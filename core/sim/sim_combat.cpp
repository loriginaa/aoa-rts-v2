#include "sim/world.hpp"

#include "math/trig_lut.hpp"

#include <algorithm>

namespace aoa {
namespace sim {

namespace {

using aoa::math::Fixed32;
using aoa::nav::NavAgent;
using aoa::nav::NavLayer;
using aoa::nav::SteerOutput;

uint8_t role_priority_for_unit(const UnitDef& u) noexcept {
    if (!u.is_ranged && !u.is_siege && u.slot != 0u && u.slot != 1u && u.slot != 9u && u.slot != 16u) {
        return 0u; // Frontline melee infantry & cavalry
    }
    if (u.is_ranged && !u.is_siege) {
        return 1u; // Ranged infantry
    }
    return 2u; // Siege, monks, villagers, traders, etc.
}

int32_t naval_counter_bonus(uint8_t attacker_slot, const Entity& target) noexcept {
    // Arrow Ship (20) > Demo Ship (21) > War Galley (22) > Arrow Ship (20)
    if (attacker_slot == 20u && target.kind == EntityKind::Unit && target.def_idx == 21u) {
        return 12;
    }
    if (attacker_slot == 21u) {
        if ((target.kind == EntityKind::Unit && target.def_idx == 22u) ||
            target.kind == EntityKind::Building) {
            return kDemoBlastBonus;
        }
        return 0;
    }
    if (attacker_slot == 22u && target.kind == EntityKind::Unit && target.def_idx == 20u) {
        return 25;
    }
    return 0;
}

} // namespace

void World::apply_damage(Entity& target, int32_t amount, DamageType dtype, Entity* attacker) {
    if (!target.alive || amount <= 0) {
        return;
    }
    int32_t armor = 0;
    switch (dtype) {
    case DamageType::Melee:
        armor = target.melee_armor;
        break;
    case DamageType::Ranged:
    case DamageType::Siege:
        armor = target.ranged_armor;
        break;
    case DamageType::Fire:
        armor = target.fire_armor;
        break;
    }
    const int32_t final_dmg = std::max(1, amount - armor);
    target.hp = std::max(0, target.hp - final_dmg);
    target.last_hit_tick = tick_;

    if (attacker != nullptr && attacker->in_stealth) {
        attacker->stealth_revealed_until_tick = tick_ + kStealthRevealDurationTicks;
    }

    if (target.hp <= 0) {
        target.alive = false;
    }
}

void World::assign_formation_offsets(const std::vector<EntityID>& ids,
                                     uint16_t goal_x,
                                     uint16_t goal_y,
                                     AoaFormation form) {
    struct FormUnit {
        EntityID id = 0u;
        uint8_t role = 2u;
    };
    std::vector<FormUnit> units;
    units.reserve(ids.size());

    int64_t sum_x = 0;
    int64_t sum_y = 0;
    for (EntityID id : ids) {
        const Entity* e = find_entity(id);
        if (!e || !e->alive || e->kind != EntityKind::Unit || e->garrisoned_in_id != 0u) {
            continue;
        }
        const UnitDef* udef = ruleset_.find_unit(e->def_idx);
        const uint8_t role = udef ? role_priority_for_unit(*udef) : 2u;
        units.push_back(FormUnit{id, role});
        sum_x += e->x.raw();
        sum_y += e->y.raw();
    }
    if (units.empty()) {
        return;
    }

    std::sort(units.begin(), units.end(),
              [](const FormUnit& a, const FormUnit& b) {
                  if (a.role != b.role) return a.role < b.role;
                  return a.id < b.id;
              });

    const int64_t avg_x = sum_x / static_cast<int64_t>(units.size());
    const int64_t avg_y = sum_y / static_cast<int64_t>(units.size());
    const int64_t gx_raw = static_cast<int64_t>(Fixed32::from_int(goal_x).raw() + Fixed32::half().raw());
    const int64_t gy_raw = static_cast<int64_t>(Fixed32::from_int(goal_y).raw() + Fixed32::half().raw());
    const uint16_t heading = aoa::math::atan2_brad(
        Fixed32::saturate_i32(gy_raw - avg_y),
        Fixed32::saturate_i32(gx_raw - avg_x));

    const Fixed32 cos_h = aoa::math::cos_brad(heading);
    const Fixed32 sin_h = aoa::math::sin_brad(heading);

    const size_t n = units.size();
    const uint32_t root_n = aoa::math::isqrt64(static_cast<uint64_t>(n));
    size_t cols = std::max<size_t>(1u, root_n);
    Fixed32 spacing = Fixed32::from_ratio(11, 10); // 1.1 tiles

    if (form == AOA_FORM_LINE) {
        cols = std::min(n, std::max<size_t>(4u, static_cast<size_t>(root_n) * 2u));
        spacing = Fixed32::from_ratio(11, 10);
    } else if (form == AOA_FORM_SPREAD) {
        cols = std::min(n, std::max<size_t>(3u, static_cast<size_t>(root_n) * 2u));
        spacing = Fixed32::from_ratio(22, 10);
    } else if (form == AOA_FORM_BOX) {
        cols = std::max<size_t>(1u, root_n);
        spacing = Fixed32::from_ratio(115, 100);
    } else if (form == AOA_FORM_WEDGE) {
        spacing = Fixed32::from_ratio(12, 10);
    }

    const size_t rows = (form == AOA_FORM_WEDGE) ? n : ((n + cols - 1u) / cols);

    for (size_t idx = 0u; idx < n; ++idx) {
        Fixed32 fwd = Fixed32::zero();
        Fixed32 right = Fixed32::zero();

        if (form == AOA_FORM_WEDGE) {
            // Triangular wedge: row r has (r + 1) units
            size_t r = 0u;
            size_t rem = idx;
            while (rem >= r + 1u) {
                rem -= (r + 1u);
                ++r;
            }
            const Fixed32 half_r = Fixed32::from_ratio(static_cast<int64_t>(r), 2);
            fwd = -Fixed32::from_int(static_cast<int32_t>(r)) * spacing;
            right = (Fixed32::from_int(static_cast<int32_t>(rem)) - half_r) * spacing;
        } else {
            const size_t r = idx / cols;
            const size_t c = idx % cols;
            const size_t row_count = (r + 1u == rows) ? (n - r * cols) : cols;
            const Fixed32 half_cols = Fixed32::from_ratio(static_cast<int64_t>(row_count) - 1, 2);
            const Fixed32 half_rows = Fixed32::from_ratio(static_cast<int64_t>(rows) - 1, 2);
            fwd = (half_rows - Fixed32::from_int(static_cast<int32_t>(r))) * spacing;
            right = (Fixed32::from_int(static_cast<int32_t>(c)) - half_cols) * spacing;
        }

        // Rotate (fwd, right) by heading: forward = (cos, sin), right = (-sin, cos)
        const Fixed32 ox = fwd * cos_h - right * sin_h;
        const Fixed32 oy = fwd * sin_h + right * cos_h;

        if (Entity* e = find_entity_mut(units[idx].id)) {
            e->formation = form;
            e->form_offset_x = ox;
            e->form_offset_y = oy;
        }
    }
}

void World::rebuild_combat_grid() {
    combat_grid_w_ = static_cast<uint16_t>((map_w_ + 3u) / 4u);
    combat_grid_h_ = static_cast<uint16_t>((map_h_ + 3u) / 4u);
    const size_t num_cells = static_cast<size_t>(combat_grid_w_) * static_cast<size_t>(combat_grid_h_);
    if (combat_grid_heads_.size() < num_cells) {
        combat_grid_heads_.resize(num_cells, -1);
    }
    if (num_cells > 0u) {
        std::fill_n(combat_grid_heads_.begin(), num_cells, -1);
    }
    combat_grid_entries_.clear();
    combat_grid_entries_.reserve(entities_.size() + 64u);
    if (combat_query_stamp_.size() < entities_.size()) {
        combat_query_stamp_.resize(entities_.size(), 0u);
    }
    if (combat_grid_w_ == 0u || combat_grid_h_ == 0u) {
        return;
    }

    for (uint32_t idx = 0u; idx < static_cast<uint32_t>(entities_.size()); ++idx) {
        const Entity& e = entities_[idx];
        if (!e.alive || e.garrisoned_in_id != 0u || e.owner_slot >= player_count_) {
            continue;
        }
        if (e.kind == EntityKind::Building) {
            const int32_t x0 = static_cast<int32_t>(e.tile_x);
            const int32_t y0 = static_cast<int32_t>(e.tile_y);
            const int32_t x1 = x0 + std::max<int32_t>(1, static_cast<int32_t>(e.footprint_w)) - 1;
            const int32_t y1 = y0 + std::max<int32_t>(1, static_cast<int32_t>(e.footprint_h)) - 1;
            const uint16_t cx0 = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(combat_grid_w_ - 1, x0 >> 2)));
            const uint16_t cy0 = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(combat_grid_h_ - 1, y0 >> 2)));
            const uint16_t cx1 = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(combat_grid_w_ - 1, x1 >> 2)));
            const uint16_t cy1 = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(combat_grid_h_ - 1, y1 >> 2)));
            for (uint16_t cy = cy0; cy <= cy1; ++cy) {
                const size_t row_off = static_cast<size_t>(cy) * static_cast<size_t>(combat_grid_w_);
                for (uint16_t cx = cx0; cx <= cx1; ++cx) {
                    const size_t cell = row_off + static_cast<size_t>(cx);
                    const int32_t eidx = static_cast<int32_t>(combat_grid_entries_.size());
                    combat_grid_entries_.push_back(CombatGridEntry{idx, combat_grid_heads_[cell]});
                    combat_grid_heads_[cell] = eidx;
                }
            }
        } else if (e.kind == EntityKind::Unit) {
            const int32_t tx = std::max<int32_t>(0, std::min<int32_t>(static_cast<int32_t>(map_w_) - 1, e.x.floor_int()));
            const int32_t ty = std::max<int32_t>(0, std::min<int32_t>(static_cast<int32_t>(map_h_) - 1, e.y.floor_int()));
            const uint16_t cx = static_cast<uint16_t>(tx >> 2);
            const uint16_t cy = static_cast<uint16_t>(ty >> 2);
            const size_t cell = static_cast<size_t>(cy) * static_cast<size_t>(combat_grid_w_) +
                                static_cast<size_t>(cx);
            const int32_t eidx = static_cast<int32_t>(combat_grid_entries_.size());
            combat_grid_entries_.push_back(CombatGridEntry{idx, combat_grid_heads_[cell]});
            combat_grid_heads_[cell] = eidx;
        }
    }
}

