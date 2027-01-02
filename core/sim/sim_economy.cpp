#include "sim/world.hpp"

#include <algorithm>

namespace aoa {
namespace sim {

namespace {

using aoa::math::Fixed32;
using aoa::nav::NavLayer;

uint8_t resource_for_tile_res(TileResourceType tr) noexcept {
    switch (tr) {
    case TileResourceType::Tree:
        return RES_WOOD;
    case TileResourceType::BerryBush:
    case TileResourceType::FishShore:
    case TileResourceType::FishDeep:
        return RES_FOOD;
    case TileResourceType::GoldMine:
        return RES_GOLD;
    case TileResourceType::StoneMine:
        return RES_STONE;
    case TileResourceType::None:
        return 255u;
    }
    return 255u;
}

bool building_accepts_resource(const BuildingDef& bdef, uint8_t res_type) noexcept {
    if (res_type == RES_FOOD) {
        return (bdef.attr_flags & ATTR_DROP_OFF_FOOD) != 0u;
    }
    if (res_type == RES_WOOD) {
        return (bdef.attr_flags & ATTR_DROP_OFF_WOOD) != 0u;
    }
    if (res_type == RES_GOLD || res_type == RES_STONE) {
        return (bdef.attr_flags & ATTR_DROP_OFF_GOLD_STONE) != 0u;
    }
    return false;
}

int32_t progress_hp(int32_t max_hp, uint16_t prog, uint16_t total) noexcept {
    const int32_t init_hp = std::max(1, max_hp / 10);
    const int32_t denom = std::max<int32_t>(1, static_cast<int32_t>(total));
    const int32_t scaled = (max_hp * static_cast<int32_t>(prog)) / denom;
    return std::max(init_hp, scaled);
}

} // namespace

bool World::execute_market_op(PlayerSlot p, uint8_t market_op) noexcept {
    if (p >= player_count_ || market_op >= AOA_MARKET_OPS) {
        return false;
    }
    if (!players_[p].alive) {
        return false;
    }
    bool has_market = false;
    for (const Entity& e : entities_) {
        if (e.alive && e.owner_slot == p && e.kind == EntityKind::Building &&
            e.def_idx == 11u && e.is_built) {
            has_market = true;
            break;
        }
    }
    if (!has_market) {
        return false;
    }

    if (market_op < 3u) {
        const uint8_t idx = market_op;
        const uint8_t res_type = (idx == 2u) ? static_cast<uint8_t>(RES_STONE) : idx;
        const int32_t price = market_.buy_price(idx);
        if (players_[p].resources[RES_GOLD] < price) {
            return false;
        }
        players_[p].resources[RES_GOLD] -= price;
        grant_resource(p, res_type, 100);
        market_.base_price[idx] = std::max(20, std::min(999, market_.base_price[idx] + 3));
        return true;
    } else {
        const uint8_t idx = static_cast<uint8_t>(market_op - 3u);
        const uint8_t res_type = (idx == 2u) ? static_cast<uint8_t>(RES_STONE) : idx;
        if (players_[p].resources[res_type] < 100) {
            return false;
        }
        players_[p].resources[res_type] -= 100;
        grant_resource(p, RES_GOLD, market_.sell_price(idx));
        market_.base_price[idx] = std::max(20, std::min(999, market_.base_price[idx] - 3));
        return true;
    }
}

bool World::queue_train_unit(PlayerSlot p, Entity& building, uint8_t train_slot, uint8_t count) {
    if (p >= player_count_ || !building.alive || !building.is_built ||
        building.kind != EntityKind::Building || building.owner_slot != p || count == 0u) {
        return false;
    }
    const UnitDef* udef = ruleset_.find_unit(train_slot);
    if (!udef || udef->trained_at_build_slot != building.def_idx) {
        return false;
    }
    if (players_[p].age < udef->min_age) {
        return false;
    }
    if (udef->req_tech_slot != 255u && !has_tech(p, udef->req_tech_slot)) {
        return false;
    }

    uint8_t queued = 0u;
    for (uint8_t k = 0u; k < count; ++k) {
        if (!can_afford(p, udef->cost)) {
            break;
        }
        if (players_[p].pop + players_[p].queued_pop + udef->pop_cost > players_[p].pop_cap) {
            break;
        }
        deduct_cost(p, udef->cost);
        players_[p].queued_pop += udef->pop_cost;

        TrainOrder ord{};
        ord.is_tech = false;
        ord.slot = train_slot;
        ord.remaining_ticks = udef->train_ticks;
        ord.total_ticks = udef->train_ticks;
        ord.pop_reserved = udef->pop_cost;
        building.train_queue.push_back(ord);
        ++queued;
    }
    return queued > 0u;
}

bool World::queue_research_tech(PlayerSlot p, Entity& building, uint8_t tech_slot) {
    if (p >= player_count_ || !building.alive || !building.is_built ||
        building.kind != EntityKind::Building || building.owner_slot != p) {
        return false;
    }
    const TechDef* tdef = ruleset_.find_tech(tech_slot);
    if (!tdef || tdef->researched_at_build_slot != building.def_idx) {
        return false;
    }
    if (players_[p].age < tdef->min_age || has_tech(p, tech_slot)) {
        return false;
    }
    if (tdef->req_tech_slot != 255u && !has_tech(p, tdef->req_tech_slot)) {
        return false;
    }

    // Check not already queued in any friendly building
    for (const Entity& e : entities_) {
        if (e.alive && e.owner_slot == p && e.kind == EntityKind::Building) {
            for (const TrainOrder& q : e.train_queue) {
                if (q.is_tech && q.slot == tech_slot) {
                    return false;
                }
            }
        }
    }

    if (!can_afford(p, tdef->cost)) {
        return false;
    }

    EntityID linked_lm_id = 0u;
    if (tdef->effect_type == TechEffectType::AgeUpLandmark) {
        const uint8_t target_age = static_cast<uint8_t>(tdef->effect_value);
        if (players_[p].age != tdef->min_age) {
            return false;
        }
        if ((players_[p].age_up_claimed_mask & (1u << target_age)) != 0u) {
            return false;
        }
        // Find a valid 4x4 site near this TC for the corresponding Landmark
        uint16_t lm_x = 0u;
        uint16_t lm_y = 0u;
        bool found_site = false;
        uint64_t best_d2 = UINT64_MAX;
        const int32_t cx = static_cast<int32_t>(building.tile_x);
        const int32_t cy = static_cast<int32_t>(building.tile_y);
        for (int32_t r = 1; r <= 16; ++r) {
            for (int32_t dy = -r; dy <= r; ++dy) {
                for (int32_t dx = -r; dx <= r; ++dx) {
                    if (std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy) != r) continue;
                    const int32_t nx = cx + dx;
                    const int32_t ny = cy + dy;
                    if (!in_bounds(nx, ny)) continue;
                    if (can_place_building(p, tdef->target_landmark_build_slot,
                                           static_cast<uint16_t>(nx), static_cast<uint16_t>(ny),
                                           false, false)) {
                        const uint64_t d2 = static_cast<uint64_t>(dx * dx + dy * dy);
                        if (d2 < best_d2) {
                            best_d2 = d2;
                            lm_x = static_cast<uint16_t>(nx);
                            lm_y = static_cast<uint16_t>(ny);
                            found_site = true;
                        }
                    }
                }
            }
            if (found_site) break;
        }
        if (!found_site) {
            return false;
        }

        const EntityID b_id = building.id;
        deduct_cost(p, tdef->cost);
        Entity* lm = place_building_blueprint(p, tdef->target_landmark_build_slot, lm_x, lm_y, false, false);
        if (lm != nullptr) {
            linked_lm_id = lm->id;
            lm->build_total_ticks = tdef->research_ticks;
        }
        Entity* b_ptr = find_entity_mut(b_id);
        if (!b_ptr) return false;
        TrainOrder ord{};
        ord.is_tech = true;
        ord.slot = tech_slot;
        ord.remaining_ticks = tdef->research_ticks;
        ord.total_ticks = tdef->research_ticks;
        ord.target_landmark_slot = tdef->target_landmark_build_slot;
        ord.linked_building_id = linked_lm_id;
        b_ptr->train_queue.push_back(ord);
        return true;
    }

