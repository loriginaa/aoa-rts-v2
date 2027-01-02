#include "capi/aoa_capi_internal.hpp"
#include "sim/command_queue.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace aoa {
namespace capi {

namespace {

using aoa::math::Fixed32;
using aoa::nav::NavLayer;
using namespace aoa::sim;

static constexpr int8_t kWallDx[AOA_WALL_DIRS] = {1, 1, 0, -1, -1, -1, 0, 1};
static constexpr int8_t kWallDy[AOA_WALL_DIRS] = {0, -1, -1, -1, 0, 1, 1, 1};

inline bool is_wall_segment_slot(uint8_t bslot) noexcept {
    return bslot == 24u || bslot == 26u;
}

inline bool is_stone_wall_like_slot(uint8_t bslot) noexcept {
    return bslot == 26u || bslot == 27u || bslot == 28u;
}

inline bool is_wall_build_verb_slot(uint8_t bslot) noexcept {
    return bslot == 24u || bslot == 26u;
}

inline bool is_non_combat_eco(uint8_t def_idx) noexcept {
    return def_idx == 0u || def_idx == 16u || def_idx == 17u || def_idx == 18u || def_idx == 19u;
}

inline bool is_idle_military_unit(const Entity& e) noexcept {
    return e.alive && e.kind == EntityKind::Unit && e.garrisoned_in_id == 0u &&
           e.order_type == OrderType::None &&
           e.def_idx != 0u && e.def_idx != 16u && e.def_idx != 17u && e.def_idx != 18u;
}

inline bool is_idle_villager(const Entity& e) noexcept {
    return e.alive && e.kind == EntityKind::Unit && e.def_idx == 0u &&
           e.garrisoned_in_id == 0u && e.order_type == OrderType::None;
}

inline bool is_production_or_garrison_bldg(const BuildingDef& bdef) noexcept {
    return bdef.garrison_cap > 0u ||
           bdef.slot == 0u || bdef.slot == 6u || bdef.slot == 7u ||
           bdef.slot == 8u || bdef.slot == 9u || bdef.slot == 14u;
}

struct FogBldgMask {
    bool has_any = false;
    bool overflow = false;
    uint16_t map_w = 0u;
    uint16_t map_h = 0u;
    uint64_t tile_bits[1024]{}; // 65536 tiles (up to 256x256)

