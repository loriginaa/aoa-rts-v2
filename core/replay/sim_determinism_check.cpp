#include "capi/aoa_capi_v1.h"
#include "math/xxh64.hpp"
#include "replay/replay.hpp"
#include "sim/world.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace {

using aoa::math::XXH64State;
using aoa::replay::ReplayPlayer;
using aoa::replay::ReplayRecorder;
using aoa::sim::Entity;
using aoa::sim::EntityKind;
using aoa::sim::Tile;
using aoa::sim::TileResourceType;
using aoa::sim::TileTerrain;
using aoa::sim::World;

void format_hex_lower(uint64_t value, char out[17]) noexcept {
    static constexpr char kHex[] = "0123456789abcdef";
    for (int i = 0; i < 16; ++i) {
        const unsigned shift = static_cast<unsigned>((15 - i) * 4);
        out[i] = kHex[(value >> shift) & 0xFULL];
    }
    out[16] = '\0';
}

uint64_t current_process_id() noexcept {
#ifdef _WIN32
    const int pid = ::_getpid();
    return (pid > 0) ? static_cast<uint64_t>(pid) : 0ULL;
#else
    const auto pid = ::getpid();
    return (pid > 0) ? static_cast<uint64_t>(pid) : 0ULL;
#endif
}

std::filesystem::path make_unique_temp_replay_path() {
    static std::atomic<uint64_t> g_counter{0ULL};
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::temp_directory_path(ec);
    if (ec || dir.empty()) {
        ec.clear();
        dir = std::filesystem::current_path(ec);
        if (ec || dir.empty()) {
            dir = std::filesystem::path(".");
        }
    }

    const uint64_t pid = current_process_id();
    for (uint32_t attempt = 0u; attempt < 1024u; ++attempt) {
        const uint64_t seq = g_counter.fetch_add(1ULL, std::memory_order_relaxed);
        const std::string filename = "aoa_sim_determinism_verify_" + std::to_string(pid) + "_" +
                                     std::to_string(seq) + ".aoarep";
        std::filesystem::path candidate = dir / filename;
        ec.clear();
        if (!std::filesystem::exists(candidate, ec) && !ec) {
            return candidate;
        }
    }
    const uint64_t fallback_seq = g_counter.fetch_add(1ULL, std::memory_order_relaxed);
    return dir / ("aoa_sim_determinism_verify_" + std::to_string(pid) + "_" +
                  std::to_string(fallback_seq) + ".aoarep");
}

struct TempFileGuard {
    std::filesystem::path path;
    explicit TempFileGuard(std::filesystem::path p) : path(std::move(p)) {}
    TempFileGuard(const TempFileGuard&) = delete;
    TempFileGuard& operator=(const TempFileGuard&) = delete;
    ~TempFileGuard() {
        if (!path.empty()) {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
    }
};

bool is_valid_hex16(const char* s) noexcept {
    if (s == nullptr || std::strlen(s) != 16u) {
        return false;
    }
    for (size_t i = 0u; i < 16u; ++i) {
        const char c = s[i];
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!ok) {
            return false;
        }
    }
    return true;
}

uint16_t encode_coarse(uint16_t tx, uint16_t ty) noexcept {
    const uint16_t cx = static_cast<uint16_t>(tx / AOA_SUBTILE_DIM);
    const uint16_t cy = static_cast<uint16_t>(ty / AOA_SUBTILE_DIM);
    return static_cast<uint16_t>(cy * AOA_SPATIAL_GRID_DIM + cx);
}

uint8_t encode_fine(uint16_t tx, uint16_t ty) noexcept {
    const uint8_t fx = static_cast<uint8_t>(tx % AOA_SUBTILE_DIM);
    const uint8_t fy = static_cast<uint8_t>(ty % AOA_SUBTILE_DIM);
    return static_cast<uint8_t>(fy * AOA_SUBTILE_DIM + fx);
}

uint16_t find_entity_slot(const uint32_t slots[AOA_MAX_ENTITIES], uint32_t entity_id) noexcept {
    if (entity_id == 0u) {
        return UINT16_MAX;
    }
    for (uint16_t i = 0u; i < AOA_MAX_ENTITIES; ++i) {
        if (slots[i] == entity_id) {
            return i;
        }
    }
    return UINT16_MAX;
}

const Entity* find_player_building(const World& w, uint8_t p, uint8_t bslot, bool built_only = true) noexcept {
    for (const Entity& e : w.entities()) {
        if (e.alive && e.owner_slot == p && e.kind == EntityKind::Building && e.def_idx == bslot) {
            if (!built_only || e.is_built) {
                return &e;
            }
        }
    }
    return nullptr;
}

std::vector<uint32_t> find_player_units(const World& w, uint8_t p, uint8_t uslot) {
    std::vector<uint32_t> ids;
    for (const Entity& e : w.entities()) {
        if (e.alive && e.owner_slot == p && e.kind == EntityKind::Unit &&
            e.def_idx == uslot && e.garrisoned_in_id == 0u) {
            ids.push_back(e.id);
        }
    }
    return ids;
}

const Entity* find_nearest_entity_kind(const World& w, uint16_t sx, uint16_t sy,
                                       EntityKind kind, uint8_t owner_filter = 255u) noexcept {
    const Entity* best = nullptr;
    int64_t best_d2 = INT64_MAX;
    for (const Entity& e : w.entities()) {
        if (!e.alive || e.kind != kind || e.garrisoned_in_id != 0u) {
            continue;
        }
        if (owner_filter != 255u && e.owner_slot != owner_filter) {
            continue;
        }
        const int64_t ex = (e.kind == EntityKind::Building) ? static_cast<int64_t>(e.tile_x)
                                                            : static_cast<int64_t>(e.x.floor_int());
        const int64_t ey = (e.kind == EntityKind::Building) ? static_cast<int64_t>(e.tile_y)
                                                            : static_cast<int64_t>(e.y.floor_int());
        const int64_t dx = ex - static_cast<int64_t>(sx);
        const int64_t dy = ey - static_cast<int64_t>(sy);
        const int64_t d2 = dx * dx + dy * dy;
        if (d2 < best_d2) {
            best_d2 = d2;
            best = &e;
        }
    }
    return best;
}