void World::step_combat_and_abilities() {
    // Snapshot alive IDs in EntityID ascending order
    combat_ids_scratch_.clear();
    combat_ids_scratch_.reserve(entities_.size());
    for (const Entity& e : entities_) {
        if (e.alive) {
            combat_ids_scratch_.push_back(e.id);
        }
    }

    rebuild_combat_grid();

    auto for_each_in_box = [&](int32_t min_tx, int32_t min_ty, int32_t max_tx, int32_t max_ty, auto&& fn) {
        if (combat_grid_w_ == 0u || combat_grid_h_ == 0u) return;
        min_tx = std::max<int32_t>(0, min_tx);
        min_ty = std::max<int32_t>(0, min_ty);
        max_tx = std::min<int32_t>(static_cast<int32_t>(map_w_) - 1, max_tx);
        max_ty = std::min<int32_t>(static_cast<int32_t>(map_h_) - 1, max_ty);
        if (min_tx > max_tx || min_ty > max_ty) return;
        const uint16_t cx0 = static_cast<uint16_t>(min_tx) >> 2;
        const uint16_t cy0 = static_cast<uint16_t>(min_ty) >> 2;
        const uint16_t cx1 = static_cast<uint16_t>(max_tx) >> 2;
        const uint16_t cy1 = static_cast<uint16_t>(max_ty) >> 2;
        ++combat_cur_stamp_;
        if (combat_cur_stamp_ == 0u) {
            std::fill(combat_query_stamp_.begin(), combat_query_stamp_.end(), 0u);
            combat_cur_stamp_ = 1u;
        }
        const uint32_t stamp = combat_cur_stamp_;
        for (uint16_t cy = cy0; cy <= cy1; ++cy) {
            const size_t row_off = static_cast<size_t>(cy) * static_cast<size_t>(combat_grid_w_);
            for (uint16_t cx = cx0; cx <= cx1; ++cx) {
                int32_t cur = combat_grid_heads_[row_off + static_cast<size_t>(cx)];
                while (cur >= 0) {
                    const CombatGridEntry& ge = combat_grid_entries_[static_cast<size_t>(cur)];
                    cur = ge.next;
                    if (combat_query_stamp_[ge.ent_idx] == stamp) continue;
                    combat_query_stamp_[ge.ent_idx] = stamp;
                    if (!fn(entities_[ge.ent_idx])) return;
                }
            }
        }
    };

    // 1. Update cooldowns, stun, charge ready, siege pack timers, bracing
    for (EntityID eid : combat_ids_scratch_) {
        Entity* e = find_entity_mut(eid);
        if (!e || !e->alive) continue;

        if (e->attack_cd_ticks > 0u) --e->attack_cd_ticks;
        if (e->oil_cd_ticks > 0u) --e->oil_cd_ticks;
        if (e->charge_cd_ticks > 0u) --e->charge_cd_ticks;
        if (e->wololo_cooldown_ticks > 0u) --e->wololo_cooldown_ticks;

        if (e->stun_ticks > 0u) {
            --e->stun_ticks;
            if (e->stun_ticks == 0u && e->charge_state == ChargeState::Stunned) {
                e->charge_state = (e->charge_cd_ticks == 0u) ? ChargeState::Ready : ChargeState::None;
            }
        }

        if (e->kind == EntityKind::Unit) {
            const UnitDef* udef = ruleset_.find_unit(e->def_idx);
            if (udef) {
                if ((udef->attr_flags & ATTR_CHARGE) != 0u &&
                    e->stun_ticks == 0u && e->charge_cd_ticks == 0u &&
                    e->charge_state == ChargeState::None) {
                    e->charge_state = ChargeState::Ready;
                }
                if ((udef->attr_flags & ATTR_BRACING) != 0u) {
                    const bool stationary = (e->vx.raw() == 0 && e->vy.raw() == 0) ||
                                            (e->order_type == OrderType::Hold);
                    e->brace_active = (e->stun_ticks == 0u) && stationary;
                }
                if ((udef->attr_flags & ATTR_PACK_UNPACK) != 0u) {
                    if (e->siege_pack_state == SiegePackState::Packing ||
                        e->siege_pack_state == SiegePackState::Unpacking) {
                        if (e->pack_timer_ticks > 0u) {
                            --e->pack_timer_ticks;
                        }
                        if (e->pack_timer_ticks == 0u) {
                            e->siege_pack_state = (e->siege_pack_state == SiegePackState::Packing)
                                                      ? SiegePackState::Packed
                                                      : SiegePackState::Unpacked;
                        }
                    }
                }
            }
        }
    }

    // 2. Monk Wololo, Monk Heal, Building Garrison/Boiling Oil, Unit Combat
    const Fixed32 wololo_radius = Fixed32::from_int(7);
    const uint64_t wololo_r2 = static_cast<uint64_t>(wololo_radius.raw()) * static_cast<uint64_t>(wololo_radius.raw());
    const Fixed32 oil_radius = Fixed32::from_ratio(5, 2); // 2.5 tiles
    const uint64_t oil_r2 = static_cast<uint64_t>(oil_radius.raw()) * static_cast<uint64_t>(oil_radius.raw());
    const Fixed32 torch_range = Fixed32::from_ratio(5, 4); // 1.25 tiles

    for (EntityID eid : combat_ids_scratch_) {
        Entity* e = find_entity_mut(eid);
        if (!e || !e->alive || e->garrisoned_in_id != 0u) continue;

        // --- BUILDINGS: Garrison arrows & Boiling Oil ---
        if (e->kind == EntityKind::Building) {
            if (!e->is_built || e->owner_slot >= player_count_) continue;
            const BuildingDef* bdef = ruleset_.find_building(e->def_idx);
            if (!bdef) continue;

            // Boiling Oil (Keep 16 & Stone Wall Tower 28)
            if ((bdef->attr_flags & ATTR_BOILING_OIL) != 0u &&
                e->oil_cd_ticks == 0u && has_tech(e->owner_slot, 32u)) {
                bool any_hostile = false;
                const int32_t oil_ceil = 3;
                const int32_t bx0 = static_cast<int32_t>(e->tile_x) - oil_ceil - 1;
                const int32_t by0 = static_cast<int32_t>(e->tile_y) - oil_ceil - 1;
                const int32_t bx1 = static_cast<int32_t>(e->tile_x + e->footprint_w) + oil_ceil + 1;
                const int32_t by1 = static_cast<int32_t>(e->tile_y + e->footprint_h) + oil_ceil + 1;
                for_each_in_box(bx0, by0, bx1, by1, [&](Entity& cand) -> bool {
                    if (!cand.alive || cand.kind != EntityKind::Unit || cand.garrisoned_in_id != 0u) return true;
                    if (!is_enemy(e->owner_slot, cand.owner_slot)) return true;
                    const UnitDef* cud = ruleset_.find_unit(cand.def_idx);
                    if (!cud || (cud->attr_flags & ATTR_NAVAL) != 0u) return true;
                    if (detail::dist2_to_entity_edge_raw(cand.x, cand.y, *e) <= oil_r2) {
                        any_hostile = true;
                        return false;
                    }
                    return true;
                });
                if (any_hostile) {
                    for_each_in_box(bx0, by0, bx1, by1, [&](Entity& cand) -> bool {
                        if (!cand.alive || cand.kind != EntityKind::Unit || cand.garrisoned_in_id != 0u) return true;
                        if (!is_enemy(e->owner_slot, cand.owner_slot)) return true;
                        const UnitDef* cud = ruleset_.find_unit(cand.def_idx);
                        if (!cud || (cud->attr_flags & ATTR_NAVAL) != 0u) return true;
                        if (detail::dist2_to_entity_edge_raw(cand.x, cand.y, *e) <= oil_r2) {
                            apply_damage(cand, kBoilingOilDamage, DamageType::Fire, nullptr);
                        }
                        return true;
                    });
                    e->oil_cd_ticks = kBoilingOilCooldownTicks;
                }
            }

            // Defensive Ranged Arrows + Garrison Extra Arrows
            if (bdef->attack_damage > 0 && e->attack_cd_ticks == 0u) {
                const uint64_t r2 = static_cast<uint64_t>(bdef->attack_range.raw()) *
                                    static_cast<uint64_t>(bdef->attack_range.raw());
                const int32_t r_ceil = (bdef->attack_range.raw() + Fixed32::kScale - 1) / Fixed32::kScale;
                EntityID best_tid = 0u;
                uint64_t best_d2 = UINT64_MAX;
                for_each_in_box(
                    static_cast<int32_t>(e->tile_x) - r_ceil - 1,
                    static_cast<int32_t>(e->tile_y) - r_ceil - 1,
                    static_cast<int32_t>(e->tile_x + e->footprint_w) + r_ceil + 1,
                    static_cast<int32_t>(e->tile_y + e->footprint_h) + r_ceil + 1,
                    [&](const Entity& cand) -> bool {
                        if (!cand.alive || cand.garrisoned_in_id != 0u) return true;
                        if (!is_enemy(e->owner_slot, cand.owner_slot)) return true;
                        if (!is_entity_visible_to(e->owner_slot, cand)) return true;
                        const uint64_t d2 = detail::dist2_to_entity_edge_raw(cand.x, cand.y, *e);
                        if (d2 <= r2 && (d2 < best_d2 || (d2 == best_d2 && cand.id < best_tid))) {
                            best_d2 = d2;
                            best_tid = cand.id;
                        }
                        return true;
                    });
                if (best_tid != 0u) {
                    if (Entity* target = find_entity_mut(best_tid)) {
                        const int32_t garrison_arrows =
                            (e->def_idx == 12u) ? 0 : static_cast<int32_t>(e->garrison_ids.size());
                        const int32_t base_dmg = bdef->attack_damage + tech_sum(e->owner_slot, TechEffectType::RangedAtk);
                        apply_damage(*target, base_dmg, DamageType::Ranged, nullptr);
                        for (int32_t g = 0; g < garrison_arrows && target->alive; ++g) {
                            apply_damage(*target, 6, DamageType::Ranged, nullptr);
                        }
                        e->attack_cd_ticks = bdef->attack_cd_ticks;
                    }
                }
            }
            continue;
        }

        // --- WILD BOAR RETALIATION ---
        if (e->kind == EntityKind::Boar) {
            if (e->order_type == OrderType::AttackTarget) {
                Entity* target = find_entity_mut(e->order_target_id);
                if (!target || !target->alive || target->garrisoned_in_id != 0u) {
                    e->order_type = OrderType::None;
                    e->order_target_id = 0u;
                    continue;
                }
                const uint64_t d2 = detail::dist2_raw_pts(e->x, e->y, target->x, target->y);
                const Fixed32 boar_rng = Fixed32::from_ratio(5, 4);
                if (d2 <= static_cast<uint64_t>(boar_rng.raw()) * static_cast<uint64_t>(boar_rng.raw())) {
                    if (e->attack_cd_ticks == 0u) {
                        apply_damage(*target, 12, DamageType::Melee, nullptr);
                        e->attack_cd_ticks = 28u;
                    }
                }
            }
            continue;
        }

        if (e->kind != EntityKind::Unit || e->owner_slot >= player_count_) {
            continue;
        }

        const UnitDef* udef = ruleset_.find_unit(e->def_idx);
        if (!udef) continue;

        // --- TRANSPORT SHIP MAN-THE-SAILS ---
        if ((udef->attr_flags & ATTR_MAN_THE_SAILS) != 0u &&
            !e->garrison_ids.empty() && e->attack_cd_ticks == 0u) {
            int32_t archer_arrows = 0;
            for (EntityID pid : e->garrison_ids) {
                const Entity* pass = find_entity(pid);
                if (pass && pass->alive && pass->kind == EntityKind::Unit &&
                    (pass->def_idx == 4u || pass->def_idx == 5u || pass->def_idx == 6u)) {
                    ++archer_arrows;
                }
            }
            if (archer_arrows > 0) {
                const uint64_t r2 = static_cast<uint64_t>(udef->attack_range.raw()) *
                                    static_cast<uint64_t>(udef->attack_range.raw());
                const int32_t r_ceil = (udef->attack_range.raw() + Fixed32::kScale - 1) / Fixed32::kScale;
                const int32_t ex_i = e->x.floor_int();
                const int32_t ey_i = e->y.floor_int();
                EntityID best_tid = 0u;
                uint64_t best_d2 = UINT64_MAX;
                for_each_in_box(ex_i - r_ceil - 1, ey_i - r_ceil - 1,
                                ex_i + r_ceil + 1, ey_i + r_ceil + 1,
                                [&](const Entity& cand) -> bool {
                    if (!cand.alive || cand.garrisoned_in_id != 0u) return true;
                    if (!is_enemy(e->owner_slot, cand.owner_slot)) return true;
                    if (!is_entity_visible_to(e->owner_slot, cand)) return true;
                    const uint64_t d2 = detail::dist2_to_entity_edge_raw(e->x, e->y, cand);
                    if (d2 <= r2 && (d2 < best_d2 || (d2 == best_d2 && cand.id < best_tid))) {
                        best_d2 = d2;
                        best_tid = cand.id;
                    }
                    return true;
                });
                if (best_tid != 0u) {
                    if (Entity* target = find_entity_mut(best_tid)) {
                        const int32_t atk = 8 + tech_sum(e->owner_slot, TechEffectType::RangedAtk);
                        for (int32_t a = 0; a < archer_arrows && target->alive; ++a) {
                            apply_damage(*target, atk, DamageType::Ranged, nullptr);
                        }
                        e->attack_cd_ticks = udef->attack_cd_ticks;
                    }
                }
            }
        }

        // --- GARRISON BOARDING ---
        if (e->order_type == OrderType::Garrison) {
            Entity* dest = find_entity_mut(e->order_target_id);
            if (!dest || !dest->alive || !is_ally_or_self(e->owner_slot, dest->owner_slot)) {
                e->order_type = OrderType::None;
                e->order_target_id = 0u;
                continue;
            }
            uint8_t cap = 0u;
            if (dest->kind == EntityKind::Building && dest->is_built) {
                if (const BuildingDef* bdef = ruleset_.find_building(dest->def_idx)) {
                    cap = bdef->garrison_cap;
                }
            } else if (dest->kind == EntityKind::Unit) {
                if (const UnitDef* dud = ruleset_.find_unit(dest->def_idx)) {
                    cap = dud->garrison_cap;
                }
            }
            if (cap == 0u || dest->garrison_ids.size() >= cap) {
                e->order_type = OrderType::None;
                e->order_target_id = 0u;
                continue;
            }
            const Fixed32 board_rng = Fixed32::from_ratio(7, 4); // 1.75 tiles
            if (detail::dist2_to_entity_edge_raw(e->x, e->y, *dest) <=
                static_cast<uint64_t>(board_rng.raw()) * static_cast<uint64_t>(board_rng.raw())) {
                dest->garrison_ids.push_back(e->id);
                e->garrisoned_in_id = dest->id;
                e->order_type = OrderType::None;
                e->order_target_id = 0u;
                e->vx = Fixed32::zero();
                e->vy = Fixed32::zero();
                e->brace_active = false;
            }
            continue;
        }

        // --- MONK WOLOLO ---
        if (e->def_idx == 9u && e->wololo_channel_ticks > 0u) {
            if (e->carrying_relic_id == 0u || e->order_type != OrderType::Wololo) {
                e->wololo_channel_ticks = 0u;
            } else {
                e->stealth_revealed_until_tick = tick_ + kStealthRevealDurationTicks;
                --e->wololo_channel_ticks;
                if (e->wololo_channel_ticks == 0u) {
                    const PlayerSlot new_owner = e->owner_slot;
                    const int32_t ex_i = e->x.floor_int();
                    const int32_t ey_i = e->y.floor_int();
                    for_each_in_box(ex_i - 8, ey_i - 8, ex_i + 8, ey_i + 8, [&](Entity& cand) -> bool {
                        if (!cand.alive || cand.kind != EntityKind::Unit || cand.garrisoned_in_id != 0u) return true;
                        if (!is_enemy(new_owner, cand.owner_slot)) return true;
                        const UnitDef* cud = ruleset_.find_unit(cand.def_idx);
                        if (!cud || cud->is_siege || cand.def_idx == 9u) return true;
                        if (detail::dist2_raw_pts(e->x, e->y, cand.x, cand.y) <= wololo_r2) {
                            const PlayerSlot old_owner = cand.owner_slot;
                            if (old_owner < player_count_) {
                                if (players_[old_owner].pop >= cud->pop_cost) {
                                    players_[old_owner].pop -= cud->pop_cost;
                                } else {
                                    players_[old_owner].pop = 0u;
                                }
                                for (auto& cg : players_[old_owner].control_groups) {
                                    cg.erase(std::remove(cg.begin(), cg.end(), cand.id), cg.end());
                                }
                            }
                            cand.owner_slot = new_owner;
                            players_[new_owner].pop += cud->pop_cost;
                            cand.order_type = OrderType::None;
                            cand.order_target_id = 0u;
                            cand.charge_state = ChargeState::None;
                        }
                        return true;
                    });
                    e->wololo_cooldown_ticks = kWololoCooldownTicks;
                    e->order_type = OrderType::None;
                    e->order_target_id = 0u;
                }
                continue;
            }
        }

        // --- MONK HEAL ABILITY ---
        if (e->def_idx == 9u && e->order_type == OrderType::Ability) {
            Entity* tgt = find_entity_mut(e->heal_target_id);
            if (!tgt || !tgt->alive || tgt->kind != EntityKind::Unit ||
                !is_ally_or_self(e->owner_slot, tgt->owner_slot) || tgt->hp >= tgt->max_hp) {
                // Auto-find nearest wounded friendly unit within 5 tiles (tie-break: highest EntityID)
                EntityID best_hid = 0u;
                uint64_t best_d2 = static_cast<uint64_t>(5 * Fixed32::kScale) * static_cast<uint64_t>(5 * Fixed32::kScale);
                const int32_t ex_i = e->x.floor_int();
                const int32_t ey_i = e->y.floor_int();
                for_each_in_box(ex_i - 6, ey_i - 6, ex_i + 6, ey_i + 6, [&](const Entity& cand) -> bool {
                    if (!cand.alive || cand.kind != EntityKind::Unit || cand.garrisoned_in_id != 0u) return true;
                    if (!is_ally_or_self(e->owner_slot, cand.owner_slot)) return true;
                    if (cand.hp >= cand.max_hp) return true;
                    const uint64_t d2 = detail::dist2_raw_pts(e->x, e->y, cand.x, cand.y);
                    if (d2 < best_d2 || (d2 == best_d2 && (best_hid == 0u || cand.id > best_hid))) {
                        best_d2 = d2;
                        best_hid = cand.id;
                    }
                    return true;
                });
                e->heal_target_id = best_hid;
                tgt = find_entity_mut(best_hid);
            }
            if (tgt && tgt->alive) {
                const uint64_t d2 = detail::dist2_raw_pts(e->x, e->y, tgt->x, tgt->y);
                const uint64_t heal_r2 = static_cast<uint64_t>(udef->attack_range.raw()) *
                                         static_cast<uint64_t>(udef->attack_range.raw());
                if (d2 <= heal_r2) {
                    if (e->attack_cd_ticks == 0u) {
                        const int32_t bonus_pct = tech_sum(e->owner_slot, TechEffectType::HealRate);
                        const int32_t heal_amt = 12 + (12 * bonus_pct) / 100;
                        tgt->hp = std::min(tgt->max_hp, tgt->hp + heal_amt);
                        e->attack_cd_ticks = std::max<uint16_t>(1u, udef->attack_cd_ticks);
                        e->stealth_revealed_until_tick = tick_ + kStealthRevealDurationTicks;
                    }
                    if (tgt->hp >= tgt->max_hp) {
                        e->heal_target_id = 0u;
                    }
                }
            }
            continue;
        }

        // --- COMBAT TARGET ACQUISITION & ATTACK ---
        if (udef->attack_damage <= 0) {
            continue;
        }

        const bool is_noncombat_eco = (e->def_idx == 0u || e->def_idx == 16u ||
                                       e->def_idx == 17u || e->def_idx == 18u || e->def_idx == 19u);

        const bool in_combat_order =
            (e->order_type == OrderType::AttackTarget) ||
            (e->order_type == OrderType::AttackMove) ||
            (e->order_type == OrderType::Hold) ||
            (e->order_type == OrderType::None && !is_noncombat_eco);
        if (!in_combat_order) {
            continue;
        }

        if (e->order_type == OrderType::AttackMove ||
            ((e->order_type == OrderType::None || e->order_type == OrderType::Hold) && !is_noncombat_eco)) {
            Entity* cur_t = find_entity_mut(e->order_target_id);
            if (!cur_t || !cur_t->alive || cur_t->garrisoned_in_id != 0u ||
                !is_enemy(e->owner_slot, cur_t->owner_slot) ||
                !is_entity_visible_to(e->owner_slot, *cur_t)) {
                e->order_target_id = 0u;
                const Fixed32 aggro_r = (e->order_type == OrderType::Hold)
                                            ? udef->attack_range
                                            : std::max(Fixed32::from_int(6), udef->attack_range + Fixed32::from_int(2));
                const uint64_t aggro_r2 = static_cast<uint64_t>(aggro_r.raw()) * static_cast<uint64_t>(aggro_r.raw());
                const int32_t r_ceil = (aggro_r.raw() + Fixed32::kScale - 1) / Fixed32::kScale;
                const int32_t ex_i = e->x.floor_int();
                const int32_t ey_i = e->y.floor_int();
                EntityID best_tid = 0u;
                uint64_t best_d2 = UINT64_MAX;
                for_each_in_box(ex_i - r_ceil - 1, ey_i - r_ceil - 1,
                                ex_i + r_ceil + 1, ey_i + r_ceil + 1,
                                [&](const Entity& cand) -> bool {
                    if (!cand.alive || cand.garrisoned_in_id != 0u) return true;
                    if (!is_enemy(e->owner_slot, cand.owner_slot)) return true;
                    if (!is_entity_visible_to(e->owner_slot, cand)) return true;
                    if ((udef->attr_flags & ATTR_BRACING) != 0u &&
                        (e->order_type == OrderType::Hold || e->brace_active)) {
                        const uint16_t dir_to_cand = aoa::math::atan2_brad(
                            (cand.y - e->y).raw(), (cand.x - e->x).raw());
                        if (detail::abs_brad_diff(e->facing_brad, dir_to_cand) > 16384u) {
                            return true;
                        }
                    }
                    // Land melee units cannot attack naval ships in deep water
                    if (!udef->is_ranged && cand.kind == EntityKind::Unit && cand.layer == NavLayer::Water &&
                        e->layer != NavLayer::Water) {
                        const Tile& ct = tile(
                            static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, cand.x.floor_int()))),
                            static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, cand.y.floor_int()))));
                        if (ct.terrain == TileTerrain::DeepWater) return true;
                    }
                    const uint64_t d2 = detail::dist2_to_entity_edge_raw(e->x, e->y, cand);
                    if (d2 <= aggro_r2 && (d2 < best_d2 || (d2 == best_d2 && cand.id < best_tid))) {
                        best_d2 = d2;
                        best_tid = cand.id;
                    }
                    return true;
                });
                e->order_target_id = best_tid;
            }
        }

        if (e->order_target_id == 0u) {
            continue;
        }
        Entity* target = find_entity_mut(e->order_target_id);
        if (!target || !target->alive || target->garrisoned_in_id != 0u ||
            !is_enemy(e->owner_slot, target->owner_slot)) {
            e->order_target_id = 0u;
            if (e->order_type == OrderType::AttackTarget) {
                e->order_type = OrderType::None;
            }
            continue;
        }

        const Fixed32 dist = detail::dist_to_entity_edge(e->x, e->y, *target);

        // Cavalry Charge activation at [2.5, 6.0] tiles
        if ((udef->attr_flags & ATTR_CHARGE) != 0u &&
            e->stun_ticks == 0u &&
            e->charge_state == ChargeState::Ready &&
            target->kind == EntityKind::Unit) {
            const Fixed32 min_chg = Fixed32::from_ratio(5, 2); // 2.5
            const Fixed32 max_chg = Fixed32::from_int(6);      // 6.0
            if (dist >= min_chg && dist <= max_chg) {
                e->charge_state = ChargeState::Charging;
            }
        }

        // Determine whether this attack uses Torch (Fire) vs regular weapon
        const UnitDef* target_udef = (target->kind == EntityKind::Unit)
                                         ? ruleset_.find_unit(target->def_idx)
                                         : nullptr;
        const bool is_land_non_siege = (!udef->is_siege && (udef->attr_flags & ATTR_NAVAL) == 0u);
        const bool use_torch = is_land_non_siege &&
                               ((target->kind == EntityKind::Building) ||
                                (target_udef != nullptr && target_udef->is_siege));

        const Fixed32 eff_range = use_torch ? torch_range : udef->attack_range;
        const Fixed32 eff_min_range = use_torch ? Fixed32::zero() : udef->min_range;

        if (dist > eff_range || dist < eff_min_range) {
            continue;
        }

        // Packable Siege must unpack before firing
        if ((udef->attr_flags & ATTR_PACK_UNPACK) != 0u &&
            e->siege_pack_state != SiegePackState::Unpacked) {
            if (e->siege_pack_state == SiegePackState::Packed ||
                e->siege_pack_state == SiegePackState::Packing) {
                e->siege_pack_state = SiegePackState::Unpacking;
                e->pack_timer_ticks = udef->pack_ticks;
            }
            continue;
        }

        if (e->attack_cd_ticks > 0u || e->stun_ticks > 0u) {
            continue;
        }

        // Demolition Ship suicide blast
        if ((udef->attr_flags & ATTR_DEMOLITION_BLAST) != 0u) {
            const Fixed32 blast_r = (udef->splash_radius.raw() > 0)
                                        ? udef->splash_radius
                                        : Fixed32::from_ratio(5, 2);
            const uint64_t blast_r2 = static_cast<uint64_t>(blast_r.raw()) * static_cast<uint64_t>(blast_r.raw());
            const int32_t demo_pct = tech_sum(e->owner_slot, TechEffectType::ShipDemoDamage);
            const int32_t base_blast = kDemoBlastDamage + (kDemoBlastDamage * demo_pct) / 100;
            const int32_t r_ceil = (blast_r.raw() + Fixed32::kScale - 1) / Fixed32::kScale;
            const int32_t ex_i = e->x.floor_int();
            const int32_t ey_i = e->y.floor_int();

            for_each_in_box(ex_i - r_ceil - 1, ey_i - r_ceil - 1,
                            ex_i + r_ceil + 1, ey_i + r_ceil + 1,
                            [&](Entity& cand) -> bool {
                if (!cand.alive || cand.garrisoned_in_id != 0u) return true;
                if (!is_enemy(e->owner_slot, cand.owner_slot)) return true;
                if (detail::dist2_to_entity_edge_raw(e->x, e->y, cand) <= blast_r2) {
                    const int32_t bonus = naval_counter_bonus(e->def_idx, cand);
                    apply_damage(cand, base_blast + bonus, DamageType::Fire, e);
                }
                return true;
            });
            e->hp = 0;
            e->alive = false;
            continue;
        }

        // Face target (stationary/Hold bracing Spearmen do not auto-spin onto rear targets)
        const uint16_t dir_to_tgt = aoa::math::atan2_brad((target->y - e->y).raw(), (target->x - e->x).raw());
        if ((udef->attr_flags & ATTR_BRACING) != 0u &&
            (e->order_type == OrderType::Hold || (e->order_type == OrderType::None && e->brace_active)) &&
            detail::abs_brad_diff(e->facing_brad, dir_to_tgt) > 16384u) {
            e->order_target_id = 0u;
            continue;
        }
        e->facing_brad = dir_to_tgt;

        // Check Spearman Bracing vs Charging Cavalry
        if (e->charge_state == ChargeState::Charging &&
            target->kind == EntityKind::Unit &&
            target_udef != nullptr &&
            (target_udef->attr_flags & ATTR_BRACING) != 0u &&
            target->brace_active) {
            const uint16_t dir_to_attacker = aoa::math::atan2_brad(
                (e->y - target->y).raw(), (e->x - target->x).raw());
            const uint16_t angle_diff = detail::abs_brad_diff(target->facing_brad, dir_to_attacker);
            if (angle_diff <= 16384u) {
                // Bracing succeeds! Stun cavalry for 40 ticks (2.5s) and counter-hit
                e->charge_state = ChargeState::Stunned;
                e->stun_ticks = kBraceStunTicks;
                e->charge_cd_ticks = kChargeCooldownTicks;
                e->vx = Fixed32::zero();
                e->vy = Fixed32::zero();

                const int32_t spear_atk = target_udef->attack_damage + target_udef->bonus_damage +
                                          tech_sum(target->owner_slot, TechEffectType::MeleeAtk);
                apply_damage(*e, spear_atk, DamageType::Melee, target);
                continue;
            }
        }

        if (use_torch) {
            const int32_t base_torch = (e->def_idx == 0u) ? 10 : (udef->is_cavalry ? 20 : 16);
            const int32_t torch_dmg = base_torch + 2 * static_cast<int32_t>(players_[e->owner_slot].age);
            apply_damage(*target, torch_dmg, DamageType::Fire, e);
            e->attack_cd_ticks = kTorchCooldownTicks;
            continue;
        }

        // Compute regular damage + tech + counter bonus + charge bonus
        int32_t dmg = udef->attack_damage;
        DamageType dtype = DamageType::Melee;

        if ((udef->attr_flags & ATTR_NAVAL) != 0u) {
            dtype = DamageType::Ranged;
            dmg += tech_sum(e->owner_slot, TechEffectType::ShipGunpowder) * dmg / 100;
            dmg += naval_counter_bonus(e->def_idx, *target);
        } else if (udef->is_siege) {
            dtype = (e->def_idx == 10u) ? DamageType::Melee : DamageType::Siege;
            if (udef->is_ranged) {
                dmg += (dmg * tech_sum(e->owner_slot, TechEffectType::Chemistry)) / 100;
            }
            if ((udef->counter_mask & COUNTER_ANTI_BUILDING) != 0u && target->kind == EntityKind::Building) {
                dmg += udef->bonus_damage;
            } else if ((udef->counter_mask & COUNTER_ANTI_ARMOR) != 0u &&
                       target_udef != nullptr && (target_udef->is_siege || target_udef->is_heavy)) {
                dmg += udef->bonus_damage;
            }
        } else if (udef->is_ranged) {
            dtype = DamageType::Ranged;
            dmg += tech_sum(e->owner_slot, TechEffectType::RangedAtk);
            if (e->def_idx == 6u) { // Handcannoneer Chemistry
                dmg += (dmg * tech_sum(e->owner_slot, TechEffectType::Chemistry)) / 100;
            }
            if (has_tech(e->owner_slot, 31u)) { // Ballistics
                dmg += 2;
            }
            if ((udef->counter_mask & COUNTER_ANTI_ARMOR) != 0u &&
                target_udef != nullptr && target_udef->is_heavy) {
                dmg += udef->bonus_damage;
            } else if (e->def_idx == 4u && target_udef != nullptr &&
                       !target_udef->is_heavy && !target_udef->is_cavalry &&
                       !target_udef->is_ranged && !target_udef->is_siege) {
                dmg += udef->bonus_damage; // Archer vs Light Infantry
            }
        } else {
            dtype = DamageType::Melee;
            dmg += tech_sum(e->owner_slot, TechEffectType::MeleeAtk);
            if ((udef->counter_mask & COUNTER_ANTI_CAV) != 0u &&
                target_udef != nullptr && target_udef->is_cavalry) {
                dmg += udef->bonus_damage;
            } else if (e->def_idx == 7u && target_udef != nullptr &&
                       (target_udef->is_ranged || target_udef->is_siege)) {
                dmg += udef->bonus_damage; // Horseman vs Ranged/Siege
            }
            if (e->charge_state == ChargeState::Charging) {
                dmg += udef->charge_bonus_damage;
                e->charge_state = ChargeState::None;
                e->charge_cd_ticks = kChargeCooldownTicks;
            }
        }

        const Fixed32 impact_x = target->x;
        const Fixed32 impact_y = target->y;
        const EntityID primary_id = target->id;

        apply_damage(*target, dmg, dtype, e);
        e->attack_cd_ticks = udef->attack_cd_ticks;

        // Mangonel / Trebuchet splash AoE
        if (udef->splash_radius.raw() > 0) {
            const uint64_t sr2 = static_cast<uint64_t>(udef->splash_radius.raw()) *
                                 static_cast<uint64_t>(udef->splash_radius.raw());
            const int32_t r_ceil = (udef->splash_radius.raw() + Fixed32::kScale - 1) / Fixed32::kScale;
            const int32_t ix_i = impact_x.floor_int();
            const int32_t iy_i = impact_y.floor_int();
            const int32_t splash_dmg = std::max(1, dmg / 2);
            for_each_in_box(ix_i - r_ceil - 1, iy_i - r_ceil - 1,
                            ix_i + r_ceil + 1, iy_i + r_ceil + 1,
                            [&](Entity& cand) -> bool {
                if (!cand.alive || cand.id == primary_id || cand.garrisoned_in_id != 0u) return true;
                if (!is_enemy(e->owner_slot, cand.owner_slot)) return true;
                if (detail::dist2_to_entity_edge_raw(impact_x, impact_y, cand) <= sr2) {
                    apply_damage(cand, splash_dmg, dtype, e);
                }
                return true;
            });
        }
    }
}