    void init(const World& w, uint8_t p) noexcept {
        const PlayerState& ps = w.player(p);
        if (ps.fog_buildings.empty()) {
            has_any = false;
            overflow = false;
            return;
        }
        map_w = w.map_w();
        map_h = w.map_h();
        const size_t total_tiles = static_cast<size_t>(map_w) * static_cast<size_t>(map_h);
        if (total_tiles > 65536u) {
            has_any = true;
            overflow = true;
            return;
        }
        overflow = false;
        const size_t nwords = (total_tiles + 63u) >> 6;
        std::memset(tile_bits, 0, nwords * sizeof(uint64_t));
        for (const FogBuildingSnapshot& fb : ps.fog_buildings) {
            for (uint8_t dy = 0u; dy < fb.footprint_h; ++dy) {
                const uint16_t y = static_cast<uint16_t>(fb.tile_y + dy);
                if (y >= map_h) continue;
                for (uint8_t dx = 0u; dx < fb.footprint_w; ++dx) {
                    const uint16_t x = static_cast<uint16_t>(fb.tile_x + dx);
                    if (x >= map_w) continue;
                    const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(map_w) + static_cast<size_t>(x);
                    tile_bits[idx >> 6] |= (1ULL << (idx & 63u));
                }
            }
        }
        has_any = true;
    }
};

inline bool is_tile_in_fog_buildings(const PlayerState& ps,
                                     uint16_t cx,
                                     uint16_t cy,
                                     const FogBldgMask* fog_mask) noexcept {
    if (fog_mask != nullptr && !fog_mask->overflow) {
        if (!fog_mask->has_any) return false;
        const size_t idx = static_cast<size_t>(cy) * static_cast<size_t>(fog_mask->map_w) + static_cast<size_t>(cx);
        return (fog_mask->tile_bits[idx >> 6] & (1ULL << (idx & 63u))) != 0ULL;
    }
    if (ps.fog_buildings.empty()) return false;
    for (const FogBuildingSnapshot& fb : ps.fog_buildings) {
        if (cx >= fb.tile_x && cx < static_cast<uint32_t>(fb.tile_x) + fb.footprint_w &&
            cy >= fb.tile_y && cy < static_cast<uint32_t>(fb.tile_y) + fb.footprint_h) {
            return true;
        }
    }
    return false;
}

bool can_place_building_impl(const World& w,
                             uint8_t p,
                             uint8_t build_slot,
                             uint16_t tx,
                             uint16_t ty,
                             bool gate_ns,
                             bool allow_replace_wall,
                             const FogBldgMask* fog_mask) noexcept;

bool has_landmark_site_near(const World& w, uint8_t p, const Entity& tc, uint8_t lm_slot,
                            const FogBldgMask* fog_mask) noexcept {
    const int32_t cx = static_cast<int32_t>(tc.tile_x);
    const int32_t cy = static_cast<int32_t>(tc.tile_y);
    for (int32_t r = 1; r <= 16; ++r) {
        for (int32_t dy = -r; dy <= r; ++dy) {
            for (int32_t dx = -r; dx <= r; ++dx) {
                if (std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy) != r) continue;
                const int32_t nx = cx + dx;
                const int32_t ny = cy + dy;
                if (!in_bounds(w, nx, ny)) continue;
                if (can_place_building_impl(w, p, lm_slot,
                                            static_cast<uint16_t>(nx),
                                            static_cast<uint16_t>(ny),
                                            false, false, fog_mask)) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool is_deepwater_naval_unit(const World& w, const Entity& e) noexcept {
    if (e.kind != EntityKind::Unit || e.layer != NavLayer::Water) return false;
    const uint16_t tx = static_cast<uint16_t>(
        std::max<int32_t>(0, std::min<int32_t>(w.map_w() - 1, e.x.floor_int())));
    const uint16_t ty = static_cast<uint16_t>(
        std::max<int32_t>(0, std::min<int32_t>(w.map_h() - 1, e.y.floor_int())));
    return w.tile(tx, ty).terrain == TileTerrain::DeepWater;
}

template <typename Pred>
void populate_unit_modes(const World& w,
                         uint8_t player_slot,
                         const MaskContext& ctx,
                         Pred&& pred,
                         AoaMaskStage2& out) noexcept {
    bool any_single = false;
    bool any_area = false;
    bool any_idle_vil = false;
    bool any_idle_mil = false;

    for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        const uint32_t eid = ctx.slots[s];
        if (eid == 0u) break;
        const Entity* ep = w.find_entity(eid);
        if (!ep || ep->owner_slot != player_slot) continue;
        if (pred(*ep)) {
            set_bit(out.entity_slot_mask, s);
            any_single = true;
        }
    }

    for (const Entity& e : w.entities()) {
        if (!e.alive || e.owner_slot != player_slot || e.garrisoned_in_id != 0u) continue;
        if (!pred(e)) continue;
        any_area = true;
        const uint8_t ec = entity_class_of(w, e);
        if (ec < AOA_NUM_ENTITY_CLASSES) {
            set_bit(out.entity_class_mask, ec);
        }
        const int32_t ex = std::max<int32_t>(0, std::min<int32_t>(w.map_w() - 1, e.x.floor_int()));
        const int32_t ey = std::max<int32_t>(0, std::min<int32_t>(w.map_h() - 1, e.y.floor_int()));
        const uint16_t cxy = static_cast<uint16_t>((ey / 4) * AOA_SPATIAL_GRID_DIM + (ex / 4));
        set_bit(out.coarse_xy_mask, cxy);

        if (is_idle_villager(e)) any_idle_vil = true;
        if (is_idle_military_unit(e)) any_idle_mil = true;
    }

    const PlayerState& ps = w.player(player_slot);
    bool any_cg = false;
    for (uint8_t cg = 0u; cg < AOA_NUM_CONTROL_GROUPS; ++cg) {
        for (uint32_t eid : ps.control_groups[cg]) {
            const Entity* ep = w.find_entity(eid);
            if (ep && ep->alive && ep->owner_slot == player_slot &&
                ep->garrisoned_in_id == 0u && pred(*ep)) {
                out.control_group_mask = static_cast<uint16_t>(out.control_group_mask | (1u << cg));
                any_cg = true;
                break;
            }
        }
    }

    if (any_single) out.select_mode_mask |= (1u << AOA_SEL_SINGLE_ENTITY);
    if (any_area) {
        out.select_mode_mask |= (1u << AOA_SEL_TYPE_IN_AREA);
        out.area_radius_mask = 0x0Fu;
    }
    if (any_cg) out.select_mode_mask |= (1u << AOA_SEL_CONTROL_GROUP);
    if (any_idle_vil) out.select_mode_mask |= (1u << AOA_SEL_IDLE_VILLAGER);
    if (any_idle_mil) out.select_mode_mask |= (1u << AOA_SEL_ALL_IDLE_MILITARY);
}

void resolve_s2_entities(const World& w,
                         uint8_t player_slot,
                         const MaskContext& ctx,
                         const AoaStage2Choice& s2,
                         std::vector<const Entity*>& out) {
    out.clear();
    switch (s2.select_mode) {
    case AOA_SEL_SINGLE_ENTITY:
        if (s2.src_entity_slot < AOA_MAX_ENTITIES) {
            const uint32_t eid = ctx.slots[s2.src_entity_slot];
            if (const Entity* ep = w.find_entity(eid)) {
                if (ep->alive && ep->owner_slot == player_slot) {
                    out.push_back(ep);
                }
            }
        }
        break;
    case AOA_SEL_TYPE_IN_AREA: {
        std::vector<uint32_t> ids;
        w.query_entities_in_area(player_slot, s2.entity_class, s2.coarse_xy, s2.area_radius_idx, ids);
        for (uint32_t id : ids) {
            if (const Entity* ep = w.find_entity(id)) {
                if (ep->alive && ep->owner_slot == player_slot) {
                    out.push_back(ep);
                }
            }
        }
        break;
    }
    case AOA_SEL_CONTROL_GROUP:
        if (s2.control_group_idx < AOA_NUM_CONTROL_GROUPS) {
            for (uint32_t id : w.player(player_slot).control_groups[s2.control_group_idx]) {
                if (const Entity* ep = w.find_entity(id)) {
                    if (ep->alive && ep->owner_slot == player_slot) {
                        out.push_back(ep);
                    }
                }
            }
        }
        break;
    case AOA_SEL_IDLE_VILLAGER:
        for (const Entity& e : w.entities()) {
            if (e.owner_slot == player_slot && is_idle_villager(e)) {
                out.push_back(&e);
            }
        }
        break;
    case AOA_SEL_ALL_IDLE_MILITARY:
        for (const Entity& e : w.entities()) {
            if (e.owner_slot == player_slot && is_idle_military_unit(e)) {
                out.push_back(&e);
            }
        }
        break;
    default:
        break;
    }
}

bool cell_has_passable_flags(const World& w,
                             uint16_t cx,
                             uint16_t cy,
                             uint8_t ally_mask,
                             bool allow_land,
                             bool allow_water,
                             bool allow_wall_top) noexcept {
    for (uint16_t fy = 0u; fy < 4u; ++fy) {
        const uint16_t ty = static_cast<uint16_t>(cy * 4u + fy);
        for (uint16_t fx = 0u; fx < 4u; ++fx) {
            const uint16_t tx = static_cast<uint16_t>(cx * 4u + fx);
            if (allow_land && w.nav_grid().is_passable(tx, ty, NavLayer::Land, ally_mask)) {
                return true;
            }
            if (allow_water && w.nav_grid().is_passable(tx, ty, NavLayer::Water, ally_mask)) {
                return true;
            }
            if (allow_wall_top && w.nav_grid().is_passable(tx, ty, NavLayer::WallTop, ally_mask)) {
                return true;
            }
        }
    }
    return false;
}

bool cell_has_explored_wall_top(const World& w, uint8_t p, uint16_t cx, uint16_t cy) noexcept {
    for (uint16_t fy = 0u; fy < 4u; ++fy) {
        const uint16_t ty = static_cast<uint16_t>(cy * 4u + fy);
        for (uint16_t fx = 0u; fx < 4u; ++fx) {
            const uint16_t tx = static_cast<uint16_t>(cx * 4u + fx);
            if (w.fog_state(p, tx, ty) >= 1u &&
                (w.nav_grid().tile_flags(tx, ty) & aoa::nav::TILE_PASS_WALL_TOP) != 0u) {
                return true;
            }
        }
    }
    return false;
}

bool tile_can_beach_unload(const World& w, uint16_t tx, uint16_t ty, uint8_t ally_mask) noexcept {
    uint16_t ox = 0u;
    uint16_t oy = 0u;
    return find_nearest_passable_tile(w, tx, ty, NavLayer::Land, ally_mask, ox, oy, 2u);
}

bool cell_can_beach_unload(const World& w, uint16_t cx, uint16_t cy, uint8_t ally_mask) noexcept {
    for (uint16_t fy = 0u; fy < 4u; ++fy) {
        const uint16_t ty = static_cast<uint16_t>(cy * 4u + fy);
        for (uint16_t fx = 0u; fx < 4u; ++fx) {
            const uint16_t tx = static_cast<uint16_t>(cx * 4u + fx);
            if (tile_can_beach_unload(w, tx, ty, ally_mask)) {
                return true;
            }
        }
    }
    return false;
}

uint8_t contiguous_wall_prefix_len(const World& w,
                                   uint8_t p,
                                   uint8_t bslot,
                                   uint16_t sx,
                                   uint16_t sy,
                                   uint8_t dir,
                                   const FogBldgMask* fog_mask = nullptr) noexcept {
    if (dir >= AOA_WALL_DIRS) return 0u;
    const BuildingDef* bdef = w.ruleset().find_building(bslot);
    if (!bdef) return 0u;
    const PlayerState& ps = w.player(p);

    int32_t rem[RES_COUNT]{};
    for (size_t r = 0u; r < RES_COUNT; ++r) {
        rem[r] = ps.resources[r];
    }

    const int32_t dx = kWallDx[dir];
    const int32_t dy = kWallDy[dir];
    uint8_t len = 0u;
    for (uint8_t k = 0u; k < AOA_WALL_MAX_LEN; ++k) {
        const int32_t tx_i = static_cast<int32_t>(sx) + static_cast<int32_t>(k) * dx;
        const int32_t ty_i = static_cast<int32_t>(sy) + static_cast<int32_t>(k) * dy;
        if (!in_bounds(w, tx_i, ty_i)) break;
        const uint16_t tx = static_cast<uint16_t>(tx_i);
        const uint16_t ty = static_cast<uint16_t>(ty_i);

        bool affordable = true;
        for (size_t r = 0u; r < RES_COUNT; ++r) {
            if (rem[r] < bdef->cost[r]) {
                affordable = false;
                break;
            }
        }
        if (!affordable) break;
        if (w.fog_state(p, tx, ty) == 0u) break;
        if (!can_place_building_impl(w, p, bslot, tx, ty, false, false, fog_mask)) break;

        for (size_t r = 0u; r < RES_COUNT; ++r) {
            rem[r] -= bdef->cost[r];
        }
        ++len;
    }
    return len;
}

bool compute_stage1_impl(const World& w,
                         uint8_t player_slot,
                         const MaskContext& ctx,
                         AoaMaskStage1& out) {
    std::memset(&out, 0, sizeof(out));
    out.verb_mask = (1u << AOA_VERB_NO_OP);

    const PlayerState& ps = w.player(player_slot);
    if (!ps.alive) {
        return true;
    }

    const Ruleset& rs = w.ruleset();
    const uint16_t map_w = w.map_w();
    const uint16_t map_h = w.map_h();

    // Pre-scan entities & actor_slots for fast S1 checks
    bool has_any_unit = false;
    bool has_combat_unit = false;
    bool has_ranged_or_naval_combat = false;
    bool has_land_vil = false;
    bool has_field_siege_builder = false;
    bool has_boardable = false;
    bool has_land_unit = false;
    bool has_monk = false;
    bool has_villager = false;
    bool has_pro_scout = false;
    bool has_pro_scout_carrying = false;
    bool has_trader = false;
    bool has_fishing_boat = false;
    bool has_trade_ship = false;
    bool has_monk_carrying_relic = false;
    bool has_damaged_wall = false;
    bool has_built_market_any = false;
    bool has_built_tc_any = false;
    bool has_built_dock_any = false;
    uint32_t built_market_id_any = 0u;
    uint32_t built_dock_id_any = 0u;
    uint64_t queued_tech_mask = 0ULL;

    bool has_built_bldg_in_slots[AOA_MAX_BUILD_SLOTS]{};
    bool has_prod_garrison_in_slots = false;
    bool has_non_empty_unload_bldg_or_ram = false;
    bool has_non_empty_transport = false;
    bool has_siege_tower_in_slots = false;
    bool has_own_gate_in_slots = false;
    bool has_wololo_monk_in_slots = false;
    bool has_packable_siege_in_slots = false;
    bool has_unit_for_assign_cg_in_slots = false;

    bool has_enemy_in_slots = false;
    bool has_non_deepwater_enemy_in_slots = false;
    bool has_damaged_ally_bldg_in_slots = false;
    bool has_wounded_ally_unit_in_slots = false;
    bool has_farm_or_animal_in_slots = false;
    bool has_ally_wall_seg = false;
    bool has_ally_stone_wall_like = false;
    uint16_t hint_x = 0u;
    uint16_t hint_y = 0u;
    bool has_hint = false;
    bool has_deer_in_slots = false;
    bool has_tc_or_mill_in_slots = false;
    bool has_ground_relic_in_slots = false;
    bool has_monastery_or_sacred_in_slots = false;
    bool has_land_trade_target_in_slots = false;
    bool has_sea_trade_target_in_slots = false;
    bool has_climb_ent_in_slots = false;
    uint32_t container_cnt_in_slots = 0u;
    uint32_t container_first_id = 0u;
    uint32_t land_unit_cnt = 0u;
    uint32_t land_unit_first_id = 0u;

    for (const Entity& e : w.entities()) {
        if (!e.alive) continue;
        if (e.owner_slot == player_slot) {
            if (e.kind == EntityKind::Building) {
                if (e.def_idx == 24u || e.def_idx == 26u) has_ally_wall_seg = true;
                if (e.def_idx == 26u || e.def_idx == 27u || e.def_idx == 28u) has_ally_stone_wall_like = true;
                for (const TrainOrder& q : e.train_queue) {
                    if (q.is_tech && q.slot < 64u) {
                        queued_tech_mask |= (1ULL << q.slot);
                    }
                }
                if (e.is_built) {
                    if (!has_hint) {
                        hint_x = e.tile_x;
                        hint_y = e.tile_y;
                        has_hint = true;
                    }
                    if (e.def_idx == 11u) {
                        has_built_market_any = true;
                        if (built_market_id_any == 0u) built_market_id_any = e.id;
                    }
                    if (e.def_idx == 0u) has_built_tc_any = true;
                    if (e.def_idx == 14u) {
                        has_built_dock_any = true;
                        if (built_dock_id_any == 0u) built_dock_id_any = e.id;
                    }
                }
                if ((e.def_idx == 24u || e.def_idx == 26u) && e.hp < e.max_hp) {
                    has_damaged_wall = true;
                }
            } else if (e.kind == EntityKind::Unit && e.garrisoned_in_id == 0u) {
                has_any_unit = true;
                if (e.layer == NavLayer::Land) {
                    has_land_unit = true;
                    ++land_unit_cnt;
                    if (land_unit_first_id == 0u) land_unit_first_id = e.id;
                    if (!has_hint && e.def_idx == 0u) {
                        hint_x = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w - 1, e.x.floor_int())));
                        hint_y = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h - 1, e.y.floor_int())));
                        has_hint = true;
                    }
                }
                const UnitDef* ud = rs.find_unit(e.def_idx);
                if (ud) {
                    if (ud->attack_damage > 0 && !is_non_combat_eco(e.def_idx)) {
                        has_combat_unit = true;
                        if (ud->is_ranged || (ud->attr_flags & ATTR_NAVAL) != 0u) {
                            has_ranged_or_naval_combat = true;
                        }
                    }
                    if ((ud->attr_flags & ATTR_FIELD_BUILD_SIEGE) != 0u) {
                        has_field_siege_builder = true;
                    }
                    if ((ud->attr_flags & ATTR_WALL_BOARDABLE) != 0u) {
                        has_boardable = true;
                    }
                }
                if (e.def_idx == 0u) {
                    has_villager = true;
                    if (e.layer == NavLayer::Land) has_land_vil = true;
                } else if (e.def_idx == 1u && has_tech(w, player_slot, 16u)) {
                    has_pro_scout = true;
                    if (e.carrying_carcass) has_pro_scout_carrying = true;
                } else if (e.def_idx == 9u) {
                    has_monk = true;
                    if (e.carrying_relic_id != 0u) has_monk_carrying_relic = true;
                } else if (e.def_idx == 16u) {
                    has_trader = true;
                } else if (e.def_idx == 17u) {
                    has_fishing_boat = true;
                } else if (e.def_idx == 18u) {
                    has_trade_ship = true;
                }
            }
        } else if (is_ally_or_self(w, player_slot, e.owner_slot)) {
            if (e.kind == EntityKind::Building) {
                if (e.def_idx == 24u || e.def_idx == 26u) {
                    has_ally_wall_seg = true;
                    if (e.hp < e.max_hp) has_damaged_wall = true;
                }
                if (e.def_idx == 26u || e.def_idx == 27u || e.def_idx == 28u) {
                    has_ally_stone_wall_like = true;
                }
            }
        }
    }

    for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        const uint32_t eid = ctx.slots[s];
        if (eid == 0u) break;
        const Entity* ep = w.find_entity(eid);
        if (!ep || !ep->alive) continue;
        const Entity& e = *ep;

        if (e.owner_slot == player_slot) {
            if (e.kind == EntityKind::Building) {
                if (e.def_idx < AOA_MAX_BUILD_SLOTS) {
                    has_unit_for_assign_cg_in_slots = true;
                    if (e.is_built) {
                        has_built_bldg_in_slots[e.def_idx] = true;
                        if (const BuildingDef* bdef = rs.find_building(e.def_idx)) {
                            if (is_production_or_garrison_bldg(*bdef)) {
                                has_prod_garrison_in_slots = true;
                            }
                        }
                        if (e.def_idx == 25u || e.def_idx == 27u) {
                            has_own_gate_in_slots = true;
                        }
                    }
                }
                if (e.def_idx != 12u && !e.garrison_ids.empty()) {
                    has_non_empty_unload_bldg_or_ram = true;
                }
                if (e.def_idx == 0u && e.is_built) has_tc_or_mill_in_slots = true;
                if (e.def_idx == 3u && e.is_built) has_tc_or_mill_in_slots = true;
                if (e.def_idx == 12u && e.is_built) has_monastery_or_sacred_in_slots = true;
                if (e.def_idx == 2u && e.is_built) has_farm_or_animal_in_slots = true;
            } else if (e.kind == EntityKind::Unit) {
                has_unit_for_assign_cg_in_slots = true;
                if (e.def_idx == 19u && !e.garrison_ids.empty()) {
                    has_non_empty_transport = true;
                } else if (!e.garrison_ids.empty()) {
                    has_non_empty_unload_bldg_or_ram = true;
                }
                if (e.def_idx == 11u) {
                    has_siege_tower_in_slots = true;
                    if (e.docked) has_climb_ent_in_slots = true;
                }
                if (e.def_idx == 9u && e.carrying_relic_id != 0u &&
                    e.wololo_cooldown_ticks == 0u && e.wololo_channel_ticks == 0u) {
                    has_wololo_monk_in_slots = true;
                }
                const UnitDef* ud = rs.find_unit(e.def_idx);
                if (ud && (ud->attr_flags & ATTR_PACK_UNPACK) != 0u) {
                    has_packable_siege_in_slots = true;
                }
            }
        }

        if (is_ally_or_self(w, player_slot, e.owner_slot)) {
            if (e.kind == EntityKind::Building) {
                if (e.hp < e.max_hp) has_damaged_ally_bldg_in_slots = true;
                if (e.is_built) {
                    if (const BuildingDef* bd = rs.find_building(e.def_idx)) {
                        if (bd->garrison_cap > 0u && e.garrison_ids.size() < bd->garrison_cap) {
                            ++container_cnt_in_slots;
                            if (container_first_id == 0u) container_first_id = e.id;
                        }
                    }
                    if (e.def_idx == 29u || e.def_idx == 27u) {
                        has_climb_ent_in_slots = true;
                    }
                }
            } else if (e.kind == EntityKind::Unit) {
                if (e.hp < e.max_hp) has_wounded_ally_unit_in_slots = true;
                if (const UnitDef* ud = rs.find_unit(e.def_idx)) {
                    if (ud->garrison_cap > 0u && e.garrison_ids.size() < ud->garrison_cap) {
                        ++container_cnt_in_slots;
                        if (container_first_id == 0u) container_first_id = e.id;
                    }
                }
                if (e.def_idx == 11u && e.docked) has_climb_ent_in_slots = true;
            }
            if (e.owner_slot != player_slot && e.kind == EntityKind::Building && e.is_built) {
                if (e.def_idx == 11u) has_land_trade_target_in_slots = true;
                if (e.def_idx == 14u) has_sea_trade_target_in_slots = true;
            }
        }

        if (is_enemy(w, player_slot, e.owner_slot)) {
            has_enemy_in_slots = true;
            if (!is_deepwater_naval_unit(w, e)) {
                has_non_deepwater_enemy_in_slots = true;
            }
            if (e.kind == EntityKind::Building && e.def_idx == 29u && e.is_built) {
                has_climb_ent_in_slots = true;
            }
        }

        if (e.kind == EntityKind::Sheep || e.kind == EntityKind::Boar) {
            has_farm_or_animal_in_slots = true;
        } else if (e.kind == EntityKind::Deer || e.kind == EntityKind::DeerCarcass) {
            has_farm_or_animal_in_slots = true;
            has_deer_in_slots = true;
        } else if (e.kind == EntityKind::Relic && e.garrisoned_in_id == 0u) {
            has_ground_relic_in_slots = true;
        } else if (e.kind == EntityKind::SacredSite) {
            has_monastery_or_sacred_in_slots = true;
        } else if (e.kind == EntityKind::TradePost) {
            has_land_trade_target_in_slots = true;
            has_sea_trade_target_in_slots = true;
        } else if (e.kind == EntityKind::Building && e.owner_slot == player_slot &&
                   e.is_built && e.def_idx == 11u && e.id != built_market_id_any) {
            has_land_trade_target_in_slots = true;
        } else if (e.kind == EntityKind::Building && e.owner_slot == player_slot &&
                   e.is_built && e.def_idx == 14u && e.id != built_dock_id_any) {
            has_sea_trade_target_in_slots = true;
        }
    }

    // Tile scan (explored resources, wall top, land passable, beach)
    bool has_explored_land_res = false;
    bool has_explored_fish = false;
    bool has_explored_coast_or_water = false;
    bool has_explored_wall_top = false;
    bool has_passable_land = false;
    bool has_beach_unload = false;

    for (uint16_t ty = 0u; ty < map_h; ++ty) {
        for (uint16_t tx = 0u; tx < map_w; ++tx) {
            const uint8_t flags = w.nav_grid().tile_flags(tx, ty);
            if (!has_passable_land && w.nav_grid().is_passable(tx, ty, NavLayer::Land, ctx.ally_mask)) {
                has_passable_land = true;
                has_beach_unload = true;
            }
            const uint8_t fs = w.fog_state(player_slot, tx, ty);
            if (fs == 0u) continue;
            if (!has_explored_wall_top && (flags & aoa::nav::TILE_PASS_WALL_TOP) != 0u) {
                has_explored_wall_top = true;
            }
            const Tile& t = w.tile(tx, ty);
            if (!has_explored_coast_or_water &&
                (t.coast_buildable || t.terrain == TileTerrain::ShallowWater ||
                 t.terrain == TileTerrain::DeepWater ||
                 t.resource_type == TileResourceType::FishShore ||
                 t.resource_type == TileResourceType::FishDeep)) {
                has_explored_coast_or_water = true;
            }
            if (!has_explored_land_res &&
                (t.resource_type == TileResourceType::Tree ||
                 t.resource_type == TileResourceType::BerryBush ||
                 t.resource_type == TileResourceType::GoldMine ||
                 t.resource_type == TileResourceType::StoneMine)) {
                has_explored_land_res = true;
            }
            if (!has_explored_fish &&
                (t.resource_type == TileResourceType::FishShore ||
                 t.resource_type == TileResourceType::FishDeep)) {
                has_explored_fish = true;
            }
            if (has_passable_land && has_explored_wall_top && has_explored_land_res && has_explored_fish) {
                break;
            }
        }
        if (has_passable_land && has_explored_wall_top && has_explored_land_res && has_explored_fish) {
            break;
        }
    }

    // Verbs 1, 2, 17, 20: MOVE, ATTACK_MOVE, STOP_OR_HOLD, SET_FORMATION
    if (has_any_unit) {
        out.verb_mask |= (1u << AOA_VERB_MOVE) |
                         (1u << AOA_VERB_ATTACK_MOVE) |
                         (1u << AOA_VERB_STOP_OR_HOLD) |
                         (1u << AOA_VERB_SET_FORMATION);
    }

    // Verb 3: ATTACK_TARGET
    if (has_combat_unit && has_enemy_in_slots) {
        if (has_non_deepwater_enemy_in_slots || has_ranged_or_naval_combat) {
            out.verb_mask |= (1u << AOA_VERB_ATTACK_TARGET);
        }
    }

    // Verb 4: GATHER_OR_INTERACT
    {
        const bool vil_ok = has_villager && (has_explored_land_res || has_farm_or_animal_in_slots);
        const bool scout_ok = has_pro_scout &&
                              (has_deer_in_slots || (has_pro_scout_carrying && (has_tc_or_mill_in_slots || has_passable_land)));
        const bool monk_ok = has_monk &&
                             (has_ground_relic_in_slots || (has_monk_carrying_relic && (has_monastery_or_sacred_in_slots || has_passable_land)));
        const bool trader_ok = has_trader && (has_built_market_any || has_built_tc_any) && has_land_trade_target_in_slots;
        const bool fish_ok = has_fishing_boat && has_explored_fish;
        const bool tship_ok = has_trade_ship && has_built_dock_any && has_sea_trade_target_in_slots;
        if (vil_ok || scout_ok || monk_ok || trader_ok || fish_ok || tship_ok) {
            out.verb_mask |= (1u << AOA_VERB_GATHER_OR_INTERACT);
        }
    }

    // Verbs 5 & 6: BUILD_STRUCTURE & BUILD_WALL (partitioned build_slot_mask)
    FogBldgMask fog_mask;
    fog_mask.init(w, player_slot);

    const uint8_t bcount = static_cast<uint8_t>(std::min<size_t>(rs.buildings.size(), AOA_MAX_BUILD_SLOTS));
    for (uint8_t bslot = 0u; bslot < bcount; ++bslot) {
        const BuildingDef* bdef = rs.find_building(bslot);
        if (!bdef) continue;
        const bool is_field_siege = (bdef->spawns_unit_slot != 255u);
        if (is_field_siege ? !has_field_siege_builder : !has_land_vil) continue;
        if (ps.age < bdef->min_age) continue;
        if (bdef->req_tech_slot != 255u && !has_tech(w, player_slot, bdef->req_tech_slot)) continue;
        if (!can_afford(w, player_slot, bdef->cost)) continue;

        if ((bdef->attr_flags & ATTR_LANDMARK) != 0u) {
            const uint8_t target_age = static_cast<uint8_t>(bdef->min_age + 1u);
            if (ps.age != bdef->min_age || (ps.age_up_claimed_mask & (1u << target_age)) != 0u) continue;
        }
        if ((bdef->attr_flags & ATTR_WONDER) != 0u && ps.wonder_entity_id != 0u) {
            const Entity* we = w.find_entity(ps.wonder_entity_id);
            if (we && we->alive) continue;
        }
        if (is_field_siege) {
            const UnitDef* sud = rs.find_unit(bdef->spawns_unit_slot);
            if (!sud || ps.pop + ps.queued_pop + sud->pop_cost > ps.pop_cap) continue;
        }

        const bool is_gate = (bdef->attr_flags & ATTR_GATE) != 0u;
        const bool allow_replace = is_gate || (bslot == 28u);
        if (bslot == 14u && !has_explored_coast_or_water) continue;
        if (is_gate && !has_ally_wall_seg) continue;
        if ((bslot == 28u || bslot == 29u) && !has_ally_stone_wall_like) continue;

        bool any_site = false;
        auto try_tile = [&](uint16_t tx, uint16_t ty) -> bool {
            if (w.fog_state(player_slot, tx, ty) == 0u) return false;
            const Tile& t = w.tile(tx, ty);
            if (bslot != 14u && t.terrain != TileTerrain::Land && t.terrain != TileTerrain::Ramp) {
                return false;
            }
            if (t.resource_type != TileResourceType::None) return false;
            const bool gns = is_gate ? decide_gate_orientation(w, player_slot, tx, ty) : false;
            return can_place_building_impl(w, player_slot, bslot, tx, ty, gns, allow_replace, &fog_mask);
        };

        if (has_hint && bslot != 14u && !allow_replace && bslot != 29u) {
            const uint16_t y0 = (hint_y > 16u) ? static_cast<uint16_t>(hint_y - 16u) : 0u;
            const uint16_t y1 = std::min<uint16_t>(map_h, static_cast<uint16_t>(hint_y + 16u));
            const uint16_t x0 = (hint_x > 16u) ? static_cast<uint16_t>(hint_x - 16u) : 0u;
            const uint16_t x1 = std::min<uint16_t>(map_w, static_cast<uint16_t>(hint_x + 16u));
            for (uint16_t ty = y0; ty < y1 && !any_site; ++ty) {
                for (uint16_t tx = x0; tx < x1; ++tx) {
                    if (try_tile(tx, ty)) {
                        any_site = true;
                        break;
                    }
                }
            }
        }

        for (uint16_t ty = 0u; ty < map_h && !any_site; ++ty) {
            for (uint16_t tx = 0u; tx < map_w; ++tx) {
                if (try_tile(tx, ty)) {
                    any_site = true;
                    break;
                }
            }
        }
        if (any_site) {
            out.build_slot_mask |= (1u << bslot);
        }
    }

    const uint32_t wall_bits = (1u << 24) | (1u << 26);
    if ((out.build_slot_mask & wall_bits) != 0u) {
        out.verb_mask |= (1u << AOA_VERB_BUILD_WALL);
    }
    if ((out.build_slot_mask & ~wall_bits) != 0u) {
        out.verb_mask |= (1u << AOA_VERB_BUILD_STRUCTURE);
    }

    // Verbs 7 & 8: TRAIN_UNIT_X1 & TRAIN_UNIT_X5
    const uint8_t tcount = static_cast<uint8_t>(std::min<size_t>(rs.units.size(), AOA_MAX_TRAIN_SLOTS));
    for (uint8_t uslot = 0u; uslot < tcount; ++uslot) {
        const UnitDef* udef = rs.find_unit(uslot);
        if (!udef) continue;
        if (udef->trained_at_build_slot >= AOA_MAX_BUILD_SLOTS ||
            !has_built_bldg_in_slots[udef->trained_at_build_slot]) {
            continue;
        }
        if (ps.age < udef->min_age) continue;
        if (udef->req_tech_slot != 255u && !has_tech(w, player_slot, udef->req_tech_slot)) continue;
        if (!can_afford(w, player_slot, udef->cost)) continue;
        if (ps.pop + ps.queued_pop + udef->pop_cost > ps.pop_cap) continue;
        out.train_slot_mask |= (1u << uslot);
    }
    if (out.train_slot_mask != 0u) {
        out.verb_mask |= (1u << AOA_VERB_TRAIN_UNIT_X1) | (1u << AOA_VERB_TRAIN_UNIT_X5);
    }

    // Verb 9: RESEARCH_TECH
    const uint8_t tech_cnt = static_cast<uint8_t>(std::min<size_t>(rs.techs.size(), AOA_MAX_TECH_SLOTS));
    for (uint8_t tslot = 0u; tslot < tech_cnt; ++tslot) {
        const TechDef* tdef = rs.find_tech(tslot);
        if (!tdef) continue;
        if (has_tech(w, player_slot, tslot) || (queued_tech_mask & (1ULL << tslot)) != 0ULL) continue;
        if (tdef->researched_at_build_slot >= AOA_MAX_BUILD_SLOTS ||
            !has_built_bldg_in_slots[tdef->researched_at_build_slot]) {
            continue;
        }
        if (ps.age < tdef->min_age) continue;
        if (tdef->req_tech_slot != 255u && !has_tech(w, player_slot, tdef->req_tech_slot)) continue;
        if (!can_afford(w, player_slot, tdef->cost)) continue;

        if (tdef->effect_type == TechEffectType::AgeUpLandmark) {
            const uint8_t target_age = static_cast<uint8_t>(tdef->effect_value);
            if (ps.age != tdef->min_age || (ps.age_up_claimed_mask & (1u << target_age)) != 0u) {
                continue;
            }
            bool any_tc_site = false;
            for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
                const uint32_t eid = ctx.slots[s];
                if (eid == 0u) break;
                const Entity* ep = w.find_entity(eid);
                if (ep && ep->alive && ep->owner_slot == player_slot &&
                    ep->kind == EntityKind::Building && ep->is_built &&
                    ep->def_idx == tdef->researched_at_build_slot) {
                    if (has_landmark_site_near(w, player_slot, *ep, tdef->target_landmark_build_slot, &fog_mask)) {
                        any_tc_site = true;
                        break;
                    }
                }
            }
            if (!any_tc_site) continue;
        }
        out.tech_slot_mask |= (1ULL << tslot);
    }
    if (out.tech_slot_mask != 0ULL) {
        out.verb_mask |= (1u << AOA_VERB_RESEARCH_TECH);
    }

    // Verb 10: SET_RALLY_POINT
    if (has_prod_garrison_in_slots) {
        out.verb_mask |= (1u << AOA_VERB_SET_RALLY_POINT);
    }

    // Verb 11: GARRISON_OR_BOARD (ensure >= 1 (src, dst) pair with src != dst)
    if (has_land_unit && container_cnt_in_slots > 0u) {
        if (land_unit_cnt > 1u || container_cnt_in_slots > 1u || land_unit_first_id != container_first_id) {
            out.verb_mask |= (1u << AOA_VERB_GARRISON_OR_BOARD);
        }
    }

    // Verb 12: UNGARRISON_OR_UNLOAD
    if ((has_non_empty_unload_bldg_or_ram && has_passable_land) ||
        (has_non_empty_transport && has_beach_unload)) {
        out.verb_mask |= (1u << AOA_VERB_UNGARRISON_OR_UNLOAD);
    }

    // Verb 13: CLIMB_WALL
    if (has_boardable) {
        bool has_wall_top_unit = false;
        for (const Entity& e : w.entities()) {
            if (e.alive && e.owner_slot == player_slot && e.kind == EntityKind::Unit &&
                e.garrisoned_in_id == 0u && e.layer == NavLayer::WallTop) {
                has_wall_top_unit = true;
                break;
            }
        }
        if (has_climb_ent_in_slots || has_explored_wall_top || (has_wall_top_unit && has_passable_land)) {
            out.verb_mask |= (1u << AOA_VERB_CLIMB_WALL);
        }
    }

    // Verb 14: DOCK_SIEGE_TOWER
    if (has_siege_tower_in_slots && has_explored_wall_top) {
        out.verb_mask |= (1u << AOA_VERB_DOCK_SIEGE_TOWER);
    }

    // Verb 15: TOGGLE_GATE
    if (has_own_gate_in_slots) {
        out.verb_mask |= (1u << AOA_VERB_TOGGLE_GATE);
    }

    // Verb 16: REPAIR
    if (has_villager && (has_damaged_ally_bldg_in_slots || has_damaged_wall)) {
        out.verb_mask |= (1u << AOA_VERB_REPAIR);
    }

    // Verb 18: ASSIGN_CONTROL_GROUP
    if (has_any_unit || has_unit_for_assign_cg_in_slots) {
        out.verb_mask |= (1u << AOA_VERB_ASSIGN_CONTROL_GROUP);
    }

    // Verb 19: MARKET_EXCHANGE
    if (has_built_bldg_in_slots[11]) {
        for (uint8_t idx = 0u; idx < 3u; ++idx) {
            if (ps.resources[RES_GOLD] >= w.market_buy_price(idx)) {
                out.market_op_mask = static_cast<uint8_t>(out.market_op_mask | (1u << idx));
            }
            const uint8_t rtype = (idx == 2u) ? static_cast<uint8_t>(RES_STONE) : idx;
            if (ps.resources[rtype] >= 100) {
                out.market_op_mask = static_cast<uint8_t>(out.market_op_mask | (1u << (idx + 3u)));
            }
        }
        if (out.market_op_mask != 0u) {
            out.verb_mask |= (1u << AOA_VERB_MARKET_EXCHANGE);
        }
    }

    // Verb 21: CONVERT_WOLOLO
    if (has_wololo_monk_in_slots) {
        out.verb_mask |= (1u << AOA_VERB_CONVERT_WOLOLO);
    }

    // Verb 22: PACK_OR_UNPACK_SIEGE
    if (has_packable_siege_in_slots) {
        out.verb_mask |= (1u << AOA_VERB_PACK_OR_UNPACK_SIEGE);
    }

    // Verb 23: USE_UNIT_ABILITY
    if (has_monk && (has_wounded_ally_unit_in_slots || has_passable_land)) {
        out.verb_mask |= (1u << AOA_VERB_USE_UNIT_ABILITY);
    }

    return true;
}

