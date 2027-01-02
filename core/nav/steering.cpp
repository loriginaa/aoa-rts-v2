#include "core/nav/steering.hpp"

#include <algorithm>

#include "core/math/isqrt64.hpp"

namespace aoa {
namespace nav {

struct SteeringDetail;

namespace {

using aoa::math::Fixed32;
using aoa::math::isqrt64;

inline uint32_t fast_isqrt64(uint64_t n) noexcept {
    if (n == 0ULL) {
        return 0u;
    }
#if defined(__GNUC__) || defined(__clang__)
    const int ms_pair = (63 - __builtin_clzll(n)) >> 1;
#else
    const int ms_pair = 31;
#endif
    uint64_t rem = 0;
    uint64_t root = 0;
    for (int i = ms_pair; i >= 0; --i) {
        rem = (rem << 2) | ((n >> (i * 2)) & 3ULL);
        const uint64_t trial = (root << 2) | 1ULL;
        root <<= 1;
        if (rem >= trial) {
            rem -= trial;
            root |= 1ULL;
        }
    }
    return static_cast<uint32_t>(root);
}

int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) noexcept {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

uint16_t clamp_tile_x(Fixed32 x, uint16_t w) noexcept {
    const int32_t tx = clamp_i32(x.floor_int(), 0, static_cast<int32_t>(w) - 1);
    return static_cast<uint16_t>(tx);
}

uint16_t clamp_tile_y(Fixed32 y, uint16_t h) noexcept {
    const int32_t ty = clamp_i32(y.floor_int(), 0, static_cast<int32_t>(h) - 1);
    return static_cast<uint16_t>(ty);
}

bool segment_passable(const NavGrid& grid,
                      Fixed32 x0, Fixed32 y0,
                      Fixed32 x1, Fixed32 y1,
                      NavLayer layer,
                      uint8_t gate_mask) noexcept {
    const uint16_t w = grid.width();
    const uint16_t h = grid.height();
    if (w == 0 || h == 0) {
        return false;
    }
    const int64_t dx = static_cast<int64_t>(x1.raw()) - static_cast<int64_t>(x0.raw());
    const int64_t dy = static_cast<int64_t>(y1.raw()) - static_cast<int64_t>(y0.raw());

    int32_t prev_tx = clamp_i32(x0.floor_int(), 0, static_cast<int32_t>(w) - 1);
    int32_t prev_ty = clamp_i32(y0.floor_int(), 0, static_cast<int32_t>(h) - 1);

    constexpr int32_t kSamples = 8;
    for (int32_t s = 1; s <= kSamples; ++s) {
        const Fixed32 sx = Fixed32::from_raw(
            Fixed32::saturate_i32(static_cast<int64_t>(x0.raw()) + (dx * s) / kSamples));
        const Fixed32 sy = Fixed32::from_raw(
            Fixed32::saturate_i32(static_cast<int64_t>(y0.raw()) + (dy * s) / kSamples));
        const int32_t tx = sx.floor_int();
        const int32_t ty = sy.floor_int();
        if (tx < 0 || ty < 0 || tx >= static_cast<int32_t>(w) || ty >= static_cast<int32_t>(h)) {
            return false;
        }
        if (!grid.is_passable(static_cast<uint16_t>(tx), static_cast<uint16_t>(ty), layer, gate_mask)) {
            return false;
        }
        if (tx != prev_tx && ty != prev_ty) {
            if (!grid.is_passable(static_cast<uint16_t>(tx), static_cast<uint16_t>(prev_ty), layer, gate_mask) ||
                !grid.is_passable(static_cast<uint16_t>(prev_tx), static_cast<uint16_t>(ty), layer, gate_mask)) {
                return false;
            }
        }
        prev_tx = tx;
        prev_ty = ty;
    }
    return true;
}

bool pos_is_passable(const NavGrid& grid, Fixed32 x, Fixed32 y, NavLayer layer, uint8_t gate_mask) noexcept {
    if (x.raw() < 0 || y.raw() < 0) {
        return false;
    }
    const int32_t tx = x.floor_int();
    const int32_t ty = y.floor_int();
    if (tx < 0 || ty < 0 ||
        tx >= static_cast<int32_t>(grid.width()) || ty >= static_cast<int32_t>(grid.height())) {
        return false;
    }
    return grid.is_passable(static_cast<uint16_t>(tx), static_cast<uint16_t>(ty), layer, gate_mask);
}

void clamp_against_impassable_edges(const NavGrid& grid,
                                    NavLayer layer,
                                    uint8_t gate_mask,
                                    Fixed32 cur_x, Fixed32 cur_y,
                                    Fixed32 radius,
                                    Fixed32& io_new_x, Fixed32& io_new_y) noexcept {
    const uint16_t w = grid.width();
    const uint16_t h = grid.height();
    if (w == 0 || h == 0) {
        io_new_x = cur_x;
        io_new_y = cur_y;
        return;
    }

    const Fixed32 max_margin = Fixed32::from_ratio(3, 8);
    const Fixed32 min_margin = Fixed32::from_ratio(1, 16);
    const Fixed32 eff_r = (radius < min_margin) ? min_margin : ((radius > max_margin) ? max_margin : radius);

    const Fixed32 min_bound = eff_r;
    const Fixed32 max_x_bound = Fixed32::from_int(w) - eff_r;
    const Fixed32 max_y_bound = Fixed32::from_int(h) - eff_r;

    if (io_new_x < min_bound) { io_new_x = min_bound; }
    if (io_new_x > max_x_bound) { io_new_x = max_x_bound; }
    if (io_new_y < min_bound) { io_new_y = min_bound; }
    if (io_new_y > max_y_bound) { io_new_y = max_y_bound; }

    // Prevent entering an impassable tile; allow sliding along passable axis.
    bool cur_passable = pos_is_passable(grid, io_new_x, io_new_y, layer, gate_mask);
    if (!cur_passable) {
        const bool x_ok = pos_is_passable(grid, io_new_x, cur_y, layer, gate_mask);
        const bool y_ok = pos_is_passable(grid, cur_x, io_new_y, layer, gate_mask);
        if (x_ok && !y_ok) {
            io_new_y = cur_y;
            cur_passable = true;
        } else if (y_ok && !x_ok) {
            io_new_x = cur_x;
            cur_passable = true;
        } else if (x_ok && y_ok) {
            const int64_t dx_abs = static_cast<int64_t>((io_new_x - cur_x).abs().raw());
            const int64_t dy_abs = static_cast<int64_t>((io_new_y - cur_y).abs().raw());
            if (dx_abs >= dy_abs) {
                io_new_y = cur_y;
            } else {
                io_new_x = cur_x;
            }
            cur_passable = true;
        } else {
            io_new_x = cur_x;
            io_new_y = cur_y;
            cur_passable = pos_is_passable(grid, io_new_x, io_new_y, layer, gate_mask);
        }
    }

    if (!cur_passable) {
        return;
    }

    const int32_t tx = clamp_i32(io_new_x.floor_int(), 0, static_cast<int32_t>(w) - 1);
    const int32_t ty = clamp_i32(io_new_y.floor_int(), 0, static_cast<int32_t>(h) - 1);
    const uint16_t utx = static_cast<uint16_t>(tx);
    const uint16_t uty = static_cast<uint16_t>(ty);

    // Push back from adjacent impassable tile edges.
    if (tx == 0 || !grid.is_passable(static_cast<uint16_t>(tx - 1), uty, layer, gate_mask)) {
        const Fixed32 min_x = Fixed32::from_int(tx) + eff_r;
        if (io_new_x < min_x) {
            io_new_x = min_x;
        }
    }
    if (tx + 1 >= static_cast<int32_t>(w) ||
        !grid.is_passable(static_cast<uint16_t>(tx + 1), uty, layer, gate_mask)) {
        const Fixed32 max_x = Fixed32::from_int(tx + 1) - eff_r;
        if (io_new_x > max_x) {
            io_new_x = max_x;
        }
    }
    if (ty == 0 || !grid.is_passable(utx, static_cast<uint16_t>(ty - 1), layer, gate_mask)) {
        const Fixed32 min_y = Fixed32::from_int(ty) + eff_r;
        if (io_new_y < min_y) {
            io_new_y = min_y;
        }
    }
    if (ty + 1 >= static_cast<int32_t>(h) ||
        !grid.is_passable(utx, static_cast<uint16_t>(ty + 1), layer, gate_mask)) {
        const Fixed32 max_y = Fixed32::from_int(ty + 1) - eff_r;
        if (io_new_y > max_y) {
            io_new_y = max_y;
        }
    }

    // Push out from impassable diagonal corner vertices if within eff_r.
    static constexpr int32_t kCornerDx[4] = {-1, 1, -1, 1};
    static constexpr int32_t kCornerDy[4] = {-1, -1, 1, 1};
    for (int c = 0; c < 4; ++c) {
        const int32_t nx = tx + kCornerDx[c];
        const int32_t ny = ty + kCornerDy[c];
        if (nx < 0 || ny < 0 || nx >= static_cast<int32_t>(w) || ny >= static_cast<int32_t>(h)) {
            continue;
        }
        if (grid.is_passable(static_cast<uint16_t>(nx), static_cast<uint16_t>(ny), layer, gate_mask)) {
            continue;
        }
        const Fixed32 vx = Fixed32::from_int((kCornerDx[c] > 0) ? (tx + 1) : tx);
        const Fixed32 vy = Fixed32::from_int((kCornerDy[c] > 0) ? (ty + 1) : ty);
        const int64_t cdx = static_cast<int64_t>(io_new_x.raw()) - static_cast<int64_t>(vx.raw());
        const int64_t cdy = static_cast<int64_t>(io_new_y.raw()) - static_cast<int64_t>(vy.raw());
        const uint64_t cdist2 = static_cast<uint64_t>(cdx * cdx) + static_cast<uint64_t>(cdy * cdy);
        const int64_t er_raw = static_cast<int64_t>(eff_r.raw());
        const uint64_t er2 = static_cast<uint64_t>(er_raw) * static_cast<uint64_t>(er_raw);
        if (cdist2 > 0ULL && cdist2 < er2) {
            const int64_t cdist = static_cast<int64_t>(fast_isqrt64(cdist2));
            if (cdist < er_raw && cdist > 0) {
                const int64_t push = er_raw - cdist;
                io_new_x = Fixed32::from_raw(Fixed32::saturate_i32(
                    static_cast<int64_t>(io_new_x.raw()) + (cdx * push) / cdist));
                io_new_y = Fixed32::from_raw(Fixed32::saturate_i32(
                    static_cast<int64_t>(io_new_y.raw()) + (cdy * push) / cdist));
            }
        }
    }
}

} // namespace

SpatialHashGrid::SpatialHashGrid() {
    cell_counts_.assign(kNumCells, 0u);
    cell_starts_.assign(kNumCells + 1u, 0u);
    cell_write_.assign(kNumCells, 0u);
}

void SpatialHashGrid::clear(uint16_t map_w, uint16_t map_h) {
    map_w_ = (map_w > kNavMaxDim) ? kNavMaxDim : map_w;
    map_h_ = (map_h > kNavMaxDim) ? kNavMaxDim : map_h;
    grid_w_ = static_cast<uint16_t>((map_w_ + kCellSize - 1u) / kCellSize);
    grid_h_ = static_cast<uint16_t>((map_h_ + kCellSize - 1u) / kCellSize);
    max_radius_ = Fixed32::zero();
    const size_t active_cells = static_cast<size_t>(grid_w_) * static_cast<size_t>(grid_h_);
    std::fill_n(cell_counts_.begin(), active_cells, 0u);
    std::fill_n(cell_starts_.begin(), active_cells + 1u, 0u);
    cell_agents_.clear();
}

void SpatialHashGrid::rebuild(uint16_t map_w, uint16_t map_h, const std::vector<NavAgent>& agents) {
    clear(map_w, map_h);
    if (grid_w_ == 0 || grid_h_ == 0 || agents.empty()) {
        return;
    }

    const size_t n = agents.size();
    const size_t active_cells = static_cast<size_t>(grid_w_) * static_cast<size_t>(grid_h_);
    agent_cell_.resize(n);
    cell_agents_.resize(n);

    for (size_t i = 0; i < n; ++i) {
        const NavAgent& a = agents[i];
        if (a.radius > max_radius_) {
            max_radius_ = a.radius;
        }
        const int32_t tx = clamp_i32(a.x.floor_int(), 0, static_cast<int32_t>(map_w_) - 1);
        const int32_t ty = clamp_i32(a.y.floor_int(), 0, static_cast<int32_t>(map_h_) - 1);
        const uint16_t cx = static_cast<uint16_t>(tx) / kCellSize;
        const uint16_t cy = static_cast<uint16_t>(ty) / kCellSize;
        const uint32_t cell = static_cast<uint32_t>(cy) * static_cast<uint32_t>(grid_w_) +
                              static_cast<uint32_t>(cx);
        agent_cell_[i] = cell;
        ++cell_counts_[cell];
    }

    uint32_t running = 0u;
    for (size_t c = 0; c < active_cells; ++c) {
        cell_starts_[c] = running;
        cell_write_[c] = running;
        running += cell_counts_[c];
    }
    cell_starts_[active_cells] = running;

    for (size_t i = 0; i < n; ++i) {
        const NavAgent& a = agents[i];
        const uint32_t pos = cell_write_[agent_cell_[i]]++;
        PackedAgent& p = cell_agents_[pos];
        p.x_raw = a.x.raw();
        p.y_raw = a.y.raw();
        p.rad_raw = a.radius.raw();
        p.entity_id = a.entity_id;
        p.agent_idx = static_cast<uint32_t>(i);
        p.layer = a.layer;
    }
}

void SpatialHashGrid::query_neighbors_unsorted(Fixed32 cx,
                                               Fixed32 cy,
                                               Fixed32 search_radius,
                                               std::vector<uint32_t>& out_agent_indices) const {
    out_agent_indices.clear();
    if (grid_w_ == 0 || grid_h_ == 0 || map_w_ == 0 || map_h_ == 0) {
        return;
    }

    const int32_t min_tx = clamp_i32((cx - search_radius).floor_int(), 0, static_cast<int32_t>(map_w_) - 1);
    const int32_t max_tx = clamp_i32((cx + search_radius).floor_int(), 0, static_cast<int32_t>(map_w_) - 1);
    const int32_t min_ty = clamp_i32((cy - search_radius).floor_int(), 0, static_cast<int32_t>(map_h_) - 1);
    const int32_t max_ty = clamp_i32((cy + search_radius).floor_int(), 0, static_cast<int32_t>(map_h_) - 1);

    const uint16_t min_cx = static_cast<uint16_t>(min_tx) / kCellSize;
    const uint16_t max_cx = static_cast<uint16_t>(max_tx) / kCellSize;
    const uint16_t min_cy = static_cast<uint16_t>(min_ty) / kCellSize;
    const uint16_t max_cy = static_cast<uint16_t>(max_ty) / kCellSize;

    for (uint16_t gy = min_cy; gy <= max_cy; ++gy) {
        const uint32_t row_off = static_cast<uint32_t>(gy) * static_cast<uint32_t>(grid_w_);
        for (uint16_t gx = min_cx; gx <= max_cx; ++gx) {
            const uint32_t cell = row_off + static_cast<uint32_t>(gx);
            const uint32_t beg = cell_starts_[cell];
            const uint32_t end = cell_starts_[cell + 1u];
            for (uint32_t k = beg; k < end; ++k) {
                out_agent_indices.push_back(cell_agents_[k].agent_idx);
            }
        }
    }
}

void SpatialHashGrid::query_neighbors(Fixed32 cx,
                                      Fixed32 cy,
                                      Fixed32 search_radius,
                                      const std::vector<NavAgent>& agents,
                                      std::vector<uint32_t>& out_agent_indices) const {
    query_neighbors_unsorted(cx, cy, search_radius, out_agent_indices);
    std::sort(out_agent_indices.begin(), out_agent_indices.end(),
              [&agents](uint32_t a, uint32_t b) {
                  if (agents[a].entity_id != agents[b].entity_id) {
                      return agents[a].entity_id < agents[b].entity_id;
                  }
                  return a < b;
              });
}

Fixed32 SpatialHashGrid::max_agent_radius() const noexcept {
    return max_radius_;
}

uint16_t SpatialHashGrid::grid_w() const noexcept {
    return grid_w_;
}

uint16_t SpatialHashGrid::grid_h() const noexcept {
    return grid_h_;
}

namespace {

} // namespace

struct SteeringDetail {
static SteerOutput compute_agent_steering_impl(const NavGrid& grid,
                                        FlowFieldCache& flow_cache,
                                        const SpatialHashGrid& spatial_hash,
                                        const std::vector<NavAgent>& agents,
                                        size_t agent_index,
                                        uint32_t current_tick,
                                        uint32_t tick_hz,
                                        std::vector<uint32_t>& neighbor_scratch) {
    SteerOutput out{};
    if (agent_index >= agents.size()) {
        return out;
    }

    const NavAgent& agent = agents[agent_index];
    out.next_stall_ticks = agent.stall_ticks;
    out.next_yield_ticks = agent.yield_ticks;
    out.next_yield_side = (agent.yield_side >= 0) ? int8_t{1} : int8_t{-1};

    const uint16_t w = grid.width();
    const uint16_t h = grid.height();
    if (w == 0 || h == 0 || agent.speed.raw() <= 0 || tick_hz == 0) {
        return out;
    }

    const uint16_t cur_tx = clamp_tile_x(agent.x, w);
    const uint16_t cur_ty = clamp_tile_y(agent.y, h);

    const int64_t max_step_raw = static_cast<int64_t>(agent.speed.raw()) / static_cast<int64_t>(tick_hz);
    if (max_step_raw <= 0) {
        return out;
    }

    const Fixed32 goal_cx = Fixed32::from_int(agent.goal_x) + Fixed32::half();
    const Fixed32 goal_cy = Fixed32::from_int(agent.goal_y) + Fixed32::half();

    const int64_t gdx_raw = static_cast<int64_t>(goal_cx.raw()) - static_cast<int64_t>(agent.x.raw());
    const int64_t gdy_raw = static_cast<int64_t>(goal_cy.raw()) - static_cast<int64_t>(agent.y.raw());
    const uint64_t gdist2_raw = static_cast<uint64_t>(gdx_raw * gdx_raw) +
                                static_cast<uint64_t>(gdy_raw * gdy_raw);
    constexpr int64_t kThreeTilesRaw = static_cast<int64_t>(3) * static_cast<int64_t>(Fixed32::kScale);
    constexpr uint64_t kThreeTilesLim2 =
        static_cast<uint64_t>(kThreeTilesRaw + 1) * static_cast<uint64_t>(kThreeTilesRaw + 1);

    int64_t desired_dx_raw = 0;
    int64_t desired_dy_raw = 0;
    bool direct_local_mode = false;

    if (agent.layer == agent.goal_layer && gdist2_raw < kThreeTilesLim2) {
        const Fixed32 form_tx = goal_cx + agent.form_offset_x;
        const Fixed32 form_ty = goal_cy + agent.form_offset_y;
        if (pos_is_passable(grid, form_tx, form_ty, agent.layer, agent.gate_owner_mask) &&
            segment_passable(grid, agent.x, agent.y, form_tx, form_ty, agent.layer, agent.gate_owner_mask)) {
            desired_dx_raw = static_cast<int64_t>(form_tx.raw()) - static_cast<int64_t>(agent.x.raw());
            desired_dy_raw = static_cast<int64_t>(form_ty.raw()) - static_cast<int64_t>(agent.y.raw());
            direct_local_mode = true;
        }
    }

    if (!direct_local_mode) {
        const FlowDir flow = flow_cache.sample_dir(grid, cur_tx, cur_ty, agent.layer,
                                                   agent.goal_x, agent.goal_y, agent.goal_layer,
                                                   agent.gate_owner_mask, agent.allow_portals,
                                                   current_tick);
        if (flow.use_portal) {
            out.transition_layer = true;
            out.next_layer = flow.portal_target_layer;
            out.portal_dst_x = flow.portal_dst_x;
            out.portal_dst_y = flow.portal_dst_y;
            out.next_stall_ticks = 0;
            out.next_yield_ticks = 0;

            const Fixed32 dst_cx = Fixed32::from_int(flow.portal_dst_x) + Fixed32::half();
            const Fixed32 dst_cy = Fixed32::from_int(flow.portal_dst_y) + Fixed32::half();
            const int64_t pdx = static_cast<int64_t>(dst_cx.raw()) - static_cast<int64_t>(agent.x.raw());
            const int64_t pdy = static_cast<int64_t>(dst_cy.raw()) - static_cast<int64_t>(agent.y.raw());
            const uint64_t pd2 = static_cast<uint64_t>(pdx * pdx) + static_cast<uint64_t>(pdy * pdy);
            const int64_t pdist = static_cast<int64_t>(fast_isqrt64(pd2));
            if (pdist > 0) {
                if (pdist <= max_step_raw) {
                    out.vx = Fixed32::from_raw(Fixed32::saturate_i32(pdx));
                    out.vy = Fixed32::from_raw(Fixed32::saturate_i32(pdy));
                } else {
                    out.vx = Fixed32::from_raw(Fixed32::saturate_i32((pdx * max_step_raw) / pdist));
                    out.vy = Fixed32::from_raw(Fixed32::saturate_i32((pdy * max_step_raw) / pdist));
                }
            }
            return out;
        }

        if (flow.dx != 0 || flow.dy != 0) {
            const int32_t next_tx = static_cast<int32_t>(cur_tx) + static_cast<int32_t>(flow.dx);
            const int32_t next_ty = static_cast<int32_t>(cur_ty) + static_cast<int32_t>(flow.dy);
            const Fixed32 next_cx = Fixed32::from_int(next_tx) + Fixed32::half();
            const Fixed32 next_cy = Fixed32::from_int(next_ty) + Fixed32::half();
            desired_dx_raw = static_cast<int64_t>(next_cx.raw()) - static_cast<int64_t>(agent.x.raw());
            desired_dy_raw = static_cast<int64_t>(next_cy.raw()) - static_cast<int64_t>(agent.y.raw());
        } else if (agent.layer == agent.goal_layer &&
                   cur_tx == agent.goal_x && cur_ty == agent.goal_y) {
            // On goal tile itself: refine toward goal center if passable.
            desired_dx_raw = gdx_raw;
            desired_dy_raw = gdy_raw;
            direct_local_mode = true;
        }
    }

    const uint64_t desired_d2 = static_cast<uint64_t>(desired_dx_raw * desired_dx_raw) +
                                static_cast<uint64_t>(desired_dy_raw * desired_dy_raw);
    const int64_t desired_dist_raw = (desired_d2 == 0ULL) ? 0 : static_cast<int64_t>(fast_isqrt64(desired_d2));

    int64_t dir_x_raw = 0;
    int64_t dir_y_raw = 0;
    int64_t desired_step_raw = 0;

    if (desired_dist_raw > 0) {
        dir_x_raw = (desired_dx_raw * static_cast<int64_t>(Fixed32::kScale)) / desired_dist_raw;
        dir_y_raw = (desired_dy_raw * static_cast<int64_t>(Fixed32::kScale)) / desired_dist_raw;
        if (direct_local_mode && desired_dist_raw < max_step_raw) {
            desired_step_raw = desired_dist_raw;
        } else {
            desired_step_raw = max_step_raw;
        }
    }

    // Query spatial neighbors on the same NavLayer (order-independent int64 sum + bool OR).
    (void)neighbor_scratch;
    const Fixed32 max_r = (spatial_hash.max_agent_radius() > agent.radius)
                              ? spatial_hash.max_agent_radius()
                              : agent.radius;
    const Fixed32 search_radius = agent.radius + max_r + Fixed32::half();

    int64_t sep_x_raw = 0;
    int64_t sep_y_raw = 0;
    bool blocked_by_lower_id = false;

    const bool agent_stall_ready = (desired_dist_raw > 0 && agent.stall_ticks >= 8u);
    const int64_t agent_rad_raw = static_cast<int64_t>(agent.radius.raw());
    const int64_t agent_x_raw = static_cast<int64_t>(agent.x.raw());
    const int64_t agent_y_raw = static_cast<int64_t>(agent.y.raw());

    const uint16_t sh_gw = spatial_hash.grid_w();
    const uint16_t sh_gh = spatial_hash.grid_h();
    if (sh_gw > 0u && sh_gh > 0u && !spatial_hash.cell_agents_.empty()) {
        const int32_t min_tx = clamp_i32((agent.x - search_radius).floor_int(), 0, static_cast<int32_t>(w) - 1);
        const int32_t max_tx = clamp_i32((agent.x + search_radius).floor_int(), 0, static_cast<int32_t>(w) - 1);
        const int32_t min_ty = clamp_i32((agent.y - search_radius).floor_int(), 0, static_cast<int32_t>(h) - 1);
        const int32_t max_ty = clamp_i32((agent.y + search_radius).floor_int(), 0, static_cast<int32_t>(h) - 1);

        const uint16_t min_cx = static_cast<uint16_t>(min_tx) / SpatialHashGrid::kCellSize;
        const uint16_t max_cx = static_cast<uint16_t>(max_tx) / SpatialHashGrid::kCellSize;
        const uint16_t min_cy = static_cast<uint16_t>(min_ty) / SpatialHashGrid::kCellSize;
        const uint16_t max_cy = static_cast<uint16_t>(max_ty) / SpatialHashGrid::kCellSize;

        const uint32_t* starts_ptr = spatial_hash.cell_starts_.data();
        const SpatialHashGrid::PackedAgent* pa_ptr = spatial_hash.cell_agents_.data();
        const uint32_t self_idx = static_cast<uint32_t>(agent_index);

        for (uint16_t gy = min_cy; gy <= max_cy; ++gy) {
            const uint32_t row_off = static_cast<uint32_t>(gy) * static_cast<uint32_t>(sh_gw);
            const uint32_t row_beg = starts_ptr[row_off + static_cast<uint32_t>(min_cx)];
            const uint32_t row_end = starts_ptr[row_off + static_cast<uint32_t>(max_cx) + 1u];
            for (uint32_t k = row_beg; k < row_end; ++k) {
                const SpatialHashGrid::PackedAgent& other = pa_ptr[k];
                if (other.agent_idx == self_idx || other.layer != agent.layer) {
                    continue;
                }

                const int64_t dx_raw = agent_x_raw - static_cast<int64_t>(other.x_raw);
                const int64_t dy_raw = agent_y_raw - static_cast<int64_t>(other.y_raw);
                const int64_t min_sep_raw = agent_rad_raw + static_cast<int64_t>(other.rad_raw);
                const bool check_stall = agent_stall_ready && (other.entity_id < agent.entity_id);
                const int64_t block_range_raw = min_sep_raw + static_cast<int64_t>(Fixed32::kScale);
                const int64_t max_r_raw = check_stall ? (block_range_raw + 1) : min_sep_raw;
                if (max_r_raw <= 0) {
                    continue;
                }
                if (dx_raw >= max_r_raw || dx_raw <= -max_r_raw ||
                    dy_raw >= max_r_raw || dy_raw <= -max_r_raw) {
                    continue;
                }

                const uint64_t dist2_raw = static_cast<uint64_t>(dx_raw * dx_raw) +
                                           static_cast<uint64_t>(dy_raw * dy_raw);
                const uint64_t min_sep_2 = (min_sep_raw > 0)
                                               ? static_cast<uint64_t>(min_sep_raw) * static_cast<uint64_t>(min_sep_raw)
                                               : 0ULL;
                const uint64_t block_lim_2 = check_stall
                                                 ? static_cast<uint64_t>(block_range_raw + 1) * static_cast<uint64_t>(block_range_raw + 1)
                                                 : 0ULL;
                if (dist2_raw >= min_sep_2 && (!check_stall || dist2_raw >= block_lim_2)) {
                    continue;
                }

                const int64_t dist_raw = static_cast<int64_t>(fast_isqrt64(dist2_raw));

                if (min_sep_raw > 0 && dist_raw < min_sep_raw) {
                    int64_t nx_raw = 0;
                    int64_t ny_raw = 0;
                    int64_t weight_raw = 0;
                    if (dist_raw == 0) {
                        nx_raw = (agent.entity_id < other.entity_id)
                                     ? -static_cast<int64_t>(Fixed32::kScale)
                                     : static_cast<int64_t>(Fixed32::kScale);
                        ny_raw = 0;
                        weight_raw = static_cast<int64_t>(Fixed32::kScale);
                    } else {
                        nx_raw = (dx_raw * static_cast<int64_t>(Fixed32::kScale)) / dist_raw;
                        ny_raw = (dy_raw * static_cast<int64_t>(Fixed32::kScale)) / dist_raw;
                        weight_raw = ((min_sep_raw - dist_raw) * static_cast<int64_t>(Fixed32::kScale)) / min_sep_raw;
                    }
                    sep_x_raw += (nx_raw * weight_raw) / static_cast<int64_t>(Fixed32::kScale);
                    sep_y_raw += (ny_raw * weight_raw) / static_cast<int64_t>(Fixed32::kScale);
                }

                // Check 8-tick stall EntityID yielding: lower EntityID has right-of-way in forward 60 deg cone.
                if (check_stall && dist_raw <= block_range_raw) {
                    if (dist_raw == 0) {
                        blocked_by_lower_id = true;
                    } else {
                        const int64_t to_j_x = -dx_raw;
                        const int64_t to_j_y = -dy_raw;
                        const int64_t dot_raw = (to_j_x * dir_x_raw + to_j_y * dir_y_raw) /
                                                static_cast<int64_t>(Fixed32::kScale);
                        if (dot_raw >= 0 && dot_raw * 2 >= dist_raw) {
                            blocked_by_lower_id = true;
                        }
                    }
                }
            }
        }
    }

    int64_t move_dir_x_raw = dir_x_raw;
    int64_t move_dir_y_raw = dir_y_raw;

    const int8_t deterministic_side = (agent.entity_id & 1u) ? int8_t{1} : int8_t{-1};

    if (agent.yield_ticks > 0u) {
        out.next_yield_ticks = static_cast<uint8_t>(agent.yield_ticks - 1u);
        out.next_yield_side = (agent.yield_side >= 0) ? int8_t{1} : int8_t{-1};
        if (desired_dist_raw > 0) {
            move_dir_x_raw = -dir_y_raw * static_cast<int64_t>(out.next_yield_side);
            move_dir_y_raw = dir_x_raw * static_cast<int64_t>(out.next_yield_side);
            desired_step_raw = max_step_raw;
        }
    } else if (desired_dist_raw > 0 && agent.stall_ticks >= 8u && blocked_by_lower_id) {
        int8_t side = deterministic_side;
        int64_t lat_x = -dir_y_raw * static_cast<int64_t>(side);
        int64_t lat_y = dir_x_raw * static_cast<int64_t>(side);

        // If chosen lateral side immediately hits a wall and opposite side is open, flip side.
        const Fixed32 probe_pos_x = agent.x + Fixed32::from_raw(Fixed32::saturate_i32(lat_x / 2));
        const Fixed32 probe_pos_y = agent.y + Fixed32::from_raw(Fixed32::saturate_i32(lat_y / 2));
        const Fixed32 probe_neg_x = agent.x - Fixed32::from_raw(Fixed32::saturate_i32(lat_x / 2));
        const Fixed32 probe_neg_y = agent.y - Fixed32::from_raw(Fixed32::saturate_i32(lat_y / 2));
        if (!pos_is_passable(grid, probe_pos_x, probe_pos_y, agent.layer, agent.gate_owner_mask) &&
            pos_is_passable(grid, probe_neg_x, probe_neg_y, agent.layer, agent.gate_owner_mask)) {
            side = static_cast<int8_t>(-side);
            lat_x = -lat_x;
            lat_y = -lat_y;
        }

        out.next_yield_ticks = 6u;
        out.next_yield_side = side;
        move_dir_x_raw = lat_x;
        move_dir_y_raw = lat_y;
        desired_step_raw = max_step_raw;
    } else {
        out.next_yield_ticks = 0u;
        out.next_yield_side = deterministic_side;
    }

    const int64_t des_vx_raw = (move_dir_x_raw * desired_step_raw) / static_cast<int64_t>(Fixed32::kScale);
    const int64_t des_vy_raw = (move_dir_y_raw * desired_step_raw) / static_cast<int64_t>(Fixed32::kScale);
    const int64_t sep_vx_raw = (sep_x_raw * max_step_raw) / static_cast<int64_t>(Fixed32::kScale);
    const int64_t sep_vy_raw = (sep_y_raw * max_step_raw) / static_cast<int64_t>(Fixed32::kScale);

    int64_t vx_raw = des_vx_raw + sep_vx_raw;
    int64_t vy_raw = des_vy_raw + sep_vy_raw;

    const uint64_t v2_raw = static_cast<uint64_t>(vx_raw * vx_raw) + static_cast<uint64_t>(vy_raw * vy_raw);
    const uint64_t max_step_lim2 =
        static_cast<uint64_t>(max_step_raw + 1) * static_cast<uint64_t>(max_step_raw + 1);
    if (v2_raw >= max_step_lim2) {
        const int64_t vlen_raw = static_cast<int64_t>(fast_isqrt64(v2_raw));
        if (vlen_raw > max_step_raw && vlen_raw > 0) {
            vx_raw = (vx_raw * max_step_raw) / vlen_raw;
            vy_raw = (vy_raw * max_step_raw) / vlen_raw;
        }
    }

    Fixed32 new_x = agent.x + Fixed32::from_raw(Fixed32::saturate_i32(vx_raw));
    Fixed32 new_y = agent.y + Fixed32::from_raw(Fixed32::saturate_i32(vy_raw));
    clamp_against_impassable_edges(grid, agent.layer, agent.gate_owner_mask,
                                   agent.x, agent.y, agent.radius, new_x, new_y);

    out.vx = new_x - agent.x;
    out.vy = new_y - agent.y;
    return out;
}
}; // struct SteeringDetail

SteerOutput compute_agent_steering(const NavGrid& grid,
                                   FlowFieldCache& flow_cache,
                                   const SpatialHashGrid& spatial_hash,
                                   const std::vector<NavAgent>& agents,
                                   size_t agent_index,
                                   uint32_t current_tick,
                                   uint32_t tick_hz) {
    std::vector<uint32_t> scratch;
    return SteeringDetail::compute_agent_steering_impl(grid, flow_cache, spatial_hash, agents,
                                                       agent_index, current_tick, tick_hz, scratch);
}

void compute_all_steering(const NavGrid& grid,
                          FlowFieldCache& flow_cache,
                          SpatialHashGrid& spatial_hash,
                          const std::vector<NavAgent>& agents,
                          std::vector<SteerOutput>& out_outputs,
                          uint32_t current_tick,
                          uint32_t tick_hz) {
    spatial_hash.rebuild(grid.width(), grid.height(), agents);
    out_outputs.resize(agents.size());
    spatial_hash.steer_scratch_.reserve(64u);
    for (size_t i = 0; i < agents.size(); ++i) {
        out_outputs[i] = SteeringDetail::compute_agent_steering_impl(grid, flow_cache, spatial_hash,
                                                                     agents, i, current_tick, tick_hz,
                                                                     spatial_hash.steer_scratch_);
    }
}

} // namespace nav
} // namespace aoa
