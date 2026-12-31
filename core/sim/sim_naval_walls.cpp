#include "sim/world.hpp"

#include <algorithm>
#include <queue>

namespace aoa {
namespace sim {

namespace {

using aoa::math::Fixed32;
using aoa::nav::NavLayer;

static constexpr int8_t kWallDx[AOA_WALL_DIRS] = {1, 1, 0, -1, -1, -1, 0, 1};
static constexpr int8_t kWallDy[AOA_WALL_DIRS] = {0, -1, -1, -1, 0, 1, 1, 1};

bool is_wall_segment_slot(uint8_t bslot) noexcept {
    return bslot == 24u || bslot == 26u;
}

bool is_stone_wall_like_slot(uint8_t bslot) noexcept {
    return bslot == 26u || bslot == 27u || bslot == 28u;
}

} // namespace

bool World::decide_gate_orientation(PlayerSlot p, uint16_t tx, uint16_t ty) const noexcept {
    // Returns true for 1x4 (N-S), false for 4x1 (E-W).
    int32_t vert_score = 0;
    int32_t horiz_score = 0;

    auto is_friendly_wall = [&](int32_t x, int32_t y) -> bool {
        if (!in_bounds(x, y)) return false;
        const Tile& t = tile(static_cast<uint16_t>(x), static_cast<uint16_t>(y));
        if (t.occupant_building_id == 0u) return false;
        const Entity* e = find_entity(t.occupant_building_id);
        return e != nullptr && e->alive && is_ally_or_self(p, e->owner_slot) &&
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

    // If vertical neighbors clearly outnumber horizontal neighbors, check 1x4 fits.
    if (vert_score > horiz_score) {
        if (static_cast<int32_t>(ty) + 4 <= static_cast<int32_t>(map_h_)) {
            return true;
        }
    }
    return false;
}

bool World::can_place_building(PlayerSlot p,
                               uint8_t build_slot,
                               uint16_t tx,
                               uint16_t ty,
                               bool gate_ns,
                               bool allow_replace_wall) const noexcept {
    if (p >= player_count_) return false;
    const BuildingDef* bdef = ruleset_.find_building(build_slot);
    if (!bdef) return false;

    const PlayerState& ps = players_[p];
    if (!ps.alive || ps.age < bdef->min_age) return false;
    if (bdef->req_tech_slot != 255u && !has_tech(p, bdef->req_tech_slot)) return false;

    // Age-tier mutual exclusion for Landmarks (17..22)
    if ((bdef->attr_flags & ATTR_LANDMARK) != 0u) {
        const uint8_t target_age = static_cast<uint8_t>(bdef->min_age + 1u);
        if (ps.age != bdef->min_age) return false;
        if ((ps.age_up_claimed_mask & (1u << target_age)) != 0u) return false;
    }

    // Max 1 active Wonder per player
    if ((bdef->attr_flags & ATTR_WONDER) != 0u) {
        if (ps.wonder_entity_id != 0u) {
            const Entity* w = find_entity(ps.wonder_entity_id);
            if (w != nullptr && w->alive) {
                return false;
            }
        }
    }

    // Field siege requires pop headroom
    if (bdef->spawns_unit_slot != 255u) {
        const UnitDef* udef = ruleset_.find_unit(bdef->spawns_unit_slot);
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

    if (static_cast<uint32_t>(tx) + fw > map_w_ || static_cast<uint32_t>(ty) + fh > map_h_) {
        return false;
    }

    bool has_coast = false;
    bool has_adj_stone_wall = false;

    for (uint8_t dy = 0u; dy < fh; ++dy) {
        for (uint8_t dx = 0u; dx < fw; ++dx) {
            const uint16_t cx = static_cast<uint16_t>(tx + dx);
            const uint16_t cy = static_cast<uint16_t>(ty + dy);
            const Tile& t = tile(cx, cy);

            if (build_slot == 14u) { // Dock: Land or ShallowWater, needs coast/water adjacency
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

            if (t.occupant_building_id != 0u) {
                if (!allow_replace_wall) {
                    return false;
                }
                const Entity* occ = find_entity(t.occupant_building_id);
                if (!occ || !occ->alive || !is_ally_or_self(p, occ->owner_slot)) {
                    return false;
                }
                if ((bdef->attr_flags & ATTR_GATE) != 0u) {
                    if (!is_wall_segment_slot(occ->def_idx)) {
                        return false;
                    }
                } else if (build_slot == 28u) { // stone_tower can replace stone_segment
                    if (occ->def_idx != 26u) {
                        return false;
                    }
                    has_adj_stone_wall = true;
                } else {
                    return false;
                }
            }
        }
    }

    if (build_slot == 14u && !has_coast) {
        // Also check 1-tile perimeter for water adjacency
        for (int32_t y = static_cast<int32_t>(ty) - 1; y <= static_cast<int32_t>(ty) + fh && !has_coast; ++y) {
            for (int32_t x = static_cast<int32_t>(tx) - 1; x <= static_cast<int32_t>(tx) + fw; ++x) {
                if (!in_bounds(x, y)) continue;
                const TileTerrain nt = tile(static_cast<uint16_t>(x), static_cast<uint16_t>(y)).terrain;
                if (nt == TileTerrain::ShallowWater || nt == TileTerrain::DeepWater) {
                    has_coast = true;
                    break;
                }
            }
        }
        if (!has_coast) return false;
    }

    if (build_slot == 28u || build_slot == 29u) { // stone_tower or stone_ramp needs friendly stone wall adjacency
        for (int32_t y = static_cast<int32_t>(ty) - 1; y <= static_cast<int32_t>(ty) + fh && !has_adj_stone_wall; ++y) {
            for (int32_t x = static_cast<int32_t>(tx) - 1; x <= static_cast<int32_t>(tx) + fw; ++x) {
                if (!in_bounds(x, y)) continue;
                const Tile& nt = tile(static_cast<uint16_t>(x), static_cast<uint16_t>(y));
                if (nt.occupant_building_id != 0u) {
                    const Entity* occ = find_entity(nt.occupant_building_id);
                    if (occ && occ->alive && is_ally_or_self(p, occ->owner_slot) &&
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

Entity* World::place_building_blueprint(PlayerSlot p,
                                        uint8_t build_slot,
                                        uint16_t tx,
                                        uint16_t ty,
                                        bool gate_ns,
                                        bool instant_built) {
    const BuildingDef* bdef = ruleset_.find_building(build_slot);
    if (!bdef) return nullptr;

    uint8_t fw = bdef->footprint_w;
    uint8_t fh = bdef->footprint_h;
    if ((bdef->attr_flags & ATTR_GATE) != 0u) {
        fw = gate_ns ? 1u : 4u;
        fh = gate_ns ? 4u : 1u;
    }

    // Replace any friendly wall segments overlapped by gate or stone_tower
    for (uint8_t dy = 0u; dy < fh; ++dy) {
        for (uint8_t dx = 0u; dx < fw; ++dx) {
            const uint16_t cx = static_cast<uint16_t>(tx + dx);
            const uint16_t cy = static_cast<uint16_t>(ty + dy);
            const EntityID occ_id = tile(cx, cy).occupant_building_id;
            if (occ_id != 0u) {
                if (Entity* occ = find_entity_mut(occ_id)) {
                    if (occ->alive) {
                        remove_building_footprint(*occ);
                        occ->alive = false;
                        occ->hp = 0;
                    }
                }
            }
        }
    }

    const Fixed32 center_x = Fixed32::from_int(tx) + Fixed32::from_ratio(fw, 2);
    const Fixed32 center_y = Fixed32::from_int(ty) + Fixed32::from_ratio(fh, 2);

    Entity& b = spawn_entity(EntityKind::Building, p, build_slot, NavLayer::Land, center_x, center_y);
    b.tile_x = tx;
    b.tile_y = ty;
    b.footprint_w = fw;
    b.footprint_h = fh;
    b.gate_orient_ns = gate_ns;
    b.gate_open = true;
    b.counts_as_landmark = ((bdef->attr_flags & ATTR_LANDMARK) != 0u);
    b.build_total_ticks = bdef->build_ticks;
    b.build_progress_ticks = instant_built ? bdef->build_ticks : 0u;
    b.is_built = instant_built;
    b.rally_x = static_cast<uint16_t>(std::min<int32_t>(map_w_ - 1, tx + fw));
    b.rally_y = static_cast<uint16_t>(std::min<int32_t>(map_h_ - 1, ty + fh / 2));
    b.has_rally = true;

    const int32_t hp_bonus_pct = tech_sum(p, TechEffectType::BuildingHp);
    const int32_t scaled_hp = bdef->max_hp + (bdef->max_hp * hp_bonus_pct) / 100;
    b.max_hp = scaled_hp;
    b.hp = instant_built ? scaled_hp : std::max(1, scaled_hp / 10);
    b.melee_armor = bdef->melee_armor;
    b.ranged_armor = bdef->ranged_armor;
    b.fire_armor = bdef->fire_armor;

    if ((bdef->attr_flags & ATTR_LANDMARK) != 0u) {
        const uint8_t target_age = static_cast<uint8_t>(bdef->min_age + 1u);
        players_[p].age_up_claimed_mask = static_cast<uint8_t>(players_[p].age_up_claimed_mask | (1u << target_age));
    }
    if ((bdef->attr_flags & ATTR_WONDER) != 0u) {
        players_[p].wonder_entity_id = b.id;
        players_[p].wonder_countdown_ticks = 0u;
    }
    if (bdef->spawns_unit_slot != 255u) {
        if (const UnitDef* udef = ruleset_.find_unit(bdef->spawns_unit_slot)) {
            players_[p].queued_pop += udef->pop_cost;
        }
    }

    // Update tile occupancy & NavGrid
    for (uint8_t dy = 0u; dy < fh; ++dy) {
        for (uint8_t dx = 0u; dx < fw; ++dx) {
            const uint16_t cx = static_cast<uint16_t>(tx + dx);
            const uint16_t cy = static_cast<uint16_t>(ty + dy);
            Tile& t = tile_mut(cx, cy);
            t.occupant_building_id = b.id;
            if (is_stone_wall_like_slot(build_slot) || build_slot == 24u || build_slot == 25u || build_slot == 29u) {
                t.occupant_wall_owner = p;
            }

            uint8_t flags = nav_grid_.tile_flags(cx, cy);
            if ((bdef->attr_flags & ATTR_GATE) != 0u) {
                flags = static_cast<uint8_t>((flags | aoa::nav::TILE_PASS_LAND | aoa::nav::TILE_IS_GATE | aoa::nav::TILE_GATE_OPEN) &
                                             ~aoa::nav::TILE_PASS_WALL_TOP);
                nav_grid_.set_tile_flags(cx, cy, flags, p);
            } else if (build_slot == 29u) { // stone_ramp
                flags = static_cast<uint8_t>(flags | aoa::nav::TILE_PASS_LAND | aoa::nav::TILE_IS_RAMP_LINK);
                nav_grid_.set_tile_flags(cx, cy, flags, 255u);
            } else {
                // Farms (2) remain passable on Land; other buildings block Land passability
                if (build_slot != 2u) {
                    flags = static_cast<uint8_t>(flags & ~aoa::nav::TILE_PASS_LAND);
                }
                nav_grid_.set_tile_flags(cx, cy, flags, 255u);
            }
        }
    }

    const EntityID bid = b.id;

    // Eject/nudge any alive non-garrisoned Land units standing inside a land-blocking footprint
    if (build_slot != 2u && (bdef->attr_flags & ATTR_GATE) == 0u && build_slot != 29u) {
        for (Entity& u : entities_) {
            if (!u.alive || u.kind != EntityKind::Unit || u.garrisoned_in_id != 0u ||
                u.layer != NavLayer::Land) {
                continue;
            }
            const int32_t ux = u.x.floor_int();
            const int32_t uy = u.y.floor_int();
            if (ux >= static_cast<int32_t>(tx) && ux < static_cast<int32_t>(tx + fw) &&
                uy >= static_cast<int32_t>(ty) && uy < static_cast<int32_t>(ty + fh)) {
                uint16_t dest_x = static_cast<uint16_t>(ux);
                uint16_t dest_y = static_cast<uint16_t>(uy);
                if (find_nearest_passable_tile(dest_x, dest_y, NavLayer::Land,
                                               player_ally_mask(u.owner_slot), dest_x, dest_y, 16u)) {
                    u.x = Fixed32::from_int(dest_x) + Fixed32::half();
                    u.y = Fixed32::from_int(dest_y) + Fixed32::half();
                    u.prev_x = u.x;
                    u.prev_y = u.y;
                    u.vx = Fixed32::zero();
                    u.vy = Fixed32::zero();
                    u.stall_ticks = 0u;
                }
            }
        }
    }

    if (instant_built) {
        Entity* bp = find_entity_mut(bid);
        if (bp != nullptr) {
            complete_building(*bp);
        }
        return find_entity_mut(bid);
    }
    return find_entity_mut(bid);
}

void World::rebuild_wall_portals_around(uint16_t x, uint16_t y, PlayerSlot owner) {
    const uint8_t ally_mask = player_ally_mask(owner);
    // Diagonal WallTop <-> WallTop links for consecutive stone wall tiles
    static constexpr int8_t kDiagDx[4] = {1, -1, -1, 1};
    static constexpr int8_t kDiagDy[4] = {-1, -1, 1, 1};
    for (int d = 0; d < 4; ++d) {
        const int32_t nx = static_cast<int32_t>(x) + kDiagDx[d];
        const int32_t ny = static_cast<int32_t>(y) + kDiagDy[d];
        if (!in_bounds(nx, ny)) continue;
        const uint8_t nf = nav_grid_.tile_flags(static_cast<uint16_t>(nx), static_cast<uint16_t>(ny));
        if ((nf & aoa::nav::TILE_PASS_WALL_TOP) != 0u) {
            nav_grid_.add_portal_link(x, y, NavLayer::WallTop,
                                      static_cast<uint16_t>(nx), static_cast<uint16_t>(ny), NavLayer::WallTop,
                                      ally_mask);
        }
    }
}

void World::undock_siege_tower(Entity& st) noexcept {
    if (st.def_idx == 11u && st.docked) {
        nav_grid_.remove_portal_link(st.docked_land_x, st.docked_land_y, NavLayer::Land,
                                     st.docked_wall_x, st.docked_wall_y, NavLayer::WallTop);
        st.docked = false;
    }
}

void World::complete_building(Entity& b) {
    const BuildingDef* bdef = ruleset_.find_building(b.def_idx);
    if (!bdef) return;

    b.is_built = true;
    b.build_progress_ticks = b.build_total_ticks;
    b.hp = (b.build_total_ticks == 0u) ? b.max_hp : std::min(b.max_hp, std::max(1, b.hp));

    const PlayerSlot p = b.owner_slot;
    const EntityID bid = b.id;

    // Field-built Battering Ram / Siege Tower transforms into Unit in-place
    if (bdef->spawns_unit_slot != 255u) {
        const uint8_t unit_slot = bdef->spawns_unit_slot;
        const Fixed32 sx = b.x;
        const Fixed32 sy = b.y;
        remove_building_footprint(b);
        b.alive = false;
        b.hp = 0;

        const UnitDef* udef = ruleset_.find_unit(unit_slot);
        if (udef && p < player_count_) {
            if (players_[p].queued_pop >= udef->pop_cost) {
                players_[p].queued_pop -= udef->pop_cost;
            } else {
                players_[p].queued_pop = 0u;
            }
            Entity& u = spawn_entity(EntityKind::Unit, p, unit_slot, NavLayer::Land, sx, sy);
            const int32_t hp_pct = tech_sum(p, TechEffectType::SiegeHp);
            u.max_hp = udef->max_hp + (udef->max_hp * hp_pct) / 100;
            u.hp = u.max_hp;
            u.melee_armor = udef->melee_armor + tech_sum(p, TechEffectType::MeleeArm);
            u.ranged_armor = udef->ranged_armor + tech_sum(p, TechEffectType::RangedArm);
            u.fire_armor = udef->fire_armor;
            players_[p].pop += udef->pop_cost;
        }
        return;
    }

    if (p < player_count_) {
        recompute_pop_cap(p);
        if ((bdef->attr_flags & ATTR_LANDMARK) != 0u) {
            const uint8_t target_age = static_cast<uint8_t>(bdef->min_age + 1u);
            if (players_[p].age < target_age) {
                players_[p].age = target_age;
            }
        }
        if ((bdef->attr_flags & ATTR_WONDER) != 0u) {
            players_[p].wonder_entity_id = bid;
            players_[p].wonder_countdown_ticks = ruleset_.wonder_victory_ticks;
        }
    }

    // WallTop & Portal activation for Stone Walls, Gates, Towers, Ramps
    const uint8_t ally_mask = player_ally_mask(p);
    if ((bdef->attr_flags & ATTR_WALL_BOARDABLE) != 0u) {
        for (uint8_t dy = 0u; dy < b.footprint_h; ++dy) {
            for (uint8_t dx = 0u; dx < b.footprint_w; ++dx) {
                const uint16_t cx = static_cast<uint16_t>(b.tile_x + dx);
                const uint16_t cy = static_cast<uint16_t>(b.tile_y + dy);
                uint8_t flags = nav_grid_.tile_flags(cx, cy);
                flags = static_cast<uint8_t>(flags | aoa::nav::TILE_PASS_WALL_TOP);
                const uint8_t g_owner = ((bdef->attr_flags & ATTR_GATE) != 0u) ? p : 255u;
                nav_grid_.set_tile_flags(cx, cy, flags, g_owner);
                rebuild_wall_portals_around(cx, cy, p);
            }
        }

        if (b.def_idx == 29u || b.def_idx == 27u) { // stone_ramp or stone_gate
            for (uint8_t dy = 0u; dy < b.footprint_h; ++dy) {
                for (uint8_t dx = 0u; dx < b.footprint_w; ++dx) {
                    const uint16_t cx = static_cast<uint16_t>(b.tile_x + dx);
                    const uint16_t cy = static_cast<uint16_t>(b.tile_y + dy);
                    nav_grid_.add_portal_link(cx, cy, NavLayer::Land,
                                              cx, cy, NavLayer::WallTop,
                                              ally_mask);
                }
            }
        } else if (b.def_idx == 28u) { // stone_tower: link adjacent passable Land tile(s) -> Tower WallTop
            static constexpr int8_t kAdjDx[4] = {0, 1, 0, -1};
            static constexpr int8_t kAdjDy[4] = {-1, 0, 1, 0};
            for (int d = 0; d < 4; ++d) {
                const int32_t lx = static_cast<int32_t>(b.tile_x) + kAdjDx[d];
                const int32_t ly = static_cast<int32_t>(b.tile_y) + kAdjDy[d];
                if (!in_bounds(lx, ly)) continue;
                const uint16_t ulx = static_cast<uint16_t>(lx);
                const uint16_t uly = static_cast<uint16_t>(ly);
                if (nav_grid_.is_passable(ulx, uly, NavLayer::Land, ally_mask)) {
                    nav_grid_.add_portal_link(ulx, uly, NavLayer::Land,
                                              b.tile_x, b.tile_y, NavLayer::WallTop,
                                              ally_mask);
                }
            }
        }
    }

    if (bdef->influence_radius > 0u) {
        recompute_influence_auras();
    }
}

void World::remove_building_footprint(const Entity& b) {
    const BuildingDef* bdef = ruleset_.find_building(b.def_idx);
    const bool had_wall_top = (bdef != nullptr) && ((bdef->attr_flags & ATTR_WALL_BOARDABLE) != 0u) && b.is_built;
    bool removed_any_tile = false;

    for (uint8_t dy = 0u; dy < b.footprint_h; ++dy) {
        for (uint8_t dx = 0u; dx < b.footprint_w; ++dx) {
            const uint16_t cx = static_cast<uint16_t>(b.tile_x + dx);
            const uint16_t cy = static_cast<uint16_t>(b.tile_y + dy);
            if (!in_bounds(cx, cy)) continue;
            Tile& t = tile_mut(cx, cy);
            if (t.occupant_building_id != b.id) {
                continue;
            }
            removed_any_tile = true;
            t.occupant_building_id = 0u;
            t.occupant_wall_owner = 255u;
            nav_grid_.remove_portals_at(cx, cy);

            uint8_t flags = nav_grid_.tile_flags(cx, cy);
            flags = static_cast<uint8_t>(flags & ~(aoa::nav::TILE_PASS_WALL_TOP |
                                                   aoa::nav::TILE_IS_GATE |
                                                   aoa::nav::TILE_GATE_OPEN |
                                                   aoa::nav::TILE_IS_RAMP_LINK));
            if ((t.terrain == TileTerrain::Land || t.terrain == TileTerrain::Ramp ||
                 t.terrain == TileTerrain::ShallowWater) &&
                t.resource_type == TileResourceType::None) {
                flags = static_cast<uint8_t>(flags | aoa::nav::TILE_PASS_LAND);
            }
            nav_grid_.set_tile_flags(cx, cy, flags, 255u);

            // Undock any Siege Tower docked onto this destroyed wall tile
            for (Entity& e : entities_) {
                if (e.alive && e.kind == EntityKind::Unit && e.def_idx == 11u && e.docked &&
                    e.docked_wall_x == cx && e.docked_wall_y == cy) {
                    e.docked = false;
                }
            }
        }
    }

    if (had_wall_top && removed_any_tile) {
        eject_wall_top_units(b.tile_x, b.tile_y, b.footprint_w, b.footprint_h);
    }
}

void World::eject_wall_top_units(uint16_t x0, uint16_t y0, uint8_t fw, uint8_t fh) {
    for (Entity& u : entities_) {
        if (!u.alive || u.kind != EntityKind::Unit || u.layer != NavLayer::WallTop) {
            continue;
        }
        const int32_t ux = u.x.floor_int();
        const int32_t uy = u.y.floor_int();
        if (ux < static_cast<int32_t>(x0) || ux >= static_cast<int32_t>(x0 + fw) ||
            uy < static_cast<int32_t>(y0) || uy >= static_cast<int32_t>(y0 + fh)) {
            continue;
        }

        // Apply 25% max_hp non-lethal fall damage (clamped to hp >= 1)
        const int32_t fall_dmg = std::max(1, u.max_hp / 4);
        u.hp = std::max(1, u.hp - fall_dmg);

        // Deterministic BFS for nearest passable NavLayer::Land tile, tie-break (dist2, y, x)
        uint16_t best_x = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, ux)));
        uint16_t best_y = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, uy)));
        const uint8_t gmask = player_ally_mask(u.owner_slot);
        find_nearest_passable_tile(best_x, best_y, NavLayer::Land, gmask, best_x, best_y, 32u);

        u.layer = NavLayer::Land;
        u.x = Fixed32::from_int(best_x) + Fixed32::half();
        u.y = Fixed32::from_int(best_y) + Fixed32::half();
        u.vx = Fixed32::zero();
        u.vy = Fixed32::zero();
        u.nav_goal_layer = NavLayer::Land;
    }
}

void World::eject_garrisoned_on_death(Entity& container, bool is_transport_ship) {
    if (container.garrison_ids.empty()) {
        return;
    }
    const uint16_t cx = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, container.x.floor_int())));
    const uint16_t cy = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, container.y.floor_int())));

    for (EntityID gid : container.garrison_ids) {
        Entity* passenger = find_entity_mut(gid);
        if (!passenger || !passenger->alive) continue;
        passenger->garrisoned_in_id = 0u;

        if (passenger->kind == EntityKind::Relic) {
            uint16_t dx = cx;
            uint16_t dy = cy;
            find_nearest_passable_tile(cx, cy, NavLayer::Land, 0xFFu, dx, dy, 12u);
            passenger->layer = NavLayer::Land;
            passenger->x = Fixed32::from_int(dx) + Fixed32::half();
            passenger->y = Fixed32::from_int(dy) + Fixed32::half();
            continue;
        }

        if (is_transport_ship) {
            // Sinking a Transport Ship kills its cargo
            passenger->hp = 0;
            passenger->alive = false;
            if (passenger->owner_slot < player_count_) {
                if (const UnitDef* udef = ruleset_.find_unit(passenger->def_idx)) {
                    if (players_[passenger->owner_slot].pop >= udef->pop_cost) {
                        players_[passenger->owner_slot].pop -= udef->pop_cost;
                    } else {
                        players_[passenger->owner_slot].pop = 0u;
                    }
                }
            }
        } else {
            // Destroying Building/Battering Ram ejects survivors at 50% HP onto adjacent passable tile
            uint16_t dx = cx;
            uint16_t dy = cy;
            find_nearest_passable_tile(cx, cy, NavLayer::Land, player_ally_mask(passenger->owner_slot), dx, dy, 12u);
            passenger->layer = NavLayer::Land;
            passenger->x = Fixed32::from_int(dx) + Fixed32::half();
            passenger->y = Fixed32::from_int(dy) + Fixed32::half();
            passenger->hp = std::max(1, passenger->hp / 2);
            passenger->order_type = OrderType::None;
            passenger->order_target_id = 0u;
        }
    }
    container.garrison_ids.clear();
}