bool compute_stage2_impl(const World& w,
                         uint8_t player_slot,
                         const MaskContext& ctx,
                         const AoaMaskStage1& m1,
                         const AoaStage1Choice& s1,
                         AoaMaskStage2& out) {
    std::memset(&out, 0, sizeof(out));
    if (s1.verb >= AOA_NUM_VERBS || (m1.verb_mask & (1u << s1.verb)) == 0u) {
        return false;
    }

    const Ruleset& rs = w.ruleset();
    const PlayerState& ps = w.player(player_slot);

    switch (s1.verb) {
    case AOA_VERB_NO_OP:
    case AOA_VERB_TOGGLE_GATE:
        out.select_mode_mask = (1u << AOA_SEL_NONE);
        return true;

    case AOA_VERB_MOVE:
    case AOA_VERB_ATTACK_MOVE:
    case AOA_VERB_STOP_OR_HOLD:
    case AOA_VERB_SET_FORMATION:
        populate_unit_modes(w, player_slot, ctx,
                            [](const Entity& e) { return e.kind == EntityKind::Unit; },
                            out);
        return out.select_mode_mask != 0u;

    case AOA_VERB_ATTACK_TARGET: {
        bool has_non_deep = false;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (ep && ep->alive && is_enemy(w, player_slot, ep->owner_slot) &&
                !is_deepwater_naval_unit(w, *ep)) {
                has_non_deep = true;
                break;
            }
        }
        populate_unit_modes(w, player_slot, ctx,
                            [&](const Entity& e) {
                                if (e.kind != EntityKind::Unit || is_non_combat_eco(e.def_idx)) return false;
                                const UnitDef* ud = rs.find_unit(e.def_idx);
                                if (!ud || ud->attack_damage <= 0) return false;
                                if (!has_non_deep && !ud->is_ranged && (ud->attr_flags & ATTR_NAVAL) == 0u) {
                                    return false;
                                }
                                return true;
                            },
                            out);
        return out.select_mode_mask != 0u;
    }

    case AOA_VERB_GATHER_OR_INTERACT: {
        bool has_farm_animal = false;
        bool has_deer = false;
        bool has_tc_mill = false;
        bool has_ground_relic = false;
        bool has_mon_sacred = false;
        bool has_land_trade = false;
        bool has_sea_trade = false;
        bool has_built_market = false;
        bool has_built_tc = false;
        bool has_built_dock = false;
        uint32_t market_id = 0u;
        uint32_t dock_id = 0u;
        for (const Entity& e : w.entities()) {
            if (e.alive && e.owner_slot == player_slot && e.kind == EntityKind::Building && e.is_built) {
                if (e.def_idx == 11u) {
                    has_built_market = true;
                    if (market_id == 0u) market_id = e.id;
                }
                if (e.def_idx == 0u) has_built_tc = true;
                if (e.def_idx == 14u) {
                    has_built_dock = true;
                    if (dock_id == 0u) dock_id = e.id;
                }
            }
        }
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (!ep || !ep->alive) continue;
            if (ep->owner_slot == player_slot && ep->kind == EntityKind::Building && ep->is_built) {
                if (ep->def_idx == 2u) has_farm_animal = true;
                if (ep->def_idx == 0u || ep->def_idx == 3u) has_tc_mill = true;
                if (ep->def_idx == 12u) has_mon_sacred = true;
                if (ep->def_idx == 11u && ep->id != market_id) has_land_trade = true;
                if (ep->def_idx == 14u && ep->id != dock_id) has_sea_trade = true;
            } else if (is_ally_or_self(w, player_slot, ep->owner_slot) && ep->owner_slot != player_slot &&
                       ep->kind == EntityKind::Building && ep->is_built) {
                if (ep->def_idx == 11u) has_land_trade = true;
                if (ep->def_idx == 14u) has_sea_trade = true;
            } else if (ep->kind == EntityKind::Sheep || ep->kind == EntityKind::Boar) {
                has_farm_animal = true;
            } else if (ep->kind == EntityKind::Deer || ep->kind == EntityKind::DeerCarcass) {
                has_farm_animal = true;
                has_deer = true;
            } else if (ep->kind == EntityKind::Relic && ep->garrisoned_in_id == 0u) {
                has_ground_relic = true;
            } else if (ep->kind == EntityKind::SacredSite) {
                has_mon_sacred = true;
            } else if (ep->kind == EntityKind::TradePost) {
                has_land_trade = true;
                has_sea_trade = true;
            }
        }
        bool has_land_res = false;
        bool has_fish = false;
        bool has_land_tile = false;
        for (uint16_t ty = 0u; ty < w.map_h(); ++ty) {
            for (uint16_t tx = 0u; tx < w.map_w(); ++tx) {
                if (!has_land_tile && w.nav_grid().is_passable(tx, ty, NavLayer::Land, ctx.ally_mask)) {
                    has_land_tile = true;
                }
                if (w.fog_state(player_slot, tx, ty) == 0u) continue;
                const TileResourceType tr = w.tile(tx, ty).resource_type;
                if (tr == TileResourceType::Tree || tr == TileResourceType::BerryBush ||
                    tr == TileResourceType::GoldMine || tr == TileResourceType::StoneMine) {
                    has_land_res = true;
                } else if (tr == TileResourceType::FishShore || tr == TileResourceType::FishDeep) {
                    has_fish = true;
                }
            }
        }
        const bool pro_scouts = has_tech(w, player_slot, 16u);
        populate_unit_modes(w, player_slot, ctx,
                            [&](const Entity& e) {
                                if (e.kind != EntityKind::Unit) return false;
                                if (e.def_idx == 0u) return has_land_res || has_farm_animal;
                                if (e.def_idx == 1u) {
                                    return pro_scouts && (has_deer || (e.carrying_carcass && (has_tc_mill || has_land_tile)));
                                }
                                if (e.def_idx == 9u) {
                                    return has_ground_relic || (e.carrying_relic_id != 0u && (has_mon_sacred || has_land_tile));
                                }
                                if (e.def_idx == 16u) return (has_built_market || has_built_tc) && has_land_trade;
                                if (e.def_idx == 17u) return has_fish;
                                if (e.def_idx == 18u) return has_built_dock && has_sea_trade;
                                return false;
                            },
                            out);
        return out.select_mode_mask != 0u;
    }

    case AOA_VERB_BUILD_STRUCTURE:
    case AOA_VERB_BUILD_WALL: {
        const uint8_t bslot = s1.catalog_slot;
        if (bslot >= AOA_MAX_BUILD_SLOTS || (m1.build_slot_mask & (1u << bslot)) == 0u) {
            return false;
        }
        if (s1.verb == AOA_VERB_BUILD_WALL && !is_wall_build_verb_slot(bslot)) {
            return false;
        }
        if (s1.verb == AOA_VERB_BUILD_STRUCTURE && is_wall_build_verb_slot(bslot)) {
            return false;
        }
        const BuildingDef* bdef = rs.find_building(bslot);
        if (!bdef) return false;
        const bool is_field_siege = (bdef->spawns_unit_slot != 255u);
        const bool is_gate = (bdef->attr_flags & ATTR_GATE) != 0u;
        const bool allow_replace = is_gate || (bslot == 28u);

        // Coarse placement mask
        FogBldgMask fog_mask;
        fog_mask.init(w, player_slot);
        bool any_coarse = false;
        for (uint16_t cy = 0u; cy < ctx.map_hc; ++cy) {
            for (uint16_t cx = 0u; cx < ctx.map_wc; ++cx) {
                bool cell_ok = false;
                for (uint16_t fy = 0u; fy < 4u && !cell_ok; ++fy) {
                    const uint16_t ty = static_cast<uint16_t>(cy * 4u + fy);
                    for (uint16_t fx = 0u; fx < 4u; ++fx) {
                        const uint16_t tx = static_cast<uint16_t>(cx * 4u + fx);
                        if (w.fog_state(player_slot, tx, ty) == 0u) continue;
                        const bool gns = is_gate ? decide_gate_orientation(w, player_slot, tx, ty) : false;
                        if (can_place_building_impl(w, player_slot, bslot, tx, ty, gns, allow_replace, &fog_mask)) {
                            cell_ok = true;
                            break;
                        }
                    }
                }
                if (cell_ok) {
                    set_bit(out.coarse_xy_mask, static_cast<size_t>(cy) * AOA_SPATIAL_GRID_DIM + cx);
                    any_coarse = true;
                }
            }
        }
        if (!any_coarse) return false;

        // Builder selection modes (NO TYPE_IN_AREA because coarse_xy is build site!)
        out.select_mode_mask |= (1u << AOA_SEL_NONE);
        bool any_single_b = false;
        bool any_cg_b = false;
        bool any_idle_vil = false;
        bool any_idle_fs = false;

        auto is_builder = [&](const Entity& e) -> bool {
            if (!e.alive || e.owner_slot != player_slot || e.kind != EntityKind::Unit || e.garrisoned_in_id != 0u) {
                return false;
            }
            if (is_field_siege) {
                const UnitDef* ud = rs.find_unit(e.def_idx);
                return ud && (ud->attr_flags & ATTR_FIELD_BUILD_SIEGE) != 0u;
            }
            return e.def_idx == 0u && e.layer == NavLayer::Land;
        };

        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (ep && is_builder(*ep)) {
                set_bit(out.entity_slot_mask, s);
                any_single_b = true;
            }
        }
        for (uint8_t cg = 0u; cg < AOA_NUM_CONTROL_GROUPS; ++cg) {
            for (uint32_t eid : ps.control_groups[cg]) {
                const Entity* ep = w.find_entity(eid);
                if (ep && is_builder(*ep)) {
                    out.control_group_mask = static_cast<uint16_t>(out.control_group_mask | (1u << cg));
                    any_cg_b = true;
                    break;
                }
            }
        }
        for (const Entity& e : w.entities()) {
            if (!is_builder(e)) continue;
            if (!is_field_siege && is_idle_villager(e)) any_idle_vil = true;
            if (is_field_siege && is_idle_military_unit(e)) any_idle_fs = true;
        }

        if (any_single_b) out.select_mode_mask |= (1u << AOA_SEL_SINGLE_ENTITY);
        if (any_cg_b) out.select_mode_mask |= (1u << AOA_SEL_CONTROL_GROUP);
        if (any_idle_vil) out.select_mode_mask |= (1u << AOA_SEL_IDLE_VILLAGER);
        if (any_idle_fs) out.select_mode_mask |= (1u << AOA_SEL_ALL_IDLE_MILITARY);
        return true;
    }

    case AOA_VERB_TRAIN_UNIT_X1:
    case AOA_VERB_TRAIN_UNIT_X5: {
        const uint8_t uslot = s1.catalog_slot;
        if (uslot >= AOA_MAX_TRAIN_SLOTS || (m1.train_slot_mask & (1u << uslot)) == 0u) {
            return false;
        }
        const UnitDef* udef = rs.find_unit(uslot);
        if (!udef) return false;
        bool any = false;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (ep && ep->alive && ep->owner_slot == player_slot &&
                ep->kind == EntityKind::Building && ep->is_built &&
                ep->def_idx == udef->trained_at_build_slot) {
                set_bit(out.entity_slot_mask, s);
                any = true;
            }
        }
        if (any) out.select_mode_mask = (1u << AOA_SEL_SINGLE_ENTITY);
        return any;
    }

    case AOA_VERB_RESEARCH_TECH: {
        const uint8_t tslot = s1.catalog_slot;
        if (tslot >= AOA_MAX_TECH_SLOTS || (m1.tech_slot_mask & (1ULL << tslot)) == 0ULL) {
            return false;
        }
        const TechDef* tdef = rs.find_tech(tslot);
        if (!tdef) return false;
        FogBldgMask fog_mask;
        if (tdef->effect_type == TechEffectType::AgeUpLandmark) {
            fog_mask.init(w, player_slot);
        }
        bool any = false;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (ep && ep->alive && ep->owner_slot == player_slot &&
                ep->kind == EntityKind::Building && ep->is_built &&
                ep->def_idx == tdef->researched_at_build_slot) {
                if (tdef->effect_type == TechEffectType::AgeUpLandmark &&
                    !has_landmark_site_near(w, player_slot, *ep, tdef->target_landmark_build_slot, &fog_mask)) {
                    continue;
                }
                set_bit(out.entity_slot_mask, s);
                any = true;
            }
        }
        if (any) out.select_mode_mask = (1u << AOA_SEL_SINGLE_ENTITY);
        return any;
    }

    case AOA_VERB_SET_RALLY_POINT: {
        bool any = false;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (ep && ep->alive && ep->owner_slot == player_slot &&
                ep->kind == EntityKind::Building && ep->is_built) {
                const BuildingDef* bdef = rs.find_building(ep->def_idx);
                if (bdef && is_production_or_garrison_bldg(*bdef)) {
                    set_bit(out.entity_slot_mask, s);
                    any = true;
                }
            }
        }
        if (any) out.select_mode_mask = (1u << AOA_SEL_SINGLE_ENTITY);
        return any;
    }

    case AOA_VERB_GARRISON_OR_BOARD: {
        uint32_t cont_cnt = 0u;
        uint32_t only_cont_id = 0u;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (!ep || !ep->alive || !is_ally_or_self(w, player_slot, ep->owner_slot)) continue;
            uint8_t cap = 0u;
            if (ep->kind == EntityKind::Building && ep->is_built) {
                if (const BuildingDef* bd = rs.find_building(ep->def_idx)) cap = bd->garrison_cap;
            } else if (ep->kind == EntityKind::Unit) {
                if (const UnitDef* ud = rs.find_unit(ep->def_idx)) cap = ud->garrison_cap;
            }
            if (cap > 0u && ep->garrison_ids.size() < cap) {
                ++cont_cnt;
                only_cont_id = ep->id;
            }
        }
        if (cont_cnt == 0u) return false;

        populate_unit_modes(w, player_slot, ctx,
                            [](const Entity& e) { return e.kind == EntityKind::Unit && e.layer == NavLayer::Land; },
                            out);

        // If SINGLE_ENTITY is set, filter out any slot whose only container is itself!
        if (cont_cnt == 1u) {
            const int16_t self_slot = ctx.slot_map.find(only_cont_id);
            if (self_slot >= 0) {
                out.entity_slot_mask[static_cast<size_t>(self_slot) >> 3] =
                    static_cast<uint8_t>(out.entity_slot_mask[static_cast<size_t>(self_slot) >> 3] &
                                         ~(1u << (static_cast<size_t>(self_slot) & 7u)));
                if (!any_bit_set(out.entity_slot_mask, sizeof(out.entity_slot_mask))) {
                    out.select_mode_mask &= static_cast<uint8_t>(~(1u << AOA_SEL_SINGLE_ENTITY));
                }
            }
        }
        return out.select_mode_mask != 0u;
    }

    case AOA_VERB_UNGARRISON_OR_UNLOAD: {
        bool has_land = false;
        bool has_beach = false;
        for (uint16_t ty = 0u; ty < w.map_h(); ++ty) {
            for (uint16_t tx = 0u; tx < w.map_w(); ++tx) {
                if (w.nav_grid().is_passable(tx, ty, NavLayer::Land, ctx.ally_mask)) {
                    has_land = true;
                    has_beach = true;
                    break;
                }
            }
            if (has_land) break;
        }
        bool any = false;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (!ep || !ep->alive || ep->owner_slot != player_slot || ep->garrison_ids.empty()) continue;
            if (ep->kind == EntityKind::Building && ep->def_idx == 12u) continue; // Exclude Monastery
            if (ep->kind == EntityKind::Unit && ep->def_idx == 19u) {
                if (!has_beach) continue;
            } else if (!has_land) {
                continue;
            }
            set_bit(out.entity_slot_mask, s);
            any = true;
        }
        if (any) out.select_mode_mask = (1u << AOA_SEL_SINGLE_ENTITY);
        return any;
    }

    case AOA_VERB_CLIMB_WALL:
        populate_unit_modes(w, player_slot, ctx,
                            [&](const Entity& e) {
                                if (e.kind != EntityKind::Unit) return false;
                                const UnitDef* ud = rs.find_unit(e.def_idx);
                                return ud && (ud->attr_flags & ATTR_WALL_BOARDABLE) != 0u;
                            },
                            out);
        return out.select_mode_mask != 0u;

    case AOA_VERB_DOCK_SIEGE_TOWER: {
        bool any = false;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (ep && ep->alive && ep->owner_slot == player_slot &&
                ep->kind == EntityKind::Unit && ep->def_idx == 11u) {
                set_bit(out.entity_slot_mask, s);
                any = true;
            }
        }
        if (any) out.select_mode_mask = (1u << AOA_SEL_SINGLE_ENTITY);
        return any;
    }

    case AOA_VERB_REPAIR:
        populate_unit_modes(w, player_slot, ctx,
                            [](const Entity& e) { return e.kind == EntityKind::Unit && e.def_idx == 0u; },
                            out);
        return out.select_mode_mask != 0u;

    case AOA_VERB_ASSIGN_CONTROL_GROUP:
        populate_unit_modes(w, player_slot, ctx,
                            [](const Entity& e) {
                                return e.kind == EntityKind::Unit || e.kind == EntityKind::Building;
                            },
                            out);
        return out.select_mode_mask != 0u;

    case AOA_VERB_MARKET_EXCHANGE: {
        if (s1.catalog_slot >= AOA_MARKET_OPS || (m1.market_op_mask & (1u << s1.catalog_slot)) == 0u) {
            return false;
        }
        bool any = false;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (ep && ep->alive && ep->owner_slot == player_slot &&
                ep->kind == EntityKind::Building && ep->is_built && ep->def_idx == 11u) {
                set_bit(out.entity_slot_mask, s);
                any = true;
            }
        }
        if (any) out.select_mode_mask = (1u << AOA_SEL_SINGLE_ENTITY);
        return any;
    }

    case AOA_VERB_CONVERT_WOLOLO: {
        bool any = false;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (ep && ep->alive && ep->owner_slot == player_slot &&
                ep->kind == EntityKind::Unit && ep->def_idx == 9u &&
                ep->carrying_relic_id != 0u && ep->wololo_cooldown_ticks == 0u &&
                ep->wololo_channel_ticks == 0u) {
                set_bit(out.entity_slot_mask, s);
                any = true;
            }
        }
        if (any) out.select_mode_mask = (1u << AOA_SEL_SINGLE_ENTITY);
        return any;
    }

    case AOA_VERB_PACK_OR_UNPACK_SIEGE: {
        bool any = false;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (ep && ep->alive && ep->owner_slot == player_slot && ep->kind == EntityKind::Unit) {
                const UnitDef* ud = rs.find_unit(ep->def_idx);
                if (ud && (ud->attr_flags & ATTR_PACK_UNPACK) != 0u) {
                    set_bit(out.entity_slot_mask, s);
                    any = true;
                }
            }
        }
        if (any) out.select_mode_mask = (1u << AOA_SEL_SINGLE_ENTITY);
        return any;
    }

    case AOA_VERB_USE_UNIT_ABILITY:
        populate_unit_modes(w, player_slot, ctx,
                            [](const Entity& e) { return e.kind == EntityKind::Unit && e.def_idx == 9u; },
                            out);
        return out.select_mode_mask != 0u;

    default:
        return false;
    }
}