    deduct_cost(p, tdef->cost);
    TrainOrder ord{};
    ord.is_tech = true;
    ord.slot = tech_slot;
    ord.remaining_ticks = tdef->research_ticks;
    ord.total_ticks = tdef->research_ticks;
    building.train_queue.push_back(ord);
    return true;
}

void World::step_economy_and_production() {
    // 1. Rotate 1-second income bucket every 16 ticks
    if ((tick_ % AOA_TICK_HZ) == 0u) {
        const size_t bucket = static_cast<size_t>((tick_ / AOA_TICK_HZ) % 60u);
        for (uint32_t p = 0u; p < player_count_; ++p) {
            for (size_t r = 0u; r < RES_COUNT; ++r) {
                players_[p].income_buckets[r][bucket] = 0;
            }
        }
    }

    // 2. Snapshot building IDs so spawning units doesn't invalidate loops
    bldg_ids_scratch_.clear();
    bldg_ids_scratch_.reserve(entities_.size());
    for (const Entity& e : entities_) {
        if (e.alive && e.kind == EntityKind::Building) {
            bldg_ids_scratch_.push_back(e.id);
        }
    }

    for (EntityID bid : bldg_ids_scratch_) {
        Entity* b = find_entity_mut(bid);
        if (!b || !b->alive || !b->is_built) continue;
        const PlayerSlot p = b->owner_slot;
        if (p >= player_count_) continue;

        // Passive Relic Gold at Monastery (12)
        if (b->def_idx == 12u && !b->garrison_ids.empty()) {
            const int32_t bonus_pct = tech_sum(p, TechEffectType::RelicGold);
            const int32_t rate_i = 110 + (110 * bonus_pct) / 100;
            const uint16_t rate = static_cast<uint16_t>(std::max<int32_t>(1, rate_i));
            b->relic_gold_accum = static_cast<uint16_t>(
                static_cast<uint32_t>(b->relic_gold_accum) +
                static_cast<uint32_t>(b->garrison_ids.size()) * static_cast<uint32_t>(rate));
            while (b->relic_gold_accum >= kGatherScale) {
                b->relic_gold_accum -= kGatherScale;
                grant_resource(p, RES_GOLD, 1);
            }
        }

        // Production / Tech queue
        if (!b->train_queue.empty()) {
            TrainOrder& front = b->train_queue.front();
            if (front.linked_building_id != 0u) {
                Entity* lm = find_entity_mut(front.linked_building_id);
                if (!lm || !lm->alive) {
                    // Linked Landmark destroyed before completion: cancel TC age-up without unlocking tech/age
                    b->train_queue.erase(b->train_queue.begin());
                    continue;
                }
                if (lm->is_built) {
                    front.remaining_ticks = 0u;
                } else {
                    if (front.remaining_ticks > 0u) {
                        --front.remaining_ticks;
                    }
                    if (lm->build_progress_ticks < lm->build_total_ticks) {
                        const int32_t prev_target = progress_hp(lm->max_hp, lm->build_progress_ticks, lm->build_total_ticks);
                        ++lm->build_progress_ticks;
                        const int32_t next_target = progress_hp(lm->max_hp, lm->build_progress_ticks, lm->build_total_ticks);
                        const int32_t delta = std::max(0, next_target - prev_target);
                        lm->hp = std::min(lm->max_hp, lm->hp + delta);
                    }
                    if (front.remaining_ticks == 0u || lm->build_progress_ticks >= lm->build_total_ticks) {
                        complete_building(*lm);
                        b = find_entity_mut(bid);
                        if (!b || !b->alive || b->train_queue.empty()) continue;
                        b->train_queue.front().remaining_ticks = 0u;
                    }
                }
                b = find_entity_mut(bid);
                if (!b || !b->alive || b->train_queue.empty()) continue;
            } else {
                if (front.remaining_ticks > 0u) {
                    --front.remaining_ticks;
                }
            }

            if (b->train_queue.front().remaining_ticks == 0u) {
                const TrainOrder done = b->train_queue.front();
                b->train_queue.erase(b->train_queue.begin());

                if (done.is_tech) {
                    if (done.slot < 64u) {
                        players_[p].tech_unlocked_mask |= (1ULL << done.slot);
                        if (const TechDef* tdef = ruleset_.find_tech(done.slot)) {
                            apply_tech_to_existing_entities(p, *tdef);
                            if (tdef->effect_type == TechEffectType::AgeUpLandmark) {
                                const uint8_t target_age = static_cast<uint8_t>(tdef->effect_value);
                                if (players_[p].age < target_age) {
                                    players_[p].age = target_age;
                                }
                            }
                        }
                    }
                } else {
                    if (players_[p].queued_pop >= done.pop_reserved) {
                        players_[p].queued_pop -= done.pop_reserved;
                    } else {
                        players_[p].queued_pop = 0u;
                    }
                    if (const UnitDef* udef = ruleset_.find_unit(done.slot)) {
                        const NavLayer u_layer = ((udef->attr_flags & ATTR_NAVAL) != 0u)
                                                     ? NavLayer::Water
                                                     : NavLayer::Land;
                        const uint16_t start_x = b->has_rally
                            ? b->rally_x
                            : static_cast<uint16_t>(std::min<int32_t>(map_w_ - 1, b->tile_x + b->footprint_w));
                        const uint16_t start_y = b->has_rally
                            ? b->rally_y
                            : static_cast<uint16_t>(std::min<int32_t>(map_h_ - 1, b->tile_y + b->footprint_h / 2));
                        uint16_t sx = start_x;
                        uint16_t sy = start_y;
                        find_nearest_passable_tile(
                            static_cast<uint16_t>(std::min<int32_t>(map_w_ - 1, b->tile_x + b->footprint_w / 2)),
                            static_cast<uint16_t>(std::min<int32_t>(map_h_ - 1, b->tile_y + b->footprint_h / 2)),
                            u_layer, player_ally_mask(p), sx, sy, 10u);

                        const bool has_r = b->has_rally;
                        const uint16_t rx = b->rally_x;
                        const uint16_t ry = b->rally_y;

                        Entity& unit = spawn_entity(EntityKind::Unit, p, done.slot, u_layer,
                                                    Fixed32::from_int(sx) + Fixed32::half(),
                                                    Fixed32::from_int(sy) + Fixed32::half());
                        players_[p].pop += udef->pop_cost;

                        // Apply existing tech bonuses to newly spawned unit
                        int32_t extra_hp = 0;
                        if (done.slot == 0u) extra_hp += tech_sum(p, TechEffectType::VillagerHp);
                        if (done.slot == 9u) extra_hp += tech_sum(p, TechEffectType::MonkHp);
                        if (udef->is_cavalry) {
                            extra_hp += (udef->max_hp * tech_sum(p, TechEffectType::Biology)) / 100;
                        }
                        if (udef->is_siege) {
                            extra_hp += (udef->max_hp * tech_sum(p, TechEffectType::SiegeHp)) / 100;
                        }
                        unit.max_hp += extra_hp;
                        unit.hp = unit.max_hp;
                        unit.melee_armor += tech_sum(p, TechEffectType::MeleeArm);
                        unit.ranged_armor += tech_sum(p, TechEffectType::RangedArm);
                        if ((udef->attr_flags & ATTR_NAVAL) != 0u) {
                            const int32_t sarm = tech_sum(p, TechEffectType::ShipArmor);
                            unit.melee_armor += sarm;
                            unit.ranged_armor += sarm;
                        }

                        if (has_r && (rx != sx || ry != sy)) {
                            unit.order_type = OrderType::Move;
                            unit.order_x = rx;
                            unit.order_y = ry;
                            unit.nav_goal_x = rx;
                            unit.nav_goal_y = ry;
                            unit.nav_goal_layer = u_layer;
                        }
                    }
                }
            }
        }
    }

    // 3. Unit economy ticks (Build, Repair, Gather, DropOff, Pro Scouts, Trade)
    unit_ids_scratch_.clear();
    unit_ids_scratch_.reserve(entities_.size());
    for (const Entity& e : entities_) {
        if (e.alive && e.kind == EntityKind::Unit && e.garrisoned_in_id == 0u) {
            unit_ids_scratch_.push_back(e.id);
        }
    }

    const Fixed32 interact_range = Fixed32::from_ratio(7, 4); // 1.75 tiles
    const uint64_t interact_r2 = static_cast<uint64_t>(interact_range.raw()) *
                                 static_cast<uint64_t>(interact_range.raw());

    for (EntityID uid : unit_ids_scratch_) {
        Entity* u = find_entity_mut(uid);
        if (!u || !u->alive || u->garrisoned_in_id != 0u) continue;
        const PlayerSlot p = u->owner_slot;
        if (p >= player_count_) continue;

        // --- BUILD ---
        if (u->order_type == OrderType::Build) {
            Entity* target = find_entity_mut(u->order_target_id);
            if (!target || !target->alive || target->kind != EntityKind::Building || target->is_built) {
                // Auto-chain to adjacent unfinished friendly wall/building within 3 tiles
                const UnitDef* u_def = ruleset_.find_unit(u->def_idx);
                EntityID next_bp = 0u;
                uint64_t best_d2 = static_cast<uint64_t>(3 * Fixed32::kScale) * static_cast<uint64_t>(3 * Fixed32::kScale);
                for (EntityID cbid : bldg_ids_scratch_) {
                    const Entity* cp = find_entity(cbid);
                    if (!cp) continue;
                    const Entity& cand = *cp;
                    if (cand.alive && cand.owner_slot == p && cand.kind == EntityKind::Building && !cand.is_built) {
                        const BuildingDef* obdef = ruleset_.find_building(cand.def_idx);
                        const bool other_field_siege = (obdef != nullptr && obdef->spawns_unit_slot != 255u);
                        const bool eligible = other_field_siege
                                                  ? (u_def != nullptr && (u_def->attr_flags & ATTR_FIELD_BUILD_SIEGE) != 0u)
                                                  : (u->def_idx == 0u);
                        if (!eligible) continue;
                        const uint64_t d2 = detail::dist2_to_entity_edge_raw(u->x, u->y, cand);
                        if (d2 < best_d2 || (d2 == best_d2 && cand.id > next_bp)) {
                            best_d2 = d2;
                            next_bp = cand.id;
                        }
                    }
                }
                if (next_bp != 0u) {
                    const Entity* nb = find_entity(next_bp);
                    u->order_target_id = next_bp;
                    u->nav_goal_x = nb->tile_x;
                    u->nav_goal_y = nb->tile_y;
                    u->nav_goal_layer = NavLayer::Land;
                } else {
                    u->order_type = OrderType::None;
                    u->order_target_id = 0u;
                }
                continue;
            }
            const uint64_t d2 = detail::dist2_to_entity_edge_raw(u->x, u->y, *target);
            if (d2 <= interact_r2) {
                u->vx = Fixed32::zero();
                u->vy = Fixed32::zero();
                if (target->build_progress_ticks < target->build_total_ticks) {
                    const int32_t prev_target = progress_hp(target->max_hp, target->build_progress_ticks, target->build_total_ticks);
                    ++target->build_progress_ticks;
                    const int32_t next_target = progress_hp(target->max_hp, target->build_progress_ticks, target->build_total_ticks);
                    const int32_t delta = std::max(0, next_target - prev_target);
                    target->hp = std::min(target->max_hp, target->hp + delta);
                }
                if (target->build_progress_ticks >= target->build_total_ticks) {
                    complete_building(*target);
                }
            }
            continue;
        }

        // --- REPAIR ---
        if (u->order_type == OrderType::Repair && u->def_idx == 0u) {
            Entity* target = find_entity_mut(u->order_target_id);
            if (!target || !target->alive || !is_ally_or_self(p, target->owner_slot) ||
                target->hp >= target->max_hp) {
                u->order_type = OrderType::None;
                u->order_target_id = 0u;
                continue;
            }
            const uint64_t d2 = detail::dist2_to_entity_edge_raw(u->x, u->y, *target);
            if (d2 <= interact_r2) {
                u->vx = Fixed32::zero();
                u->vy = Fixed32::zero();
                const uint8_t repair_res = (target->kind == EntityKind::Building &&
                                            (target->def_idx == 16u ||
                                             (target->def_idx >= 26u && target->def_idx <= 29u)))
                                               ? static_cast<uint8_t>(RES_STONE)
                                               : static_cast<uint8_t>(RES_WOOD);
                if ((tick_ % 8u) == 0u) {
                    if (players_[p].resources[repair_res] <= 0) {
                        continue;
                    }
                    --players_[p].resources[repair_res];
                }
                target->hp = std::min(target->max_hp, target->hp + 4);
                if (target->hp >= target->max_hp) {
                    u->order_type = OrderType::None;
                    u->order_target_id = 0u;
                }
            }
            continue;
        }

        // --- PRO SCOUTS (Scout carrying or picking up Deer/DeerCarcass) ---
        if (u->def_idx == 1u && u->order_type == OrderType::GatherInteract) {
            if (!has_tech(p, 16u)) {
                u->order_type = OrderType::None;
                u->order_target_id = 0u;
                continue;
            }
            if (u->carrying_carcass) {
                if (u->order_target_id != 0u) {
                    Entity* target = find_entity_mut(u->order_target_id);
                    if (!target || !target->alive || target->owner_slot != p ||
                        target->kind != EntityKind::Building || !target->is_built ||
                        (target->def_idx != 0u && target->def_idx != 3u)) {
                        u->order_type = OrderType::None;
                        u->order_target_id = 0u;
                        continue;
                    }
                    const uint64_t d2 = detail::dist2_to_entity_edge_raw(u->x, u->y, *target);
                    if (d2 <= interact_r2) {
                        const uint16_t food_amt = u->carcass_food_amount;
                        u->carrying_carcass = false;
                        u->carcass_food_amount = 0u;
                        u->order_type = OrderType::None;
                        u->order_target_id = 0u;
                        uint16_t cx = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, u->x.floor_int())));
                        uint16_t cy = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, u->y.floor_int())));
                        find_nearest_passable_tile(cx, cy, NavLayer::Land, player_ally_mask(p), cx, cy, 4u);
                        Entity& carcass = spawn_entity(EntityKind::DeerCarcass, kNeutralSlot, 0u, NavLayer::Land,
                                                       Fixed32::from_int(cx) + Fixed32::half(),
                                                       Fixed32::from_int(cy) + Fixed32::half());
                        carcass.hp = 50;
                        carcass.max_hp = 50;
                        carcass.resource_amount = static_cast<int32_t>(food_amt);
                    }
                } else {
                    const Fixed32 gx = Fixed32::from_int(u->order_x) + Fixed32::half();
                    const Fixed32 gy = Fixed32::from_int(u->order_y) + Fixed32::half();
                    if (detail::dist2_raw_pts(u->x, u->y, gx, gy) <= interact_r2) {
                        const uint16_t food_amt = u->carcass_food_amount;
                        u->carrying_carcass = false;
                        u->carcass_food_amount = 0u;
                        u->order_type = OrderType::None;
                        u->order_target_id = 0u;
                        uint16_t cx = u->order_x;
                        uint16_t cy = u->order_y;
                        if (!find_nearest_passable_tile(cx, cy, NavLayer::Land, player_ally_mask(p), cx, cy, 4u)) {
                            cx = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, u->x.floor_int())));
                            cy = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, u->y.floor_int())));
                            find_nearest_passable_tile(cx, cy, NavLayer::Land, player_ally_mask(p), cx, cy, 4u);
                        }
                        Entity& carcass = spawn_entity(EntityKind::DeerCarcass, kNeutralSlot, 0u, NavLayer::Land,
                                                       Fixed32::from_int(cx) + Fixed32::half(),
                                                       Fixed32::from_int(cy) + Fixed32::half());
                        carcass.hp = 50;
                        carcass.max_hp = 50;
                        carcass.resource_amount = static_cast<int32_t>(food_amt);
                    }
                }
                continue;
            }
            if (!u->carrying_carcass) {
                Entity* target = find_entity_mut(u->order_target_id);
                if (!target || !target->alive ||
                    (target->kind != EntityKind::Deer && target->kind != EntityKind::DeerCarcass)) {
                    u->order_type = OrderType::None;
                    u->order_target_id = 0u;
                    continue;
                }
                const uint64_t d2 = detail::dist2_raw_pts(u->x, u->y, target->x, target->y);
                if (d2 <= interact_r2) {
                    u->carrying_carcass = true;
                    u->carcass_food_amount = static_cast<uint16_t>(std::max(1, target->resource_amount));
                    target->alive = false;
                    target->hp = 0;

                    // Find nearest friendly TC or Mill
                    EntityID drop_id = 0u;
                    uint64_t best_d2 = UINT64_MAX;
                    for (const Entity& d : entities_) {
                        if (d.alive && d.owner_slot == p && d.kind == EntityKind::Building && d.is_built &&
                            (d.def_idx == 0u || d.def_idx == 3u)) {
                            const uint64_t dd2 = detail::dist2_to_entity_edge_raw(u->x, u->y, d);
                            if (dd2 < best_d2 || (dd2 == best_d2 && d.id < drop_id)) {
                                best_d2 = dd2;
                                drop_id = d.id;
                            }
                        }
                    }
                    if (drop_id != 0u) {
                        const Entity* db = find_entity(drop_id);
                        u->order_type = OrderType::DropOff;
                        u->order_target_id = drop_id;
                        u->nav_goal_x = db->tile_x;
                        u->nav_goal_y = db->tile_y;
                        u->nav_goal_layer = NavLayer::Land;
                    } else {
                        u->order_type = OrderType::None;
                        u->order_target_id = 0u;
                    }
                }
            }
            continue;
        }

        // --- DROP OFF ---
        if (u->order_type == OrderType::DropOff) {
            Entity* drop = find_entity_mut(u->order_target_id);
            if (!drop || !drop->alive || !drop->is_built) {
                u->order_type = OrderType::None;
                u->order_target_id = 0u;
                continue;
            }
            const uint64_t d2 = detail::dist2_to_entity_edge_raw(u->x, u->y, *drop);
            if (d2 <= interact_r2) {
                if (u->def_idx == 1u && u->carrying_carcass) {
                    const uint16_t food_amt = u->carcass_food_amount;
                    u->carrying_carcass = false;
                    u->carcass_food_amount = 0u;
                    u->order_type = OrderType::None;
                    u->order_target_id = 0u;
                    uint16_t cx = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, u->x.floor_int())));
                    uint16_t cy = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, u->y.floor_int())));
                    find_nearest_passable_tile(cx, cy, NavLayer::Land, player_ally_mask(p), cx, cy, 4u);
                    Entity& carcass = spawn_entity(EntityKind::DeerCarcass, kNeutralSlot, 0u, NavLayer::Land,
                                                   Fixed32::from_int(cx) + Fixed32::half(),
                                                   Fixed32::from_int(cy) + Fixed32::half());
                    carcass.hp = 50;
                    carcass.max_hp = 50;
                    carcass.resource_amount = static_cast<int32_t>(food_amt);
                    continue;
                }

                if (u->carry_amount > 0 && u->carry_type < RES_COUNT) {
                    grant_resource(p, u->carry_type, u->carry_amount);
                    u->carry_amount = 0;
                    u->carry_type = 255u;
                }
                // Resume gathering at previous target
                if (u->gather_res_kind != 0u) {
                    u->order_type = OrderType::GatherInteract;
                    u->nav_goal_x = u->gather_target_x;
                    u->nav_goal_y = u->gather_target_y;
                    u->nav_goal_layer = u->layer;
                    if (u->gather_res_kind == 2u) {
                        // Entity-based gather (farm / sheep / carcass)
                        // order_target_id may have been overwritten by drop_id, so find nearest or farm at gather_target_x/y
                        EntityID res_eid = 0u;
                        const Tile& gt = tile(u->gather_target_x, u->gather_target_y);
                        if (gt.occupant_building_id != 0u) {
                            res_eid = gt.occupant_building_id;
                        } else {
                            uint64_t best_d2 = static_cast<uint64_t>(4 * Fixed32::kScale) * static_cast<uint64_t>(4 * Fixed32::kScale);
                            for (const Entity& cand : entities_) {
                                if (cand.alive && (cand.kind == EntityKind::Sheep || cand.kind == EntityKind::DeerCarcass ||
                                                   cand.kind == EntityKind::Deer || cand.kind == EntityKind::Boar) &&
                                    cand.resource_amount > 0) {
                                    const uint64_t cd2 = detail::dist2_raw_pts(
                                        Fixed32::from_int(u->gather_target_x) + Fixed32::half(),
                                        Fixed32::from_int(u->gather_target_y) + Fixed32::half(),
                                        cand.x, cand.y);
                                    if (cd2 < best_d2) {
                                        best_d2 = cd2;
                                        res_eid = cand.id;
                                    }
                                }
                            }
                        }
                        u->order_target_id = res_eid;
                        u->order_x = u->gather_target_x;
                        u->order_y = u->gather_target_y;
                    } else {
                        u->order_target_id = 0u;
                        u->order_x = u->gather_target_x;
                        u->order_y = u->gather_target_y;
                    }
                } else {
                    u->order_type = OrderType::None;
                    u->order_target_id = 0u;
                }
            }
            continue;
        }

        // --- GATHER (Villager 0 & Fishing Boat 17) ---
        if ((u->def_idx == 0u || u->def_idx == 17u) && u->order_type == OrderType::GatherInteract) {
            const uint8_t carry_cap = (u->def_idx == 0u)
                                          ? static_cast<uint8_t>(kBaseVillagerCarryCap + tech_sum(p, TechEffectType::CarryCap))
                                          : 15u;

            auto start_dropoff = [&](uint8_t rtype) {
                EntityID best_drop = 0u;
                uint64_t best_d2 = UINT64_MAX;
                for (EntityID cbid : bldg_ids_scratch_) {
                    const Entity* cp = find_entity(cbid);
                    if (!cp) continue;
                    const Entity& cand = *cp;
                    if (!cand.alive || cand.owner_slot != p || cand.kind != EntityKind::Building || !cand.is_built) {
                        continue;
                    }
                    const BuildingDef* bdef = ruleset_.find_building(cand.def_idx);
                    if (!bdef || !building_accepts_resource(*bdef, rtype)) {
                        continue;
                    }
                    if (u->def_idx == 17u && cand.def_idx != 14u) { // Fishing Boat drops at Dock only
                        continue;
                    }
                    const uint64_t dd2 = detail::dist2_to_entity_edge_raw(u->x, u->y, cand);
                    if (dd2 < best_d2 || (dd2 == best_d2 && cand.id < best_drop)) {
                        best_d2 = dd2;
                        best_drop = cand.id;
                    }
                }
                if (best_drop != 0u) {
                    const Entity* db = find_entity(best_drop);
                    u->order_type = OrderType::DropOff;
                    u->order_target_id = best_drop;
                    u->nav_goal_x = db->tile_x;
                    u->nav_goal_y = db->tile_y;
                    u->nav_goal_layer = u->layer;
                } else {
                    u->order_type = OrderType::None;
                    u->order_target_id = 0u;
                }
            };

            if (u->carry_amount >= static_cast<int32_t>(carry_cap) && u->carry_type < RES_COUNT) {
                start_dropoff(u->carry_type);
                continue;
            }

            // Check entity target first (Farm, Sheep, Deer, DeerCarcass, Boar)
            if (u->order_target_id != 0u) {
                Entity* target = find_entity_mut(u->order_target_id);
                if (!target || !target->alive) {
                    u->order_target_id = 0u;
                    if (u->carry_amount > 0 && u->carry_type < RES_COUNT) {
                        start_dropoff(u->carry_type);
                    } else {
                        u->order_type = OrderType::None;
                    }
                    continue;
                }

                if (target->kind == EntityKind::Building && target->def_idx == 2u && target->is_built) {
                    // Owned Farm
                    u->gather_res_kind = 2u;
                    u->gather_target_x = target->tile_x;
                    u->gather_target_y = target->tile_y;
                    const uint64_t d2 = detail::dist2_to_entity_edge_raw(u->x, u->y, *target);
                    if (d2 <= interact_r2) {
                        u->vx = Fixed32::zero();
                        u->vy = Fixed32::zero();
                        if (u->carry_type != RES_FOOD) {
                            u->carry_type = RES_FOOD;
                            u->carry_amount = 0;
                        }
                        const int32_t pct = tech_sum(p, TechEffectType::FoodGather);
                        const uint16_t rate = static_cast<uint16_t>(std::max<int32_t>(1, 80 + (80 * pct) / 100));
                        u->gather_accum += rate;
                        while (u->gather_accum >= kGatherScale && u->carry_amount < static_cast<int32_t>(carry_cap)) {
                            u->gather_accum -= kGatherScale;
                            ++u->carry_amount;
                        }
                        if (u->carry_amount >= static_cast<int32_t>(carry_cap)) {
                            start_dropoff(RES_FOOD);
                        }
                    }
                    continue;
                }

                if (target->kind == EntityKind::Deer || target->kind == EntityKind::Boar) {
                    // Kill/hunt first
                    const uint64_t d2 = detail::dist2_raw_pts(u->x, u->y, target->x, target->y);
                    if (d2 <= interact_r2) {
                        u->vx = Fixed32::zero();
                        u->vy = Fixed32::zero();
                        if (u->attack_cd_ticks == 0u) {
                            u->attack_cd_ticks = 24u;
                            const int32_t dmg = (target->kind == EntityKind::Deer) ? 50 : 12;
                            target->hp -= dmg;
                            if (target->kind == EntityKind::Boar && target->hp > 0) {
                                target->order_type = OrderType::AttackTarget;
                                target->order_target_id = u->id;
                            }
                            if (target->hp <= 0) {
                                const int32_t food_amt = (target->resource_amount > 0)
                                                             ? target->resource_amount
                                                             : ((target->kind == EntityKind::Boar) ? 2000 : 350);
                                target->kind = EntityKind::DeerCarcass;
                                target->hp = 50;
                                target->max_hp = 50;
                                target->resource_amount = food_amt;
                                target->order_type = OrderType::None;
                                target->order_target_id = 0u;
                            }
                        }
                    }
                    continue;
                }

                if (target->kind == EntityKind::Sheep || target->kind == EntityKind::DeerCarcass) {
                    u->gather_res_kind = 2u;
                    u->gather_target_x = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, target->x.floor_int())));
                    u->gather_target_y = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, target->y.floor_int())));
                    const uint64_t d2 = detail::dist2_raw_pts(u->x, u->y, target->x, target->y);
                    if (d2 <= interact_r2) {
                        u->vx = Fixed32::zero();
                        u->vy = Fixed32::zero();
                        if (u->carry_type != RES_FOOD) {
                            u->carry_type = RES_FOOD;
                            u->carry_amount = 0;
                        }
                        const int32_t pct = tech_sum(p, TechEffectType::FoodGather);
                        const uint16_t rate = static_cast<uint16_t>(std::max<int32_t>(1, 100 + (100 * pct) / 100));
                        u->gather_accum += rate;
                        while (u->gather_accum >= kGatherScale &&
                               u->carry_amount < static_cast<int32_t>(carry_cap) &&
                               target->resource_amount > 0) {
                            u->gather_accum -= kGatherScale;
                            ++u->carry_amount;
                            --target->resource_amount;
                        }
                        if (target->resource_amount <= 0) {
                            target->alive = false;
                            target->hp = 0;
                        }
                        if (u->carry_amount >= static_cast<int32_t>(carry_cap) || target->resource_amount <= 0) {
                            if (u->carry_amount > 0) {
                                start_dropoff(RES_FOOD);
                            }
                        }
                    }
                    continue;
                }
            }

            // Tile-based resource gathering (Tree, BerryBush, GoldMine, StoneMine, FishShore, FishDeep)
            if (in_bounds(u->order_x, u->order_y)) {
                Tile& rt = tile_mut(u->order_x, u->order_y);
                uint8_t rtype = resource_for_tile_res(rt.resource_type);
                if (rtype == 255u || rt.resource_amount == 0u) {
                    // Search small radius for matching tile resource
                    bool found_adj = false;
                    for (int32_t r = 1; r <= 4 && !found_adj; ++r) {
                        for (int32_t dy = -r; dy <= r && !found_adj; ++dy) {
                            for (int32_t dx = -r; dx <= r; ++dx) {
                                const int32_t nx = static_cast<int32_t>(u->order_x) + dx;
                                const int32_t ny = static_cast<int32_t>(u->order_y) + dy;
                                if (!in_bounds(nx, ny)) continue;
                                const Tile& nt = tile(static_cast<uint16_t>(nx), static_cast<uint16_t>(ny));
                                if (nt.resource_type != TileResourceType::None && nt.resource_amount > 0u) {
                                    const uint8_t nt_res = resource_for_tile_res(nt.resource_type);
                                    if (u->def_idx == 17u && nt_res != RES_FOOD) continue;
                                    if (u->carry_type == 255u || u->carry_type == nt_res) {
                                        u->order_x = static_cast<uint16_t>(nx);
                                        u->order_y = static_cast<uint16_t>(ny);
                                        u->nav_goal_x = u->order_x;
                                        u->nav_goal_y = u->order_y;
                                        found_adj = true;
                                        break;
                                    }
                                }
                            }
                        }
                    }
                    if (!found_adj) {
                        if (u->carry_amount > 0 && u->carry_type < RES_COUNT) {
                            start_dropoff(u->carry_type);
                        } else {
                            u->order_type = OrderType::None;
                            u->order_target_id = 0u;
                        }
                        continue;
                    }
                }

                Tile& gt = tile_mut(u->order_x, u->order_y);
                rtype = resource_for_tile_res(gt.resource_type);
                u->gather_res_kind = 1u;
                u->gather_target_x = u->order_x;
                u->gather_target_y = u->order_y;

                const Fixed32 rcx = Fixed32::from_int(u->order_x) + Fixed32::half();
                const Fixed32 rcy = Fixed32::from_int(u->order_y) + Fixed32::half();
                const uint64_t d2 = detail::dist2_raw_pts(u->x, u->y, rcx, rcy);
                if (d2 <= interact_r2) {
                    u->vx = Fixed32::zero();
                    u->vy = Fixed32::zero();
                    if (u->carry_type != rtype) {
                        u->carry_type = rtype;
                        u->carry_amount = 0;
                    }

                    int32_t pct = 0;
                    uint16_t base_rate = 80u;
                    if (u->def_idx == 17u) {
                        base_rate = (gt.resource_type == TileResourceType::FishDeep) ? 120u : 90u;
                        pct = tech_sum(p, TechEffectType::FishGather);
                    } else if (rtype == RES_FOOD) {
                        pct = tech_sum(p, TechEffectType::FoodGather);
                    } else if (rtype == RES_WOOD) {
                        pct = tech_sum(p, TechEffectType::WoodGather);
                    } else {
                        pct = tech_sum(p, TechEffectType::MiningGather);
                    }

                    const int32_t br = static_cast<int32_t>(base_rate);
                    const uint16_t rate = static_cast<uint16_t>(std::max<int32_t>(1, br + (br * pct) / 100));
                    u->gather_accum += rate;
                    while (u->gather_accum >= kGatherScale &&
                           u->carry_amount < static_cast<int32_t>(carry_cap) &&
                           gt.resource_amount > 0u) {
                        u->gather_accum -= kGatherScale;
                        ++u->carry_amount;
                        --gt.resource_amount;
                    }
                    if (gt.resource_amount == 0u) {
                        gt.resource_type = TileResourceType::None;
                        // Restore Land passability when tree/mine/berry depletes
                        if (gt.terrain == TileTerrain::Land || gt.terrain == TileTerrain::Ramp) {
                            if (gt.occupant_building_id == 0u) {
                                const uint8_t fl = static_cast<uint8_t>(
                                    nav_grid_.tile_flags(u->order_x, u->order_y) | aoa::nav::TILE_PASS_LAND);
                                nav_grid_.set_tile_flags(u->order_x, u->order_y, fl, 255u);
                            }
                        }
                    }
                    if (u->carry_amount >= static_cast<int32_t>(carry_cap) || gt.resource_amount == 0u) {
                        if (u->carry_amount > 0) {
                            start_dropoff(rtype);
                        }
                    }
                }
            }
            continue;
        }

        // --- TRADER (16) & TRADE SHIP (18) ---
        if ((u->def_idx == 16u || u->def_idx == 18u) && u->order_type == OrderType::Trade) {
            const EntityID dst_id = u->trade_returning ? u->trade_home_id : u->trade_target_id;
            Entity* dst = find_entity_mut(dst_id);
            if (!dst || !dst->alive) {
                u->order_type = OrderType::None;
                u->order_target_id = 0u;
                continue;
            }
            const uint64_t d2 = detail::dist2_to_entity_edge_raw(u->x, u->y, *dst);
            const Fixed32 trade_reach = Fixed32::from_ratio(9, 4); // 2.25 tiles
            if (d2 <= static_cast<uint64_t>(trade_reach.raw()) * static_cast<uint64_t>(trade_reach.raw())) {
                if (!u->trade_returning) {
                    const Entity* home = find_entity(u->trade_home_id);
                    int32_t gold_amt = 25;
                    if (home && home->alive) {
                        const Fixed32 dist = detail::dist_fx(home->x, home->y, dst->x, dst->y);
                        gold_amt = std::max(10, std::min(200, (dist.floor_int() * 3) / 2));
                    }
                    u->carry_type = RES_GOLD;
                    u->carry_amount = gold_amt;
                    u->trade_returning = true;
                    if (home && home->alive) {
                        u->nav_goal_x = (home->kind == EntityKind::Building)
                                            ? home->tile_x
                                            : static_cast<uint16_t>(home->x.floor_int());
                        u->nav_goal_y = (home->kind == EntityKind::Building)
                                            ? home->tile_y
                                            : static_cast<uint16_t>(home->y.floor_int());
                    }
                } else {
                    if (u->carry_amount > 0) {
                        grant_resource(p, RES_GOLD, u->carry_amount);
                        u->carry_amount = 0;
                    }
                    u->trade_returning = false;
                    if (const Entity* tgt = find_entity(u->trade_target_id)) {
                        u->nav_goal_x = (tgt->kind == EntityKind::Building)
                                            ? tgt->tile_x
                                            : static_cast<uint16_t>(tgt->x.floor_int());
                        u->nav_goal_y = (tgt->kind == EntityKind::Building)
                                            ? tgt->tile_y
                                            : static_cast<uint16_t>(tgt->y.floor_int());
                    }
                }
            }
            continue;
        }

        // --- MONK (9) Relic Pickup / Deposit / Drop ---
        if (u->def_idx == 9u && u->order_type == OrderType::GatherInteract) {
            if (u->order_target_id == 0u) {
                if (u->carrying_relic_id != 0u) {
                    const Fixed32 gx = Fixed32::from_int(u->order_x) + Fixed32::half();
                    const Fixed32 gy = Fixed32::from_int(u->order_y) + Fixed32::half();
                    if (detail::dist2_raw_pts(u->x, u->y, gx, gy) <= interact_r2) {
                        uint16_t dx = u->order_x;
                        uint16_t dy = u->order_y;
                        if (!find_nearest_passable_tile(u->order_x, u->order_y, NavLayer::Land, 0xFFu, dx, dy, 4u)) {
                            dx = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, u->x.floor_int())));
                            dy = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, u->y.floor_int())));
                            find_nearest_passable_tile(dx, dy, NavLayer::Land, 0xFFu, dx, dy, 4u);
                        }
                        if (Entity* relic = find_entity_mut(u->carrying_relic_id)) {
                            relic->garrisoned_in_id = 0u;
                            relic->layer = NavLayer::Land;
                            relic->x = Fixed32::from_int(dx) + Fixed32::half();
                            relic->y = Fixed32::from_int(dy) + Fixed32::half();
                        }
                        u->carrying_relic_id = 0u;
                        u->order_type = OrderType::None;
                        u->order_target_id = 0u;
                    }
                } else {
                    u->order_type = OrderType::None;
                    u->order_target_id = 0u;
                }
                continue;
            }
            Entity* target = find_entity_mut(u->order_target_id);
            if (!target || !target->alive) {
                u->order_type = OrderType::None;
                u->order_target_id = 0u;
                continue;
            }
            const uint64_t d2 = detail::dist2_to_entity_edge_raw(u->x, u->y, *target);
            if (d2 <= interact_r2) {
                if (target->kind == EntityKind::Relic && target->garrisoned_in_id == 0u && u->carrying_relic_id == 0u) {
                    u->carrying_relic_id = target->id;
                    target->garrisoned_in_id = u->id;
                    u->order_type = OrderType::None;
                    u->order_target_id = 0u;
                } else if (target->kind == EntityKind::Building && target->def_idx == 12u &&
                           target->owner_slot == p && target->is_built && u->carrying_relic_id != 0u) {
                    if (Entity* relic = find_entity_mut(u->carrying_relic_id)) {
                        relic->garrisoned_in_id = target->id;
                        target->garrison_ids.push_back(relic->id);
                    }
                    u->carrying_relic_id = 0u;
                    u->order_type = OrderType::None;
                    u->order_target_id = 0u;
                } else if (target->kind == EntityKind::SacredSite) {
                    u->order_type = OrderType::None;
                    u->order_target_id = 0u;
                } else if (u->carrying_relic_id != 0u) {
                    uint16_t dx = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, u->x.floor_int())));
                    uint16_t dy = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, u->y.floor_int())));
                    find_nearest_passable_tile(dx, dy, NavLayer::Land, 0xFFu, dx, dy, 4u);
                    if (Entity* relic = find_entity_mut(u->carrying_relic_id)) {
                        relic->garrisoned_in_id = 0u;
                        relic->layer = NavLayer::Land;
                        relic->x = Fixed32::from_int(dx) + Fixed32::half();
                        relic->y = Fixed32::from_int(dy) + Fixed32::half();
                    }
                    u->carrying_relic_id = 0u;
                    u->order_type = OrderType::None;
                    u->order_target_id = 0u;
                }
            }
            continue;
        }
    }
}

} // namespace sim
} // namespace aoa