const Entity* find_enemy_target(const World& w, uint8_t p, uint16_t sx, uint16_t sy,
                                bool avoid_tc = true, bool naval_only = false) noexcept {
    const uint8_t my_team = w.player(p).team;
    const Entity* best = nullptr;
    int64_t best_d2 = INT64_MAX;
    for (const Entity& e : w.entities()) {
        if (!e.alive || e.garrisoned_in_id != 0u || e.owner_slot >= w.player_count()) {
            continue;
        }
        if (w.player(e.owner_slot).team == my_team) {
            continue;
        }
        if (avoid_tc && e.kind == EntityKind::Building && (e.def_idx == 0u || e.counts_as_landmark)) {
            continue;
        }
        if (naval_only) {
            if (e.kind != EntityKind::Unit) {
                continue;
            }
            const auto* udef = w.ruleset().find_unit(e.def_idx);
            if (!udef || (udef->attr_flags & aoa::sim::ATTR_NAVAL) == 0u) {
                continue;
            }
        }
        const int64_t ex = (e.kind == EntityKind::Building) ? static_cast<int64_t>(e.tile_x)
                                                            : static_cast<int64_t>(e.x.floor_int());
        const int64_t ey = (e.kind == EntityKind::Building) ? static_cast<int64_t>(e.tile_y)
                                                            : static_cast<int64_t>(e.y.floor_int());
        const int64_t dx = ex - static_cast<int64_t>(sx);
        const int64_t dy = ey - static_cast<int64_t>(sy);
        const int64_t d2 = dx * dx + dy * dy;
        if (d2 < best_d2) {
            best_d2 = d2;
            best = &e;
        }
    }
    return best;
}

bool find_nearest_resource_tile(const World& w, uint16_t sx, uint16_t sy,
                                TileResourceType rtype, uint16_t max_r,
                                uint16_t& out_x, uint16_t& out_y) noexcept {
    int64_t best_d2 = INT64_MAX;
    bool found = false;
    const int32_t x0 = std::max<int32_t>(0, static_cast<int32_t>(sx) - max_r);
    const int32_t y0 = std::max<int32_t>(0, static_cast<int32_t>(sy) - max_r);
    const int32_t x1 = std::min<int32_t>(static_cast<int32_t>(w.map_w()) - 1, static_cast<int32_t>(sx) + max_r);
    const int32_t y1 = std::min<int32_t>(static_cast<int32_t>(w.map_h()) - 1, static_cast<int32_t>(sy) + max_r);
    for (int32_t y = y0; y <= y1; ++y) {
        for (int32_t x = x0; x <= x1; ++x) {
            const Tile& t = w.tile(static_cast<uint16_t>(x), static_cast<uint16_t>(y));
            if (t.resource_type == rtype && t.resource_amount > 0u) {
                const int64_t dx = x - static_cast<int64_t>(sx);
                const int64_t dy = y - static_cast<int64_t>(sy);
                const int64_t d2 = dx * dx + dy * dy;
                if (!found || d2 < best_d2) {
                    found = true;
                    best_d2 = d2;
                    out_x = static_cast<uint16_t>(x);
                    out_y = static_cast<uint16_t>(y);
                }
            }
        }
    }
    return found;
}

bool find_build_spot(const World& w, uint8_t bslot, uint16_t sx, uint16_t sy, uint16_t max_r,
                     uint16_t& out_x, uint16_t& out_y) noexcept {
    const auto* bdef = w.ruleset().find_building(bslot);
    if (!bdef) {
        return false;
    }
    const uint8_t fw = bdef->footprint_w;
    const uint8_t fh = bdef->footprint_h;
    int64_t best_d2 = INT64_MAX;
    bool found = false;

    for (int32_t dy = -static_cast<int32_t>(max_r); dy <= static_cast<int32_t>(max_r); ++dy) {
        for (int32_t dx = -static_cast<int32_t>(max_r); dx <= static_cast<int32_t>(max_r); ++dx) {
            const int32_t tx = static_cast<int32_t>(sx) + dx;
            const int32_t ty = static_cast<int32_t>(sy) + dy;
            if (tx < 1 || ty < 1 ||
                tx + fw + 1 >= static_cast<int32_t>(w.map_w()) ||
                ty + fh + 1 >= static_cast<int32_t>(w.map_h())) {
                continue;
            }
            bool ok = true;
            bool has_coast = false;
            for (uint8_t fy = 0u; fy < fh && ok; ++fy) {
                for (uint8_t fx = 0u; fx < fw; ++fx) {
                    const Tile& t = w.tile(static_cast<uint16_t>(tx + fx), static_cast<uint16_t>(ty + fy));
                    if (bslot == 14u) {
                        if (t.terrain != TileTerrain::Land && t.terrain != TileTerrain::ShallowWater) {
                            ok = false;
                            break;
                        }
                        if (t.coast_buildable || t.terrain == TileTerrain::ShallowWater) {
                            has_coast = true;
                        }
                    } else if (t.terrain != TileTerrain::Land) {
                        ok = false;
                        break;
                    }
                    if (t.resource_type != TileResourceType::None || t.occupant_building_id != 0u) {
                        ok = false;
                        break;
                    }
                }
            }
            if (!ok) {
                continue;
            }
            if (bslot == 14u && !has_coast) {
                continue;
            }
            const int64_t d2 = static_cast<int64_t>(dx) * dx + static_cast<int64_t>(dy) * dy;
            if (!found || d2 < best_d2) {
                found = true;
                best_d2 = d2;
                out_x = static_cast<uint16_t>(tx);
                out_y = static_cast<uint16_t>(ty);
            }
        }
    }
    return found;
}