bool validate_s2_against_m2(const AoaMaskStage2& m2, const AoaStage2Choice& s2) noexcept {
    if (s2.select_mode > AOA_SEL_ALL_IDLE_MILITARY) return false;
    if ((m2.select_mode_mask & (1u << s2.select_mode)) == 0u) return false;

    switch (s2.select_mode) {
    case AOA_SEL_SINGLE_ENTITY:
        if (s2.src_entity_slot >= AOA_MAX_ENTITIES || !test_bit(m2.entity_slot_mask, s2.src_entity_slot)) {
            return false;
        }
        break;
    case AOA_SEL_TYPE_IN_AREA:
        if (s2.entity_class >= AOA_NUM_ENTITY_CLASSES || !test_bit(m2.entity_class_mask, s2.entity_class)) {
            return false;
        }
        if (s2.area_radius_idx >= AOA_NUM_AREA_RADII || (m2.area_radius_mask & (1u << s2.area_radius_idx)) == 0u) {
            return false;
        }
        if (s2.coarse_xy >= AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM ||
            !test_bit(m2.coarse_xy_mask, s2.coarse_xy)) {
            return false;
        }
        break;
    case AOA_SEL_CONTROL_GROUP:
        if (s2.control_group_idx >= AOA_NUM_CONTROL_GROUPS ||
            (m2.control_group_mask & (1u << s2.control_group_idx)) == 0u) {
            return false;
        }
        break;
    case AOA_SEL_NONE:
    case AOA_SEL_IDLE_VILLAGER:
    case AOA_SEL_ALL_IDLE_MILITARY:
        break;
    }
    return true;
}

