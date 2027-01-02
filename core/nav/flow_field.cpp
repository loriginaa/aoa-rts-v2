#include "core/nav/flow_field.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

namespace aoa {
namespace nav {

namespace {

uint8_t layer_to_idx(NavLayer layer) noexcept {
    switch (layer) {
    case NavLayer::Land:
        return 0u;
    case NavLayer::Water:
        return 1u;
    case NavLayer::WallTop:
        return 2u;
    }
    return 0u;
}

NavLayer idx_to_layer(uint8_t idx) noexcept {
    switch (idx) {
    case 0u:
        return NavLayer::Land;
    case 1u:
        return NavLayer::Water;
    case 2u:
        return NavLayer::WallTop;
    }
    return NavLayer::Land;
}

inline void mark_chunk_bit(uint64_t touched_mask[4], uint16_t tx, uint16_t ty) noexcept {
    const uint32_t cx = static_cast<uint32_t>(tx) >> 4u;
    const uint32_t cy = static_cast<uint32_t>(ty) >> 4u;
    const uint32_t c = (cy << 4u) | cx;
    touched_mask[c >> 6u] |= (1ULL << (c & 63u));
}

inline void finalize_chunk_snapshots(const uint64_t touched_mask[4],
                                     uint32_t chunk_ver_snapshot[kNavMaxChunkCount],
                                     const NavGrid& grid) noexcept;

inline bool land_passable_raw(const uint8_t* flags_ptr,
                              const uint8_t* owners_ptr,
                              uint32_t idx,
                              uint8_t gate_mask) noexcept {
    const uint8_t flags = flags_ptr[idx];
    if ((flags & TILE_PASS_LAND) == 0u) return false;
    if ((flags & TILE_IS_GATE) != 0u) {
        if ((flags & TILE_GATE_OPEN) == 0u) return false;
        const uint8_t owner = owners_ptr[idx];
        if (owner >= 8u || (((gate_mask >> owner) & 1u) == 0u)) return false;
    }
    return true;
}

uint32_t ctz64_portable(uint64_t v) noexcept {
    uint32_t n = 0;
    if ((v & 0x00000000FFFFFFFFULL) == 0ULL) { n += 32u; v >>= 32u; }
    if ((v & 0x000000000000FFFFULL) == 0ULL) { n += 16u; v >>= 16u; }
    if ((v & 0x00000000000000FFULL) == 0ULL) { n += 8u;  v >>= 8u;  }
    if ((v & 0x000000000000000FULL) == 0ULL) { n += 4u;  v >>= 4u;  }
    if ((v & 0x0000000000000003ULL) == 0ULL) { n += 2u;  v >>= 2u;  }
    if ((v & 0x0000000000000001ULL) == 0ULL) { n += 1u; }
    return n;
}

inline void finalize_chunk_snapshots(const uint64_t touched_mask[4],
                                     uint32_t chunk_ver_snapshot[kNavMaxChunkCount],
                                     const NavGrid& grid) noexcept {
    const uint32_t* cvers = grid.chunk_versions_data();
    for (uint32_t word = 0u; word < 4u; ++word) {
        uint64_t mask = touched_mask[word];
        while (mask != 0ULL) {
            const uint32_t bit = ctz64_portable(mask);
            const uint32_t c = (word << 6u) | bit;
            chunk_ver_snapshot[c] = cvers[c];
            mask &= (mask - 1ULL);
        }
    }
}

} // namespace

FlowFieldCache::FlowFieldCache() {
    entries_.resize(kMaxCachedFields);
}

void FlowFieldCache::reset() {
    for (CacheEntry& e : entries_) {
        e.valid = false;
        e.last_used_tick = 0;
        e.touched_chunks_mask[0] = 0ULL;
        e.touched_chunks_mask[1] = 0ULL;
        e.touched_chunks_mask[2] = 0ULL;
        e.touched_chunks_mask[3] = 0ULL;
        e.primary_cost.clear();
        e.wall_cost.clear();
        e.land_dir_cache.clear();
    }
    key_slots_.fill(KeySlot{});
    last_hit_slot_ = 0;
    cache_hits_ = 0;
    cache_misses_ = 0;
}

uint64_t FlowFieldCache::cache_hits() const noexcept {
    return cache_hits_;
}

uint64_t FlowFieldCache::cache_misses() const noexcept {
    return cache_misses_;
}

bool FlowFieldCache::is_entry_valid(CacheEntry& entry, const NavGrid& grid) noexcept {
    if (!entry.valid) {
        return false;
    }
    if (entry.grid_w != grid.width() || entry.grid_h != grid.height()) {
        return false;
    }
    if (entry.allow_portals && entry.cached_portal_version != grid.portal_version()) {
        return false;
    }
    const uint32_t tv = grid.terrain_version();
    const uint32_t gv = grid.gate_version();
    if (entry.verified_terrain_ver == tv && entry.verified_gate_ver == gv) {
        return true;
    }
    for (uint32_t word = 0; word < 4u; ++word) {
        uint64_t mask = entry.touched_chunks_mask[word];
        while (mask != 0ULL) {
            const uint32_t bit = ctz64_portable(mask);
            const uint32_t c = word * 64u + bit;
            const uint16_t cx = static_cast<uint16_t>(c % kNavMaxChunks);
            const uint16_t cy = static_cast<uint16_t>(c / kNavMaxChunks);
            if (entry.chunk_ver_snapshot[c] != grid.chunk_version(cx, cy)) {
                return false;
            }
            mask &= (mask - 1ULL);
        }
    }
    entry.verified_terrain_ver = tv;
    entry.verified_gate_ver = gv;
    return true;
}

void FlowFieldCache::build_entry(size_t slot_idx,
                                 const NavGrid& grid,
                                 uint16_t goal_x, uint16_t goal_y,
                                 NavLayer goal_layer,
                                 uint8_t gate_owner_mask,
                                 bool allow_portals,
                                 uint32_t current_tick) {
    CacheEntry& entry = entries_[slot_idx];
    const uint16_t w = grid.width();
    const uint16_t h = grid.height();
    const size_t total = static_cast<size_t>(w) * static_cast<size_t>(h);

    const bool effective_portals = (goal_layer != NavLayer::Water) && allow_portals;

    entry.valid = true;
    entry.goal_x = goal_x;
    entry.goal_y = goal_y;
    entry.goal_layer = goal_layer;
    entry.gate_owner_mask = gate_owner_mask;
    entry.allow_portals = effective_portals;
    entry.grid_w = w;
    entry.grid_h = h;
    entry.last_used_tick = current_tick;
    entry.touched_chunks_mask[0] = 0ULL;
    entry.touched_chunks_mask[1] = 0ULL;
    entry.touched_chunks_mask[2] = 0ULL;
    entry.touched_chunks_mask[3] = 0ULL;
    entry.cached_portal_version = grid.portal_version();
    entry.verified_terrain_ver = grid.terrain_version();
    entry.verified_gate_ver = grid.gate_version();

    KeySlot& ks = key_slots_[slot_idx];
    ks.goal_x = goal_x;
    ks.goal_y = goal_y;
    ks.goal_layer = goal_layer;
    ks.gate_owner_mask = gate_owner_mask;
    ks.allow_portals = effective_portals;
    ks.valid = true;

    if (goal_layer == NavLayer::Water) {
        entry.primary_cost.resize(total);
        if (total > 0u) std::memset(entry.primary_cost.data(), 0xFF, total * sizeof(uint32_t));
        entry.wall_cost.clear();
        entry.land_dir_cache.clear();
    } else if (effective_portals) {
        entry.primary_cost.resize(total);
        entry.wall_cost.resize(total);
        if (total > 0u) {
            std::memset(entry.primary_cost.data(), 0xFF, total * sizeof(uint32_t));
            std::memset(entry.wall_cost.data(), 0xFF, total * sizeof(uint32_t));
        }
        entry.land_dir_cache.clear();
    } else if (goal_layer == NavLayer::Land) {
        entry.primary_cost.resize(total);
        entry.land_dir_cache.resize(total);
        if (total > 0u) {
            std::memset(entry.primary_cost.data(), 0xFF, total * sizeof(uint32_t));
            std::memset(entry.land_dir_cache.data(), 0xFF, total);
        }
        entry.wall_cost.clear();
    } else {
        entry.primary_cost.clear();
        entry.wall_cost.resize(total);
        if (total > 0u) std::memset(entry.wall_cost.data(), 0xFF, total * sizeof(uint32_t));
        entry.land_dir_cache.clear();
    }

    auto cost_vec_for_layer = [&entry](uint8_t lidx) -> std::vector<uint32_t>* {
        if (lidx == 2u) {
            return entry.wall_cost.empty() ? nullptr : &entry.wall_cost;
        }
        return entry.primary_cost.empty() ? nullptr : &entry.primary_cost;
    };

    if (w == 0 || h == 0 || goal_x >= w || goal_y >= h) {
        return;
    }

    for (auto& b : scratch_buckets_) {
        b.clear();
    }
    size_t active_count = 0;

    const uint8_t goal_lidx = layer_to_idx(goal_layer);
    std::vector<uint32_t>* goal_costs = cost_vec_for_layer(goal_lidx);
    if (goal_costs == nullptr) {
        return;
    }

    mark_chunk_bit(entry.touched_chunks_mask, goal_x, goal_y);

    if (grid.is_passable(goal_x, goal_y, goal_layer, gate_owner_mask)) {
        const uint32_t gidx = static_cast<uint32_t>(goal_y) * static_cast<uint32_t>(w) +
                              static_cast<uint32_t>(goal_x);
        (*goal_costs)[gidx] = 0u;
        scratch_buckets_[0].push_back(QueueNode{goal_lidx, gidx});
        ++active_count;
    } else {
        // Goal tile is blocked (e.g. building footprint): deterministically seed nearest passable tile(s).
        uint64_t best_d2 = UINT64_MAX;
        scratch_seeds_.clear();

        const uint16_t max_rx = std::max(goal_x, static_cast<uint16_t>(w - 1u - goal_x));
        const uint16_t max_ry = std::max(goal_y, static_cast<uint16_t>(h - 1u - goal_y));
        const uint16_t max_r = std::max(max_rx, max_ry);

        auto consider_seed = [&](uint16_t tx, uint16_t ty) {
            mark_chunk_bit(entry.touched_chunks_mask, tx, ty);
            if (!grid.is_passable(tx, ty, goal_layer, gate_owner_mask)) {
                return;
            }
            const int64_t dx = static_cast<int64_t>(tx) - static_cast<int64_t>(goal_x);
            const int64_t dy = static_cast<int64_t>(ty) - static_cast<int64_t>(goal_y);
            const uint64_t d2 = static_cast<uint64_t>(dx * dx + dy * dy);
            if (d2 < best_d2) {
                best_d2 = d2;
                scratch_seeds_.clear();
                scratch_seeds_.emplace_back(tx, ty);
            } else if (d2 == best_d2) {
                scratch_seeds_.emplace_back(tx, ty);
            }
        };

        for (uint16_t r = 1u; r <= max_r; ++r) {
            const uint64_t r2 = static_cast<uint64_t>(r) * static_cast<uint64_t>(r);
            if (best_d2 != UINT64_MAX && r2 > best_d2) {
                break;
            }
            const int32_t min_x = std::max<int32_t>(0, static_cast<int32_t>(goal_x) - static_cast<int32_t>(r));
            const int32_t max_x = std::min<int32_t>(static_cast<int32_t>(w) - 1,
                                                    static_cast<int32_t>(goal_x) + static_cast<int32_t>(r));
            const int32_t min_y = std::max<int32_t>(0, static_cast<int32_t>(goal_y) - static_cast<int32_t>(r));
            const int32_t max_y = std::min<int32_t>(static_cast<int32_t>(h) - 1,
                                                    static_cast<int32_t>(goal_y) + static_cast<int32_t>(r));

            const int32_t top_y = static_cast<int32_t>(goal_y) - static_cast<int32_t>(r);
            const int32_t bot_y = static_cast<int32_t>(goal_y) + static_cast<int32_t>(r);
            const int32_t left_x = static_cast<int32_t>(goal_x) - static_cast<int32_t>(r);
            const int32_t right_x = static_cast<int32_t>(goal_x) + static_cast<int32_t>(r);

            if (top_y >= 0) {
                for (int32_t x = min_x; x <= max_x; ++x) {
                    consider_seed(static_cast<uint16_t>(x), static_cast<uint16_t>(top_y));
                }
            }
            if (bot_y < static_cast<int32_t>(h)) {
                for (int32_t x = min_x; x <= max_x; ++x) {
                    consider_seed(static_cast<uint16_t>(x), static_cast<uint16_t>(bot_y));
                }
            }
            const int32_t inner_min_y = std::max(min_y, top_y + 1);
            const int32_t inner_max_y = std::min(max_y, bot_y - 1);
            for (int32_t y = inner_min_y; y <= inner_max_y; ++y) {
                if (left_x >= 0) {
                    consider_seed(static_cast<uint16_t>(left_x), static_cast<uint16_t>(y));
                }
                if (right_x < static_cast<int32_t>(w)) {
                    consider_seed(static_cast<uint16_t>(right_x), static_cast<uint16_t>(y));
                }
            }
        }

        std::sort(scratch_seeds_.begin(), scratch_seeds_.end(),
                  [](const std::pair<uint16_t, uint16_t>& a, const std::pair<uint16_t, uint16_t>& b) {
                      if (a.second != b.second) {
                          return a.second < b.second;
                      }
                      return a.first < b.first;
                  });
        for (const auto& s : scratch_seeds_) {
            const uint32_t sidx = static_cast<uint32_t>(s.second) * static_cast<uint32_t>(w) +
                                  static_cast<uint32_t>(s.first);
            if ((*goal_costs)[sidx] != 0u) {
                (*goal_costs)[sidx] = 0u;
                scratch_buckets_[0].push_back(QueueNode{goal_lidx, sidx});
                ++active_count;
            }
        }
    }

    if (active_count == 0) {
        finalize_chunk_snapshots(entry.touched_chunks_mask, entry.chunk_ver_snapshot, grid);
        return;
    }

    static constexpr int8_t kDx[8] = {0, 1, 1, 1, 0, -1, -1, -1};
    static constexpr int8_t kDy[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
    static constexpr uint32_t kStepCost[8] = {10u, 14u, 10u, 14u, 10u, 14u, 10u, 14u};

    if (!effective_portals && goal_layer == NavLayer::Land) {
        uint32_t* costs = entry.primary_cost.data();
        const uint8_t* flags_ptr = grid.tile_flags_data();
        const uint8_t* owners_ptr = grid.gate_owners_data();
        const uint32_t wu = static_cast<uint32_t>(w);
        const uint32_t hu = static_cast<uint32_t>(h);
        uint32_t cur_cost = 0u;

        while (active_count > 0) {
            while (scratch_buckets_[cur_cost & 15u].empty()) {
                ++cur_cost;
            }
            scratch_cur_bucket_.clear();
            scratch_cur_bucket_.swap(scratch_buckets_[cur_cost & 15u]);
            active_count -= scratch_cur_bucket_.size();

            const uint32_t c_card = cur_cost + 10u;
            const uint32_t c_diag = cur_cost + 14u;
            std::vector<QueueNode>& b_card = scratch_buckets_[c_card & 15u];
            std::vector<QueueNode>& b_diag = scratch_buckets_[c_diag & 15u];

            for (const QueueNode& node : scratch_cur_bucket_) {
                const uint32_t u = node.tile_idx;
                if (cur_cost > costs[u]) {
                    continue;
                }
                const uint32_t x = u % wu;
                const uint32_t y = u / wu;

                if (x > 0u && x + 1u < wu && y > 0u && y + 1u < hu) {
                    const uint32_t xm = x & 15u;
                    const uint32_t ym = y & 15u;
                    if (xm > 0u && xm < 15u && ym > 0u && ym < 15u) {
                        const uint32_t c = ((y >> 4u) << 4u) | (x >> 4u);
                        entry.touched_chunks_mask[c >> 6u] |= (1ULL << (c & 63u));
                    } else {
                        for (int oy = -1; oy <= 1; ++oy) {
                            for (int ox = -1; ox <= 1; ++ox) {
                                mark_chunk_bit(entry.touched_chunks_mask,
                                               static_cast<uint16_t>(static_cast<int32_t>(x) + ox),
                                               static_cast<uint16_t>(static_cast<int32_t>(y) + oy));
                            }
                        }
                    }

                    const uint32_t n_idx = u - wu;
                    const uint32_t e_idx = u + 1u;
                    const uint32_t s_idx = u + wu;
                    const uint32_t w_idx = u - 1u;

                    const bool n_ok = land_passable_raw(flags_ptr, owners_ptr, n_idx, gate_owner_mask);
                    const bool e_ok = land_passable_raw(flags_ptr, owners_ptr, e_idx, gate_owner_mask);
                    const bool s_ok = land_passable_raw(flags_ptr, owners_ptr, s_idx, gate_owner_mask);
                    const bool w_ok = land_passable_raw(flags_ptr, owners_ptr, w_idx, gate_owner_mask);

                    if (n_ok && c_card < costs[n_idx]) {
                        costs[n_idx] = c_card;
                        b_card.push_back(QueueNode{0u, n_idx});
                        ++active_count;
                    }
                    if (e_ok && c_card < costs[e_idx]) {
                        costs[e_idx] = c_card;
                        b_card.push_back(QueueNode{0u, e_idx});
                        ++active_count;
                    }
                    if (s_ok && c_card < costs[s_idx]) {
                        costs[s_idx] = c_card;
                        b_card.push_back(QueueNode{0u, s_idx});
                        ++active_count;
                    }
                    if (w_ok && c_card < costs[w_idx]) {
                        costs[w_idx] = c_card;
                        b_card.push_back(QueueNode{0u, w_idx});
                        ++active_count;
                    }

                    if (n_ok && e_ok) {
                        const uint32_t ne = n_idx + 1u;
                        if (land_passable_raw(flags_ptr, owners_ptr, ne, gate_owner_mask) && c_diag < costs[ne]) {
                            costs[ne] = c_diag;
                            b_diag.push_back(QueueNode{0u, ne});
                            ++active_count;
                        }
                    }
                    if (s_ok && e_ok) {
                        const uint32_t se = s_idx + 1u;
                        if (land_passable_raw(flags_ptr, owners_ptr, se, gate_owner_mask) && c_diag < costs[se]) {
                            costs[se] = c_diag;
                            b_diag.push_back(QueueNode{0u, se});
                            ++active_count;
                        }
                    }
                    if (s_ok && w_ok) {
                        const uint32_t sw = s_idx - 1u;
                        if (land_passable_raw(flags_ptr, owners_ptr, sw, gate_owner_mask) && c_diag < costs[sw]) {
                            costs[sw] = c_diag;
                            b_diag.push_back(QueueNode{0u, sw});
                            ++active_count;
                        }
                    }
                    if (n_ok && w_ok) {
                        const uint32_t nw = n_idx - 1u;
                        if (land_passable_raw(flags_ptr, owners_ptr, nw, gate_owner_mask) && c_diag < costs[nw]) {
                            costs[nw] = c_diag;
                            b_diag.push_back(QueueNode{0u, nw});
                            ++active_count;
                        }
                    }
                } else {
                    mark_chunk_bit(entry.touched_chunks_mask, static_cast<uint16_t>(x), static_cast<uint16_t>(y));
                    for (int d = 0; d < 8; ++d) {
                        const int32_t nx_i = static_cast<int32_t>(x) + static_cast<int32_t>(kDx[d]);
                        const int32_t ny_i = static_cast<int32_t>(y) + static_cast<int32_t>(kDy[d]);
                        if (nx_i < 0 || ny_i < 0 ||
                            nx_i >= static_cast<int32_t>(w) || ny_i >= static_cast<int32_t>(h)) {
                            continue;
                        }
                        const uint16_t nx = static_cast<uint16_t>(nx_i);
                        const uint16_t ny = static_cast<uint16_t>(ny_i);
                        mark_chunk_bit(entry.touched_chunks_mask, nx, ny);
                        const uint32_t nidx = static_cast<uint32_t>(ny) * wu + static_cast<uint32_t>(nx);
                        if (!land_passable_raw(flags_ptr, owners_ptr, nidx, gate_owner_mask)) {
                            continue;
                        }
                        if (kDx[d] != 0 && kDy[d] != 0) {
                            mark_chunk_bit(entry.touched_chunks_mask, nx, static_cast<uint16_t>(y));
                            mark_chunk_bit(entry.touched_chunks_mask, static_cast<uint16_t>(x), ny);
                            if (!land_passable_raw(flags_ptr, owners_ptr, static_cast<uint32_t>(y) * wu + nx, gate_owner_mask) ||
                                !land_passable_raw(flags_ptr, owners_ptr, static_cast<uint32_t>(ny) * wu + x, gate_owner_mask)) {
                                continue;
                            }
                        }
                        const uint32_t ncost = cur_cost + kStepCost[d];
                        if (ncost < costs[nidx]) {
                            costs[nidx] = ncost;
                            scratch_buckets_[ncost & 15u].push_back(QueueNode{0u, nidx});
                            ++active_count;
                        }
                    }
                }
            }
        }
        finalize_chunk_snapshots(entry.touched_chunks_mask, entry.chunk_ver_snapshot, grid);
        return;
    }

    scratch_portal_edges_.clear();
    if (effective_portals) {
        const auto& portals = grid.portals();
        scratch_portal_edges_.reserve(portals.size() * 2u);
        for (const PortalLink& p : portals) {
            if ((p.allowed_player_mask & gate_owner_mask) == 0u) {
                continue;
            }
            if (p.ax < w && p.ay < h && p.bx < w && p.by < h) {
                if ((p.alayer == NavLayer::Land || p.alayer == NavLayer::WallTop) &&
                    (p.blayer == NavLayer::Land || p.blayer == NavLayer::WallTop)) {
                    const uint32_t a_idx = static_cast<uint32_t>(p.ay) * static_cast<uint32_t>(w) +
                                           static_cast<uint32_t>(p.ax);
                    const uint32_t b_idx = static_cast<uint32_t>(p.by) * static_cast<uint32_t>(w) +
                                           static_cast<uint32_t>(p.bx);
                    const uint8_t a_lidx = layer_to_idx(p.alayer);
                    const uint8_t b_lidx = layer_to_idx(p.blayer);

                    scratch_portal_edges_.push_back(PortalEdge{a_lidx, a_idx, b_lidx, p.bx, p.by, p.blayer});
                    scratch_portal_edges_.push_back(PortalEdge{b_lidx, b_idx, a_lidx, p.ax, p.ay, p.alayer});
                }
            }
        }
        std::sort(scratch_portal_edges_.begin(), scratch_portal_edges_.end(),
                  [](const PortalEdge& lhs, const PortalEdge& rhs) {
                      if (lhs.src_layer_idx != rhs.src_layer_idx) {
                          return lhs.src_layer_idx < rhs.src_layer_idx;
                      }
                      if (lhs.src_tile_idx != rhs.src_tile_idx) {
                          return lhs.src_tile_idx < rhs.src_tile_idx;
                      }
                      if (lhs.dst_layer_idx != rhs.dst_layer_idx) {
                          return lhs.dst_layer_idx < rhs.dst_layer_idx;
                      }
                      if (lhs.dst_y != rhs.dst_y) {
                          return lhs.dst_y < rhs.dst_y;
                      }
                      return lhs.dst_x < rhs.dst_x;
                  });
    }

    uint32_t cur_cost = 0u;

    while (active_count > 0) {
        while (scratch_buckets_[cur_cost & 15u].empty()) {
            ++cur_cost;
        }
        scratch_cur_bucket_.clear();
        scratch_cur_bucket_.swap(scratch_buckets_[cur_cost & 15u]);
        active_count -= scratch_cur_bucket_.size();

        for (const QueueNode& node : scratch_cur_bucket_) {
            std::vector<uint32_t>* cur_costs = cost_vec_for_layer(node.layer_idx);
            if (cur_costs == nullptr || cur_cost > (*cur_costs)[node.tile_idx]) {
                continue;
            }

            const uint16_t x = static_cast<uint16_t>(node.tile_idx % static_cast<uint32_t>(w));
            const uint16_t y = static_cast<uint16_t>(node.tile_idx / static_cast<uint32_t>(w));
            const NavLayer layer = idx_to_layer(node.layer_idx);
            mark_chunk_bit(entry.touched_chunks_mask, x, y);

            for (int d = 0; d < 8; ++d) {
                const int32_t nx_i = static_cast<int32_t>(x) + static_cast<int32_t>(kDx[d]);
                const int32_t ny_i = static_cast<int32_t>(y) + static_cast<int32_t>(kDy[d]);
                if (nx_i < 0 || ny_i < 0 ||
                    nx_i >= static_cast<int32_t>(w) || ny_i >= static_cast<int32_t>(h)) {
                    continue;
                }
                const uint16_t nx = static_cast<uint16_t>(nx_i);
                const uint16_t ny = static_cast<uint16_t>(ny_i);
                mark_chunk_bit(entry.touched_chunks_mask, nx, ny);

                if (!grid.is_passable(nx, ny, layer, gate_owner_mask)) {
                    continue;
                }
                if (kDx[d] != 0 && kDy[d] != 0) {
                    mark_chunk_bit(entry.touched_chunks_mask, nx, y);
                    mark_chunk_bit(entry.touched_chunks_mask, x, ny);
                    if (!grid.is_passable(nx, y, layer, gate_owner_mask) ||
                        !grid.is_passable(x, ny, layer, gate_owner_mask)) {
                        continue;
                    }
                }

                const uint32_t nidx = static_cast<uint32_t>(ny) * static_cast<uint32_t>(w) +
                                      static_cast<uint32_t>(nx);
                const uint32_t ncost = cur_cost + kStepCost[d];
                if (ncost < (*cur_costs)[nidx]) {
                    (*cur_costs)[nidx] = ncost;
                    scratch_buckets_[ncost & 15u].push_back(QueueNode{node.layer_idx, nidx});
                    ++active_count;
                }
            }

            if (effective_portals && !scratch_portal_edges_.empty()) {
                PortalEdge key{};
                key.src_layer_idx = node.layer_idx;
                key.src_tile_idx = node.tile_idx;
                auto it = std::lower_bound(
                    scratch_portal_edges_.begin(), scratch_portal_edges_.end(), key,
                    [](const PortalEdge& edge, const PortalEdge& target) {
                        if (edge.src_layer_idx != target.src_layer_idx) {
                            return edge.src_layer_idx < target.src_layer_idx;
                        }
                        return edge.src_tile_idx < target.src_tile_idx;
                    });
                for (; it != scratch_portal_edges_.end() &&
                       it->src_layer_idx == node.layer_idx &&
                       it->src_tile_idx == node.tile_idx; ++it) {
                    mark_chunk_bit(entry.touched_chunks_mask, it->dst_x, it->dst_y);
                    if (!grid.is_passable(it->dst_x, it->dst_y, it->dst_layer, gate_owner_mask)) {
                        continue;
                    }
                    std::vector<uint32_t>* dst_costs = cost_vec_for_layer(it->dst_layer_idx);
                    if (dst_costs == nullptr) {
                        continue;
                    }
                    const uint32_t dst_idx = static_cast<uint32_t>(it->dst_y) * static_cast<uint32_t>(w) +
                                             static_cast<uint32_t>(it->dst_x);
                    const uint32_t ncost = cur_cost + 10u;
                    if (ncost < (*dst_costs)[dst_idx]) {
                        (*dst_costs)[dst_idx] = ncost;
                        scratch_buckets_[ncost & 15u].push_back(QueueNode{it->dst_layer_idx, dst_idx});
                        ++active_count;
                    }
                }
            }
        }
    }
    finalize_chunk_snapshots(entry.touched_chunks_mask, entry.chunk_ver_snapshot, grid);
}

FlowFieldCache::CacheEntry* FlowFieldCache::acquire_entry(const NavGrid& grid,
                                                          uint16_t goal_x, uint16_t goal_y,
                                                          NavLayer goal_layer,
                                                          uint8_t gate_owner_mask,
                                                          bool allow_portals,
                                                          uint32_t current_tick) {
    if (grid.width() == 0 || grid.height() == 0 ||
        goal_x >= grid.width() || goal_y >= grid.height()) {
        return nullptr;
    }

    const bool effective_portals = (goal_layer != NavLayer::Water) && allow_portals;

    // Fast MRU check
    if (last_hit_slot_ < entries_.size()) {
        const KeySlot& ks = key_slots_[last_hit_slot_];
        if (ks.valid &&
            ks.goal_x == goal_x &&
            ks.goal_y == goal_y &&
            ks.goal_layer == goal_layer &&
            ks.gate_owner_mask == gate_owner_mask &&
            ks.allow_portals == effective_portals) {
            CacheEntry& e = entries_[last_hit_slot_];
            if (is_entry_valid(e, grid)) {
                e.last_used_tick = current_tick;
                ++cache_hits_;
                return &e;
            }
        }
    }

    // Pass 1: compact L1 scan of key_slots_ before touching CacheEntry
    size_t key_match_slot = kMaxCachedFields;
    for (size_t i = 0; i < kMaxCachedFields; ++i) {
        const KeySlot& ks = key_slots_[i];
        if (ks.valid &&
            ks.goal_x == goal_x &&
            ks.goal_y == goal_y &&
            ks.goal_layer == goal_layer &&
            ks.gate_owner_mask == gate_owner_mask &&
            ks.allow_portals == effective_portals) {
            CacheEntry& e = entries_[i];
            if (is_entry_valid(e, grid)) {
                e.last_used_tick = current_tick;
                last_hit_slot_ = i;
                ++cache_hits_;
                return &e;
            }
            key_match_slot = i;
            break;
        }
    }

    // Pass 2 (cache miss only): find invalid or LRU slot
    ++cache_misses_;
    size_t target_slot = key_match_slot;
    if (target_slot >= kMaxCachedFields) {
        size_t invalid_slot = kMaxCachedFields;
        size_t lru_slot = 0;
        uint32_t lru_tick = UINT32_MAX;
        for (size_t i = 0; i < entries_.size(); ++i) {
            CacheEntry& e = entries_[i];
            if (!e.valid || !is_entry_valid(e, grid)) {
                invalid_slot = i;
                break;
            }
            if (e.last_used_tick < lru_tick) {
                lru_tick = e.last_used_tick;
                lru_slot = i;
            }
        }
        target_slot = (invalid_slot < kMaxCachedFields) ? invalid_slot : lru_slot;
    }

    build_entry(target_slot, grid, goal_x, goal_y, goal_layer,
                gate_owner_mask, effective_portals, current_tick);
    last_hit_slot_ = target_slot;
    return &entries_[target_slot];
}

const uint32_t* FlowFieldCache::acquire_cost_field(const NavGrid& grid,
                                                   uint16_t goal_x, uint16_t goal_y,
                                                   NavLayer goal_layer,
                                                   uint8_t gate_owner_mask,
                                                   bool allow_portals,
                                                   uint32_t current_tick,
                                                   NavLayer query_layer) {
    const CacheEntry* entry = acquire_entry(grid, goal_x, goal_y, goal_layer,
                                            gate_owner_mask, allow_portals, current_tick);
    if (entry == nullptr) {
        return nullptr;
    }
    if (query_layer == NavLayer::WallTop) {
        return entry->wall_cost.empty() ? nullptr : entry->wall_cost.data();
    }
    if (query_layer == NavLayer::Water) {
        if (goal_layer != NavLayer::Water) {
            return nullptr;
        }
        return entry->primary_cost.empty() ? nullptr : entry->primary_cost.data();
    }
    // query_layer == NavLayer::Land
    if (goal_layer == NavLayer::Water) {
        return nullptr;
    }
    return entry->primary_cost.empty() ? nullptr : entry->primary_cost.data();
}

FlowDir FlowFieldCache::sample_dir(const NavGrid& grid,
                                   uint16_t x, uint16_t y,
                                   NavLayer current_layer,
                                   uint16_t goal_x, uint16_t goal_y,
                                   NavLayer goal_layer,
                                   uint8_t gate_owner_mask,
                                   bool allow_portals,
                                   uint32_t current_tick) {
    FlowDir out{};
    const uint16_t w = grid.width();
    const uint16_t h = grid.height();
    if (x >= w || y >= h || goal_x >= w || goal_y >= h) {
        return out;
    }

    const bool effective_portals = (goal_layer != NavLayer::Water) && allow_portals;
    if (current_layer == NavLayer::Water && goal_layer != NavLayer::Water) {
        return out;
    }
    if (current_layer != NavLayer::Water && goal_layer == NavLayer::Water) {
        return out;
    }
    if (!effective_portals && current_layer != goal_layer) {
        return out;
    }

    CacheEntry* entry = acquire_entry(grid, goal_x, goal_y, goal_layer,
                                      gate_owner_mask, allow_portals, current_tick);
    if (entry == nullptr) {
        return out;
    }

    static constexpr int8_t kDx[8] = {0, 1, 1, 1, 0, -1, -1, -1};
    static constexpr int8_t kDy[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
    static constexpr uint32_t kStepCost[8] = {10u, 14u, 10u, 14u, 10u, 14u, 10u, 14u};

    const uint32_t cur_idx = static_cast<uint32_t>(y) * static_cast<uint32_t>(w) + static_cast<uint32_t>(x);
    if (!effective_portals && current_layer == NavLayer::Land && goal_layer == NavLayer::Land &&
        cur_idx < entry->land_dir_cache.size()) {
        const uint8_t cached = entry->land_dir_cache[cur_idx];
        if (cached != 0xFFu) {
            if (cached < 8u) {
                out.dx = kDx[cached];
                out.dy = kDy[cached];
            }
            return out;
        }
        const uint32_t* costs = entry->primary_cost.data();
        const uint32_t cur_cost = costs[cur_idx];
        if (cur_cost == kNavUnreachable || cur_cost == 0u) {
            entry->land_dir_cache[cur_idx] = 8u;
            return out;
        }
        uint32_t best_total = UINT32_MAX;
        uint32_t best_ncost = cur_cost;
        uint8_t best_d = 8u;
        for (int d = 0; d < 8; ++d) {
            const int32_t nx_i = static_cast<int32_t>(x) + static_cast<int32_t>(kDx[d]);
            const int32_t ny_i = static_cast<int32_t>(y) + static_cast<int32_t>(kDy[d]);
            if (nx_i < 0 || ny_i < 0 ||
                nx_i >= static_cast<int32_t>(w) || ny_i >= static_cast<int32_t>(h)) {
                continue;
            }
            const uint16_t nx = static_cast<uint16_t>(nx_i);
            const uint16_t ny = static_cast<uint16_t>(ny_i);
            if (!grid.is_passable(nx, ny, NavLayer::Land, gate_owner_mask)) {
                continue;
            }
            if (kDx[d] != 0 && kDy[d] != 0) {
                if (!grid.is_passable(nx, y, NavLayer::Land, gate_owner_mask) ||
                    !grid.is_passable(x, ny, NavLayer::Land, gate_owner_mask)) {
                    continue;
                }
            }
            const uint32_t nidx = static_cast<uint32_t>(ny) * static_cast<uint32_t>(w) + static_cast<uint32_t>(nx);
            const uint32_t ncost = costs[nidx];
            if (ncost == kNavUnreachable || ncost >= cur_cost) {
                continue;
            }
            const uint32_t total = ncost + kStepCost[d];
            if (total < best_total || (total == best_total && ncost < best_ncost)) {
                best_total = total;
                best_ncost = ncost;
                best_d = static_cast<uint8_t>(d);
                out.dx = kDx[d];
                out.dy = kDy[d];
            }
        }
        entry->land_dir_cache[cur_idx] = best_d;
        return out;
    }

    auto cost_for = [entry](NavLayer l, uint32_t idx) -> uint32_t {
        if (l == NavLayer::WallTop) {
            return entry->wall_cost.empty() ? kNavUnreachable : entry->wall_cost[idx];
        }
        return entry->primary_cost.empty() ? kNavUnreachable : entry->primary_cost[idx];
    };

    const uint32_t cur_cost = cost_for(current_layer, cur_idx);
    if (cur_cost == kNavUnreachable || cur_cost == 0u) {
        return out;
    }

    uint32_t best_total = UINT32_MAX;
    uint32_t best_ncost = cur_cost;

    for (int d = 0; d < 8; ++d) {
        const int32_t nx_i = static_cast<int32_t>(x) + static_cast<int32_t>(kDx[d]);
        const int32_t ny_i = static_cast<int32_t>(y) + static_cast<int32_t>(kDy[d]);
        if (nx_i < 0 || ny_i < 0 ||
            nx_i >= static_cast<int32_t>(w) || ny_i >= static_cast<int32_t>(h)) {
            continue;
        }
        const uint16_t nx = static_cast<uint16_t>(nx_i);
        const uint16_t ny = static_cast<uint16_t>(ny_i);
        if (!grid.is_passable(nx, ny, current_layer, gate_owner_mask)) {
            continue;
        }
        if (kDx[d] != 0 && kDy[d] != 0) {
            if (!grid.is_passable(nx, y, current_layer, gate_owner_mask) ||
                !grid.is_passable(x, ny, current_layer, gate_owner_mask)) {
                continue;
            }
        }
        const uint32_t nidx = static_cast<uint32_t>(ny) * static_cast<uint32_t>(w) + static_cast<uint32_t>(nx);
        const uint32_t ncost = cost_for(current_layer, nidx);
        if (ncost == kNavUnreachable || ncost >= cur_cost) {
            continue;
        }
        const uint32_t total = ncost + kStepCost[d];
        if (total < best_total || (total == best_total && ncost < best_ncost)) {
            best_total = total;
            best_ncost = ncost;
            out.dx = kDx[d];
            out.dy = kDy[d];
            out.use_portal = false;
            out.portal_target_layer = NavLayer::Land;
            out.portal_dst_x = 0;
            out.portal_dst_y = 0;
        }
    }

    if (effective_portals) {
        for (const PortalLink& p : grid.portals()) {
            if ((p.allowed_player_mask & gate_owner_mask) == 0u) {
                continue;
            }
            bool match = false;
            uint16_t dst_x = 0;
            uint16_t dst_y = 0;
            NavLayer dst_layer = NavLayer::Land;
            if (p.ax == x && p.ay == y && p.alayer == current_layer) {
                match = true;
                dst_x = p.bx;
                dst_y = p.by;
                dst_layer = p.blayer;
            } else if (p.bx == x && p.by == y && p.blayer == current_layer) {
                match = true;
                dst_x = p.ax;
                dst_y = p.ay;
                dst_layer = p.alayer;
            }
            if (!match || dst_x >= w || dst_y >= h) {
                continue;
            }
            if (!grid.is_passable(dst_x, dst_y, dst_layer, gate_owner_mask)) {
                continue;
            }
            const uint32_t dst_idx = static_cast<uint32_t>(dst_y) * static_cast<uint32_t>(w) +
                                     static_cast<uint32_t>(dst_x);
            const uint32_t ncost = cost_for(dst_layer, dst_idx);
            if (ncost == kNavUnreachable || ncost >= cur_cost) {
                continue;
            }
            const uint32_t total = ncost + 10u;
            if (total < best_total || (total == best_total && ncost < best_ncost)) {
                best_total = total;
                best_ncost = ncost;
                out.dx = 0;
                out.dy = 0;
                out.use_portal = true;
                out.portal_target_layer = dst_layer;
                out.portal_dst_x = dst_x;
                out.portal_dst_y = dst_y;
            }
        }
    }

    return out;
}

} // namespace nav
} // namespace aoa