bool find_stealth_tile(const World& w, uint16_t sx, uint16_t sy, uint16_t& out_x, uint16_t& out_y) noexcept {
    int64_t best_d2 = INT64_MAX;
    bool found = false;
    for (uint16_t y = 0u; y < w.map_h(); ++y) {
        for (uint16_t x = 0u; x < w.map_w(); ++x) {
            const Tile& t = w.tile(x, y);
            if (t.stealth_forest && t.terrain == TileTerrain::Land && t.resource_type == TileResourceType::None) {
                const int64_t dx = static_cast<int64_t>(x) - static_cast<int64_t>(sx);
                const int64_t dy = static_cast<int64_t>(y) - static_cast<int64_t>(sy);
                const int64_t d2 = dx * dx + dy * dy;
                if (!found || d2 < best_d2) {
                    found = true;
                    best_d2 = d2;
                    out_x = x;
                    out_y = y;
                }
            }
        }
    }
    return found;
}

bool find_water_tile(const World& w, uint16_t sx, uint16_t sy, uint16_t& out_x, uint16_t& out_y) noexcept {
    int64_t best_d2 = INT64_MAX;
    bool found = false;
    for (uint16_t y = 0u; y < w.map_h(); ++y) {
        for (uint16_t x = 0u; x < w.map_w(); ++x) {
            const Tile& t = w.tile(x, y);
            if (t.terrain == TileTerrain::DeepWater && t.resource_type == TileResourceType::None) {
                const int64_t dx = static_cast<int64_t>(x) - static_cast<int64_t>(sx);
                const int64_t dy = static_cast<int64_t>(y) - static_cast<int64_t>(sy);
                const int64_t d2 = dx * dx + dy * dy;
                if (!found || d2 < best_d2) {
                    found = true;
                    best_d2 = d2;
                    out_x = x;
                    out_y = y;
                }
            }
        }
    }
    return found;
}

void submit_human(World& w,
                  uint8_t player_slot,
                  AoaVerb verb,
                  uint8_t catalog_slot,
                  uint8_t param_u8,
                  uint8_t wall_len,
                  uint32_t target_entity_id,
                  uint16_t tx,
                  uint16_t ty,
                  const std::vector<uint32_t>& selected) {
    AoaHumanCommand cmd{};
    cmd.exec_tick = w.tick();
    cmd.player_slot = player_slot;
    cmd.verb = static_cast<uint8_t>(verb);
    cmd.catalog_slot = catalog_slot;
    cmd.param_u8 = param_u8;
    cmd.wall_len = wall_len;
    cmd.target_entity_id = target_entity_id;
    cmd.target_tile_x = tx;
    cmd.target_tile_y = ty;
    cmd.selected_count = static_cast<uint32_t>(selected.size());
    cmd.selected_entity_ids = selected.empty() ? nullptr : selected.data();
    (void)w.submit_human_command(cmd);
}

bool is_ai_decision_tick(uint32_t tick, uint8_t player_slot) noexcept {
    return (player_slot < AOA_MAX_PLAYERS) && ((tick % AOA_AI_STEP_TICKS) == player_slot);
}

bool try_submit_ai_single(World& w,
                          uint32_t total_ticks,
                          uint8_t player_slot,
                          AoaVerb verb,
                          uint8_t catalog_slot,
                          uint32_t src_id,
                          uint32_t dst_id,
                          uint16_t src_x,
                          uint16_t src_y,
                          uint16_t dst_x,
                          uint16_t dst_y,
                          uint8_t formation_idx = 0u,
                          uint8_t wall_dir = 0u,
                          uint8_t wall_len = 0u) {
    const uint32_t t = w.tick();
    if (!is_ai_decision_tick(t, player_slot) || t + AOA_AI_CMD_DELAY_TICKS >= total_ticks) {
        return false;
    }
    uint32_t slots[AOA_MAX_ENTITIES]{};
    w.compute_actor_entity_slots(player_slot, slots);

    const uint16_t src_slot = find_entity_slot(slots, src_id);
    const uint16_t dst_slot = find_entity_slot(slots, dst_id);

    AoaAiAction act{};
    act.exec_tick = t + AOA_AI_CMD_DELAY_TICKS;
    act.player_slot = player_slot;
    act.verb = static_cast<uint8_t>(verb);
    act.catalog_slot = catalog_slot;
    act.select_mode = (src_slot < AOA_MAX_ENTITIES) ? static_cast<uint8_t>(AOA_SEL_SINGLE_ENTITY)
                                                   : static_cast<uint8_t>(AOA_SEL_NONE);
    act.src_entity_slot = (src_slot < AOA_MAX_ENTITIES) ? src_slot : 0u;
    act.dst_entity_slot = (dst_slot < AOA_MAX_ENTITIES) ? dst_slot : 0u;
    act.src_coarse_xy = encode_coarse(src_x, src_y);
    act.dst_coarse_xy = encode_coarse(dst_x, dst_y);
    act.fine_4x4_idx = encode_fine((verb == AOA_VERB_BUILD_STRUCTURE || verb == AOA_VERB_BUILD_WALL) ? src_x : dst_x,
                                   (verb == AOA_VERB_BUILD_STRUCTURE || verb == AOA_VERB_BUILD_WALL) ? src_y : dst_y);
    act.formation_idx = formation_idx;
    act.wall_dir = wall_dir;
    act.wall_len = wall_len;
    return w.submit_ai_action(act, true) == AOA_OK;
}

bool try_submit_ai_area(World& w,
                        uint32_t total_ticks,
                        uint8_t player_slot,
                        AoaVerb verb,
                        uint8_t entity_class,
                        uint16_t center_x,
                        uint16_t center_y,
                        uint8_t radius_idx,
                        uint16_t dst_x,
                        uint16_t dst_y,
                        uint8_t formation_idx = 0u) {
    const uint32_t t = w.tick();
    if (!is_ai_decision_tick(t, player_slot) || t + AOA_AI_CMD_DELAY_TICKS >= total_ticks) {
        return false;
    }
    AoaAiAction act{};
    act.exec_tick = t + AOA_AI_CMD_DELAY_TICKS;
    act.player_slot = player_slot;
    act.verb = static_cast<uint8_t>(verb);
    act.select_mode = static_cast<uint8_t>(AOA_SEL_TYPE_IN_AREA);
    act.entity_class = entity_class;
    act.area_radius_idx = radius_idx;
    act.src_coarse_xy = encode_coarse(center_x, center_y);
    act.dst_coarse_xy = encode_coarse(dst_x, dst_y);
    act.fine_4x4_idx = encode_fine(dst_x, dst_y);
    act.formation_idx = formation_idx;
    return w.submit_ai_action(act, true) == AOA_OK;
}