bool compute_stage3_impl(const World& w,
                         uint8_t player_slot,
                         const MaskContext& ctx,
                         const AoaMaskStage1& m1,
                         const AoaMaskStage2& m2,
                         const AoaStage1Choice& s1,
                         const AoaStage2Choice& s2,
                         AoaMaskStage3& out) {
    std::memset(&out, 0, sizeof(out));
    if (s1.verb >= AOA_NUM_VERBS || (m1.verb_mask & (1u << s1.verb)) == 0u) {
        return false;
    }
    if (!validate_s2_against_m2(m2, s2)) {
        return false;
    }

    const Ruleset& rs = w.ruleset();
    std::vector<const Entity*> sel;
    resolve_s2_entities(w, player_slot, ctx, s2, sel);

    switch (s1.verb) {
    case AOA_VERB_NO_OP:
    case AOA_VERB_TRAIN_UNIT_X1:
    case AOA_VERB_TRAIN_UNIT_X5:
    case AOA_VERB_RESEARCH_TECH:
    case AOA_VERB_STOP_OR_HOLD:
    case AOA_VERB_MARKET_EXCHANGE:
    case AOA_VERB_CONVERT_WOLOLO:
    case AOA_VERB_PACK_OR_UNPACK_SIEGE:
        return true;

    case AOA_VERB_MOVE:
    case AOA_VERB_ATTACK_MOVE: {
        bool allow_land = false;
        bool allow_water = false;
        bool allow_wall_top = false;

        if (!sel.empty()) {
            for (const Entity* ep : sel) {
                if (ep->kind != EntityKind::Unit) continue;
                const UnitDef* ud = rs.find_unit(ep->def_idx);
                if (ud && (ud->attr_flags & ATTR_NAVAL) != 0u) {
                    allow_water = true;
                } else {
                    allow_land = true;
                    if (ud && (ud->attr_flags & ATTR_WALL_BOARDABLE) != 0u) {
                        allow_wall_top = true;
                    }
                }
            }
        } else if (s2.select_mode == AOA_SEL_TYPE_IN_AREA) {
            if (s2.entity_class == 13u || s2.entity_class == 14u || s2.entity_class == 15u) {
                allow_water = true;
            } else {
                allow_land = true;
            }
        } else {
            allow_land = true;
        }

        bool any_c = false;
        for (uint16_t cy = 0u; cy < ctx.map_hc; ++cy) {
            for (uint16_t cx = 0u; cx < ctx.map_wc; ++cx) {
                if (cell_has_passable_flags(w, cx, cy, ctx.ally_mask, allow_land, allow_water, allow_wall_top)) {
                    set_bit(out.target_coarse_xy_mask, static_cast<size_t>(cy) * AOA_SPATIAL_GRID_DIM + cx);
                    any_c = true;
                }
            }
        }
        if (any_c) out.fine_4x4_mask = 0xFFFFu;
        return any_c;
    }

    case AOA_VERB_ATTACK_TARGET: {
        bool can_hit_deepwater = false;
        if (!sel.empty()) {
            for (const Entity* ep : sel) {
                if (ep->kind != EntityKind::Unit) continue;
                const UnitDef* ud = rs.find_unit(ep->def_idx);
                if (ud && (ud->is_ranged || (ud->attr_flags & ATTR_NAVAL) != 0u)) {
                    can_hit_deepwater = true;
                    break;
                }
            }
        } else {
            can_hit_deepwater = true;
        }

        bool any_t = false;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (!ep || !ep->alive || !is_enemy(w, player_slot, ep->owner_slot)) continue;
            if (!can_hit_deepwater && is_deepwater_naval_unit(w, *ep)) continue;
            set_bit(out.target_entity_slot_mask, s);
            any_t = true;
        }
        return any_t;
    }

    case AOA_VERB_GATHER_OR_INTERACT: {
        bool has_vil = false;
        bool has_scout = false;
        bool has_scout_carcass = false;
        bool has_monk = false;
        bool has_monk_relic = false;
        bool has_trader = false;
        bool has_fish = false;
        bool has_tship = false;

        if (!sel.empty()) {
            for (const Entity* ep : sel) {
                if (ep->kind != EntityKind::Unit) continue;
                if (ep->def_idx == 0u) has_vil = true;
                else if (ep->def_idx == 1u) {
                    has_scout = true;
                    if (ep->carrying_carcass) has_scout_carcass = true;
                } else if (ep->def_idx == 9u) {
                    has_monk = true;
                    if (ep->carrying_relic_id != 0u) has_monk_relic = true;
                } else if (ep->def_idx == 16u) has_trader = true;
                else if (ep->def_idx == 17u) has_fish = true;
                else if (ep->def_idx == 18u) has_tship = true;
            }
        } else if (s2.select_mode == AOA_SEL_TYPE_IN_AREA) {
            if (s2.entity_class == 0u) has_vil = true;
            else if (s2.entity_class == 1u) has_scout = true;
            else if (s2.entity_class == 9u) has_monk = true;
            else if (s2.entity_class == 12u) has_trader = true;
            else if (s2.entity_class == 13u) { has_fish = true; has_tship = true; }
        }

        uint32_t home_market_id = 0u;
        uint32_t home_dock_id = 0u;
        if (has_trader || has_tship) {
            for (const Entity& e : w.entities()) {
                if (e.alive && e.owner_slot == player_slot && e.kind == EntityKind::Building && e.is_built) {
                    if (e.def_idx == 11u && home_market_id == 0u) home_market_id = e.id;
                    if (e.def_idx == 14u && home_dock_id == 0u) home_dock_id = e.id;
                }
            }
        }

        bool any_ent = false;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (!ep || !ep->alive) continue;
            bool ok = false;
            if (has_vil) {
                if ((ep->kind == EntityKind::Building && ep->owner_slot == player_slot && ep->def_idx == 2u && ep->is_built) ||
                    ep->kind == EntityKind::Sheep || ep->kind == EntityKind::Deer ||
                    ep->kind == EntityKind::DeerCarcass || ep->kind == EntityKind::Boar) {
                    ok = true;
                }
            }
            if (has_scout) {
                if (has_scout_carcass && ep->kind == EntityKind::Building && ep->owner_slot == player_slot &&
                    ep->is_built && (ep->def_idx == 0u || ep->def_idx == 3u)) {
                    ok = true;
                }
                if (ep->kind == EntityKind::Deer || ep->kind == EntityKind::DeerCarcass) {
                    ok = true;
                }
            }
            if (has_monk) {
                if (ep->kind == EntityKind::Relic && ep->garrisoned_in_id == 0u) ok = true;
                if (has_monk_relic &&
                    ((ep->kind == EntityKind::Building && ep->owner_slot == player_slot && ep->def_idx == 12u && ep->is_built) ||
                     ep->kind == EntityKind::SacredSite)) {
                    ok = true;
                }
            }
            if (has_trader) {
                if (ep->kind == EntityKind::TradePost ||
                    (ep->kind == EntityKind::Building && ep->is_built && ep->def_idx == 11u &&
                     is_ally_or_self(w, player_slot, ep->owner_slot) &&
                     (ep->owner_slot != player_slot || ep->id != home_market_id))) {
                    ok = true;
                }
            }
            if (has_tship) {
                if (ep->kind == EntityKind::TradePost ||
                    (ep->kind == EntityKind::Building && ep->is_built && ep->def_idx == 14u &&
                     is_ally_or_self(w, player_slot, ep->owner_slot) &&
                     (ep->owner_slot != player_slot || ep->id != home_dock_id))) {
                    ok = true;
                }
            }
            if (ok) {
                set_bit(out.target_entity_slot_mask, s);
                any_ent = true;
            }
        }

        bool any_c = false;
        if (has_vil || has_fish || has_scout_carcass || has_monk_relic) {
            for (uint16_t cy = 0u; cy < ctx.map_hc; ++cy) {
                for (uint16_t cx = 0u; cx < ctx.map_wc; ++cx) {
                    bool cell_ok = false;
                    for (uint16_t fy = 0u; fy < 4u && !cell_ok; ++fy) {
                        const uint16_t ty = static_cast<uint16_t>(cy * 4u + fy);
                        for (uint16_t fx = 0u; fx < 4u; ++fx) {
                            const uint16_t tx = static_cast<uint16_t>(cx * 4u + fx);
                            if ((has_scout_carcass || has_monk_relic) &&
                                w.nav_grid().is_passable(tx, ty, NavLayer::Land, ctx.ally_mask)) {
                                cell_ok = true;
                                break;
                            }
                            if (w.fog_state(player_slot, tx, ty) == 0u) continue;
                            const TileResourceType tr = w.tile(tx, ty).resource_type;
                            if (has_vil &&
                                (tr == TileResourceType::Tree || tr == TileResourceType::BerryBush ||
                                 tr == TileResourceType::GoldMine || tr == TileResourceType::StoneMine)) {
                                cell_ok = true;
                                break;
                            }
                            if (has_fish &&
                                (tr == TileResourceType::FishShore || tr == TileResourceType::FishDeep)) {
                                cell_ok = true;
                                break;
                            }
                        }
                    }
                    if (cell_ok) {
                        set_bit(out.target_coarse_xy_mask, static_cast<size_t>(cy) * AOA_SPATIAL_GRID_DIM + cx);
                        any_c = true;
                    }
                }
            }
        }
        if (any_c) {
            out.fine_4x4_mask = 0xFFFFu;
        } else if (!any_ent && s2.select_mode == AOA_SEL_TYPE_IN_AREA) {
            // Fallback for empty factorized TYPE_IN_AREA combination
            const bool water_cls = (s2.entity_class == 13u || s2.entity_class == 14u || s2.entity_class == 15u);
            for (uint16_t cy = 0u; cy < ctx.map_hc; ++cy) {
                for (uint16_t cx = 0u; cx < ctx.map_wc; ++cx) {
                    if (cell_has_passable_flags(w, cx, cy, ctx.ally_mask, !water_cls, water_cls, false)) {
                        set_bit(out.target_coarse_xy_mask, static_cast<size_t>(cy) * AOA_SPATIAL_GRID_DIM + cx);
                        any_c = true;
                    }
                }
            }
            if (any_c) out.fine_4x4_mask = 0xFFFFu;
        }
        return any_ent || any_c;
    }

    case AOA_VERB_BUILD_STRUCTURE:
    case AOA_VERB_BUILD_WALL: {
        const uint8_t bslot = s1.catalog_slot;
        const BuildingDef* bdef = rs.find_building(bslot);
        if (!bdef) return false;
        if (s2.coarse_xy >= AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM ||
            !test_bit(m2.coarse_xy_mask, s2.coarse_xy)) {
            return false;
        }
        const uint16_t cx = static_cast<uint16_t>(s2.coarse_xy % AOA_SPATIAL_GRID_DIM);
        const uint16_t cy = static_cast<uint16_t>(s2.coarse_xy / AOA_SPATIAL_GRID_DIM);
        if (cx >= ctx.map_wc || cy >= ctx.map_hc) return false;

        const bool is_gate = (bdef->attr_flags & ATTR_GATE) != 0u;
        const bool allow_replace = is_gate || (bslot == 28u);
        FogBldgMask fog_mask;
        fog_mask.init(w, player_slot);

        for (uint16_t fy = 0u; fy < 4u; ++fy) {
            const uint16_t ty = static_cast<uint16_t>(cy * 4u + fy);
            for (uint16_t fx = 0u; fx < 4u; ++fx) {
                const uint16_t tx = static_cast<uint16_t>(cx * 4u + fx);
                if (w.fog_state(player_slot, tx, ty) == 0u) continue;
                const bool gns = is_gate ? decide_gate_orientation(w, player_slot, tx, ty) : false;
                if (can_place_building_impl(w, player_slot, bslot, tx, ty, gns, allow_replace, &fog_mask)) {
                    const uint8_t fidx = static_cast<uint8_t>(fy * 4u + fx);
                    out.fine_4x4_mask = static_cast<uint16_t>(out.fine_4x4_mask | (1u << fidx));
                    if (s1.verb == AOA_VERB_BUILD_WALL) {
                        for (uint8_t dir = 0u; dir < AOA_WALL_DIRS; ++dir) {
                            const uint8_t plen = contiguous_wall_prefix_len(w, player_slot, bslot, tx, ty, dir, &fog_mask);
                            if (plen > 0u) {
                                out.wall_dir_mask = static_cast<uint8_t>(out.wall_dir_mask | (1u << dir));
                                for (uint8_t l = 0u; l < plen; ++l) {
                                    out.wall_len_mask[dir] = static_cast<uint16_t>(out.wall_len_mask[dir] | (1u << l));
                                }
                            }
                        }
                    }
                }
            }
        }
        return out.fine_4x4_mask != 0u;
    }

    case AOA_VERB_SET_RALLY_POINT: {
        bool any_c = false;
        for (uint16_t cy = 0u; cy < ctx.map_hc; ++cy) {
            for (uint16_t cx = 0u; cx < ctx.map_wc; ++cx) {
                set_bit(out.target_coarse_xy_mask, static_cast<size_t>(cy) * AOA_SPATIAL_GRID_DIM + cx);
                any_c = true;
            }
        }
        if (any_c) out.fine_4x4_mask = 0xFFFFu;
        return any_c;
    }

    case AOA_VERB_GARRISON_OR_BOARD: {
        bool any = false;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            if (s2.select_mode == AOA_SEL_SINGLE_ENTITY && s == s2.src_entity_slot) {
                continue; // Cannot garrison into itself
            }
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (!ep || !ep->alive || !is_ally_or_self(w, player_slot, ep->owner_slot)) continue;
            uint8_t cap = 0u;
            if (ep->kind == EntityKind::Building && ep->is_built) {
                if (const BuildingDef* bd = rs.find_building(ep->def_idx)) cap = bd->garrison_cap;
            } else if (ep->kind == EntityKind::Unit) {
                if (const UnitDef* ud = rs.find_unit(ep->def_idx)) cap = ud->garrison_cap;
            }
            if (cap > 0u && ep->garrison_ids.size() < cap) {
                set_bit(out.target_entity_slot_mask, s);
                any = true;
            }
        }
        return any;
    }

    case AOA_VERB_UNGARRISON_OR_UNLOAD: {
        const bool is_transport = (!sel.empty() && sel[0]->kind == EntityKind::Unit && sel[0]->def_idx == 19u);
        bool any_c = false;
        for (uint16_t cy = 0u; cy < ctx.map_hc; ++cy) {
            for (uint16_t cx = 0u; cx < ctx.map_wc; ++cx) {
                const bool ok = is_transport
                                    ? cell_can_beach_unload(w, cx, cy, ctx.ally_mask)
                                    : cell_has_passable_flags(w, cx, cy, ctx.ally_mask, true, false, false);
                if (ok) {
                    set_bit(out.target_coarse_xy_mask, static_cast<size_t>(cy) * AOA_SPATIAL_GRID_DIM + cx);
                    any_c = true;
                }
            }
        }
        if (any_c) out.fine_4x4_mask = 0xFFFFu;
        return any_c;
    }

    case AOA_VERB_CLIMB_WALL: {
        bool any_on_land = false;
        bool any_on_wall = false;
        for (const Entity* ep : sel) {
            if (ep->layer == NavLayer::WallTop) any_on_wall = true;
            else any_on_land = true;
        }
        if (sel.empty()) {
            any_on_land = true;
        }

        bool any_ent = false;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (!ep || !ep->alive) continue;
            bool ok = false;
            if (ep->kind == EntityKind::Building && ep->is_built) {
                if (ep->def_idx == 29u || (ep->def_idx == 27u && is_ally_or_self(w, player_slot, ep->owner_slot))) {
                    ok = true;
                }
            } else if (ep->kind == EntityKind::Unit && ep->def_idx == 11u && ep->docked &&
                       is_ally_or_self(w, player_slot, ep->owner_slot)) {
                ok = true;
            }
            if (ok) {
                set_bit(out.target_entity_slot_mask, s);
                any_ent = true;
            }
        }

        bool any_c = false;
        for (uint16_t cy = 0u; cy < ctx.map_hc; ++cy) {
            for (uint16_t cx = 0u; cx < ctx.map_wc; ++cx) {
                bool ok = false;
                if (any_on_land && cell_has_explored_wall_top(w, player_slot, cx, cy)) ok = true;
                if (!ok && any_on_wall && cell_has_passable_flags(w, cx, cy, ctx.ally_mask, true, false, false)) ok = true;
                if (ok) {
                    set_bit(out.target_coarse_xy_mask, static_cast<size_t>(cy) * AOA_SPATIAL_GRID_DIM + cx);
                    any_c = true;
                }
            }
        }
        if (!any_ent && !any_c && s2.select_mode == AOA_SEL_TYPE_IN_AREA) {
            // Fallback for empty factorized TYPE_IN_AREA
            for (uint16_t cy = 0u; cy < ctx.map_hc; ++cy) {
                for (uint16_t cx = 0u; cx < ctx.map_wc; ++cx) {
                    if (cell_has_passable_flags(w, cx, cy, ctx.ally_mask, true, false, false)) {
                        set_bit(out.target_coarse_xy_mask, static_cast<size_t>(cy) * AOA_SPATIAL_GRID_DIM + cx);
                        any_c = true;
                    }
                }
            }
        }
        if (any_c) out.fine_4x4_mask = 0xFFFFu;
        return any_ent || any_c;
    }

    case AOA_VERB_DOCK_SIEGE_TOWER: {
        bool any_c = false;
        for (uint16_t cy = 0u; cy < ctx.map_hc; ++cy) {
            for (uint16_t cx = 0u; cx < ctx.map_wc; ++cx) {
                if (cell_has_explored_wall_top(w, player_slot, cx, cy)) {
                    set_bit(out.target_coarse_xy_mask, static_cast<size_t>(cy) * AOA_SPATIAL_GRID_DIM + cx);
                    any_c = true;
                }
            }
        }
        if (any_c) out.fine_4x4_mask = 0xFFFFu;
        return any_c;
    }

    case AOA_VERB_TOGGLE_GATE: {
        bool any = false;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (ep && ep->alive && ep->owner_slot == player_slot &&
                ep->kind == EntityKind::Building && ep->is_built &&
                (ep->def_idx == 25u || ep->def_idx == 27u)) {
                set_bit(out.target_entity_slot_mask, s);
                any = true;
            }
        }
        return any;
    }

    case AOA_VERB_REPAIR: {
        bool any_ent = false;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (ep && ep->alive && ep->kind == EntityKind::Building &&
                is_ally_or_self(w, player_slot, ep->owner_slot) && ep->hp < ep->max_hp) {
                set_bit(out.target_entity_slot_mask, s);
                any_ent = true;
            }
        }

        bool any_c = false;
        for (const Entity& e : w.entities()) {
            if (!e.alive || e.kind != EntityKind::Building ||
                !is_ally_or_self(w, player_slot, e.owner_slot) || e.hp >= e.max_hp) {
                continue;
            }
            if (e.def_idx != 24u && e.def_idx != 26u) continue;
            const uint16_t cx = static_cast<uint16_t>(e.tile_x / 4u);
            const uint16_t cy = static_cast<uint16_t>(e.tile_y / 4u);
            if (cx < ctx.map_wc && cy < ctx.map_hc) {
                set_bit(out.target_coarse_xy_mask, static_cast<size_t>(cy) * AOA_SPATIAL_GRID_DIM + cx);
                any_c = true;
            }
        }
        if (any_c) out.fine_4x4_mask = 0xFFFFu;
        return any_ent || any_c;
    }

    case AOA_VERB_ASSIGN_CONTROL_GROUP:
        out.control_group_dst_mask = 0x3FFu;
        return true;

    case AOA_VERB_SET_FORMATION:
        out.formation_mask = 0x0Fu;
        return true;

    case AOA_VERB_USE_UNIT_ABILITY: {
        bool any_ent = false;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = ctx.slots[s];
            if (eid == 0u) break;
            const Entity* ep = w.find_entity(eid);
            if (ep && ep->alive && ep->kind == EntityKind::Unit &&
                is_ally_or_self(w, player_slot, ep->owner_slot) && ep->hp < ep->max_hp) {
                set_bit(out.target_entity_slot_mask, s);
                any_ent = true;
            }
        }
        bool any_c = false;
        for (uint16_t cy = 0u; cy < ctx.map_hc; ++cy) {
            for (uint16_t cx = 0u; cx < ctx.map_wc; ++cx) {
                if (cell_has_passable_flags(w, cx, cy, ctx.ally_mask, true, false, false)) {
                    set_bit(out.target_coarse_xy_mask, static_cast<size_t>(cy) * AOA_SPATIAL_GRID_DIM + cx);
                    any_c = true;
                }
            }
        }
        if (any_c) out.fine_4x4_mask = 0xFFFFu;
        return any_ent || any_c;
    }

    default:
        return false;
    }
}

