#include "capi/aoa_capi_internal.hpp"
#include "math/fixed32.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace aoa {
namespace capi {

namespace {

using aoa::math::Fixed32;
using aoa::nav::NavLayer;
using namespace aoa::sim;

bool is_entity_visible_cached(const World& w,
                              uint8_t viewer,
                              const Entity& target,
                              std::vector<VisionSource>&,
                              bool&) {
    return w.is_entity_visible_to_viewer(viewer, target);
}

inline uint16_t clamp_tile_x(const World& w, Fixed32 x) noexcept {
    return static_cast<uint16_t>(
        std::max<int32_t>(0, std::min<int32_t>(static_cast<int32_t>(w.map_w()) - 1, x.floor_int())));
}

inline uint16_t clamp_tile_y(const World& w, Fixed32 y) noexcept {
    return static_cast<uint16_t>(
        std::max<int32_t>(0, std::min<int32_t>(static_cast<int32_t>(w.map_h()) - 1, y.floor_int())));
}

inline uint8_t decay_last_seen_u8(uint32_t dt) noexcept {
    if (dt >= 3840u) return 0u;
    const uint32_t shift = dt / 480u;
    const uint32_t rem = dt % 480u;
    const uint32_t hi = 255u >> shift;
    const uint32_t lo = 255u >> (shift + 1u);
    const uint32_t val = hi - ((hi - lo) * rem) / 480u;
    return static_cast<uint8_t>(std::max<uint32_t>(1u, std::min<uint32_t>(255u, val)));
}

// Classify a villager's current task into Ch 26 (Food/Wood), Ch 27 (Gold/Stone), or Ch 28 (Idle/Build/Other).
uint8_t classify_villager_channel(const World& w, const Entity& e) noexcept {
    if (e.order_type == OrderType::GatherInteract || e.order_type == OrderType::DropOff) {
        if (e.carry_type == RES_FOOD || e.carry_type == RES_WOOD) {
            return 26u;
        }
        if (e.carry_type == RES_GOLD || e.carry_type == RES_STONE) {
            return 27u;
        }
        if (e.order_target_id != 0u) {
            if (const Entity* tgt = w.find_entity(e.order_target_id)) {
                if ((tgt->kind == EntityKind::Building && tgt->def_idx == 2u) ||
                    tgt->kind == EntityKind::Sheep ||
                    tgt->kind == EntityKind::Deer ||
                    tgt->kind == EntityKind::DeerCarcass ||
                    tgt->kind == EntityKind::Boar) {
                    return 26u;
                }
            }
        }
        if (e.order_type == OrderType::GatherInteract &&
            in_bounds(w, e.order_x, e.order_y)) {
            const TileResourceType tr = w.tile(e.order_x, e.order_y).resource_type;
            if (tr == TileResourceType::Tree || tr == TileResourceType::BerryBush ||
                tr == TileResourceType::FishShore || tr == TileResourceType::FishDeep) {
                return 26u;
            }
            if (tr == TileResourceType::GoldMine || tr == TileResourceType::StoneMine) {
                return 27u;
            }
        }
        if (e.gather_res_kind == 1u && in_bounds(w, e.gather_target_x, e.gather_target_y)) {
            const TileResourceType tr = w.tile(e.gather_target_x, e.gather_target_y).resource_type;
            if (tr == TileResourceType::Tree || tr == TileResourceType::BerryBush ||
                tr == TileResourceType::FishShore || tr == TileResourceType::FishDeep) {
                return 26u;
            }
            if (tr == TileResourceType::GoldMine || tr == TileResourceType::StoneMine) {
                return 27u;
            }
        }
        if (e.gather_res_kind == 2u) {
            return 26u;
        }
    }
    return 28u;
}

void stamp_building_threat(const World& w,
                           uint16_t tile_x,
                           uint16_t tile_y,
                           uint8_t fw,
                           uint8_t fh,
                           Fixed32 range,
                           uint16_t map_w_coarse,
                           uint16_t map_h_coarse,
                           uint8_t (&counts)[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]) noexcept {
    if (range.raw() <= 0) return;
    const Fixed32 x0 = Fixed32::from_int(tile_x);
    const Fixed32 y0 = Fixed32::from_int(tile_y);
    const Fixed32 x1 = Fixed32::from_int(tile_x + fw);
    const Fixed32 y1 = Fixed32::from_int(tile_y + fh);
    const uint64_t r2 = static_cast<uint64_t>(range.raw()) * static_cast<uint64_t>(range.raw());

    const int32_t r_ceil = (range.raw() + Fixed32::kScale - 1) / Fixed32::kScale;
    const int32_t cx_min = std::max<int32_t>(0, (static_cast<int32_t>(tile_x) - r_ceil) / 4);
    const int32_t cy_min = std::max<int32_t>(0, (static_cast<int32_t>(tile_y) - r_ceil) / 4);
    const int32_t cx_max = std::min<int32_t>(static_cast<int32_t>(map_w_coarse) - 1,
                                             (static_cast<int32_t>(tile_x + fw) + r_ceil) / 4);
    const int32_t cy_max = std::min<int32_t>(static_cast<int32_t>(map_h_coarse) - 1,
                                             (static_cast<int32_t>(tile_y + fh) + r_ceil) / 4);

    for (int32_t cy = cy_min; cy <= cy_max; ++cy) {
        const Fixed32 py = Fixed32::from_int(cy * 4 + 2);
        const Fixed32 cpy = aoa::math::clamp(py, y0, y1);
        for (int32_t cx = cx_min; cx <= cx_max; ++cx) {
            const Fixed32 px = Fixed32::from_int(cx * 4 + 2);
            const Fixed32 cpx = aoa::math::clamp(px, x0, x1);
            if (detail::dist2_raw_pts(px, py, cpx, cpy) <= r2) {
                if (counts[cy][cx] < 255u) {
                    ++counts[cy][cx];
                }
            }
        }
    }
    (void)w;
}

void stamp_circle_threat(Fixed32 cx_fx,
                         Fixed32 cy_fx,
                         Fixed32 range,
                         uint16_t map_w_coarse,
                         uint16_t map_h_coarse,
                         uint8_t (&counts)[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]) noexcept {
    if (range.raw() <= 0) return;
    const uint64_t r2 = static_cast<uint64_t>(range.raw()) * static_cast<uint64_t>(range.raw());
    const int32_t r_ceil = (range.raw() + Fixed32::kScale - 1) / Fixed32::kScale;
    const int32_t tx = cx_fx.floor_int();
    const int32_t ty = cy_fx.floor_int();
    const int32_t cx_min = std::max<int32_t>(0, (tx - r_ceil) / 4);
    const int32_t cy_min = std::max<int32_t>(0, (ty - r_ceil) / 4);
    const int32_t cx_max = std::min<int32_t>(static_cast<int32_t>(map_w_coarse) - 1, (tx + r_ceil) / 4);
    const int32_t cy_max = std::min<int32_t>(static_cast<int32_t>(map_h_coarse) - 1, (ty + r_ceil) / 4);

    for (int32_t cy = cy_min; cy <= cy_max; ++cy) {
        const Fixed32 py = Fixed32::from_int(cy * 4 + 2);
        for (int32_t cx = cx_min; cx <= cx_max; ++cx) {
            const Fixed32 px = Fixed32::from_int(cx * 4 + 2);
            if (detail::dist2_raw_pts(px, py, cx_fx, cy_fx) <= r2) {
                if (counts[cy][cx] < 255u) {
                    ++counts[cy][cx];
                }
            }
        }
    }
}

#ifndef AOA_NO_PRIVILEGED
uint8_t priv_building_role(uint8_t def_idx) noexcept {
    // Wall/gate/tower/ramp
    if (def_idx >= 24u && def_idx <= 29u) return 1u;
    return 0u;
}
#endif

} // namespace

bool is_entity_visible_to(const World& w, uint8_t viewer, const Entity& target) {
    return w.is_entity_visible_to_viewer(viewer, target);
}

} // namespace capi
} // namespace aoa

using namespace aoa::capi;
using namespace aoa::sim;
using aoa::math::Fixed32;
using aoa::nav::NavLayer;