void World::step_movement_and_steering() {
    steer_agents_scratch_.clear();
    steer_indices_scratch_.clear();
    steer_agents_scratch_.reserve(entities_.size());
    steer_indices_scratch_.reserve(entities_.size());

    for (size_t i = 0u; i < entities_.size(); ++i) {
        Entity& u = entities_[i];
        if (!u.alive || u.kind != EntityKind::Unit || u.garrisoned_in_id != 0u) {
            continue;
        }
        if (u.stun_ticks > 0u || u.wololo_channel_ticks > 0u) {
            u.vx = Fixed32::zero();
            u.vy = Fixed32::zero();
            continue;
        }
        const UnitDef* udef = ruleset_.find_unit(u.def_idx);
        if (!udef) continue;

        bool wants_move = false;
        uint16_t gx = u.nav_goal_x;
        uint16_t gy = u.nav_goal_y;
        NavLayer glayer = u.nav_goal_layer;

        switch (u.order_type) {
        case OrderType::Move:
        case OrderType::ClimbWall:
        case OrderType::DockTower:
        case OrderType::Build:
        case OrderType::Repair:
        case OrderType::Garrison:
        case OrderType::GatherInteract:
        case OrderType::DropOff:
        case OrderType::Trade:
        case OrderType::Ability:
            wants_move = true;
            if (u.order_target_id != 0u) {
                if (const Entity* tgt = find_entity(u.order_target_id)) {
                    if (tgt->alive) {
                        if (tgt->kind == EntityKind::Building) {
                            gx = tgt->tile_x;
                            gy = tgt->tile_y;
                        } else {
                            gx = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, tgt->x.floor_int())));
                            gy = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, tgt->y.floor_int())));
                        }
                        if (u.order_type == OrderType::Ability || u.order_type == OrderType::GatherInteract ||
                            u.order_type == OrderType::DropOff || u.order_type == OrderType::Trade ||
                            u.order_type == OrderType::Garrison) {
                            const uint64_t d2 = detail::dist2_to_entity_edge_raw(u.x, u.y, *tgt);
                            const Fixed32 stop_d = (u.order_type == OrderType::Ability)
                                                       ? udef->attack_range
                                                       : Fixed32::from_ratio(3, 2);
                            const uint64_t lim2 = static_cast<uint64_t>(stop_d.raw() + 1) *
                                                  static_cast<uint64_t>(stop_d.raw() + 1);
                            if (d2 < lim2) {
                                wants_move = false;
                            }
                        }
                    }
                }
            } else if (u.order_type == OrderType::GatherInteract) {
                const uint64_t d2 = detail::dist2_raw_pts(
                    u.x, u.y, Fixed32::from_int(gx) + Fixed32::half(),
                    Fixed32::from_int(gy) + Fixed32::half());
                constexpr int64_t kStopRaw = Fixed32::from_ratio(3, 2).raw();
                constexpr uint64_t kStopLim2 =
                    static_cast<uint64_t>(kStopRaw + 1) * static_cast<uint64_t>(kStopRaw + 1);
                if (d2 < kStopLim2) {
                    wants_move = false;
                }
            }
            break;

        case OrderType::AttackMove:
            wants_move = true;
            if (u.order_target_id != 0u) {
                if (const Entity* tgt = find_entity(u.order_target_id)) {
                    if (tgt->alive) {
                        const uint64_t d2 = detail::dist2_to_entity_edge_raw(u.x, u.y, *tgt);
                        const uint64_t max_lim2 =
                            static_cast<uint64_t>(udef->attack_range.raw() + 1) *
                            static_cast<uint64_t>(udef->attack_range.raw() + 1);
                        const uint64_t min_lim2 =
                            (udef->min_range.raw() > 0)
                                ? static_cast<uint64_t>(udef->min_range.raw()) *
                                      static_cast<uint64_t>(udef->min_range.raw())
                                : 0ULL;
                        if (d2 < max_lim2 && d2 >= min_lim2) {
                            wants_move = false;
                        } else {
                            gx = (tgt->kind == EntityKind::Building)
                                     ? tgt->tile_x
                                     : static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, tgt->x.floor_int())));
                            gy = (tgt->kind == EntityKind::Building)
                                     ? tgt->tile_y
                                     : static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, tgt->y.floor_int())));
                        }
                    }
                }
            }
            break;

        case OrderType::AttackTarget:
            if (u.order_target_id != 0u) {
                if (const Entity* tgt = find_entity(u.order_target_id)) {
                    if (tgt->alive) {
                        const UnitDef* tud = (tgt->kind == EntityKind::Unit) ? ruleset_.find_unit(tgt->def_idx) : nullptr;
                        const bool is_torch = (!udef->is_siege && (udef->attr_flags & ATTR_NAVAL) == 0u) &&
                                              (tgt->kind == EntityKind::Building || (tud && tud->is_siege));
                        const Fixed32 rng = is_torch ? Fixed32::from_ratio(5, 4) : udef->attack_range;
                        const uint64_t d2 = detail::dist2_to_entity_edge_raw(u.x, u.y, *tgt);
                        const uint64_t rng_lim2 =
                            static_cast<uint64_t>(rng.raw() + 1) *
                            static_cast<uint64_t>(rng.raw() + 1);
                        if (d2 >= rng_lim2) {
                            wants_move = true;
                            gx = (tgt->kind == EntityKind::Building)
                                     ? tgt->tile_x
                                     : static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, tgt->x.floor_int())));
                            gy = (tgt->kind == EntityKind::Building)
                                     ? tgt->tile_y
                                     : static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, tgt->y.floor_int())));
                            glayer = (tgt->kind == EntityKind::Unit && tgt->layer == NavLayer::WallTop &&
                                      (udef->attr_flags & ATTR_WALL_BOARDABLE) != 0u)
                                         ? NavLayer::WallTop
                                         : u.layer;
                        }
                    }
                }
            }
            break;

        case OrderType::None:
        case OrderType::Hold:
        case OrderType::Wololo:
            wants_move = false;
            break;
        }

        if (!wants_move) {
            u.vx = Fixed32::zero();
            u.vy = Fixed32::zero();
            u.stall_ticks = 0u;
            continue;
        }

        undock_siege_tower(u);

        // Packable Siege must pack before moving
        if ((udef->attr_flags & ATTR_PACK_UNPACK) != 0u &&
            u.siege_pack_state != SiegePackState::Packed) {
            if (u.siege_pack_state == SiegePackState::Unpacked ||
                u.siege_pack_state == SiegePackState::Unpacking) {
                u.siege_pack_state = SiegePackState::Packing;
                u.pack_timer_ticks = udef->pack_ticks;
            }
            u.vx = Fixed32::zero();
            u.vy = Fixed32::zero();
            continue;
        }

        Fixed32 eff_speed = udef->move_speed;
        if (u.charge_state == ChargeState::Charging) {
            eff_speed = eff_speed * Fixed32::from_ratio(27, 20); // 1.35x
        }
        if (u.def_idx == 0u && u.owner_slot < player_count_ && has_tech(u.owner_slot, 24u)) {
            eff_speed = eff_speed * Fixed32::from_ratio(23, 20); // 1.15x Wheelbarrow
        }

        const uint8_t gmask = player_ally_mask(u.owner_slot);
        const bool allow_portals = ((udef->attr_flags & ATTR_WALL_BOARDABLE) != 0u);

        // Season 3 Naval turning inertia & speed scaling
        if ((udef->attr_flags & ATTR_NAVAL) != 0u && udef->turn_rate_brad > 0u) {
            const uint16_t cur_tx = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, u.x.floor_int())));
            const uint16_t cur_ty = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, u.y.floor_int())));
            const aoa::nav::FlowDir fd = flow_cache_.sample_dir(
                nav_grid_, cur_tx, cur_ty, u.layer, gx, gy, glayer, gmask, false, tick_);
            int32_t dx_raw = 0;
            int32_t dy_raw = 0;
            if (fd.dx != 0 || fd.dy != 0) {
                dx_raw = static_cast<int32_t>(fd.dx) * Fixed32::kScale;
                dy_raw = static_cast<int32_t>(fd.dy) * Fixed32::kScale;
            } else {
                dx_raw = (Fixed32::from_int(gx) + Fixed32::half() - u.x).raw();
                dy_raw = (Fixed32::from_int(gy) + Fixed32::half() - u.y).raw();
            }
            if (dx_raw != 0 || dy_raw != 0) {
                const uint16_t desired_brad = aoa::math::atan2_brad(dy_raw, dx_raw);
                const uint16_t err = detail::abs_brad_diff(desired_brad, u.facing_brad);
                if (err <= udef->turn_rate_brad) {
                    u.facing_brad = desired_brad;
                } else {
                    const int16_t signed_diff = static_cast<int16_t>(desired_brad - u.facing_brad);
                    if (signed_diff >= 0) {
                        u.facing_brad = static_cast<uint16_t>(u.facing_brad + udef->turn_rate_brad);
                    } else {
                        u.facing_brad = static_cast<uint16_t>(u.facing_brad - udef->turn_rate_brad);
                    }
                }
                const uint16_t rem_err = detail::abs_brad_diff(desired_brad, u.facing_brad);
                if (rem_err <= 4096u) {
                    // 1.0x
                } else if (rem_err <= 12288u) {
                    eff_speed = eff_speed * Fixed32::half(); // 0.5x
                } else {
                    eff_speed = eff_speed * Fixed32::from_ratio(1, 5); // 0.2x
                }
            }
        }

        NavAgent a{};
        a.entity_id = u.id;
        a.layer = u.layer;
        a.x = u.x;
        a.y = u.y;
        a.radius = udef->collision_radius;
        a.speed = eff_speed;
        a.goal_x = gx;
        a.goal_y = gy;
        a.goal_layer = glayer;
        a.form_offset_x = (u.order_type == OrderType::Move || u.order_type == OrderType::AttackMove)
                              ? u.form_offset_x
                              : Fixed32::zero();
        a.form_offset_y = (u.order_type == OrderType::Move || u.order_type == OrderType::AttackMove)
                              ? u.form_offset_y
                              : Fixed32::zero();
        a.gate_owner_mask = gmask;
        a.allow_portals = allow_portals;
        a.stall_ticks = u.stall_ticks;
        a.yield_ticks = u.yield_ticks;
        a.yield_side = u.yield_side;

        steer_agents_scratch_.push_back(a);
        steer_indices_scratch_.push_back(i);
    }

    if (steer_agents_scratch_.empty()) {
        return;
    }

    aoa::nav::compute_all_steering(nav_grid_, flow_cache_, spatial_hash_,
                                   steer_agents_scratch_, steer_outputs_scratch_, tick_, AOA_TICK_HZ);

    constexpr Fixed32 stall_thresh = Fixed32::from_ratio(1, 32);
    constexpr uint64_t stall_thresh_2 =
        static_cast<uint64_t>(stall_thresh.raw()) * static_cast<uint64_t>(stall_thresh.raw());
    constexpr Fixed32 arrive_thresh = Fixed32::from_ratio(3, 5); // 0.6 tiles
    constexpr uint64_t arrive_lim_2 =
        static_cast<uint64_t>(arrive_thresh.raw() + 1) * static_cast<uint64_t>(arrive_thresh.raw() + 1);

    for (size_t k = 0u; k < steer_agents_scratch_.size(); ++k) {
        Entity& u = entities_[steer_indices_scratch_[k]];
        const SteerOutput& out = steer_outputs_scratch_[k];
        const UnitDef* udef = ruleset_.find_unit(u.def_idx);

        u.prev_x = u.x;
        u.prev_y = u.y;
        u.yield_side = out.next_yield_side;

        if (out.transition_layer) {
            u.layer = out.next_layer;
            u.x = Fixed32::from_int(out.portal_dst_x) + Fixed32::half();
            u.y = Fixed32::from_int(out.portal_dst_y) + Fixed32::half();
            u.vx = Fixed32::zero();
            u.vy = Fixed32::zero();
            u.stall_ticks = 0u;
            u.yield_ticks = 0u;
        } else {
            u.vx = out.vx;
            u.vy = out.vy;
            u.x += out.vx;
            u.y += out.vy;
            u.yield_ticks = out.next_yield_ticks;

            const uint64_t moved2 = detail::dist2_raw_pts(u.prev_x, u.prev_y, u.x, u.y);
            if (moved2 < stall_thresh_2) {
                if (u.stall_ticks < 65535u) ++u.stall_ticks;
            } else {
                u.stall_ticks = 0u;
            }
        }

        if ((udef == nullptr || (udef->attr_flags & ATTR_NAVAL) == 0u) &&
            (out.vx.raw() != 0 || out.vy.raw() != 0)) {
            u.facing_brad = aoa::math::atan2_brad(out.vy.raw(), out.vx.raw());
        }

        // Check arrival at destination for Move / AttackMove / ClimbWall
        if (u.order_type == OrderType::Move || u.order_type == OrderType::AttackMove ||
            u.order_type == OrderType::ClimbWall) {
            if (u.layer == u.nav_goal_layer) {
                if (u.order_type != OrderType::AttackMove || u.order_target_id == 0u) {
                    const Fixed32 tx = Fixed32::from_int(u.nav_goal_x) + Fixed32::half() +
                                       ((u.order_type == OrderType::ClimbWall) ? Fixed32::zero() : u.form_offset_x);
                    const Fixed32 ty = Fixed32::from_int(u.nav_goal_y) + Fixed32::half() +
                                       ((u.order_type == OrderType::ClimbWall) ? Fixed32::zero() : u.form_offset_y);
                    const uint64_t d2 = detail::dist2_raw_pts(u.x, u.y, tx, ty);
                    if (d2 < arrive_lim_2) {
                        u.order_type = OrderType::None;
                        u.order_target_id = 0u;
                        u.vx = Fixed32::zero();
                        u.vy = Fixed32::zero();
                        u.stall_ticks = 0u;
                    }
                }
            }
        }
    }
}

} // namespace sim
} // namespace aoa