bool can_place_building_impl(const World& w,
                             uint8_t p,
                             uint8_t build_slot,
                             uint16_t tx,
                             uint16_t ty,
                             bool gate_ns,
                             bool allow_replace_wall,
                             const FogBldgMask* fog_mask) noexcept {
    if (p >= w.player_count()) return false;
    const BuildingDef* bdef = w.ruleset().find_building(build_slot);
    if (!bdef) return false;

    const PlayerState& ps = w.player(p);
    if (!ps.alive || ps.age < bdef->min_age) return false;
    if (bdef->req_tech_slot != 255u && !has_tech(w, p, bdef->req_tech_slot)) return false;

    if ((bdef->attr_flags & ATTR_LANDMARK) != 0u) {
        const uint8_t target_age = static_cast<uint8_t>(bdef->min_age + 1u);
        if (ps.age != bdef->min_age) return false;
        if ((ps.age_up_claimed_mask & (1u << target_age)) != 0u) return false;
    }

    if ((bdef->attr_flags & ATTR_WONDER) != 0u) {
        if (ps.wonder_entity_id != 0u) {
            const Entity* we = w.find_entity(ps.wonder_entity_id);
            if (we != nullptr && we->alive) {
                return false;
            }
        }
    }

    if (bdef->spawns_unit_slot != 255u) {
        const UnitDef* udef = w.ruleset().find_unit(bdef->spawns_unit_slot);
        if (!udef) return false;
        if (ps.pop + ps.queued_pop + udef->pop_cost > ps.pop_cap) {
            return false;
        }
    }

    uint8_t fw = bdef->footprint_w;
    uint8_t fh = bdef->footprint_h;
    if ((bdef->attr_flags & ATTR_GATE) != 0u) {
        fw = gate_ns ? 1u : 4u;
        fh = gate_ns ? 4u : 1u;
    }

    if (static_cast<uint32_t>(tx) + fw > w.map_w() ||
        static_cast<uint32_t>(ty) + fh > w.map_h()) {
        return false;
    }

    bool has_coast = false;
    bool has_adj_stone_wall = false;

    for (uint8_t dy = 0u; dy < fh; ++dy) {
        for (uint8_t dx = 0u; dx < fw; ++dx) {
            const uint16_t cx = static_cast<uint16_t>(tx + dx);
            const uint16_t cy = static_cast<uint16_t>(ty + dy);
            const uint8_t fs = w.fog_state(p, cx, cy);
            if (fs == 0u) {
                return false;
            }
            const Tile& t = w.tile(cx, cy);

            if (build_slot == 14u) {
                if (t.terrain != TileTerrain::Land && t.terrain != TileTerrain::ShallowWater) {
                    return false;
                }
                if (t.coast_buildable || t.terrain == TileTerrain::ShallowWater) {
                    has_coast = true;
                }
            } else {
                if (t.terrain != TileTerrain::Land && t.terrain != TileTerrain::Ramp) {
                    return false;
                }
            }

            if (t.resource_type != TileResourceType::None) {
                return false;
            }

            if (fs == 2u) {
                if (t.occupant_building_id != 0u) {
                    if (!allow_replace_wall) {
                        return false;
                    }
                    const Entity* occ = w.find_entity(t.occupant_building_id);
                    if (!occ || !occ->alive || !is_ally_or_self(w, p, occ->owner_slot)) {
                        return false;
                    }
                    if ((bdef->attr_flags & ATTR_GATE) != 0u) {
                        if (!is_wall_segment_slot(occ->def_idx)) {
                            return false;
                        }
                    } else if (build_slot == 28u) {
                        if (occ->def_idx != 26u) {
                            return false;
                        }
                        has_adj_stone_wall = true;
                    } else {
                        return false;
                    }
                }
            } else { // fs == 1u
                bool has_friendly_occ = false;
                if (t.occupant_building_id != 0u) {
                    const Entity* occ = w.find_entity(t.occupant_building_id);
                    if (occ && occ->alive && is_ally_or_self(w, p, occ->owner_slot)) {
                        has_friendly_occ = true;
                        if (!allow_replace_wall) {
                            return false;
                        }
                        if ((bdef->attr_flags & ATTR_GATE) != 0u) {
                            if (!is_wall_segment_slot(occ->def_idx)) {
                                return false;
                            }
                        } else if (build_slot == 28u) {
                            if (occ->def_idx != 26u) {
                                return false;
                            }
                            has_adj_stone_wall = true;
                        } else {
                            return false;
                        }
                    }
                }
                if (!has_friendly_occ && is_tile_in_fog_buildings(ps, cx, cy, fog_mask)) {
                    return false;
                }
            }
        }
    }

    if (build_slot == 14u && !has_coast) {
        for (int32_t y = static_cast<int32_t>(ty) - 1; y <= static_cast<int32_t>(ty) + fh && !has_coast; ++y) {
            for (int32_t x = static_cast<int32_t>(tx) - 1; x <= static_cast<int32_t>(tx) + fw; ++x) {
                if (!in_bounds(w, x, y)) continue;
                const uint16_t ux = static_cast<uint16_t>(x);
                const uint16_t uy = static_cast<uint16_t>(y);
                if (w.fog_state(p, ux, uy) == 0u) continue;
                const TileTerrain nt = w.tile(ux, uy).terrain;
                if (nt == TileTerrain::ShallowWater || nt == TileTerrain::DeepWater) {
                    has_coast = true;
                    break;
                }
            }
        }
        if (!has_coast) return false;
    }

    if (build_slot == 28u || build_slot == 29u) {
        for (int32_t y = static_cast<int32_t>(ty) - 1; y <= static_cast<int32_t>(ty) + fh && !has_adj_stone_wall; ++y) {
            for (int32_t x = static_cast<int32_t>(tx) - 1; x <= static_cast<int32_t>(tx) + fw; ++x) {
                if (!in_bounds(w, x, y)) continue;
                const uint16_t ux = static_cast<uint16_t>(x);
                const uint16_t uy = static_cast<uint16_t>(y);
                if (w.fog_state(p, ux, uy) == 0u) continue;
                const Tile& nt = w.tile(ux, uy);
                if (nt.occupant_building_id != 0u) {
                    const Entity* occ = w.find_entity(nt.occupant_building_id);
                    if (occ && occ->alive && is_ally_or_self(w, p, occ->owner_slot) &&
                        is_stone_wall_like_slot(occ->def_idx)) {
                        has_adj_stone_wall = true;
                        break;
                    }
                }
            }
        }
        if (!has_adj_stone_wall) return false;
    }

    return true;
}

} // namespace