extern "C" {

AoaStatus aoa_get_actor_obs(const AoaWorld* w, uint8_t player_slot, AoaActorObs* out) {
    if (!w || !w->sim || !out) {
        return AOA_ERR_INVALID_ARG;
    }
    const World& sim = *w->sim;
    if (static_cast<uint32_t>(player_slot) >= sim.player_count()) {
        return AOA_ERR_OUT_OF_RANGE;
    }

    std::memset(out, 0, sizeof(*out));
    const uint32_t tick = sim.tick();
    const uint16_t map_w = sim.map_w();
    const uint16_t map_h = sim.map_h();
    const uint16_t map_wc = static_cast<uint16_t>(map_w / AOA_SUBTILE_DIM);
    const uint16_t map_hc = static_cast<uint16_t>(map_h / AOA_SUBTILE_DIM);

    out->tick = tick;
    out->player_slot = player_slot;
    out->map_w_coarse = static_cast<uint8_t>(map_wc);
    out->map_h_coarse = static_cast<uint8_t>(map_hc);

    const PlayerState& ps = sim.player(player_slot);
    const Ruleset& rs = sim.ruleset();

    // Precompute actor entity slots (4-tier deterministic priority truncation)
    sim.compute_actor_entity_slots(player_slot, out->entity_ids);

    // Precompute highest control group slot [0..9] per own entity ID (ZERO for non-self!)
    // Use flat lookup for entity_ids in actor_slots via ActorSlotMap.
    ActorSlotMap slot_map;
    slot_map.build(out->entity_ids);

    int8_t highest_cg[AOA_MAX_ENTITIES];
    std::memset(highest_cg, -1, sizeof(highest_cg));
    for (int8_t cg = 0; cg < static_cast<int8_t>(AOA_NUM_CONTROL_GROUPS); ++cg) {
        for (uint32_t eid : ps.control_groups[static_cast<size_t>(cg)]) {
            const int16_t s = slot_map.find(eid);
            if (s >= 0) {
                highest_cg[s] = cg;
            }
        }
    }

    // Fill 448 x 44 fp16 entity features
    const float inv_denom_5000 = 1.0f / std::log1p(5000.0f);
    for (uint32_t slot = 0u; slot < AOA_MAX_ENTITIES; ++slot) {
        const uint32_t eid = out->entity_ids[slot];
        if (eid == 0u) break;
        const Entity* ep = sim.find_entity(eid);
        if (!ep) continue;
        const Entity& e = *ep;

        float f[AOA_ENTITY_FEAT_DIM]{};
        f[0] = 1.0f;
        const bool is_self = (e.owner_slot == player_slot);
        const bool is_ally = (!is_self && is_ally_or_self(sim, player_slot, e.owner_slot));
        const bool is_en = is_enemy(sim, player_slot, e.owner_slot);
        const bool is_neu = (e.owner_slot == kNeutralSlot);

        f[1] = is_self ? 1.0f : 0.0f;
        f[2] = is_ally ? 1.0f : 0.0f;
        f[3] = is_en ? 1.0f : 0.0f;
        f[4] = is_neu ? 1.0f : 0.0f;
        f[5] = (e.owner_slot < AOA_MAX_PLAYERS)
                   ? (static_cast<float>(e.owner_slot) / 7.0f)
                   : 0.0f;

        f[6] = clamp01(fx_to_float(e.x) / 256.0f);
        f[7] = clamp01(fx_to_float(e.y) / 256.0f);
        f[8] = (e.layer == NavLayer::Land) ? 1.0f : 0.0f;
        f[9] = (e.layer == NavLayer::Water) ? 1.0f : 0.0f;
        f[10] = (e.layer == NavLayer::WallTop) ? 1.0f : 0.0f;

        f[11] = (e.max_hp > 0) ? clamp01(static_cast<float>(e.hp) / static_cast<float>(e.max_hp)) : 0.0f;
        f[12] = clamp01(std::log1p(static_cast<float>(std::max(0, e.max_hp))) * inv_denom_5000);

        const UnitDef* udef = (e.kind == EntityKind::Unit) ? rs.find_unit(e.def_idx) : nullptr;
        const BuildingDef* bdef = (e.kind == EntityKind::Building) ? rs.find_building(e.def_idx) : nullptr;

        f[13] = (e.kind == EntityKind::Unit) ? 1.0f : 0.0f;
        f[14] = (e.kind == EntityKind::Building) ? 1.0f : 0.0f;
        f[15] = (e.kind == EntityKind::Unit &&
                 (e.def_idx == 0u || e.def_idx == 16u || e.def_idx == 17u || e.def_idx == 18u))
                    ? 1.0f
                    : 0.0f;
        f[16] = (e.kind == EntityKind::Unit && udef && !udef->is_ranged && !udef->is_siege &&
                 e.def_idx != 0u && e.def_idx != 9u && e.def_idx != 16u &&
                 e.def_idx != 17u && e.def_idx != 18u && e.def_idx != 19u)
                    ? 1.0f
                    : 0.0f;
        f[17] = (e.kind == EntityKind::Unit && udef && udef->is_ranged && !udef->is_siege) ? 1.0f : 0.0f;
        f[18] = (e.kind == EntityKind::Unit && udef && udef->is_cavalry) ? 1.0f : 0.0f;
        f[19] = (e.kind == EntityKind::Unit && udef && udef->is_siege) ? 1.0f : 0.0f;
        f[20] = (e.kind == EntityKind::Unit && udef && (udef->attr_flags & ATTR_NAVAL) != 0u) ? 1.0f : 0.0f;
        f[21] = (e.kind == EntityKind::Unit && (e.def_idx == 1u || e.def_idx == 9u)) ? 1.0f : 0.0f;
        f[22] = (e.kind == EntityKind::Building &&
                 (e.def_idx == 25u || e.def_idx == 27u || e.def_idx == 29u))
                    ? 1.0f
                    : 0.0f;
        f[23] = (e.kind != EntityKind::Unit && e.kind != EntityKind::Building) ? 1.0f : 0.0f;

        if (udef) {
            f[24] = clamp01(static_cast<float>(udef->attack_damage) / 120.0f);
            f[25] = clamp01(fx_to_float(udef->attack_range) / 16.0f);
            f[28] = clamp01(fx_to_float(udef->move_speed) / 3.0f);
            f[29] = clamp01(static_cast<float>(udef->counter_mask) / 15.0f);
        } else if (bdef) {
            f[24] = clamp01(static_cast<float>(bdef->attack_damage) / 120.0f);
            f[25] = clamp01(fx_to_float(bdef->attack_range) / 16.0f);
        }

        f[26] = clamp01(static_cast<float>(e.melee_armor) / 15.0f);
        f[27] = clamp01(static_cast<float>(e.ranged_armor) / 15.0f);

        if (e.kind == EntityKind::Building) {
            if (e.is_built) {
                f[30] = 1.0f;
            } else if (e.build_total_ticks > 0u) {
                f[30] = clamp01(static_cast<float>(e.build_progress_ticks) /
                                static_cast<float>(e.build_total_ticks));
            }
        } else {
            f[30] = 1.0f;
        }

        uint8_t gcap = 0u;
        if (udef) gcap = udef->garrison_cap;
        else if (bdef) gcap = bdef->garrison_cap;
        if (gcap > 0u) {
            f[31] = clamp01(static_cast<float>(e.garrison_ids.size()) / static_cast<float>(gcap));
        } else if (e.kind == EntityKind::Building && e.def_idx == 12u) {
            f[31] = clamp01(static_cast<float>(e.garrison_ids.size()) / 5.0f);
        } else if (e.kind == EntityKind::Unit && e.def_idx == 9u && e.carrying_relic_id != 0u) {
            f[31] = 1.0f;
        }

        // Zero FOW leak: queue_busy_ratio is 0 for enemy buildings
        if (e.kind == EntityKind::Building && (is_self || is_ally)) {
            f[32] = clamp01(static_cast<float>(e.train_queue.size()) / 10.0f);
        }

        f[33] = (e.order_type == OrderType::None) ? 1.0f : 0.0f;
        f[34] = (e.order_type == OrderType::GatherInteract ||
                 e.order_type == OrderType::DropOff ||
                 e.order_type == OrderType::Trade)
                    ? 1.0f
                    : 0.0f;
        f[35] = (e.vx.raw() != 0 || e.vy.raw() != 0 ||
                 e.order_type == OrderType::Move || e.order_type == OrderType::AttackMove)
                    ? 1.0f
                    : 0.0f;
        f[36] = (e.order_type == OrderType::AttackTarget ||
                 (e.last_hit_tick > 0u && tick - e.last_hit_tick <= 32u))
                    ? 1.0f
                    : 0.0f;

        const bool special = e.in_stealth || e.carrying_carcass || (e.carrying_relic_id != 0u) ||
                             (e.kind == EntityKind::Building &&
                              (e.def_idx == 25u || e.def_idx == 27u) && e.gate_open) ||
                             (e.kind == EntityKind::Unit && e.def_idx == 11u && e.docked);
        f[37] = special ? 1.0f : 0.0f;

        // Zero FOW leak: control_group_hash is 0 for non-self entities
        f[38] = (is_self && highest_cg[slot] >= 0)
                    ? (static_cast<float>(highest_cg[slot] + 1) / 10.0f)
                    : 0.0f;
        f[39] = 1.0f;

        if (e.charge_state == ChargeState::Stunned) {
            f[40] = 1.0f;
        } else if (e.charge_state == ChargeState::Charging || e.brace_active) {
            f[40] = 0.66f;
        } else if (e.charge_state == ChargeState::Ready) {
            f[40] = 0.33f;
        }

        if (e.siege_pack_state == SiegePackState::Unpacked) {
            f[41] = 1.0f;
        } else if (e.siege_pack_state == SiegePackState::Packing ||
                   e.siege_pack_state == SiegePackState::Unpacking) {
            f[41] = 0.5f;
        }

        f[42] = static_cast<float>(e.formation) / 3.0f;
        f[43] = clamp01(static_cast<float>(e.fire_armor) / 10.0f);

        for (uint32_t d = 0u; d < AOA_ENTITY_FEAT_DIM; ++d) {
            out->entities_fp16[slot][d] = float_to_fp16(f[d]);
        }
    }

    // Coarse-grid accumulators (over [0..map_hc-1][0..map_wc-1])
    uint8_t farm_tiles[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint32_t wall_self_hp_sum[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t wall_ally_tiles[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t wall_enemy_tiles[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t house_self_tiles[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t house_other_tiles[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t blueprint_tiles[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t ally_bldg_tiles[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t enemy_bldg_tiles[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t gate_state[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint32_t core_bldg_hp_sum[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t core_bldg_cnt[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};

    uint8_t wall_top_self[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t wall_top_enemy[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t vil_fw[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t vil_gs[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t vil_idle[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t self_inf[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t self_rng[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t self_cav[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t self_siege_monk[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t self_naval[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t ally_mil[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t enemy_vil[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t enemy_mil_land[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t enemy_naval[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t enemy_vis_any[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};

    uint8_t self_threat[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t enemy_threat[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t under_hit[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t aoe_threat[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t food_ent_sum[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint32_t food_ent_res[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t carcass_marker[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t objective_marker[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t ctrl_zone_strong[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};

    // Global state counters
    uint32_t idle_vil_cnt = 0u;
    uint32_t idle_mil_cnt = 0u;
    uint32_t total_vil_cnt = 0u;
    uint32_t vil_gather_cnt[RES_COUNT]{};
    uint32_t land_mil_cnt = 0u;
    uint32_t naval_mil_cnt = 0u;
    uint32_t siege_cnt = 0u;
    uint32_t eco_ship_trader_cnt = 0u;
    uint32_t monastery_relic_cnt = 0u;
    uint32_t owned_sacred_cnt = 0u;
    uint32_t total_sacred_cnt = 0u;
    uint32_t self_sacred_owned_cnt = 0u;
    uint32_t enemy_sacred_owned_by_team[AOA_MAX_PLAYERS]{};
    uint32_t tc_cnt = 0u;
    uint32_t dock_cnt = 0u;
    uint32_t landmark_alive_cnt = 0u;
    uint32_t stone_gate_cnt = 0u;
    std::array<uint32_t, AOA_NUM_FORMATIONS> form_counts{};

    std::vector<VisionSource> cached_sources;
    bool sources_built = false;

    const uint8_t my_team = ps.team;

    // 1. Scan entities (strictly FOW-gated!)
    for (const Entity& e : sim.entities()) {
        if (!e.alive) continue;

        if (e.kind == EntityKind::SacredSite) {
            ++total_sacred_cnt;
            if (e.sacred_owner_team == static_cast<int8_t>(my_team)) {
                ++owned_sacred_cnt;
                ++self_sacred_owned_cnt;
            } else if (e.sacred_owner_team >= 0 && e.sacred_owner_team < static_cast<int8_t>(AOA_MAX_PLAYERS)) {
                ++enemy_sacred_owned_by_team[static_cast<size_t>(e.sacred_owner_team)];
            }
        }

        if (e.garrisoned_in_id != 0u) continue;

        const bool is_self = (e.owner_slot == player_slot);
        const bool is_ally = (!is_self && is_ally_or_self(sim, player_slot, e.owner_slot));
        const bool is_en = is_enemy(sim, player_slot, e.owner_slot);

        // Global stats for self
        if (is_self) {
            if (e.kind == EntityKind::Building) {
                if (e.def_idx == 0u) ++tc_cnt;
                if (e.def_idx == 14u) ++dock_cnt;
                if (e.counts_as_landmark && e.is_built) ++landmark_alive_cnt;
                if (e.def_idx == 27u && e.is_built) ++stone_gate_cnt;
                if (e.def_idx == 12u) monastery_relic_cnt += static_cast<uint32_t>(e.garrison_ids.size());
            } else if (e.kind == EntityKind::Unit) {
                ++form_counts[static_cast<size_t>(e.formation) % AOA_NUM_FORMATIONS];
                if (e.def_idx == 0u) {
                    ++total_vil_cnt;
                    if (e.order_type == OrderType::None) {
                        ++idle_vil_cnt;
                    } else if (e.order_type == OrderType::GatherInteract || e.order_type == OrderType::DropOff) {
                        const uint8_t ch = classify_villager_channel(sim, e);
                        if (ch == 26u) {
                            if (e.carry_type == RES_WOOD ||
                                (e.order_type == OrderType::GatherInteract &&
                                 in_bounds(sim, e.order_x, e.order_y) &&
                                 sim.tile(e.order_x, e.order_y).resource_type == TileResourceType::Tree)) {
                                ++vil_gather_cnt[RES_WOOD];
                            } else {
                                ++vil_gather_cnt[RES_FOOD];
                            }
                        } else if (ch == 27u) {
                            if (e.carry_type == RES_STONE ||
                                (e.order_type == OrderType::GatherInteract &&
                                 in_bounds(sim, e.order_x, e.order_y) &&
                                 sim.tile(e.order_x, e.order_y).resource_type == TileResourceType::StoneMine)) {
                                ++vil_gather_cnt[RES_STONE];
                            } else {
                                ++vil_gather_cnt[RES_GOLD];
                            }
                        }
                    }
                } else {
                    const bool is_eco_ship_trader = (e.def_idx == 16u || e.def_idx == 17u || e.def_idx == 18u);
                    if (!is_eco_ship_trader && e.order_type == OrderType::None) {
                        ++idle_mil_cnt;
                    }
                    const UnitDef* ud = rs.find_unit(e.def_idx);
                    if (is_eco_ship_trader) {
                        ++eco_ship_trader_cnt;
                    } else if (ud && (ud->attr_flags & ATTR_NAVAL) != 0u) {
                        ++naval_mil_cnt;
                    } else if (ud && ud->is_siege) {
                        ++siege_cnt;
                    } else {
                        ++land_mil_cnt;
                    }
                }
            }
        }

        // Spatial Grid projection
        if (e.kind == EntityKind::Building) {
            if (is_en) {
                // Enemy buildings come from fog_buildings below; live invisible ones are NEVER read here.
                // Check only live visible AoE threats (Boiling Oil when currently visible)
                if (e.is_built && is_entity_visible_cached(sim, player_slot, e, cached_sources, sources_built)) {
                    const BuildingDef* bdef = rs.find_building(e.def_idx);
                    if (bdef && (bdef->attr_flags & ATTR_BOILING_OIL) != 0u &&
                        has_tech(sim, e.owner_slot, 32u)) {
                        stamp_building_threat(sim, e.tile_x, e.tile_y, e.footprint_w, e.footprint_h,
                                              Fixed32::from_ratio(5, 2), map_wc, map_hc, aoe_threat);
                    }
                }
                continue;
            }
            if (!is_self && !is_ally) continue;

            const BuildingDef* bdef = rs.find_building(e.def_idx);
            const uint32_t hp_q = (e.max_hp > 0)
                                      ? static_cast<uint32_t>((static_cast<int64_t>(e.hp) * 255) / e.max_hp)
                                      : 0u;
            for (uint8_t dy = 0u; dy < e.footprint_h; ++dy) {
                for (uint8_t dx = 0u; dx < e.footprint_w; ++dx) {
                    const uint16_t tx = static_cast<uint16_t>(e.tile_x + dx);
                    const uint16_t ty = static_cast<uint16_t>(e.tile_y + dy);
                    if (tx >= map_w || ty >= map_h) continue;
                    const uint16_t cx = tx / 4u;
                    const uint16_t cy = ty / 4u;

                    if (is_self) {
                        if (e.def_idx == 2u) {
                            ++farm_tiles[cy][cx];
                        } else if (e.def_idx == 24u || e.def_idx == 26u) {
                            wall_self_hp_sum[cy][cx] += hp_q;
                        } else if (e.def_idx == 1u) {
                            ++house_self_tiles[cy][cx];
                        } else {
                            core_bldg_hp_sum[cy][cx] += hp_q;
                            ++core_bldg_cnt[cy][cx];
                        }
                        if (!e.is_built) {
                            ++blueprint_tiles[cy][cx];
                        }
                        if (e.def_idx == 25u || e.def_idx == 27u) {
                            const uint8_t gs = e.gate_open ? 255u : 127u;
                            if (gate_state[cy][cx] < gs) gate_state[cy][cx] = gs;
                        }
                    } else { // ally
                        ++ally_bldg_tiles[cy][cx];
                        if (e.def_idx == 24u || e.def_idx == 26u) {
                            ++wall_ally_tiles[cy][cx];
                        } else if (e.def_idx == 1u) {
                            ++house_other_tiles[cy][cx];
                        }
                        if (e.def_idx == 25u || e.def_idx == 27u) {
                            const uint8_t gs = e.gate_open ? 255u : 127u;
                            if (gate_state[cy][cx] < gs) gate_state[cy][cx] = gs;
                        }
                    }
                    if (e.last_hit_tick > 0u && tick - e.last_hit_tick <= 128u) {
                        if (under_hit[cy][cx] < 255u) ++under_hit[cy][cx];
                    }
                }
            }
            if (is_self && e.is_built && bdef && bdef->attack_damage > 0) {
                stamp_building_threat(sim, e.tile_x, e.tile_y, e.footprint_w, e.footprint_h,
                                      bdef->attack_range, map_wc, map_hc, self_threat);
            }
            continue;
        }

        const uint16_t tx = clamp_tile_x(sim, e.x);
        const uint16_t ty = clamp_tile_y(sim, e.y);
        const uint16_t cx = tx / 4u;
        const uint16_t cy = ty / 4u;

        if (e.kind == EntityKind::Unit) {
            if (is_en && !is_entity_visible_cached(sim, player_slot, e, cached_sources, sources_built)) {
                continue; // Stealth forest or fog-of-war: strictly excluded!
            }

            if (is_self) {
                if (e.layer == NavLayer::WallTop && wall_top_self[cy][cx] < 255u) {
                    ++wall_top_self[cy][cx];
                }
                if (e.def_idx == 0u) {
                    const uint8_t ch = classify_villager_channel(sim, e);
                    if (ch == 26u) ++vil_fw[cy][cx];
                    else if (ch == 27u) ++vil_gs[cy][cx];
                    else ++vil_idle[cy][cx];
                } else if (e.def_idx == 2u || e.def_idx == 3u) {
                    ++self_inf[cy][cx];
                } else if (e.def_idx == 4u || e.def_idx == 5u || e.def_idx == 6u) {
                    ++self_rng[cy][cx];
                } else if (e.def_idx == 7u || e.def_idx == 8u) {
                    ++self_cav[cy][cx];
                } else if (e.def_idx == 1u || (e.def_idx >= 9u && e.def_idx <= 16u)) {
                    ++self_siege_monk[cy][cx];
                } else if (e.def_idx >= 17u && e.def_idx <= 22u) {
                    ++self_naval[cy][cx];
                }

                if (e.def_idx != 0u && e.def_idx != 16u && e.def_idx != 17u && e.def_idx != 18u) {
                    ctrl_zone_strong[cy][cx] = 1u;
                }
                if (e.last_hit_tick > 0u && tick - e.last_hit_tick <= 128u) {
                    if (under_hit[cy][cx] < 255u) ++under_hit[cy][cx];
                }
            } else if (is_ally) {
                if (e.def_idx != 0u) {
                    ++ally_mil[cy][cx];
                    if (e.def_idx != 16u && e.def_idx != 17u && e.def_idx != 18u) {
                        ctrl_zone_strong[cy][cx] = 1u;
                    }
                }
                if (e.last_hit_tick > 0u && tick - e.last_hit_tick <= 128u) {
                    if (under_hit[cy][cx] < 255u) ++under_hit[cy][cx];
                }
            } else if (is_en) {
                enemy_vis_any[cy][cx] = 1u;
                if (e.layer == NavLayer::WallTop && wall_top_enemy[cy][cx] < 255u) {
                    ++wall_top_enemy[cy][cx];
                }
                if (e.def_idx == 0u) {
                    ++enemy_vil[cy][cx];
                } else if (e.def_idx >= 17u && e.def_idx <= 22u) {
                    ++enemy_naval[cy][cx];
                } else {
                    ++enemy_mil_land[cy][cx];
                }

                // Visible enemy AoE threats: Wololo channel or Mangonel/Trebuchet attack
                if (e.def_idx == 9u && e.wololo_channel_ticks > 0u) {
                    stamp_circle_threat(e.x, e.y, Fixed32::from_int(7), map_wc, map_hc, aoe_threat);
                } else if ((e.def_idx == 12u || e.def_idx == 14u) &&
                           (e.order_type == OrderType::AttackTarget || e.order_type == OrderType::AttackMove)) {
                    const UnitDef* ud = rs.find_unit(e.def_idx);
                    if (ud && ud->splash_radius.raw() > 0) {
                        stamp_circle_threat(e.x, e.y, ud->splash_radius, map_wc, map_hc, aoe_threat);
                    }
                }
            }
            continue;
        }

        // Neutral wildlife & objectives (strictly visibility-gated!)
        if (!is_entity_visible_cached(sim, player_slot, e, cached_sources, sources_built)) {
            continue;
        }
        if (e.kind == EntityKind::Sheep || e.kind == EntityKind::Deer || e.kind == EntityKind::Boar) {
            food_ent_res[cy][cx] += static_cast<uint32_t>(std::max(0, e.resource_amount));
            (void)food_ent_sum;
        } else if (e.kind == EntityKind::DeerCarcass) {
            carcass_marker[cy][cx] = 255u;
        } else if (e.kind == EntityKind::SacredSite) {
            objective_marker[cy][cx] = 255u;
            if (e.sacred_owner_team == static_cast<int8_t>(my_team)) {
                ctrl_zone_strong[cy][cx] = 1u;
            }
        } else if (e.kind == EntityKind::TradePost) {
            if (objective_marker[cy][cx] < 170u) objective_marker[cy][cx] = 170u;
        } else if (e.kind == EntityKind::Relic) {
            if (objective_marker[cy][cx] < 85u) objective_marker[cy][cx] = 85u;
        }
    }

    // 2. Enemy fog_buildings snapshots (ZERO unrevealed live enemy leak!)
    for (const FogBuildingSnapshot& fb : ps.fog_buildings) {
        const BuildingDef* bdef = rs.find_building(fb.def_idx);
        for (uint8_t dy = 0u; dy < fb.footprint_h; ++dy) {
            for (uint8_t dx = 0u; dx < fb.footprint_w; ++dx) {
                const uint16_t tx = static_cast<uint16_t>(fb.tile_x + dx);
                const uint16_t ty = static_cast<uint16_t>(fb.tile_y + dy);
                if (tx >= map_w || ty >= map_h) continue;
                const uint16_t cx = tx / 4u;
                const uint16_t cy = ty / 4u;
                ++enemy_bldg_tiles[cy][cx];
                if (fb.def_idx == 24u || fb.def_idx == 26u) {
                    ++wall_enemy_tiles[cy][cx];
                } else if (fb.def_idx == 1u) {
                    ++house_other_tiles[cy][cx];
                }
            }
        }
        if (bdef && bdef->attack_damage > 0) {
            stamp_building_threat(sim, fb.tile_x, fb.tile_y, fb.footprint_w, fb.footprint_h,
                                  bdef->attack_range, map_wc, map_hc, enemy_threat);
        }
    }

    // 3. Populate spatial[48][64][64] for in-bounds coarse cells
    uint32_t water_tiles_total = 0u;
    const Tile* tiles_ptr = sim.tiles().data();
    const uint8_t* fog_ptr = ps.fog_state.data();
    const uint8_t* aura_ptr = ps.influence_aura.data();
    const uint32_t* lseen_ptr = ps.last_seen_enemy_tick.data();
    for (uint16_t cy = 0u; cy < map_hc; ++cy) {
        for (uint16_t cx = 0u; cx < map_wc; ++cx) {
            uint32_t fog_sum = 0u;
            bool any_vis = false;
            uint32_t elev_sum = 0u;
            uint32_t walkable_land_cnt = 0u;
            uint32_t shallow_cnt = 0u;
            uint32_t deep_cnt = 0u;
            uint32_t coast_cnt = 0u;
            uint32_t cliff_cnt = 0u;
            uint32_t ramp_cnt = 0u;
            uint32_t tree_res_sum = 0u;
            uint32_t stealth_cnt = 0u;
            uint32_t berry_res_sum = 0u;
            uint8_t fish_carcass = carcass_marker[cy][cx];
            uint32_t gold_res_sum = 0u;
            uint32_t stone_res_sum = 0u;
            uint8_t max_aura = 0u;
            uint32_t max_last_seen = 0u;

            for (uint16_t fy = 0u; fy < 4u; ++fy) {
                const uint16_t ty = static_cast<uint16_t>(cy * 4u + fy);
                const size_t row_off = static_cast<size_t>(ty) * static_cast<size_t>(map_w) +
                                       static_cast<size_t>(cx * 4u);
                for (uint16_t fx = 0u; fx < 4u; ++fx) {
                    const size_t tidx = row_off + static_cast<size_t>(fx);
                    const Tile& t = tiles_ptr[tidx];
                    if (t.terrain == TileTerrain::ShallowWater || t.terrain == TileTerrain::DeepWater) {
                        ++water_tiles_total;
                    }

                    const uint8_t fs = fog_ptr[tidx];
                    if (fs == 2u) {
                        fog_sum += 255u;
                        any_vis = true;
                    } else if (fs == 1u) {
                        fog_sum += 127u;
                    }

                    if (fs == 0u) {
                        continue; // Strict Fog Gate: unexplored tiles contribute NOTHING to Ch 2..47!
                    }

                    elev_sum += t.elevation;
                    if ((t.terrain == TileTerrain::Land || t.terrain == TileTerrain::Ramp ||
                         t.terrain == TileTerrain::ShallowWater) &&
                        t.resource_type == TileResourceType::None) {
                        ++walkable_land_cnt;
                    }
                    if (t.terrain == TileTerrain::ShallowWater) ++shallow_cnt;
                    if (t.terrain == TileTerrain::DeepWater) ++deep_cnt;
                    if (t.coast_buildable) ++coast_cnt;
                    if (t.terrain == TileTerrain::Cliff) ++cliff_cnt;
                    if (t.terrain == TileTerrain::Ramp) ++ramp_cnt;
                    if (t.stealth_forest) ++stealth_cnt;

                    switch (t.resource_type) {
                    case TileResourceType::Tree:
                        tree_res_sum += t.resource_amount;
                        break;
                    case TileResourceType::BerryBush:
                        berry_res_sum += t.resource_amount;
                        break;
                    case TileResourceType::FishShore:
                        if (fish_carcass < 85u) fish_carcass = 85u;
                        break;
                    case TileResourceType::FishDeep:
                        if (fish_carcass < 170u) fish_carcass = 170u;
                        break;
                    case TileResourceType::GoldMine:
                        gold_res_sum += t.resource_amount;
                        break;
                    case TileResourceType::StoneMine:
                        stone_res_sum += t.resource_amount;
                        break;
                    case TileResourceType::None:
                        break;
                    }

                    const uint8_t aura = aura_ptr[tidx];
                    if (aura > max_aura) max_aura = aura;

                    const uint32_t lseen = lseen_ptr[tidx];
                    if (lseen > max_last_seen) max_last_seen = lseen;
                }
            }

            out->spatial[0][cy][cx] = 255u;
            out->spatial[1][cy][cx] = static_cast<uint8_t>((fog_sum + 8u) / 16u);
            out->spatial[2][cy][cx] = quant_u8(static_cast<int64_t>(elev_sum), 16 * 7);
            out->spatial[3][cy][cx] = quant_u8(walkable_land_cnt, 16);
            out->spatial[4][cy][cx] = quant_u8(shallow_cnt, 16);
            out->spatial[5][cy][cx] = quant_u8(deep_cnt, 16);
            out->spatial[6][cy][cx] = quant_u8(coast_cnt, 16);
            out->spatial[7][cy][cx] = quant_u8(cliff_cnt, 16);
            out->spatial[8][cy][cx] = quant_u8(ramp_cnt, 16);
            out->spatial[9][cy][cx] = quant_u8(tree_res_sum, 4800);
            out->spatial[10][cy][cx] = quant_u8(stealth_cnt, 16);
            out->spatial[11][cy][cx] = quant_u8(berry_res_sum + food_ent_res[cy][cx], 4000);
            out->spatial[12][cy][cx] = fish_carcass;
            out->spatial[13][cy][cx] = quant_u8(gold_res_sum, 16000);
            out->spatial[14][cy][cx] = quant_u8(stone_res_sum, 9600);

            out->spatial[15][cy][cx] = quant_u8(farm_tiles[cy][cx], 16);
            out->spatial[16][cy][cx] = quant_u8(wall_self_hp_sum[cy][cx], 16u * 255u);
            out->spatial[17][cy][cx] = quant_u8(wall_ally_tiles[cy][cx], 16);
            out->spatial[18][cy][cx] = quant_u8(wall_enemy_tiles[cy][cx], 16);
            out->spatial[19][cy][cx] = quant_u8(wall_top_self[cy][cx], 16);
            out->spatial[20][cy][cx] = quant_u8(wall_top_enemy[cy][cx], 16);
            out->spatial[21][cy][cx] = gate_state[cy][cx];
            out->spatial[22][cy][cx] = quant_u8(house_self_tiles[cy][cx], 16);
            out->spatial[23][cy][cx] = quant_u8(house_other_tiles[cy][cx], 16);
            out->spatial[24][cy][cx] = quant_u8(max_aura, 25);
            out->spatial[25][cy][cx] = quant_u8(blueprint_tiles[cy][cx], 16);

            out->spatial[26][cy][cx] = quant_u8(vil_fw[cy][cx], 16);
            out->spatial[27][cy][cx] = quant_u8(vil_gs[cy][cx], 16);
            out->spatial[28][cy][cx] = quant_u8(vil_idle[cy][cx], 16);
            out->spatial[29][cy][cx] = quant_u8(self_inf[cy][cx], 24);
            out->spatial[30][cy][cx] = quant_u8(self_rng[cy][cx], 24);
            out->spatial[31][cy][cx] = quant_u8(self_cav[cy][cx], 24);
            out->spatial[32][cy][cx] = quant_u8(self_siege_monk[cy][cx], 12);
            out->spatial[33][cy][cx] = quant_u8(self_naval[cy][cx], 12);
            out->spatial[34][cy][cx] = (core_bldg_cnt[cy][cx] > 0u)
                                           ? static_cast<uint8_t>(std::min<uint32_t>(
                                                 255u, core_bldg_hp_sum[cy][cx] / core_bldg_cnt[cy][cx]))
                                           : 0u;
            out->spatial[35][cy][cx] = quant_u8(self_threat[cy][cx], 3);

            out->spatial[36][cy][cx] = quant_u8(ally_mil[cy][cx], 24);
            out->spatial[37][cy][cx] = quant_u8(ally_bldg_tiles[cy][cx], 16);
            out->spatial[38][cy][cx] = quant_u8(enemy_vil[cy][cx], 16);
            out->spatial[39][cy][cx] = quant_u8(enemy_mil_land[cy][cx], 24);
            out->spatial[40][cy][cx] = quant_u8(enemy_naval[cy][cx], 12);
            if (enemy_vis_any[cy][cx] != 0u) {
                out->spatial[41][cy][cx] = 255u;
            } else if (max_last_seen > 0u && tick >= max_last_seen) {
                out->spatial[41][cy][cx] = decay_last_seen_u8(tick - max_last_seen);
            }
            out->spatial[42][cy][cx] = quant_u8(enemy_bldg_tiles[cy][cx], 16);
            out->spatial[43][cy][cx] = quant_u8(enemy_threat[cy][cx], 3);
            out->spatial[44][cy][cx] = quant_u8(under_hit[cy][cx], 8);
            out->spatial[45][cy][cx] = quant_u8(aoe_threat[cy][cx], 2);
            out->spatial[46][cy][cx] = objective_marker[cy][cx];
            out->spatial[47][cy][cx] = (ctrl_zone_strong[cy][cx] != 0u) ? 255u : (any_vis ? 127u : 0u);
        }
    }

    // 4. Populate 96-float global_state
    float* g = out->global_state;
    const float denom_res = std::log1p(20000.0f);
    for (size_t r = 0u; r < RES_COUNT; ++r) {
        g[r] = clamp01(std::log1p(static_cast<float>(std::max(0, ps.resources[r]))) / denom_res);
        int32_t inc_sum = 0;
        for (size_t b = 0u; b < 60u; ++b) {
            inc_sum += ps.income_buckets[r][b];
        }
        g[4u + r] = clamp01(static_cast<float>(std::max(0, inc_sum)) / 2000.0f);
    }

    g[8] = clamp01(static_cast<float>(ps.pop) / 200.0f);
    g[9] = clamp01(static_cast<float>(ps.pop_cap) / 200.0f);
    g[10] = clamp01(static_cast<float>(std::min<uint32_t>(idle_vil_cnt, 50u)) / 50.0f);
    g[11] = clamp01(static_cast<float>(std::min<uint32_t>(idle_mil_cnt, 80u)) / 80.0f);
    g[12] = clamp01(static_cast<float>(std::min<uint32_t>(total_vil_cnt, 120u)) / 120.0f);

    if (ps.age < 4u) {
        g[13u + ps.age] = 1.0f;
    }

    const float vil_denom = static_cast<float>(std::max<uint32_t>(1u, total_vil_cnt));
    for (size_t r = 0u; r < RES_COUNT; ++r) {
        g[17u + r] = clamp01(static_cast<float>(vil_gather_cnt[r]) / vil_denom);
    }

    g[21] = clamp01(std::log1p(static_cast<float>(land_mil_cnt)) / std::log1p(200.0f));
    g[22] = clamp01(std::log1p(static_cast<float>(naval_mil_cnt)) / std::log1p(100.0f));
    g[23] = clamp01(std::log1p(static_cast<float>(siege_cnt)) / std::log1p(40.0f));
    g[24] = clamp01(std::log1p(static_cast<float>(eco_ship_trader_cnt)) / std::log1p(50.0f));

    int32_t mkt_dev = 0;
    for (uint8_t idx = 0u; idx < 3u; ++idx) {
        mkt_dev += std::abs(sim.market_price_gold(idx) - 100);
    }
    g[25] = clamp01(static_cast<float>(mkt_dev) / 600.0f);
    g[26] = clamp01(static_cast<float>(monastery_relic_cnt) / 5.0f);
    g[27] = clamp01(static_cast<float>(owned_sacred_cnt) / 3.0f);

    uint32_t ally_cnt = 0u;
    for (uint32_t p = 0u; p < sim.player_count(); ++p) {
        if (p != player_slot && sim.player(static_cast<uint8_t>(p)).alive &&
            sim.player(static_cast<uint8_t>(p)).team == my_team) {
            ++ally_cnt;
        }
    }
    g[28] = clamp01(static_cast<float>(ally_cnt) / 7.0f);

    g[29] = clamp01(std::min(static_cast<float>(tick) / 16.0f, 2700.0f) / 2700.0f);
    g[30] = static_cast<float>(map_w) / 256.0f;
    g[31] = static_cast<float>(map_h) / 256.0f;
    g[32] = clamp01(static_cast<float>(water_tiles_total) /
                    static_cast<float>(std::max<uint32_t>(1u, static_cast<uint32_t>(map_w) * map_h)));

    g[33] = clamp01(static_cast<float>(std::min<uint32_t>(tc_cnt, 5u)) / 5.0f);
    g[34] = clamp01(static_cast<float>(std::min<uint32_t>(dock_cnt, 5u)) / 5.0f);
    g[35] = clamp01(static_cast<float>(landmark_alive_cnt) / static_cast<float>(1u + ps.age));
    g[36] = clamp01(static_cast<float>(std::min<uint32_t>(stone_gate_cnt, 16u)) / 16.0f);

    for (uint32_t p = 0u; p < AOA_MAX_PLAYERS; ++p) {
        if (p < sim.player_count() && sim.player(static_cast<uint8_t>(p)).alive) {
            if (p == player_slot) g[37u + p] = 1.0f;
            else if (sim.player(static_cast<uint8_t>(p)).team == my_team) g[37u + p] = 0.66f;
            else g[37u + p] = 0.33f;
        }
    }

    // 45..60: 16-dim unlocked tech summary
    const auto count_tier = [&](uint8_t s0, uint8_t s1, uint8_t s2) -> float {
        int c = 0;
        if (has_tech(sim, player_slot, s0)) ++c;
        if (has_tech(sim, player_slot, s1)) ++c;
        if (has_tech(sim, player_slot, s2)) ++c;
        return static_cast<float>(c) / 3.0f;
    };
    g[45] = count_tier(0u, 1u, 2u);    // MeleeAtk
    g[46] = count_tier(3u, 4u, 5u);    // MeleeArm
    g[47] = count_tier(6u, 7u, 8u);    // RangedAtk
    g[48] = count_tier(9u, 10u, 11u);  // RangedArm
    g[49] = has_tech(sim, player_slot, 12u) ? 1.0f : 0.0f; // SiegeEng
    g[50] = count_tier(13u, 14u, 15u); // FoodGather
    g[51] = count_tier(17u, 18u, 19u); // WoodGather
    g[52] = count_tier(20u, 21u, 22u); // MiningGather
    g[53] = has_tech(sim, player_slot, 16u) ? 1.0f : 0.0f; // ProScouts
    g[54] = has_tech(sim, player_slot, 24u) ? 1.0f : 0.0f; // Wheelbarrow
    g[55] = has_tech(sim, player_slot, 28u) ? 1.0f : 0.0f; // Chemistry
    g[56] = has_tech(sim, player_slot, 29u) ? 1.0f : 0.0f; // Biology
    g[57] = has_tech(sim, player_slot, 30u) ? 1.0f : 0.0f; // CourtArchitects
    g[58] = has_tech(sim, player_slot, 31u) ? 1.0f : 0.0f; // Ballistics
    g[59] = has_tech(sim, player_slot, 32u) ? 1.0f : 0.0f; // BoilingOil
    int naval_tech_cnt = 0;
    for (uint8_t nt = 34u; nt <= 37u; ++nt) {
        if (has_tech(sim, player_slot, nt)) ++naval_tech_cnt;
    }
    g[60] = static_cast<float>(naval_tech_cnt) / 4.0f;

    // 61..68: last action receipt & dominant formation
    g[61] = ps.last_action_receipt.was_rejected ? 1.0f : 0.0f;
    g[62] = clamp01(static_cast<float>(ps.last_action_receipt.last_verb) / 23.0f);
    const uint32_t dt_cmd = (tick >= ps.last_action_receipt.last_cmd_tick)
                                ? (tick - ps.last_action_receipt.last_cmd_tick)
                                : 0u;
    g[63] = clamp01(static_cast<float>(std::min<uint32_t>(dt_cmd, 128u)) / 128.0f);
    uint8_t dom_form = 0u;
    uint32_t dom_cnt = 0u;
    for (uint8_t fi = 0u; fi < AOA_NUM_FORMATIONS; ++fi) {
        if (form_counts[fi] > dom_cnt) {
            dom_cnt = form_counts[fi];
            dom_form = fi;
        }
    }
    if (dom_cnt > 0u) {
        g[64u + dom_form] = 1.0f;
    }
    g[68] = ps.alive ? 1.0f : 0.0f;

    // 69..74: Sacred & Wonder victory countdowns
    const float sacred_denom = static_cast<float>(std::max<uint32_t>(1u, total_sacred_cnt));
    g[69] = clamp01(static_cast<float>(self_sacred_owned_cnt) / sacred_denom);
    uint32_t max_en_sacred = 0u;
    for (uint32_t tm = 0u; tm < AOA_MAX_PLAYERS; ++tm) {
        if (tm != my_team && enemy_sacred_owned_by_team[tm] > max_en_sacred) {
            max_en_sacred = enemy_sacred_owned_by_team[tm];
        }
    }
    g[70] = clamp01(static_cast<float>(max_en_sacred) / sacred_denom);

    const float wonder_total = static_cast<float>(std::max<uint32_t>(1u, rs.wonder_victory_ticks));
    if (ps.wonder_entity_id != 0u) {
        const Entity* we = sim.find_entity(ps.wonder_entity_id);
        if (we && we->alive) {
            g[71] = 1.0f;
            if (we->is_built) {
                g[72] = clamp01(static_cast<float>(rs.wonder_victory_ticks -
                                                   std::min(rs.wonder_victory_ticks, ps.wonder_countdown_ticks)) /
                                wonder_total);
            }
        }
    }
    for (uint32_t p = 0u; p < sim.player_count(); ++p) {
        if (sim.player(static_cast<uint8_t>(p)).team == my_team) continue;
        const PlayerState& eps = sim.player(static_cast<uint8_t>(p));
        if (!eps.alive || eps.wonder_entity_id == 0u) continue;
        const Entity* we = sim.find_entity(eps.wonder_entity_id);
        if (we && we->alive) {
            g[73] = 1.0f;
            if (we->is_built) {
                const float prog = clamp01(
                    static_cast<float>(rs.wonder_victory_ticks -
                                       std::min(rs.wonder_victory_ticks, eps.wonder_countdown_ticks)) /
                    wonder_total);
                if (prog > g[74]) g[74] = prog;
            }
        }
    }

    // 75..79 reserved = 0.0f
    // 80..95 civ_trait_vector
    for (size_t i = 0u; i < 16u; ++i) {
        g[80u + i] = static_cast<float>(rs.civ_trait_fx[i]) / 65536.0f;
    }

    return AOA_OK;
}

AoaStatus aoa_extract_fine_patch(const AoaWorld* w, uint8_t player_slot,
                                 uint8_t coarse_x, uint8_t coarse_y,
                                 const AoaStage1Choice* s1, AoaFinePatch* out) {
    if (!w || !w->sim || !s1 || !out) {
        return AOA_ERR_INVALID_ARG;
    }
    const World& sim = *w->sim;
    if (static_cast<uint32_t>(player_slot) >= sim.player_count()) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    const uint32_t coarse_w = static_cast<uint32_t>(sim.map_w() / AOA_SUBTILE_DIM);
    const uint32_t coarse_h = static_cast<uint32_t>(sim.map_h() / AOA_SUBTILE_DIM);
    if (static_cast<uint32_t>(coarse_x) >= coarse_w ||
        static_cast<uint32_t>(coarse_y) >= coarse_h ||
        s1->verb >= AOA_NUM_VERBS) {
        return AOA_ERR_OUT_OF_RANGE;
    }

    std::memset(out, 0, sizeof(*out));
    out->coarse_x = coarse_x;
    out->coarse_y = coarse_y;

    const PlayerState& ps = sim.player(player_slot);
    const uint16_t map_w = sim.map_w();
    const uint16_t map_h = sim.map_h();
    const int32_t x0 = static_cast<int32_t>(coarse_x) * 4 - 1;
    const int32_t y0 = static_cast<int32_t>(coarse_y) * 4 - 1;
    const uint8_t ally_mask = player_ally_mask(sim, player_slot);

    // Pre-collect visible unit occupancy and visible DeerCarcass in the 6x6 window
    uint8_t unit_occ[AOA_FINE_PATCH_DIM][AOA_FINE_PATCH_DIM]{};
    uint8_t carcass_occ[AOA_FINE_PATCH_DIM][AOA_FINE_PATCH_DIM]{};
    uint8_t gather_ent_occ[AOA_FINE_PATCH_DIM][AOA_FINE_PATCH_DIM]{};

    std::vector<VisionSource> cached_sources;
    bool sources_built = false;

    for (const Entity& e : sim.entities()) {
        if (!e.alive || e.garrisoned_in_id != 0u || e.kind == EntityKind::Building) {
            continue;
        }
        const int32_t ex = e.x.floor_int();
        const int32_t ey = e.y.floor_int();
        if (ex < x0 || ex >= x0 + static_cast<int32_t>(AOA_FINE_PATCH_DIM) ||
            ey < y0 || ey >= y0 + static_cast<int32_t>(AOA_FINE_PATCH_DIM)) {
            continue;
        }
        const int32_t px = ex - x0;
        const int32_t py = ey - y0;
        if (!is_entity_visible_cached(sim, player_slot, e, cached_sources, sources_built)) {
            continue;
        }
        if (e.kind == EntityKind::Unit) {
            if (is_ally_or_self(sim, player_slot, e.owner_slot)) {
                if (unit_occ[py][px] < 127u) unit_occ[py][px] = 127u;
            } else if (is_enemy(sim, player_slot, e.owner_slot)) {
                unit_occ[py][px] = 255u;
            }
        } else if (e.kind == EntityKind::DeerCarcass) {
            carcass_occ[py][px] = 1u;
            gather_ent_occ[py][px] = 1u;
        } else if (e.kind == EntityKind::Sheep || e.kind == EntityKind::Deer ||
                   e.kind == EntityKind::Boar || e.kind == EntityKind::Relic ||
                   e.kind == EntityKind::SacredSite || e.kind == EntityKind::TradePost) {
            gather_ent_occ[py][px] = 1u;
        }
    }

    // Pre-collect enemy fog_buildings overlapping the 6x6 window
    uint8_t fog_other_bldg[AOA_FINE_PATCH_DIM][AOA_FINE_PATCH_DIM]{};
    uint8_t fog_other_wall[AOA_FINE_PATCH_DIM][AOA_FINE_PATCH_DIM]{};
    for (const FogBuildingSnapshot& fb : ps.fog_buildings) {
        for (uint8_t dy = 0u; dy < fb.footprint_h; ++dy) {
            for (uint8_t dx = 0u; dx < fb.footprint_w; ++dx) {
                const int32_t bx = static_cast<int32_t>(fb.tile_x) + dx;
                const int32_t by = static_cast<int32_t>(fb.tile_y) + dy;
                if (bx < x0 || bx >= x0 + static_cast<int32_t>(AOA_FINE_PATCH_DIM) ||
                    by < y0 || by >= y0 + static_cast<int32_t>(AOA_FINE_PATCH_DIM)) {
                    continue;
                }
                const int32_t px = bx - x0;
                const int32_t py = by - y0;
                fog_other_bldg[py][px] = 255u;
                if (fb.def_idx == 24u || fb.def_idx == 26u) {
                    if (fog_other_wall[py][px] < 127u) fog_other_wall[py][px] = 127u;
                } else if (fb.def_idx == 25u || fb.def_idx == 27u ||
                           fb.def_idx == 28u || fb.def_idx == 29u) {
                    fog_other_wall[py][px] = 255u;
                }
            }
        }
    }

    const bool is_build_verb = (s1->verb == AOA_VERB_BUILD_STRUCTURE || s1->verb == AOA_VERB_BUILD_WALL);
    const BuildingDef* build_def = is_build_verb ? sim.ruleset().find_building(s1->catalog_slot) : nullptr;
    const bool build_is_gate = build_def && ((build_def->attr_flags & ATTR_GATE) != 0u);
    const bool build_allow_replace = build_is_gate || (s1->catalog_slot == 28u);

    for (int32_t py = 0; py < static_cast<int32_t>(AOA_FINE_PATCH_DIM); ++py) {
        const int32_t ty_i = y0 + py;
        for (int32_t px = 0; px < static_cast<int32_t>(AOA_FINE_PATCH_DIM); ++px) {
            const int32_t tx_i = x0 + px;
            if (tx_i < 0 || ty_i < 0 || tx_i >= map_w || ty_i >= map_h) {
                continue;
            }
            const uint16_t tx = static_cast<uint16_t>(tx_i);
            const uint16_t ty = static_cast<uint16_t>(ty_i);
            const uint8_t fs = sim.fog_state(player_slot, tx, ty);
            if (fs == 0u) {
                continue; // Unexplored -> all 12 channels stay 0
            }

            const Tile& t = sim.tile(tx, ty);
            out->data[0][py][px] = (fs == 2u) ? 255u : 127u;

            if (t.terrain == TileTerrain::Land || t.terrain == TileTerrain::Ramp) {
                out->data[1][py][px] = 255u;
            } else if (t.terrain == TileTerrain::ShallowWater) {
                out->data[1][py][px] = 127u;
            }

            if (t.terrain == TileTerrain::ShallowWater) {
                out->data[2][py][px] = 127u;
            } else if (t.terrain == TileTerrain::DeepWater) {
                out->data[2][py][px] = 255u;
            }

            if (t.coast_buildable || t.terrain == TileTerrain::ShallowWater) {
                out->data[3][py][px] = 255u;
            }

            uint8_t ch4 = 0u;
            switch (t.resource_type) {
            case TileResourceType::Tree: ch4 = 64u; break;
            case TileResourceType::BerryBush:
            case TileResourceType::GoldMine:
            case TileResourceType::StoneMine: ch4 = 170u; break;
            case TileResourceType::FishShore: ch4 = 212u; break;
            case TileResourceType::FishDeep: ch4 = 255u; break;
            case TileResourceType::None:
                if (t.stealth_forest) ch4 = 127u;
                break;
            }
            if (carcass_occ[py][px] != 0u && ch4 < 170u) {
                ch4 = 170u;
            }
            out->data[4][py][px] = ch4;

            out->data[5][py][px] = quant_u8(t.elevation, 7);

            if (t.occupant_building_id != 0u) {
                if (const Entity* occ = sim.find_entity(t.occupant_building_id)) {
                    if (occ->alive) {
                        const uint8_t wcode = (occ->def_idx == 24u || occ->def_idx == 26u)
                                                  ? 127u
                                                  : ((occ->def_idx == 25u || occ->def_idx == 27u ||
                                                      occ->def_idx == 28u || occ->def_idx == 29u)
                                                         ? 255u
                                                         : 0u);
                        if (occ->owner_slot == player_slot) {
                            out->data[6][py][px] = 255u;
                            out->data[8][py][px] = wcode;
                        } else if (is_ally_or_self(sim, player_slot, occ->owner_slot)) {
                            out->data[7][py][px] = 255u;
                            out->data[9][py][px] = wcode;
                        }
                    }
                }
            }
            if (fog_other_bldg[py][px] != 0u) {
                out->data[7][py][px] = 255u;
            }
            if (fog_other_wall[py][px] > out->data[9][py][px]) {
                out->data[9][py][px] = fog_other_wall[py][px];
            }

            out->data[10][py][px] = unit_occ[py][px];

            // Ch 11: placement_valid_hint
            uint8_t hint = 0u;
            switch (s1->verb) {
            case AOA_VERB_BUILD_STRUCTURE:
                if (s1->catalog_slot != 24u && s1->catalog_slot != 26u && build_def != nullptr) {
                    const bool gns = build_is_gate ? decide_gate_orientation(sim, player_slot, tx, ty) : false;
                    if (can_place_building(sim, player_slot, s1->catalog_slot, tx, ty, gns, build_allow_replace)) {
                        hint = 255u;
                    }
                }
                break;
            case AOA_VERB_BUILD_WALL:
                if ((s1->catalog_slot == 24u || s1->catalog_slot == 26u) && build_def != nullptr) {
                    if (can_place_building(sim, player_slot, s1->catalog_slot, tx, ty, false, false)) {
                        hint = 255u;
                    }
                }
                break;
            case AOA_VERB_DOCK_SIEGE_TOWER:
                if ((sim.nav_grid().tile_flags(tx, ty) & aoa::nav::TILE_PASS_WALL_TOP) != 0u) {
                    hint = 255u;
                }
                break;
            case AOA_VERB_CLIMB_WALL:
                if ((sim.nav_grid().tile_flags(tx, ty) &
                     (aoa::nav::TILE_PASS_WALL_TOP | aoa::nav::TILE_PASS_LAND)) != 0u) {
                    hint = 255u;
                }
                break;
            case AOA_VERB_GATHER_OR_INTERACT:
                if (t.resource_type != TileResourceType::None || gather_ent_occ[py][px] != 0u) {
                    hint = 255u;
                } else if (t.occupant_building_id != 0u) {
                    const Entity* occ = sim.find_entity(t.occupant_building_id);
                    if (occ && occ->alive && occ->is_built) {
                        if (occ->owner_slot == player_slot) {
                            if (occ->def_idx == 0u || occ->def_idx == 2u || occ->def_idx == 3u ||
                                occ->def_idx == 11u || occ->def_idx == 12u || occ->def_idx == 14u) {
                                hint = 255u;
                            }
                        } else if (is_ally_or_self(sim, player_slot, occ->owner_slot)) {
                            if (occ->def_idx == 11u || occ->def_idx == 14u) {
                                hint = 255u;
                            }
                        }
                    }
                }
                break;
            case AOA_VERB_REPAIR:
                if (t.occupant_building_id != 0u) {
                    const Entity* occ = sim.find_entity(t.occupant_building_id);
                    if (occ && occ->alive && is_ally_or_self(sim, player_slot, occ->owner_slot) &&
                        occ->hp < occ->max_hp) {
                        hint = 255u;
                    }
                }
                break;
            case AOA_VERB_UNGARRISON_OR_UNLOAD: {
                uint16_t ox = 0u;
                uint16_t oy = 0u;
                if (find_nearest_passable_tile(sim, tx, ty, NavLayer::Land, ally_mask, ox, oy, 2u)) {
                    hint = 255u;
                }
                break;
            }
            case AOA_VERB_MOVE:
            case AOA_VERB_ATTACK_MOVE:
            case AOA_VERB_SET_RALLY_POINT:
            case AOA_VERB_USE_UNIT_ABILITY:
                if ((sim.nav_grid().tile_flags(tx, ty) &
                     (aoa::nav::TILE_PASS_LAND | aoa::nav::TILE_PASS_WATER | aoa::nav::TILE_PASS_WALL_TOP)) != 0u) {
                    hint = 255u;
                }
                break;
            default:
                break;
            }
            out->data[11][py][px] = hint;
        }
    }

    return AOA_OK;
}

#ifndef AOA_NO_PRIVILEGED
AoaStatus aoa_get_privileged_obs(const AoaWorld* w, AoaPrivilegedObs* out) {
    if (!w || !w->sim || !out) {
        return AOA_ERR_INVALID_ARG;
    }
    const World& sim = *w->sim;
    std::memset(out, 0, sizeof(*out));
    const uint32_t tick = sim.tick();
    const uint16_t map_w = sim.map_w();
    const uint16_t map_h = sim.map_h();
    const uint16_t map_wc = static_cast<uint16_t>(map_w / AOA_SUBTILE_DIM);
    const uint16_t map_hc = static_cast<uint16_t>(map_h / AOA_SUBTILE_DIM);

    out->tick = tick;
    const uint32_t pc = sim.player_count();
    for (uint32_t p = 0u; p < pc && p < AOA_MAX_PLAYERS; ++p) {
        const PlayerState& ps = sim.player(static_cast<uint8_t>(p));
        out->player_alive[p] = ps.alive ? 1u : 0u;
        out->player_team[p] = ps.team;
    }

    uint8_t bldg_t0[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t bldg_t1[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t wall_t0[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t wall_t1[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t vil_t0[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t vil_t1[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t mc_t0[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t mc_t1[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t rng_t0[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t rng_t1[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t sm_t0[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t sm_t1[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t nav_t0[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t nav_t1[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t stealth_cnt[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t hit_cnt[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint8_t obj_cnt[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};
    uint32_t food_ent[AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM]{};

    uint32_t idle_vil[AOA_MAX_PLAYERS]{};
    uint32_t idle_mil[AOA_MAX_PLAYERS]{};
    uint32_t total_vil[AOA_MAX_PLAYERS]{};
    uint32_t land_mil[AOA_MAX_PLAYERS]{};
    uint32_t naval_mil[AOA_MAX_PLAYERS]{};
    uint32_t siege_cnt[AOA_MAX_PLAYERS]{};
    uint32_t monk_cnt[AOA_MAX_PLAYERS]{};
    uint32_t tc_cnt[AOA_MAX_PLAYERS]{};
    uint32_t dock_cnt[AOA_MAX_PLAYERS]{};
    uint32_t prod_cnt[AOA_MAX_PLAYERS]{};
    uint32_t unit_hp[AOA_MAX_PLAYERS]{};
    uint32_t bldg_hp[AOA_MAX_PLAYERS]{};
    uint32_t relics_held[AOA_MAX_PLAYERS]{};
    uint32_t under_atk[AOA_MAX_PLAYERS]{};
    uint32_t team_sacred[2]{};
    uint32_t total_sacred = 0u;

    const Ruleset& rs = sim.ruleset();

    for (const Entity& e : sim.entities()) {
        if (!e.alive) continue;

        if (e.kind == EntityKind::SacredSite) {
            ++total_sacred;
            if (e.sacred_owner_team == 0) ++team_sacred[0];
            else if (e.sacred_owner_team > 0) ++team_sacred[1];
        }

        if (e.garrisoned_in_id != 0u) continue;

        const bool has_owner = (e.owner_slot < pc);
        const uint8_t team_bucket = has_owner ? ((sim.player(e.owner_slot).team == 0u) ? 0u : 1u) : 2u;

        if (e.kind == EntityKind::Building) {
            if (has_owner) {
                bldg_hp[e.owner_slot] += static_cast<uint32_t>(std::max(0, e.hp));
                if (e.def_idx == 0u) ++tc_cnt[e.owner_slot];
                if (e.def_idx == 14u) ++dock_cnt[e.owner_slot];
                if (e.def_idx >= 6u && e.def_idx <= 9u) ++prod_cnt[e.owner_slot];
                if (e.def_idx == 12u) relics_held[e.owner_slot] += static_cast<uint32_t>(e.garrison_ids.size());
                if (e.last_hit_tick > 0u && tick - e.last_hit_tick <= 128u) ++under_atk[e.owner_slot];
            }
            const bool is_wall = (priv_building_role(e.def_idx) != 0u);
            for (uint8_t dy = 0u; dy < e.footprint_h; ++dy) {
                for (uint8_t dx = 0u; dx < e.footprint_w; ++dx) {
                    const uint16_t tx = static_cast<uint16_t>(e.tile_x + dx);
                    const uint16_t ty = static_cast<uint16_t>(e.tile_y + dy);
                    if (tx >= map_w || ty >= map_h) continue;
                    const uint16_t cx = tx / 4u;
                    const uint16_t cy = ty / 4u;
                    if (team_bucket == 0u) {
                        ++bldg_t0[cy][cx];
                        if (is_wall) ++wall_t0[cy][cx];
                    } else if (team_bucket == 1u) {
                        ++bldg_t1[cy][cx];
                        if (is_wall) ++wall_t1[cy][cx];
                    }
                    if (e.last_hit_tick > 0u && tick - e.last_hit_tick <= 128u) {
                        if (hit_cnt[cy][cx] < 255u) ++hit_cnt[cy][cx];
                    }
                }
            }
            continue;
        }

        const uint16_t tx = clamp_tile_x(sim, e.x);
        const uint16_t ty = clamp_tile_y(sim, e.y);
        const uint16_t cx = tx / 4u;
        const uint16_t cy = ty / 4u;

        if (e.kind == EntityKind::Unit) {
            if (e.in_stealth && stealth_cnt[cy][cx] < 255u) {
                ++stealth_cnt[cy][cx];
            }
            if (e.last_hit_tick > 0u && tick - e.last_hit_tick <= 128u && hit_cnt[cy][cx] < 255u) {
                ++hit_cnt[cy][cx];
            }
            if (has_owner) {
                unit_hp[e.owner_slot] += static_cast<uint32_t>(std::max(0, e.hp));
                if (e.last_hit_tick > 0u && tick - e.last_hit_tick <= 128u) ++under_atk[e.owner_slot];
                const UnitDef* ud = rs.find_unit(e.def_idx);
                if (e.def_idx == 0u) {
                    ++total_vil[e.owner_slot];
                    if (e.order_type == OrderType::None) ++idle_vil[e.owner_slot];
                } else {
                    const bool is_eco = (e.def_idx == 16u || e.def_idx == 17u || e.def_idx == 18u);
                    if (!is_eco && e.order_type == OrderType::None) ++idle_mil[e.owner_slot];
                    if (e.def_idx == 9u) {
                        ++monk_cnt[e.owner_slot];
                        if (e.carrying_relic_id != 0u) ++relics_held[e.owner_slot];
                    }
                    if (ud && (ud->attr_flags & ATTR_NAVAL) != 0u) {
                        if (!is_eco) ++naval_mil[e.owner_slot];
                    } else if (ud && ud->is_siege) {
                        ++siege_cnt[e.owner_slot];
                    } else if (!is_eco) {
                        ++land_mil[e.owner_slot];
                    }
                }
            }
            if (team_bucket == 0u || team_bucket == 1u) {
                auto& v_arr = (team_bucket == 0u) ? vil_t0 : vil_t1;
                auto& m_arr = (team_bucket == 0u) ? mc_t0 : mc_t1;
                auto& r_arr = (team_bucket == 0u) ? rng_t0 : rng_t1;
                auto& s_arr = (team_bucket == 0u) ? sm_t0 : sm_t1;
                auto& n_arr = (team_bucket == 0u) ? nav_t0 : nav_t1;
                if (e.def_idx == 0u) ++v_arr[cy][cx];
                else if (e.def_idx == 1u || e.def_idx == 2u || e.def_idx == 3u || e.def_idx == 7u || e.def_idx == 8u) ++m_arr[cy][cx];
                else if (e.def_idx == 4u || e.def_idx == 5u || e.def_idx == 6u) ++r_arr[cy][cx];
                else if (e.def_idx >= 9u && e.def_idx <= 16u) ++s_arr[cy][cx];
                else if (e.def_idx >= 17u && e.def_idx <= 22u) ++n_arr[cy][cx];
            }
            continue;
        }

        if (e.kind == EntityKind::Sheep || e.kind == EntityKind::Deer ||
            e.kind == EntityKind::DeerCarcass || e.kind == EntityKind::Boar) {
            food_ent[cy][cx] += static_cast<uint32_t>(std::max(0, e.resource_amount));
        } else if (e.kind == EntityKind::Relic || e.kind == EntityKind::SacredSite ||
                   e.kind == EntityKind::TradePost) {
            if (obj_cnt[cy][cx] < 255u) ++obj_cnt[cy][cx];
        }
    }

    for (uint16_t cy = 0u; cy < map_hc; ++cy) {
        for (uint16_t cx = 0u; cx < map_wc; ++cx) {
            uint32_t elev_sum = 0u;
            uint32_t land_cnt = 0u;
            uint32_t water_cnt = 0u;
            uint32_t forest_cnt = 0u;
            uint32_t berry_sum = 0u;
            uint32_t mineral_sum = 0u;
            for (uint16_t fy = 0u; fy < 4u; ++fy) {
                for (uint16_t fx = 0u; fx < 4u; ++fx) {
                    const Tile& t = sim.tile(static_cast<uint16_t>(cx * 4u + fx),
                                             static_cast<uint16_t>(cy * 4u + fy));
                    elev_sum += t.elevation;
                    if ((t.terrain == TileTerrain::Land || t.terrain == TileTerrain::Ramp ||
                         t.terrain == TileTerrain::ShallowWater) &&
                        t.resource_type == TileResourceType::None) {
                        ++land_cnt;
                    }
                    if (t.terrain == TileTerrain::ShallowWater || t.terrain == TileTerrain::DeepWater) {
                        ++water_cnt;
                    }
                    if (t.resource_type == TileResourceType::Tree || t.stealth_forest) {
                        ++forest_cnt;
                    }
                    if (t.resource_type == TileResourceType::BerryBush) berry_sum += t.resource_amount;
                    if (t.resource_type == TileResourceType::GoldMine ||
                        t.resource_type == TileResourceType::StoneMine) {
                        mineral_sum += t.resource_amount;
                    }
                }
            }

            out->spatial_unmasked[0][cy][cx] = 255u;
            out->spatial_unmasked[1][cy][cx] = quant_u8(elev_sum, 16 * 7);
            out->spatial_unmasked[2][cy][cx] = quant_u8(land_cnt, 16);
            out->spatial_unmasked[3][cy][cx] = quant_u8(water_cnt, 16);
            out->spatial_unmasked[4][cy][cx] = quant_u8(forest_cnt, 16);
            out->spatial_unmasked[5][cy][cx] = quant_u8(berry_sum + food_ent[cy][cx], 4000);
            out->spatial_unmasked[6][cy][cx] = quant_u8(mineral_sum, 16000);
            out->spatial_unmasked[7][cy][cx] = quant_u8(bldg_t0[cy][cx], 16);
            out->spatial_unmasked[8][cy][cx] = quant_u8(bldg_t1[cy][cx], 16);
            out->spatial_unmasked[9][cy][cx] = quant_u8(wall_t0[cy][cx], 16);
            out->spatial_unmasked[10][cy][cx] = quant_u8(wall_t1[cy][cx], 16);
            out->spatial_unmasked[11][cy][cx] = quant_u8(vil_t0[cy][cx], 16);
            out->spatial_unmasked[12][cy][cx] = quant_u8(vil_t1[cy][cx], 16);
            out->spatial_unmasked[13][cy][cx] = quant_u8(mc_t0[cy][cx], 24);
            out->spatial_unmasked[14][cy][cx] = quant_u8(mc_t1[cy][cx], 24);
            out->spatial_unmasked[15][cy][cx] = quant_u8(rng_t0[cy][cx], 24);
            out->spatial_unmasked[16][cy][cx] = quant_u8(rng_t1[cy][cx], 24);
            out->spatial_unmasked[17][cy][cx] = quant_u8(sm_t0[cy][cx], 12);
            out->spatial_unmasked[18][cy][cx] = quant_u8(sm_t1[cy][cx], 12);
            out->spatial_unmasked[19][cy][cx] = quant_u8(nav_t0[cy][cx], 12);
            out->spatial_unmasked[20][cy][cx] = quant_u8(nav_t1[cy][cx], 12);
            out->spatial_unmasked[21][cy][cx] = quant_u8(stealth_cnt[cy][cx], 8);
            out->spatial_unmasked[22][cy][cx] = quant_u8(hit_cnt[cy][cx], 8);
            out->spatial_unmasked[23][cy][cx] = quant_u8(obj_cnt[cy][cx], 2);
        }
    }

    const float denom_res = std::log1p(20000.0f);
    const float wonder_total = static_cast<float>(std::max<uint32_t>(1u, rs.wonder_victory_ticks));
    float team_res[2]{};
    float team_pop[2]{};
    float team_army_hp[2]{};
    float team_vils[2]{};
    float team_techs[2]{};
    uint32_t team_sacred_owned[2]{team_sacred[0], team_sacred[1]};
    float team_wonder_prog[2]{};

    for (uint32_t p = 0u; p < pc && p < AOA_MAX_PLAYERS; ++p) {
        const PlayerState& ps = sim.player(static_cast<uint8_t>(p));
        float* pg = out->players_global[p];
        const uint8_t tb = (ps.team == 0u) ? 0u : 1u;

        int32_t res_total = 0;
        for (size_t r = 0u; r < RES_COUNT; ++r) {
            res_total += std::max(0, ps.resources[r]);
            pg[r] = clamp01(std::log1p(static_cast<float>(std::max(0, ps.resources[r]))) / denom_res);
            int32_t inc_sum = 0;
            for (size_t b = 0u; b < 60u; ++b) {
                inc_sum += ps.income_buckets[r][b];
            }
            pg[4u + r] = clamp01(static_cast<float>(std::max(0, inc_sum)) / 2000.0f);
        }

        pg[8] = clamp01(static_cast<float>(ps.pop) / 200.0f);
        pg[9] = clamp01(static_cast<float>(ps.pop_cap) / 200.0f);
        pg[10] = clamp01(static_cast<float>(idle_vil[p]) / 50.0f);
        pg[11] = clamp01(static_cast<float>(idle_mil[p]) / 80.0f);
        pg[12] = clamp01(static_cast<float>(total_vil[p]) / 120.0f);
        pg[13] = static_cast<float>(ps.age) / 3.0f;
        pg[14] = clamp01(static_cast<float>(land_mil[p]) / 200.0f);
        pg[15] = clamp01(static_cast<float>(naval_mil[p]) / 100.0f);
        pg[16] = clamp01(static_cast<float>(siege_cnt[p]) / 40.0f);
        pg[17] = clamp01(static_cast<float>(monk_cnt[p]) / 20.0f);
        pg[18] = clamp01(static_cast<float>(tc_cnt[p]) / 5.0f);
        pg[19] = clamp01(static_cast<float>(dock_cnt[p]) / 5.0f);
        pg[20] = clamp01(static_cast<float>(prod_cnt[p]) / 15.0f);

        uint32_t tcnt = 0u;
        for (uint8_t b = 0u; b < 64u; ++b) {
            if ((ps.tech_unlocked_mask & (1ULL << b)) != 0ULL) ++tcnt;
        }
        pg[21] = clamp01(static_cast<float>(tcnt) / 44.0f);
        pg[22] = clamp01(static_cast<float>(unit_hp[p]) / 50000.0f);
        pg[23] = clamp01(static_cast<float>(bldg_hp[p]) / 50000.0f);
        pg[24] = clamp01(static_cast<float>(team_sacred_owned[tb]) / 3.0f);
        pg[25] = clamp01(static_cast<float>(relics_held[p]) / 5.0f);

        if (ps.wonder_entity_id != 0u) {
            const Entity* we = sim.find_entity(ps.wonder_entity_id);
            if (we && we->alive) {
                pg[26] = 1.0f;
                if (we->is_built) {
                    pg[27] = clamp01(static_cast<float>(rs.wonder_victory_ticks -
                                                        std::min(rs.wonder_victory_ticks, ps.wonder_countdown_ticks)) /
                                     wonder_total);
                    if (pg[27] > team_wonder_prog[tb]) team_wonder_prog[tb] = pg[27];
                }
            }
        }
        pg[28] = clamp01(static_cast<float>(under_atk[p]) / 20.0f);
        pg[29] = ps.alive ? 1.0f : 0.0f;
        pg[30] = static_cast<float>(ps.team) / 7.0f;
        pg[31] = clamp01(static_cast<float>(ps.queued_pop) / 50.0f);

        team_res[tb] += static_cast<float>(res_total);
        team_pop[tb] += static_cast<float>(ps.pop);
        team_army_hp[tb] += static_cast<float>(unit_hp[p]);
        team_vils[tb] += static_cast<float>(total_vil[p]);
        team_techs[tb] += static_cast<float>(tcnt);
    }

    auto norm_diff = [](float a, float b) -> float {
        const float s = a + b;
        if (s <= 0.0f) return 0.0f;
        return (a - b) / s;
    };

    out->aux_targets[0] = norm_diff(team_pop[0], team_pop[1]);
    out->aux_targets[1] = norm_diff(team_res[0], team_res[1]);
    out->aux_targets[2] = norm_diff(team_army_hp[0], team_army_hp[1]);
    out->aux_targets[3] = norm_diff(team_vils[0], team_vils[1]);
    out->aux_targets[4] = norm_diff(team_techs[0], team_techs[1]);
    const float sd = static_cast<float>(std::max<uint32_t>(1u, total_sacred));
    out->aux_targets[5] = static_cast<float>(team_sacred_owned[0]) / sd;
    out->aux_targets[6] = static_cast<float>(team_sacred_owned[1]) / sd;
    out->aux_targets[7] = team_wonder_prog[0];
    out->aux_targets[8] = team_wonder_prog[1];
    out->aux_targets[9] = clamp01(static_cast<float>(tick) / 43200.0f);

    return AOA_OK;
}
#endif // AOA_NO_PRIVILEGED

}  // extern "C"