bool World::toggle_gate(PlayerSlot p, EntityID gate_id) {
    Entity* gate = find_entity_mut(gate_id);
    if (!gate || !gate->alive || gate->kind != EntityKind::Building) {
        return false;
    }
    if (gate->owner_slot != p) {
        return false;
    }
    const BuildingDef* bdef = ruleset_.find_building(gate->def_idx);
    if (!bdef || (bdef->attr_flags & ATTR_GATE) == 0u) {
        return false;
    }

    gate->gate_open = !gate->gate_open;
    for (uint8_t dy = 0u; dy < gate->footprint_h; ++dy) {
        for (uint8_t dx = 0u; dx < gate->footprint_w; ++dx) {
            const uint16_t cx = static_cast<uint16_t>(gate->tile_x + dx);
            const uint16_t cy = static_cast<uint16_t>(gate->tile_y + dy);
            nav_grid_.set_gate(cx, cy, true, gate->gate_open, gate->owner_slot);
        }
    }
    return true;
}

bool World::build_wall_line(PlayerSlot p,
                            uint8_t build_slot,
                            uint16_t sx,
                            uint16_t sy,
                            uint8_t wall_dir,
                            uint8_t wall_len,
                            const std::vector<EntityID>& builders) {
    if (p >= player_count_ || (build_slot != 24u && build_slot != 26u)) {
        return false;
    }
    if (wall_dir >= AOA_WALL_DIRS || wall_len == 0u || wall_len > AOA_WALL_MAX_LEN) {
        return false;
    }
    const BuildingDef* bdef = ruleset_.find_building(build_slot);
    if (!bdef || players_[p].age < bdef->min_age) {
        return false;
    }

    std::vector<EntityID> valid_builders;
    valid_builders.reserve(builders.size());
    for (EntityID bid : builders) {
        const Entity* u = find_entity(bid);
        if (u && u->alive && u->owner_slot == p && u->kind == EntityKind::Unit &&
            u->def_idx == 0u && u->garrisoned_in_id == 0u && u->layer == NavLayer::Land) {
            valid_builders.push_back(bid);
        }
    }
    if (valid_builders.empty()) {
        return false;
    }

    const int32_t dx = kWallDx[wall_dir];
    const int32_t dy = kWallDy[wall_dir];
    std::vector<EntityID> placed_ids;

    for (uint8_t k = 0u; k < wall_len; ++k) {
        const int32_t tx_i = static_cast<int32_t>(sx) + static_cast<int32_t>(k) * dx;
        const int32_t ty_i = static_cast<int32_t>(sy) + static_cast<int32_t>(k) * dy;
        if (!in_bounds(tx_i, ty_i)) {
            break;
        }
        const uint16_t tx = static_cast<uint16_t>(tx_i);
        const uint16_t ty = static_cast<uint16_t>(ty_i);

        if (!can_afford(p, bdef->cost)) {
            break;
        }
        if (!can_place_building(p, build_slot, tx, ty, false, false)) {
            continue;
        }
        deduct_cost(p, bdef->cost);
        if (Entity* seg = place_building_blueprint(p, build_slot, tx, ty, false, false)) {
            placed_ids.push_back(seg->id);
        }
    }

    if (placed_ids.empty()) {
        return false;
    }

    const EntityID first_id = placed_ids[0];
    const Entity* first = find_entity(first_id);
    if (first != nullptr) {
        for (EntityID bid : valid_builders) {
            Entity* u = find_entity_mut(bid);
            if (!u || !u->alive || u->owner_slot != p || u->kind != EntityKind::Unit ||
                u->def_idx != 0u || u->garrisoned_in_id != 0u || u->layer != NavLayer::Land) {
                continue;
            }
            u->order_type = OrderType::Build;
            u->order_target_id = first_id;
            u->nav_goal_x = first->tile_x;
            u->nav_goal_y = first->tile_y;
            u->nav_goal_layer = NavLayer::Land;
        }
    }
    return true;
}