bool decide_gate_orientation(const World& w, uint8_t p, uint16_t tx, uint16_t ty) noexcept {
    int32_t vert_score = 0;
    int32_t horiz_score = 0;

    auto is_friendly_wall = [&](int32_t x, int32_t y) -> bool {
        if (!in_bounds(w, x, y)) return false;
        const Tile& t = w.tile(static_cast<uint16_t>(x), static_cast<uint16_t>(y));
        if (t.occupant_building_id == 0u) return false;
        const Entity* e = w.find_entity(t.occupant_building_id);
        return e != nullptr && e->alive && is_ally_or_self(w, p, e->owner_slot) &&
               is_wall_segment_slot(e->def_idx);
    };

    for (int32_t dy = -1; dy <= 4; ++dy) {
        if (is_friendly_wall(static_cast<int32_t>(tx), static_cast<int32_t>(ty) + dy)) {
            ++vert_score;
        }
    }
    for (int32_t dx = -1; dx <= 4; ++dx) {
        if (is_friendly_wall(static_cast<int32_t>(tx) + dx, static_cast<int32_t>(ty))) {
            ++horiz_score;
        }
    }

    if (vert_score > horiz_score) {
        if (static_cast<int32_t>(ty) + 4 <= static_cast<int32_t>(w.map_h())) {
            return true;
        }
    }
    return false;
}

bool can_place_building(const World& w,
                        uint8_t p,
                        uint8_t build_slot,
                        uint16_t tx,
                        uint16_t ty,
                        bool gate_ns,
                        bool allow_replace_wall) noexcept {
    return can_place_building_impl(w, p, build_slot, tx, ty, gate_ns, allow_replace_wall, nullptr);
}

bool find_nearest_passable_tile(const World& w,
                                uint16_t sx,
                                uint16_t sy,
                                NavLayer layer,
                                uint8_t gate_mask,
                                uint16_t& out_x,
                                uint16_t& out_y,
                                uint16_t max_radius) noexcept {
    if (sx < w.map_w() && sy < w.map_h() && w.nav_grid().is_passable(sx, sy, layer, gate_mask)) {
        out_x = sx;
        out_y = sy;
        return true;
    }

    uint64_t best_d2 = UINT64_MAX;
    bool found = false;
    uint16_t best_x = sx;
    uint16_t best_y = sy;

    for (uint16_t r = 1u; r <= max_radius; ++r) {
        const uint64_t r2 = static_cast<uint64_t>(r) * static_cast<uint64_t>(r);
        if (found && r2 > best_d2) {
            break;
        }
        const int32_t y0 = std::max<int32_t>(0, static_cast<int32_t>(sy) - r);
        const int32_t y1 = std::min<int32_t>(static_cast<int32_t>(w.map_h()) - 1, static_cast<int32_t>(sy) + r);
        const int32_t x0 = std::max<int32_t>(0, static_cast<int32_t>(sx) - r);
        const int32_t x1 = std::min<int32_t>(static_cast<int32_t>(w.map_w()) - 1, static_cast<int32_t>(sx) + r);

        for (int32_t y = y0; y <= y1; ++y) {
            for (int32_t x = x0; x <= x1; ++x) {
                const uint16_t ux = static_cast<uint16_t>(x);
                const uint16_t uy = static_cast<uint16_t>(y);
                if (!w.nav_grid().is_passable(ux, uy, layer, gate_mask)) {
                    continue;
                }
                const int64_t dx = static_cast<int64_t>(x) - static_cast<int64_t>(sx);
                const int64_t dy = static_cast<int64_t>(y) - static_cast<int64_t>(sy);
                const uint64_t d2 = static_cast<uint64_t>(dx * dx + dy * dy);
                if (!found || d2 < best_d2 || (d2 == best_d2 && (uy < best_y || (uy == best_y && ux < best_x)))) {
                    found = true;
                    best_d2 = d2;
                    best_x = ux;
                    best_y = uy;
                }
            }
        }
    }

    if (found) {
        out_x = best_x;
        out_y = best_y;
    }
    return found;
}

AoaStatus validate_and_fix_ai_action_with_ctx(const World& w,
                                              const MaskContext& ctx,
                                              const AoaMaskStage1& m1,
                                              const AoaAiAction& act,
                                              AoaAiAction& out_fixed,
                                              const AoaMaskStage2* cached_m2,
                                              bool cached_m2_ok,
                                              const AoaMaskStage3* cached_m3,
                                              bool cached_m3_ok);

const PlayerMaskCache& ensure_s1_cache(const AoaWorld& w, uint8_t p) {
    PlayerMaskCache& c = w.mask_cache[p];
    const uint32_t tick = w.sim->tick();
    if (c.has_s1 && c.step_epoch == w.step_epoch && c.sim_tick == tick) {
        return c;
    }
    c.step_epoch = w.step_epoch;
    c.sim_tick = tick;
    c.has_s1 = false;
    c.has_s2 = false;
    c.has_s3 = false;
    c.ctx.init(*w.sim, p);
    compute_stage1_impl(*w.sim, p, c.ctx, c.m1);
    c.has_s1 = true;
    return c;
}

const PlayerMaskCache& ensure_s2_cache(const AoaWorld& w, uint8_t p, const AoaStage1Choice& s1) {
    ensure_s1_cache(w, p);
    PlayerMaskCache& c = w.mask_cache[p];
    if (c.has_s2 &&
        c.s1_for_m2.verb == s1.verb &&
        c.s1_for_m2.catalog_slot == s1.catalog_slot) {
        return c;
    }
    c.has_s3 = false;
    c.s1_for_m2 = s1;
    c.s2_ok = compute_stage2_impl(*w.sim, p, c.ctx, c.m1, s1, c.m2);
    if (!c.s2_ok) {
        std::memset(&c.m2, 0, sizeof(c.m2));
    }
    c.has_s2 = true;
    return c;
}

const PlayerMaskCache& ensure_s3_cache(const AoaWorld& w,
                                       uint8_t p,
                                       const AoaStage1Choice& s1,
                                       const AoaStage2Choice& s2) {
    ensure_s2_cache(w, p, s1);
    PlayerMaskCache& c = w.mask_cache[p];
    if (c.has_s3 &&
        c.s1_for_m3.verb == s1.verb &&
        c.s1_for_m3.catalog_slot == s1.catalog_slot &&
        c.s2_for_m3.select_mode == s2.select_mode &&
        c.s2_for_m3.entity_class == s2.entity_class &&
        c.s2_for_m3.area_radius_idx == s2.area_radius_idx &&
        c.s2_for_m3.control_group_idx == s2.control_group_idx &&
        c.s2_for_m3.src_entity_slot == s2.src_entity_slot &&
        c.s2_for_m3.coarse_xy == s2.coarse_xy) {
        return c;
    }
    c.s1_for_m3 = s1;
    c.s2_for_m3 = s2;
    c.s3_ok = c.s2_ok && compute_stage3_impl(*w.sim, p, c.ctx, c.m1, c.m2, s1, s2, c.m3);
    if (!c.s3_ok) {
        std::memset(&c.m3, 0, sizeof(c.m3));
    }
    c.has_s3 = true;
    return c;
}

AoaStatus validate_and_fix_ai_action(const World& w,
                                     const AoaAiAction& act,
                                     AoaAiAction& out_fixed) {
    out_fixed = act;
    const uint8_t p = act.player_slot;

    MaskContext ctx;
    ctx.init(w, p);

    AoaMaskStage1 m1{};
    compute_stage1_impl(w, p, ctx, m1);

    return validate_and_fix_ai_action_with_ctx(w, ctx, m1, act, out_fixed, nullptr, false, nullptr, false);
}

AoaStatus validate_and_fix_ai_action_cached(const AoaWorld& w,
                                            const AoaAiAction& act,
                                            AoaAiAction& out_fixed) {
    out_fixed = act;
    const uint8_t p = act.player_slot;
    const PlayerMaskCache& c = ensure_s1_cache(w, p);

    const bool m2_hit = c.has_s2 &&
                        c.s1_for_m2.verb == act.verb &&
                        c.s1_for_m2.catalog_slot == act.catalog_slot;
    const bool m3_hit = m2_hit && c.has_s3 &&
                        c.s1_for_m3.verb == act.verb &&
                        c.s1_for_m3.catalog_slot == act.catalog_slot &&
                        c.s2_for_m3.select_mode == act.select_mode &&
                        c.s2_for_m3.entity_class == act.entity_class &&
                        c.s2_for_m3.area_radius_idx == act.area_radius_idx &&
                        c.s2_for_m3.control_group_idx == act.control_group_idx &&
                        c.s2_for_m3.src_entity_slot == act.src_entity_slot &&
                        c.s2_for_m3.coarse_xy == act.src_coarse_xy;

    return validate_and_fix_ai_action_with_ctx(
        *w.sim, c.ctx, c.m1, act, out_fixed,
        m2_hit ? &c.m2 : nullptr, c.s2_ok,
        m3_hit ? &c.m3 : nullptr, c.s3_ok);
}