void issue_scripted_commands(World& w, uint32_t total_ticks) {
    const uint32_t t = w.tick();
    if (w.is_game_over() || t >= total_ticks) {
        return;
    }

    // Gather/build macro loop every 240 ticks using staggered AI and human commands
    if (t == 0u) {
        for (uint8_t p = 0u; p < 4u; ++p) {
            const Entity* tc = find_player_building(w, p, 0u);
            if (!tc) continue;
            auto vils = find_player_units(w, p, 0u);
            uint16_t bx = tc->tile_x, by = tc->tile_y;
            uint16_t gx = tc->tile_x, gy = tc->tile_y;
            uint16_t wx = tc->tile_x, wy = tc->tile_y;
            uint16_t sx = tc->tile_x, sy = tc->tile_y;
            find_nearest_resource_tile(w, tc->tile_x, tc->tile_y, TileResourceType::BerryBush, 20u, bx, by);
            find_nearest_resource_tile(w, tc->tile_x, tc->tile_y, TileResourceType::GoldMine, 20u, gx, gy);
            find_nearest_resource_tile(w, tc->tile_x, tc->tile_y, TileResourceType::Tree, 20u, wx, wy);
            find_nearest_resource_tile(w, tc->tile_x, tc->tile_y, TileResourceType::StoneMine, 20u, sx, sy);

            if (vils.size() >= 6u) {
                submit_human(w, p, AOA_VERB_GATHER_OR_INTERACT, 0u, 0u, 0u, 0u, bx, by, {vils[0], vils[1]});
                submit_human(w, p, AOA_VERB_GATHER_OR_INTERACT, 0u, 0u, 0u, 0u, gx, gy, {vils[2]});
                submit_human(w, p, AOA_VERB_GATHER_OR_INTERACT, 0u, 0u, 0u, 0u, wx, wy, {vils[3], vils[4]});
                submit_human(w, p, AOA_VERB_GATHER_OR_INTERACT, 0u, 0u, 0u, 0u, sx, sy, {vils[5]});
            }
            submit_human(w, p, AOA_VERB_TRAIN_UNIT_X1, 0u, 0u, 0u, 0u, 0u, 0u, {tc->id});
            submit_human(w, p, AOA_VERB_SET_RALLY_POINT, 0u, 0u, 0u, 0u, bx, by, {tc->id});
        }
    }

    // Staggered AI decisions across players 0..3
    for (uint8_t p = 0u; p < 4u; ++p) {
        if (!is_ai_decision_tick(t, p) || t + AOA_AI_CMD_DELAY_TICKS >= total_ticks) {
            continue;
        }
        const Entity* tc = find_player_building(w, p, 0u);
        if (!tc) continue;

        // Train Villagers up to 16 per player
        if (t < 3000u && (t % 320u) == p && find_player_units(w, p, 0u).size() < 16u) {
            try_submit_ai_single(w, total_ticks, p, AOA_VERB_TRAIN_UNIT_X1, 0u, tc->id, 0u, 0u, 0u, 0u, 0u);
        }

        // Build Houses
        if ((t == 40u + p || t == 560u + p || t == 1200u + p || t == 2000u + p || t == 3200u + p)) {
            uint16_t hx = 0u, hy = 0u;
            if (find_build_spot(w, 1u, tc->tile_x, tc->tile_y, 12u, hx, hy)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 1u, 0u, 0u, hx, hy, 0u, 0u);
            }
        }

        // Eco drop-off camps & Farms
        if (t == 160u + p) {
            uint16_t fx = 0u, fy = 0u;
            if (find_build_spot(w, 4u, tc->tile_x, tc->tile_y, 12u, fx, fy)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 4u, 0u, 0u, fx, fy, 0u, 0u);
            }
        }
        if (t == 320u + p) {
            uint16_t fx = 0u, fy = 0u;
            if (find_build_spot(w, 5u, tc->tile_x, tc->tile_y, 12u, fx, fy)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 5u, 0u, 0u, fx, fy, 0u, 0u);
            }
        }
        if (t == 440u + p || t == 1400u + p) {
            uint16_t fx = 0u, fy = 0u;
            if (find_build_spot(w, 2u, tc->tile_x, tc->tile_y, 10u, fx, fy)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 2u, 0u, 0u, fx, fy, 0u, 0u);
            }
        }

        // Build Mill + Market + Blacksmith
        if (t == 480u + p) {
            uint16_t mx = 0u, my = 0u;
            if (find_build_spot(w, 3u, tc->tile_x, tc->tile_y, 10u, mx, my)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 3u, 0u, 0u, mx, my, 0u, 0u);
            }
        }
        if (t == 640u + p) {
            uint16_t mx = 0u, my = 0u;
            if (find_build_spot(w, 11u, tc->tile_x, tc->tile_y, 14u, mx, my)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 11u, 0u, 0u, mx, my, 0u, 0u);
            }
        }
        if (t == 720u + p) {
            uint16_t bx = 0u, by = 0u;
            if (find_build_spot(w, 10u, tc->tile_x, tc->tile_y, 14u, bx, by)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 10u, 0u, 0u, bx, by, 0u, 0u);
            }
        }

        // Market exchange & Trader
        if (t == 960u + p || t == 1800u + p || t == 3400u + p) {
            if (const Entity* mkt = find_player_building(w, p, 11u)) {
                const uint8_t op = static_cast<uint8_t>((t / 160u + p) % 6u);
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_MARKET_EXCHANGE, op, mkt->id, 0u, 0u, 0u, 0u, 0u);
            }
        }

        // Age II: P0/P1 build Landmark, P2/P3 research TC Age-up tech
        if (t == 880u + p) {
            if (p < 2u) {
                uint16_t lx = 0u, ly = 0u;
                if (find_build_spot(w, 17u, tc->tile_x, tc->tile_y, 14u, lx, ly)) {
                    try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 17u, 0u, 0u, lx, ly, 0u, 0u);
                }
            } else {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_RESEARCH_TECH, 39u, tc->id, 0u, 0u, 0u, 0u, 0u);
            }
        }

        // Age I/II techs at Mill/Blacksmith
        if (t == 1040u + p) {
            if (const Entity* mill = find_player_building(w, p, 3u)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_RESEARCH_TECH, 16u, mill->id, 0u, 0u, 0u, 0u, 0u); // Pro Scouts
            }
        }
        if (t == 1120u + p) {
            if (const Entity* bs = find_player_building(w, p, 10u)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_RESEARCH_TECH, 12u, bs->id, 0u, 0u, 0u, 0u, 0u); // Siege Engineering
            }
        }

        // Pro Scouts deer carry once unlocked
        if (t == 1520u + p) {
            auto scouts = find_player_units(w, p, 1u);
            if (!scouts.empty()) {
                if (const Entity* deer = find_nearest_entity_kind(w, tc->tile_x, tc->tile_y, EntityKind::Deer)) {
                    try_submit_ai_single(w, total_ticks, p, AOA_VERB_GATHER_OR_INTERACT, 0u,
                                         scouts[0], deer->id, 0u, 0u,
                                         static_cast<uint16_t>(deer->x.floor_int()),
                                         static_cast<uint16_t>(deer->y.floor_int()));
                }
            }
        }

        // Production buildings: Barracks (6), Archery Range (7), Stable (8), Dock (14)
        if (t == 1280u + p) {
            uint16_t bx = 0u, by = 0u;
            if (find_build_spot(w, 6u, tc->tile_x, tc->tile_y, 15u, bx, by)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 6u, 0u, 0u, bx, by, 0u, 0u);
            }
        }
        if (t == 1360u + p) {
            uint16_t ax = 0u, ay = 0u;
            if (find_build_spot(w, 7u, tc->tile_x, tc->tile_y, 15u, ax, ay)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 7u, 0u, 0u, ax, ay, 0u, 0u);
            }
        }
        if (t == 1440u + p) {
            uint16_t sx = 0u, sy = 0u;
            if (find_build_spot(w, 8u, tc->tile_x, tc->tile_y, 15u, sx, sy)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 8u, 0u, 0u, sx, sy, 0u, 0u);
            }
        }
        if (t == 1560u + p) {
            uint16_t dx = 0u, dy = 0u;
            if (find_build_spot(w, 14u, tc->tile_x, tc->tile_y, 26u, dx, dy)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 14u, 0u, 0u, dx, dy, 0u, 0u);
            }
        }

        // Train Age II military + naval
        if (t == 1760u + p || t == 2400u + p) {
            if (const Entity* bar = find_player_building(w, p, 6u)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_TRAIN_UNIT_X5, 2u, bar->id, 0u, 0u, 0u, 0u, 0u);
            }
        }
        if (t == 1840u + p || t == 2480u + p) {
            if (const Entity* ar = find_player_building(w, p, 7u)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_TRAIN_UNIT_X5, 4u, ar->id, 0u, 0u, 0u, 0u, 0u);
            }
        }
        if (t == 1920u + p) {
            if (const Entity* stb = find_player_building(w, p, 8u)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_TRAIN_UNIT_X1, 7u, stb->id, 0u, 0u, 0u, 0u, 0u);
            }
        }
        if (t == 2080u + p) {
            if (const Entity* dock = find_player_building(w, p, 14u)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_TRAIN_UNIT_X1, 17u, dock->id, 0u, 0u, 0u, 0u, 0u); // Fishing Boat
            }
        }
        if (t == 2240u + p) {
            if (const Entity* dock = find_player_building(w, p, 14u)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_TRAIN_UNIT_X1, 19u, dock->id, 0u, 0u, 0u, 0u, 0u); // Transport Ship
            }
        }
        if (t == 2560u + p) {
            if (const Entity* dock = find_player_building(w, p, 14u)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_TRAIN_UNIT_X1, 20u, dock->id, 0u, 0u, 0u, 0u, 0u); // Arrow Ship
            }
        }

        // Age III: Castle landmark / TC tech
        if (t == 2640u + p) {
            if (p < 2u) {
                uint16_t lx = 0u, ly = 0u;
                if (find_build_spot(w, 19u, tc->tile_x, tc->tile_y, 16u, lx, ly)) {
                    try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 19u, 0u, 0u, lx, ly, 0u, 0u);
                }
            } else {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_RESEARCH_TECH, 41u, tc->id, 0u, 0u, 0u, 0u, 0u);
            }
        }

        // Castle Buildings: Siege Workshop (9), Monastery (12), University (13), Keep (16)
        if (t == 3280u + p) {
            uint16_t bx = 0u, by = 0u;
            if (find_build_spot(w, 9u, tc->tile_x, tc->tile_y, 16u, bx, by)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 9u, 0u, 0u, bx, by, 0u, 0u);
            }
        }
        if (t == 3360u + p) {
            uint16_t bx = 0u, by = 0u;
            if (find_build_spot(w, 12u, tc->tile_x, tc->tile_y, 16u, bx, by)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 12u, 0u, 0u, bx, by, 0u, 0u);
            }
        }
        if (t == 3440u + p) {
            uint16_t bx = 0u, by = 0u;
            if (find_build_spot(w, 13u, tc->tile_x, tc->tile_y, 16u, bx, by)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 13u, 0u, 0u, bx, by, 0u, 0u);
            }
        }
        if (t == 3600u + p && p == 0u) {
            uint16_t kx = 0u, ky = 0u;
            if (find_build_spot(w, 16u, tc->tile_x, tc->tile_y, 18u, kx, ky)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 16u, 0u, 0u, kx, ky, 0u, 0u);
            }
        }

        // Age III Techs & Units
        if (t == 3920u + p) {
            if (const Entity* uni = find_player_building(w, p, 13u)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_RESEARCH_TECH, 32u, uni->id, 0u, 0u, 0u, 0u, 0u); // Boiling Oil
            }
        }
        if (t == 4000u + p) {
            if (const Entity* mon = find_player_building(w, p, 12u)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_TRAIN_UNIT_X1, 9u, mon->id, 0u, 0u, 0u, 0u, 0u); // Monk
            }
        }
        if (t == 4080u + p) {
            if (const Entity* stb = find_player_building(w, p, 8u)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_TRAIN_UNIT_X1, 8u, stb->id, 0u, 0u, 0u, 0u, 0u); // Knight
            }
        }
        if (t == 4160u + p) {
            if (const Entity* sw = find_player_building(w, p, 9u)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_TRAIN_UNIT_X1, 12u, sw->id, 0u, 0u, 0u, 0u, 0u); // Mangonel
                if (p == 0u) {
                    try_submit_ai_single(w, total_ticks, p, AOA_VERB_TRAIN_UNIT_X1, 14u, sw->id, 0u, 0u, 0u, 0u, 0u); // Trebuchet
                }
            }
        }
        if (t == 4240u + p) {
            if (const Entity* dock = find_player_building(w, p, 14u)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_TRAIN_UNIT_X1, 21u, dock->id, 0u, 0u, 0u, 0u, 0u); // Demo Ship
            }
        }
        if (t == 4480u + p) {
            if (const Entity* dock = find_player_building(w, p, 14u)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_TRAIN_UNIT_X1, 22u, dock->id, 0u, 0u, 0u, 0u, 0u); // War Galley
            }
        }

        // Age IV
        if (t == 5040u + p) {
            if (p < 2u) {
                uint16_t lx = 0u, ly = 0u;
                if (find_build_spot(w, 21u, tc->tile_x, tc->tile_y, 18u, lx, ly)) {
                    try_submit_ai_single(w, total_ticks, p, AOA_VERB_BUILD_STRUCTURE, 21u, 0u, 0u, lx, ly, 0u, 0u);
                }
            } else {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_RESEARCH_TECH, 43u, tc->id, 0u, 0u, 0u, 0u, 0u);
            }
        }
        if (t == 5600u + p) {
            if (const Entity* sw = find_player_building(w, p, 9u)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_TRAIN_UNIT_X1, 15u, sw->id, 0u, 0u, 0u, 0u, 0u); // Bombard
            }
        }
        if (t == 5680u + p) {
            if (const Entity* ar = find_player_building(w, p, 7u)) {
                try_submit_ai_single(w, total_ticks, p, AOA_VERB_TRAIN_UNIT_X1, 6u, ar->id, 0u, 0u, 0u, 0u, 0u); // Handcannoneer
            }
        }
    }

    // Human-commanded combined-arms & special mechanics milestones
    if (t == 2800u) {
        // Player 0 builds a Stone Wall line, stealth forest scout move, and field Ram
        const Entity* tc0 = find_player_building(w, 0u, 0u);
        if (tc0) {
            uint16_t wx = 0u, wy = 0u;
            if (find_build_spot(w, 26u, tc0->tile_x + 8u, tc0->tile_y, 14u, wx, wy)) {
                submit_human(w, 0u, AOA_VERB_BUILD_WALL, 26u, 0u, 6u, 0u, wx, wy, {});
            }
            uint16_t stx = 0u, sty = 0u;
            if (find_stealth_tile(w, tc0->tile_x, tc0->tile_y, stx, sty)) {
                auto scouts = find_player_units(w, 0u, 1u);
                if (!scouts.empty()) {
                    submit_human(w, 0u, AOA_VERB_MOVE, 0u, 0u, 0u, 0u, stx, sty, {scouts[0]});
                }
            }
            auto spears = find_player_units(w, 0u, 2u);
            if (!spears.empty()) {
                uint16_t rx = 0u, ry = 0u;
                if (find_build_spot(w, 30u, tc0->tile_x, tc0->tile_y, 14u, rx, ry)) {
                    submit_human(w, 0u, AOA_VERB_BUILD_STRUCTURE, 30u, 0u, 0u, 0u, rx, ry, {spears[0]});
                }
                if (spears.size() >= 2u) {
                    uint16_t tx = 0u, ty = 0u;
                    if (find_build_spot(w, 31u, tc0->tile_x, tc0->tile_y, 14u, tx, ty)) {
                        submit_human(w, 0u, AOA_VERB_BUILD_STRUCTURE, 31u, 0u, 0u, 0u, tx, ty, {spears[1]});
                    }
                }
            }
        }
    }

    if (t == 3600u) {
        // Place Stone Gate (27) and Stone Ramp (29) on P0's stone wall if present
        const Entity* wall = find_player_building(w, 0u, 26u);
        if (wall) {
            submit_human(w, 0u, AOA_VERB_BUILD_STRUCTURE, 27u, 0u, 0u, 0u, wall->tile_x, wall->tile_y, {});
            if (wall->tile_y >= 2u) {
                submit_human(w, 0u, AOA_VERB_BUILD_STRUCTURE, 29u, 0u, 0u, 0u, wall->tile_x,
                             static_cast<uint16_t>(wall->tile_y - 2u), {});
            }
        }
        // Fishing boat gathers shore fish
        auto fboats = find_player_units(w, 0u, 17u);
        if (!fboats.empty()) {
            uint16_t fx = 0u, fy = 0u;
            if (find_nearest_resource_tile(w, 64u, 64u, TileResourceType::FishShore, 64u, fx, fy) ||
                find_nearest_resource_tile(w, 64u, 64u, TileResourceType::FishDeep, 64u, fx, fy)) {
                submit_human(w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, 0u, 0u, 0u, fx, fy, {fboats[0]});
            }
        }
    }

    if (t == 4600u) {
        // Toggle gate, climb wall, garrison Transport Ship, unpack siege, Monk pickup Relic
        if (const Entity* gate = find_player_building(w, 0u, 27u)) {
            submit_human(w, 0u, AOA_VERB_TOGGLE_GATE, 0u, 0u, 0u, gate->id, 0u, 0u, {});
        }
        if (const Entity* ramp = find_player_building(w, 0u, 29u)) {
            auto archers = find_player_units(w, 0u, 4u);
            if (!archers.empty()) {
                submit_human(w, 0u, AOA_VERB_CLIMB_WALL, 0u, 0u, 0u, ramp->id, ramp->tile_x, ramp->tile_y, {archers[0]});
            }
        }
        auto tships = find_player_units(w, 0u, 19u);
        auto archers = find_player_units(w, 0u, 4u);
        if (!tships.empty() && archers.size() >= 2u) {
            submit_human(w, 0u, AOA_VERB_GARRISON_OR_BOARD, 0u, 0u, 0u, tships[0], 0u, 0u, {archers[1]});
        }
        auto trebs = find_player_units(w, 0u, 14u);
        if (!trebs.empty()) {
            submit_human(w, 0u, AOA_VERB_PACK_OR_UNPACK_SIEGE, 0u, 0u, 0u, 0u, 0u, 0u, {trebs[0]});
        }
        auto monks = find_player_units(w, 0u, 9u);
        if (!monks.empty()) {
            if (const Entity* rel = find_nearest_entity_kind(w, 64u, 64u, EntityKind::Relic)) {
                submit_human(w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, 0u, 0u, rel->id,
                             static_cast<uint16_t>(rel->x.floor_int()),
                             static_cast<uint16_t>(rel->y.floor_int()), {monks[0]});
            }
        }
    }

    if (t == 5200u) {
        // Assign formations, control groups, Spearman brace vs Knight charge
        auto p0_spears = find_player_units(w, 0u, 2u);
        if (!p0_spears.empty()) {
            submit_human(w, 0u, AOA_VERB_ASSIGN_CONTROL_GROUP, 0u, 1u, 0u, 0u, 0u, 0u, p0_spears);
            submit_human(w, 0u, AOA_VERB_SET_FORMATION, 0u, static_cast<uint8_t>(AOA_FORM_WEDGE), 0u, 0u, 0u, 0u, p0_spears);
            submit_human(w, 0u, AOA_VERB_MOVE, 0u, 0u, 0u, 0u, 64u, 64u, p0_spears);
        }
        auto p1_knights = find_player_units(w, 1u, 8u);
        if (!p1_knights.empty()) {
            submit_human(w, 1u, AOA_VERB_SET_FORMATION, 0u, static_cast<uint8_t>(AOA_FORM_BOX), 0u, 0u, 0u, 0u, p1_knights);
            submit_human(w, 1u, AOA_VERB_ATTACK_MOVE, 0u, 0u, 0u, 0u, 64u, 64u, p1_knights);
        }
        // Naval fleet move to center water
        uint16_t wx = 64u, wy = 64u;
        find_water_tile(w, 64u, 64u, wx, wy);
        for (uint8_t p = 0u; p < 2u; ++p) {
            static constexpr uint8_t kShipSlots[] = {19u, 20u, 21u, 22u};
            for (uint8_t ship_slot : kShipSlots) {
                auto ships = find_player_units(w, p, ship_slot);
                if (!ships.empty()) {
                    submit_human(w, p, AOA_VERB_ATTACK_MOVE, 0u, 0u, 0u, 0u, wx, wy, ships);
                }
            }
        }
    }

    if (t == 5800u) {
        // Brace Spearmen, dock Siege Tower on P0 wall, Monk Wololo & Heal
        auto p0_spears = find_player_units(w, 0u, 2u);
        if (!p0_spears.empty()) {
            submit_human(w, 0u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, 0u, 0u, p0_spears);
        }
        if (const Entity* wall = find_player_building(w, 0u, 26u)) {
            auto stowers = find_player_units(w, 0u, 11u);
            if (!stowers.empty()) {
                submit_human(w, 0u, AOA_VERB_DOCK_SIEGE_TOWER, 0u, 0u, 0u, 0u, wall->tile_x, wall->tile_y, {stowers[0]});
            }
        }
        auto monks = find_player_units(w, 0u, 9u);
        if (!monks.empty()) {
            submit_human(w, 0u, AOA_VERB_MOVE, 0u, 0u, 0u, 0u, 64u, 64u, {monks[0]});
        }
    }

    if (t == 6400u) {
        // Monk Wololo + Transport beach unload + Demo Ship attack
        auto monks = find_player_units(w, 0u, 9u);
        if (!monks.empty()) {
            submit_human(w, 0u, AOA_VERB_CONVERT_WOLOLO, 0u, 0u, 0u, 0u, 0u, 0u, {monks[0]});
            auto spears = find_player_units(w, 0u, 2u);
            if (!spears.empty()) {
                submit_human(w, 0u, AOA_VERB_USE_UNIT_ABILITY, 0u, 0u, 0u, spears[0], 64u, 64u, {monks[0]});
            }
        }
        auto tships = find_player_units(w, 0u, 19u);
        if (!tships.empty()) {
            submit_human(w, 0u, AOA_VERB_UNGARRISON_OR_UNLOAD, 0u, 0u, 0u, 0u, 64u, 64u, {tships[0]});
        }
    }

    // Ongoing AI-staggered skirmishing through tick 10,000
    if (t >= 6000u && (t % 320u) < 4u) {
        const uint8_t p = static_cast<uint8_t>(t % 4u);
        if (is_ai_decision_tick(t, p) && t + AOA_AI_CMD_DELAY_TICKS < total_ticks) {
            const Entity* tc = find_player_building(w, p, 0u);
            if (tc) {
                const Entity* enemy = find_enemy_target(w, p, 64u, 64u, true, false);
                const uint16_t gx = enemy ? static_cast<uint16_t>(enemy->x.floor_int()) : 64u;
                const uint16_t gy = enemy ? static_cast<uint16_t>(enemy->y.floor_int()) : 64u;
                try_submit_ai_area(w, total_ticks, p, AOA_VERB_ATTACK_MOVE, 2u, tc->tile_x, tc->tile_y, 3u, gx, gy,
                                   static_cast<uint8_t>((t / 320u) % 4u));
                try_submit_ai_area(w, total_ticks, p, AOA_VERB_ATTACK_MOVE, 4u, 64u, 64u, 3u, gx, gy,
                                   static_cast<uint8_t>(AOA_FORM_SPREAD));
            }
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    uint32_t ticks = 10000u;
    const char* expected_hex = nullptr;
    bool verify_replay = false;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--ticks") == 0) {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "Error: --ticks requires a positive integer argument\n");
                return 1;
            }
            char* endp = nullptr;
            const unsigned long parsed = std::strtoul(argv[++i], &endp, 10);
            if (endp == argv[i] || *endp != '\0' || parsed == 0UL || parsed > 1000000UL) {
                std::fprintf(stderr, "Error: invalid --ticks value\n");
                return 1;
            }
            ticks = static_cast<uint32_t>(parsed);
        } else if (std::strcmp(argv[i], "--expected") == 0) {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "Error: --expected requires a 16-hex argument\n");
                return 1;
            }
            expected_hex = argv[++i];
            if (!is_valid_hex16(expected_hex)) {
                std::fprintf(stderr, "Error: --expected must be 16 lowercase hex chars\n");
                return 1;
            }
        } else if (std::strcmp(argv[i], "--verify-replay") == 0) {
            verify_replay = true;
        } else {
            std::fprintf(stderr, "Error: unknown argument '%s'\n", argv[i]);
            return 1;
        }
    }

    static constexpr uint64_t kSeed = 0x414F415F4D31415FULL;
    static constexpr const char* kRulesetJson = "{\"map\":\"archipelago\"}";

    std::unique_ptr<World> world = World::create(kSeed, kRulesetJson, 4u, 128u, 128u);
    if (!world) {
        std::fprintf(stderr, "Error: World::create failed\n");
        return 1;
    }

    ReplayRecorder recorder;
    if (verify_replay) {
        if (!recorder.start(*world, kRulesetJson)) {
            std::fprintf(stderr, "Error: ReplayRecorder::start failed\n");
            return 1;
        }
    }

    XXH64State acc(0ULL);
    auto feed_u64 = [&acc](uint64_t v) {
        uint8_t b[8]{};
        for (size_t k = 0u; k < 8u; ++k) {
            b[k] = static_cast<uint8_t>((v >> (k * 8u)) & 0xFFu);
        }
        acc.update(b, sizeof(b));
    };

    feed_u64(world->state_hash());

    for (uint32_t t = 0u; t < ticks; ++t) {
        issue_scripted_commands(*world, ticks);
        const AoaStatus st = world->step_tick();
        if (st != AOA_OK) {
            std::fprintf(stderr, "Error: step_tick failed at tick %u\n", t);
            return 1;
        }
        if (verify_replay) {
            recorder.on_tick_stepped(*world);
        }
        if ((world->tick() % 100u) == 0u || world->tick() == ticks) {
            feed_u64(world->state_hash());
        }
    }

    const uint64_t digest = acc.digest();
    char actual_hex[17];
    format_hex_lower(digest, actual_hex);

    if (verify_replay) {
        const TempFileGuard tmp_guard(make_unique_temp_replay_path());
        const std::string tmp_str = tmp_guard.path.string();

        std::string err;
        if (!recorder.save(*world, tmp_str, err)) {
            std::fprintf(stderr, "Error: ReplayRecorder::save failed: %s\n", err.c_str());
            return 1;
        }

        std::unique_ptr<ReplayPlayer> player = ReplayPlayer::open(tmp_str, err);
        if (!player) {
            std::fprintf(stderr, "Error: ReplayPlayer::open failed: %s\n", err.c_str());
            return 1;
        }

        std::unique_ptr<World> play_world = player->create_world();
        if (!play_world) {
            std::fprintf(stderr, "Error: ReplayPlayer::create_world failed\n");
            return 1;
        }

        XXH64State play_acc(0ULL);
        auto feed_play_u64 = [&play_acc](uint64_t v) {
            uint8_t b[8]{};
            for (size_t k = 0u; k < 8u; ++k) {
                b[k] = static_cast<uint8_t>((v >> (k * 8u)) & 0xFFu);
            }
            play_acc.update(b, sizeof(b));
        };
        feed_play_u64(play_world->state_hash());

        bool eof = false;
        while (!eof) {
            const AoaStatus pst = player->step_next(*play_world, eof, err);
            if (pst != AOA_OK) {
                std::fprintf(stderr, "Error: ReplayPlayer::step_next failed: %s\n", err.c_str());
                return 1;
            }
            if ((play_world->tick() % 100u) == 0u || play_world->tick() == ticks) {
                feed_play_u64(play_world->state_hash());
            }
        }

        if (play_world->tick() != ticks) {
            std::fprintf(stderr, "Error: replay ended at tick %u, expected %u\n",
                         play_world->tick(), ticks);
            return 1;
        }

        const uint64_t play_digest = play_acc.digest();
        if (play_digest != digest) {
            char play_hex[17];
            format_hex_lower(play_digest, play_hex);
            std::fprintf(stderr, "Replay mismatch: recorded %s, replayed %s\n",
                         actual_hex, play_hex);
            return 1;
        }
    }

    std::printf("XXH64=%s\n", actual_hex);

    if (expected_hex != nullptr) {
        if (std::strcmp(actual_hex, expected_hex) != 0) {
            std::fprintf(stderr, "Determinism mismatch: expected %s, got %s\n",
                         expected_hex, actual_hex);
            return 1;
        }
    }

    return 0;
}