void World::step_naval_and_walls() {
    // Handle Siege Tower docking onto target stone wall
    for (size_t i = 0u; i < entities_.size(); ++i) {
        Entity& u = entities_[i];
        if (!u.alive || u.kind != EntityKind::Unit || u.def_idx != 11u) {
            continue;
        }
        if (u.order_type != OrderType::DockTower || u.docked) {
            continue;
        }
        const uint16_t wx = u.order_x;
        const uint16_t wy = u.order_y;
        if (!in_bounds(wx, wy)) {
            u.order_type = OrderType::None;
            u.order_target_id = 0u;
            continue;
        }
        if ((nav_grid_.tile_flags(wx, wy) & aoa::nav::TILE_PASS_WALL_TOP) == 0u) {
            continue;
        }

        const Fixed32 wcx = Fixed32::from_int(wx) + Fixed32::half();
        const Fixed32 wcy = Fixed32::from_int(wy) + Fixed32::half();
        const uint64_t d2 = detail::dist2_raw_pts(u.x, u.y, wcx, wcy);
        const Fixed32 max_dock_dist = Fixed32::from_ratio(7, 4); // 1.75 tiles
        const uint64_t max_d2 = static_cast<uint64_t>(max_dock_dist.raw()) *
                                static_cast<uint64_t>(max_dock_dist.raw());
        if (d2 <= max_d2) {
            const uint16_t sx = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, u.x.floor_int())));
            const uint16_t sy = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, u.y.floor_int())));
            if (nav_grid_.is_passable(sx, sy, NavLayer::Land, player_ally_mask(u.owner_slot))) {
                u.docked = true;
                u.docked_land_x = sx;
                u.docked_land_y = sy;
                u.docked_wall_x = wx;
                u.docked_wall_y = wy;
                u.order_type = OrderType::None;
                u.order_target_id = 0u;
                u.vx = Fixed32::zero();
                u.vy = Fixed32::zero();
                nav_grid_.add_portal_link(sx, sy, NavLayer::Land,
                                          wx, wy, NavLayer::WallTop, 0xFFu);

                // Unload any garrisoned passengers directly onto WallTop
                if (!u.garrison_ids.empty()) {
                    std::vector<EntityID> cargo = u.garrison_ids;
                    u.garrison_ids.clear();
                    for (EntityID pid : cargo) {
                        if (Entity* pass = find_entity_mut(pid)) {
                            pass->garrisoned_in_id = 0u;
                            pass->layer = NavLayer::WallTop;
                            pass->x = wcx;
                            pass->y = wcy;
                            pass->order_type = OrderType::None;
                            pass->order_target_id = 0u;
                        }
                    }
                }
            }
        }
    }

    // Handle Transport Ship beach unloading (when ordered to unload at shore)
    for (size_t i = 0u; i < entities_.size(); ++i) {
        Entity& ship = entities_[i];
        if (!ship.alive || ship.kind != EntityKind::Unit || ship.def_idx != 19u) {
            continue;
        }
        if (ship.order_type != OrderType::Ability || ship.garrison_ids.empty()) {
            continue;
        }
        const Fixed32 tx = Fixed32::from_int(ship.order_x) + Fixed32::half();
        const Fixed32 ty = Fixed32::from_int(ship.order_y) + Fixed32::half();
        const uint64_t d2 = detail::dist2_raw_pts(ship.x, ship.y, tx, ty);
        const Fixed32 max_unload = Fixed32::from_ratio(5, 2); // 2.5 tiles
        if (d2 <= static_cast<uint64_t>(max_unload.raw()) * static_cast<uint64_t>(max_unload.raw())) {
            uint16_t land_x = ship.order_x;
            uint16_t land_y = ship.order_y;
            if (find_nearest_passable_tile(ship.order_x, ship.order_y, NavLayer::Land,
                                           player_ally_mask(ship.owner_slot), land_x, land_y, 2u)) {
                const uint64_t sd2 = detail::dist2_raw_pts(
                    ship.x, ship.y,
                    Fixed32::from_int(land_x) + Fixed32::half(),
                    Fixed32::from_int(land_y) + Fixed32::half());
                const Fixed32 beach_dist = Fixed32::from_ratio(5, 2);
                if (sd2 <= static_cast<uint64_t>(beach_dist.raw()) * static_cast<uint64_t>(beach_dist.raw())) {
                    std::vector<EntityID> cargo = ship.garrison_ids;
                    ship.garrison_ids.clear();
                    for (EntityID pid : cargo) {
                        if (Entity* pass = find_entity_mut(pid)) {
                            pass->garrisoned_in_id = 0u;
                            pass->layer = NavLayer::Land;
                            pass->x = Fixed32::from_int(land_x) + Fixed32::half();
                            pass->y = Fixed32::from_int(land_y) + Fixed32::half();
                            pass->order_type = OrderType::None;
                            pass->order_target_id = 0u;
                        }
                    }
                    ship.order_type = OrderType::None;
                    ship.order_target_id = 0u;
                }
            }
        }
    }
}

} // namespace sim
} // namespace aoa