AoaStatus validate_and_fix_ai_action_with_ctx(const World& w,
                                              const MaskContext& ctx,
                                              const AoaMaskStage1& m1,
                                              const AoaAiAction& act,
                                              AoaAiAction& out_fixed,
                                              const AoaMaskStage2* cached_m2,
                                              bool cached_m2_ok,
                                              const AoaMaskStage3* cached_m3,
                                              bool cached_m3_ok) {
    const uint8_t p = act.player_slot;

    if (act.verb >= AOA_NUM_VERBS || (m1.verb_mask & (1u << act.verb)) == 0u) {
        return AOA_ERR_ILLEGAL_ACTION;
    }

    switch (act.verb) {
    case AOA_VERB_BUILD_STRUCTURE:
        if (act.catalog_slot >= AOA_MAX_BUILD_SLOTS ||
            is_wall_build_verb_slot(act.catalog_slot) ||
            (m1.build_slot_mask & (1u << act.catalog_slot)) == 0u) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        break;
    case AOA_VERB_BUILD_WALL:
        if (!is_wall_build_verb_slot(act.catalog_slot) ||
            (m1.build_slot_mask & (1u << act.catalog_slot)) == 0u) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        break;
    case AOA_VERB_TRAIN_UNIT_X1:
    case AOA_VERB_TRAIN_UNIT_X5:
        if (act.catalog_slot >= AOA_MAX_TRAIN_SLOTS ||
            (m1.train_slot_mask & (1u << act.catalog_slot)) == 0u) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        break;
    case AOA_VERB_RESEARCH_TECH:
        if (act.catalog_slot >= AOA_MAX_TECH_SLOTS ||
            (m1.tech_slot_mask & (1ULL << act.catalog_slot)) == 0ULL) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        break;
    case AOA_VERB_MARKET_EXCHANGE:
        if (act.catalog_slot >= AOA_MARKET_OPS ||
            (m1.market_op_mask & (1u << act.catalog_slot)) == 0u) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        break;
    default:
        break;
    }

    AoaStage1Choice s1{};
    s1.verb = act.verb;
    s1.catalog_slot = act.catalog_slot;

    AoaMaskStage2 m2_local{};
    const AoaMaskStage2* m2_ptr = cached_m2;
    if (m2_ptr != nullptr) {
        if (!cached_m2_ok) return AOA_ERR_ILLEGAL_ACTION;
    } else {
        if (!compute_stage2_impl(w, p, ctx, m1, s1, m2_local)) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        m2_ptr = &m2_local;
    }
    const AoaMaskStage2& m2 = *m2_ptr;

    AoaStage2Choice s2{};
    s2.select_mode = act.select_mode;
    s2.entity_class = act.entity_class;
    s2.area_radius_idx = act.area_radius_idx;
    s2.control_group_idx = act.control_group_idx;
    s2.src_entity_slot = act.src_entity_slot;
    s2.coarse_xy = act.src_coarse_xy;

    if (!validate_s2_against_m2(m2, s2)) {
        return AOA_ERR_ILLEGAL_ACTION;
    }

    if (act.verb == AOA_VERB_BUILD_STRUCTURE || act.verb == AOA_VERB_BUILD_WALL) {
        if (act.src_coarse_xy >= AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM ||
            !test_bit(m2.coarse_xy_mask, act.src_coarse_xy)) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
    }

    AoaMaskStage3 m3_local{};
    const AoaMaskStage3* m3_ptr = cached_m3;
    if (m3_ptr != nullptr) {
        if (!cached_m3_ok) return AOA_ERR_ILLEGAL_ACTION;
    } else {
        if (!compute_stage3_impl(w, p, ctx, m1, m2, s1, s2, m3_local)) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        m3_ptr = &m3_local;
    }
    const AoaMaskStage3& m3 = *m3_ptr;

    auto valid_spatial_dst = [&]() -> bool {
        return act.dst_coarse_xy < AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM &&
               test_bit(m3.target_coarse_xy_mask, act.dst_coarse_xy) &&
               act.fine_4x4_idx < 16u &&
               (m3.fine_4x4_mask & (1u << act.fine_4x4_idx)) != 0u;
    };

    switch (act.verb) {
    case AOA_VERB_NO_OP:
    case AOA_VERB_TRAIN_UNIT_X1:
    case AOA_VERB_TRAIN_UNIT_X5:
    case AOA_VERB_RESEARCH_TECH:
    case AOA_VERB_STOP_OR_HOLD:
    case AOA_VERB_MARKET_EXCHANGE:
    case AOA_VERB_CONVERT_WOLOLO:
    case AOA_VERB_PACK_OR_UNPACK_SIEGE:
        return AOA_OK;

    case AOA_VERB_BUILD_STRUCTURE:
        if (act.fine_4x4_idx >= 16u || (m3.fine_4x4_mask & (1u << act.fine_4x4_idx)) == 0u) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        return AOA_OK;

    case AOA_VERB_BUILD_WALL: {
        if (act.fine_4x4_idx >= 16u || (m3.fine_4x4_mask & (1u << act.fine_4x4_idx)) == 0u) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        if (act.wall_dir >= AOA_WALL_DIRS || (m3.wall_dir_mask & (1u << act.wall_dir)) == 0u) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        if (act.wall_len == 0u || act.wall_len > AOA_WALL_MAX_LEN ||
            (m3.wall_len_mask[act.wall_dir] & (1u << (act.wall_len - 1u))) == 0u) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        uint16_t sx = 0u;
        uint16_t sy = 0u;
        decode_coarse_fine(act.src_coarse_xy, act.fine_4x4_idx, sx, sy);
        const uint8_t actual_prefix = contiguous_wall_prefix_len(w, p, act.catalog_slot, sx, sy, act.wall_dir);
        if (actual_prefix == 0u) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        if (out_fixed.wall_len > actual_prefix) {
            out_fixed.wall_len = actual_prefix;
        }
        return AOA_OK;
    }

    case AOA_VERB_ATTACK_TARGET:
    case AOA_VERB_GARRISON_OR_BOARD:
    case AOA_VERB_TOGGLE_GATE:
        if (act.dst_entity_slot >= AOA_MAX_ENTITIES ||
            !test_bit(m3.target_entity_slot_mask, act.dst_entity_slot)) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        return AOA_OK;

    case AOA_VERB_ASSIGN_CONTROL_GROUP:
        if (act.dst_entity_slot < AOA_NUM_CONTROL_GROUPS) {
            if ((m3.control_group_dst_mask & (1u << act.dst_entity_slot)) == 0u) {
                return AOA_ERR_ILLEGAL_ACTION;
            }
            if (act.select_mode != AOA_SEL_CONTROL_GROUP && act.dst_entity_slot == 0u) {
                out_fixed.control_group_idx = 0u;
            }
            return AOA_OK;
        }
        if (act.dst_entity_slot == UINT16_MAX && act.control_group_idx < AOA_NUM_CONTROL_GROUPS &&
            (m3.control_group_dst_mask & (1u << act.control_group_idx)) != 0u) {
            return AOA_OK;
        }
        return AOA_ERR_ILLEGAL_ACTION;

    case AOA_VERB_SET_FORMATION:
        if (act.formation_idx >= AOA_NUM_FORMATIONS ||
            (m3.formation_mask & (1u << act.formation_idx)) == 0u) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        return AOA_OK;

    case AOA_VERB_MOVE:
    case AOA_VERB_ATTACK_MOVE:
    case AOA_VERB_SET_RALLY_POINT:
        if (!valid_spatial_dst()) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        return AOA_OK;

    case AOA_VERB_DOCK_SIEGE_TOWER: {
        if (!valid_spatial_dst()) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        uint16_t tx = 0u;
        uint16_t ty = 0u;
        decode_coarse_fine(act.dst_coarse_xy, act.fine_4x4_idx, tx, ty);
        if (w.fog_state(p, tx, ty) == 0u ||
            (w.nav_grid().tile_flags(tx, ty) & aoa::nav::TILE_PASS_WALL_TOP) == 0u) {
            const uint16_t cx = static_cast<uint16_t>(act.dst_coarse_xy % AOA_SPATIAL_GRID_DIM);
            const uint16_t cy = static_cast<uint16_t>(act.dst_coarse_xy / AOA_SPATIAL_GRID_DIM);
            for (uint8_t fidx = 0u; fidx < 16u; ++fidx) {
                const uint16_t nx = static_cast<uint16_t>(cx * 4u + (fidx % 4u));
                const uint16_t ny = static_cast<uint16_t>(cy * 4u + (fidx / 4u));
                if (w.fog_state(p, nx, ny) >= 1u &&
                    (w.nav_grid().tile_flags(nx, ny) & aoa::nav::TILE_PASS_WALL_TOP) != 0u) {
                    out_fixed.fine_4x4_idx = fidx;
                    break;
                }
            }
        }
        return AOA_OK;
    }

    case AOA_VERB_UNGARRISON_OR_UNLOAD: {
        if (!valid_spatial_dst()) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        const Entity* cont = w.find_entity(ctx.slots[act.src_entity_slot]);
        if (cont && cont->kind == EntityKind::Unit && cont->def_idx == 19u) {
            uint16_t tx = 0u;
            uint16_t ty = 0u;
            decode_coarse_fine(act.dst_coarse_xy, act.fine_4x4_idx, tx, ty);
            if (!tile_can_beach_unload(w, tx, ty, ctx.ally_mask)) {
                const uint16_t cx = static_cast<uint16_t>(act.dst_coarse_xy % AOA_SPATIAL_GRID_DIM);
                const uint16_t cy = static_cast<uint16_t>(act.dst_coarse_xy / AOA_SPATIAL_GRID_DIM);
                for (uint8_t fidx = 0u; fidx < 16u; ++fidx) {
                    const uint16_t nx = static_cast<uint16_t>(cx * 4u + (fidx % 4u));
                    const uint16_t ny = static_cast<uint16_t>(cy * 4u + (fidx / 4u));
                    if (tile_can_beach_unload(w, nx, ny, ctx.ally_mask)) {
                        out_fixed.fine_4x4_idx = fidx;
                        break;
                    }
                }
            }
        }
        return AOA_OK;
    }

    case AOA_VERB_GATHER_OR_INTERACT:
    case AOA_VERB_CLIMB_WALL:
    case AOA_VERB_REPAIR:
    case AOA_VERB_USE_UNIT_ABILITY: {
        if (act.dst_entity_slot < AOA_MAX_ENTITIES &&
            test_bit(m3.target_entity_slot_mask, act.dst_entity_slot)) {
            out_fixed.dst_entity_slot = act.dst_entity_slot;
            return AOA_OK;
        }
        if (!valid_spatial_dst()) {
            return AOA_ERR_ILLEGAL_ACTION;
        }
        // Spatial targeting: force dst_entity_slot = UINT16_MAX to prevent slots[0] hazard!
        out_fixed.dst_entity_slot = UINT16_MAX;

        if (act.verb == AOA_VERB_REPAIR) {
            uint16_t tx = 0u;
            uint16_t ty = 0u;
            decode_coarse_fine(act.dst_coarse_xy, act.fine_4x4_idx, tx, ty);
            auto is_damaged_ally_wall = [&](uint16_t x, uint16_t y) -> bool {
                const uint32_t bid = w.tile(x, y).occupant_building_id;
                if (bid == 0u) return false;
                const Entity* occ = w.find_entity(bid);
                return occ && occ->alive && is_ally_or_self(w, p, occ->owner_slot) &&
                       occ->hp < occ->max_hp;
            };
            if (!is_damaged_ally_wall(tx, ty)) {
                const uint16_t cx = static_cast<uint16_t>(act.dst_coarse_xy % AOA_SPATIAL_GRID_DIM);
                const uint16_t cy = static_cast<uint16_t>(act.dst_coarse_xy / AOA_SPATIAL_GRID_DIM);
                for (uint8_t fidx = 0u; fidx < 16u; ++fidx) {
                    const uint16_t nx = static_cast<uint16_t>(cx * 4u + (fidx % 4u));
                    const uint16_t ny = static_cast<uint16_t>(cy * 4u + (fidx / 4u));
                    if (is_damaged_ally_wall(nx, ny)) {
                        out_fixed.fine_4x4_idx = fidx;
                        break;
                    }
                }
            }
        } else if (act.verb == AOA_VERB_GATHER_OR_INTERACT) {
            uint16_t tx = 0u;
            uint16_t ty = 0u;
            decode_coarse_fine(act.dst_coarse_xy, act.fine_4x4_idx, tx, ty);
            if (w.fog_state(p, tx, ty) == 0u || w.tile(tx, ty).resource_type == TileResourceType::None) {
                const uint16_t cx = static_cast<uint16_t>(act.dst_coarse_xy % AOA_SPATIAL_GRID_DIM);
                const uint16_t cy = static_cast<uint16_t>(act.dst_coarse_xy / AOA_SPATIAL_GRID_DIM);
                for (uint8_t fidx = 0u; fidx < 16u; ++fidx) {
                    const uint16_t nx = static_cast<uint16_t>(cx * 4u + (fidx % 4u));
                    const uint16_t ny = static_cast<uint16_t>(cy * 4u + (fidx / 4u));
                    if (w.fog_state(p, nx, ny) >= 1u &&
                        w.tile(nx, ny).resource_type != TileResourceType::None) {
                        out_fixed.fine_4x4_idx = fidx;
                        break;
                    }
                }
            }
        }
        return AOA_OK;
    }

    default:
        return AOA_ERR_ILLEGAL_ACTION;
    }
}

} // namespace capi
} // namespace aoa

using namespace aoa::capi;
using namespace aoa::sim;

extern "C" {

AoaStatus aoa_mask_stage1(const AoaWorld* w, uint8_t player_slot, AoaMaskStage1* out) {
    if (!w || !w->sim || !out) {
        return AOA_ERR_INVALID_ARG;
    }
    if (static_cast<uint32_t>(player_slot) >= w->sim->player_count()) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    const PlayerMaskCache& c = ensure_s1_cache(*w, player_slot);
    *out = c.m1;
    return AOA_OK;
}

AoaStatus aoa_mask_stage2(const AoaWorld* w, uint8_t player_slot,
                          const AoaStage1Choice* s1, AoaMaskStage2* out) {
    if (!w || !w->sim || !s1 || !out) {
        return AOA_ERR_INVALID_ARG;
    }
    if (static_cast<uint32_t>(player_slot) >= w->sim->player_count() ||
        s1->verb >= AOA_NUM_VERBS) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    const PlayerMaskCache& c = ensure_s2_cache(*w, player_slot, *s1);
    *out = c.m2;
    return AOA_OK;
}

AoaStatus aoa_mask_stage3(const AoaWorld* w, uint8_t player_slot,
                          const AoaStage1Choice* s1, const AoaStage2Choice* s2,
                          AoaMaskStage3* out) {
    if (!w || !w->sim || !s1 || !s2 || !out) {
        return AOA_ERR_INVALID_ARG;
    }
    if (static_cast<uint32_t>(player_slot) >= w->sim->player_count() ||
        s1->verb >= AOA_NUM_VERBS ||
        s2->select_mode > AOA_SEL_ALL_IDLE_MILITARY) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    const PlayerMaskCache& c = ensure_s3_cache(*w, player_slot, *s1, *s2);
    *out = c.m3;
    return AOA_OK;
}

}  // extern "C"
