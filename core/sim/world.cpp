#include "sim/world.hpp"

#include "math/trig_lut.hpp"

#include <algorithm>
#include <cstring>

namespace aoa {
namespace sim {

namespace {

using aoa::math::Fixed32;
using aoa::nav::NavLayer;

bool is_slot_excluded_from_actor_slots(const Entity& e) noexcept {
    if (e.garrisoned_in_id != 0u) {
        return true;
    }
    if (e.kind == EntityKind::Building) {
        // Houses (1), Farms (2), Palisade Segment (24), Stone Segment (26) are spatial-grid only
        if (e.def_idx == 1u || e.def_idx == 2u || e.def_idx == 24u || e.def_idx == 26u) {
            return true;
        }
    }
    return false;
}

} // namespace

std::unique_ptr<World> World::create(uint64_t seed,
                                     const char* ruleset_json,
                                     uint32_t player_count,
                                     uint16_t map_w,
                                     uint16_t map_h) {
    if (player_count < 1u || player_count > AOA_MAX_PLAYERS) {
        return nullptr;
    }
    if (!is_valid_map_dimensions(map_w, map_h)) {
        return nullptr;
    }

    WorldConfig cfg{};
    std::string err;
    if (!parse_world_config(ruleset_json, player_count, cfg, err)) {
        return nullptr;
    }

    const MapPreset* preset = cfg.ruleset.find_map_preset(cfg.map_id);
    if (!preset) {
        return nullptr;
    }

    GeneratedMap gen_map{};
    if (!generate_map(seed, *preset, player_count, map_w, map_h, gen_map, err)) {
        return nullptr;
    }

    std::unique_ptr<World> w(new World());
    w->tick_ = 0u;
    w->seed_ = seed;
    w->player_count_ = player_count;
    w->map_w_ = map_w;
    w->map_h_ = map_h;
    w->ruleset_ = std::move(cfg.ruleset);
    w->ruleset_hash_ = w->ruleset_.xxh64();
    w->next_entity_id_ = 1u;
    w->market_ = MarketState{};
    w->command_queue_.reset();
    w->sacred_countdown_ticks_ = w->ruleset_.sacred_victory_ticks;

    const size_t total_tiles = static_cast<size_t>(map_w) * static_cast<size_t>(map_h);
    w->tiles_.resize(total_tiles);
    w->nav_grid_.reset(map_w, map_h);

    for (uint16_t y = 0u; y < map_h; ++y) {
        for (uint16_t x = 0u; x < map_w; ++x) {
            const GeneratedTile& gt = gen_map.at(x, y);
            Tile& t = w->tile_mut(x, y);
            t.terrain = gt.terrain;
            t.elevation = gt.elevation;
            t.stealth_forest = gt.stealth_forest;
            t.coast_buildable = gt.coast_buildable;
            t.resource_type = gt.resource_type;
            t.resource_amount = gt.resource_amount;

            uint8_t flags = 0u;
            if (gt.terrain == TileTerrain::Land || gt.terrain == TileTerrain::Ramp) {
                if (gt.resource_type == TileResourceType::None) {
                    flags |= aoa::nav::TILE_PASS_LAND;
                }
            } else if (gt.terrain == TileTerrain::ShallowWater) {
                flags |= static_cast<uint8_t>(aoa::nav::TILE_PASS_LAND |
                                              aoa::nav::TILE_PASS_WATER |
                                              aoa::nav::TILE_IS_SHALLOW);
            } else if (gt.terrain == TileTerrain::DeepWater) {
                flags |= aoa::nav::TILE_PASS_WATER;
            }
            w->nav_grid_.set_tile_flags(x, y, flags, 255u);
        }
    }

    for (uint32_t p = 0u; p < player_count; ++p) {
        PlayerState& ps = w->players_[p];
        ps.alive = true;
        ps.team = cfg.teams[p];
        ps.age = 0u;
        ps.resources[RES_FOOD] = w->ruleset_.start_food;
        ps.resources[RES_WOOD] = w->ruleset_.start_wood;
        ps.resources[RES_GOLD] = w->ruleset_.start_gold;
        ps.resources[RES_STONE] = w->ruleset_.start_stone;
        ps.fog_state.assign(total_tiles, 0u);
        ps.last_seen_enemy_tick.assign(total_tiles, 0u);
        ps.influence_aura.assign(total_tiles, 0u);
    }

    // Spawn each player's starting Capital TC (counts_as_landmark = true), 6 Villagers, 1 Scout
    for (const PlayerStart& start : gen_map.player_starts) {
        const PlayerSlot p = start.player_slot;
        Entity* tc = w->place_building_blueprint(p, 0u, start.tc_x, start.tc_y, false, true);
        if (tc) {
            tc->counts_as_landmark = true;
            tc->rally_x = start.rally_x;
            tc->rally_y = start.rally_y;
            tc->has_rally = true;
        }

        // Spawn 6 Villagers + 1 Scout on passable tiles around TC
        const uint16_t cx = static_cast<uint16_t>(start.tc_x + 2u);
        const uint16_t cy = static_cast<uint16_t>(start.tc_y + 2u);
        std::vector<std::pair<uint16_t, uint16_t>> spawn_tiles;
        for (int32_t r = 2; r <= 6 && spawn_tiles.size() < 7u; ++r) {
            for (int32_t dy = -r; dy <= r && spawn_tiles.size() < 7u; ++dy) {
                for (int32_t dx = -r; dx <= r && spawn_tiles.size() < 7u; ++dx) {
                    if (std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy) != r) continue;
                    const int32_t sx = static_cast<int32_t>(cx) + dx;
                    const int32_t sy = static_cast<int32_t>(cy) + dy;
                    if (!w->in_bounds(sx, sy)) continue;
                    const uint16_t ux = static_cast<uint16_t>(sx);
                    const uint16_t uy = static_cast<uint16_t>(sy);
                    if (w->nav_grid_.is_passable(ux, uy, NavLayer::Land, w->player_ally_mask(p))) {
                        spawn_tiles.emplace_back(ux, uy);
                    }
                }
            }
        }

        for (size_t k = 0u; k < 7u; ++k) {
            const uint16_t sx = (k < spawn_tiles.size()) ? spawn_tiles[k].first : start.rally_x;
            const uint16_t sy = (k < spawn_tiles.size()) ? spawn_tiles[k].second : start.rally_y;
            const uint8_t unit_slot = (k < 6u) ? 0u : 1u;
            const Fixed32 fx = Fixed32::from_int(sx) + Fixed32::half();
            const Fixed32 fy = Fixed32::from_int(sy) + Fixed32::half();
            w->spawn_entity(EntityKind::Unit, p, unit_slot, NavLayer::Land, fx, fy);
            if (const UnitDef* udef = w->ruleset_.find_unit(unit_slot)) {
                w->players_[p].pop += udef->pop_cost;
            }
        }
    }

    // Spawn wildlife, relics, sacred sites, trade posts
    for (const GeneratedSpawn& sp : gen_map.spawns) {
        const Fixed32 fx = Fixed32::from_int(sp.x) + Fixed32::half();
        const Fixed32 fy = Fixed32::from_int(sp.y) + Fixed32::half();
        switch (sp.kind) {
        case SpawnKind::Sheep: {
            const PlayerSlot owner = (sp.hint_player_slot < player_count) ? sp.hint_player_slot : kNeutralSlot;
            Entity& e = w->spawn_entity(EntityKind::Sheep, owner, 0u, NavLayer::Land, fx, fy);
            e.hp = 35;
            e.max_hp = 35;
            e.resource_amount = 250;
            break;
        }
        case SpawnKind::Deer: {
            Entity& e = w->spawn_entity(EntityKind::Deer, kNeutralSlot, 0u, NavLayer::Land, fx, fy);
            e.hp = 50;
            e.max_hp = 50;
            e.resource_amount = 350;
            break;
        }
        case SpawnKind::Boar: {
            Entity& e = w->spawn_entity(EntityKind::Boar, kNeutralSlot, 0u, NavLayer::Land, fx, fy);
            e.hp = 250;
            e.max_hp = 250;
            e.resource_amount = 2000;
            break;
        }
        case SpawnKind::Relic: {
            Entity& e = w->spawn_entity(EntityKind::Relic, kNeutralSlot, 0u, NavLayer::Land, fx, fy);
            e.hp = 100;
            e.max_hp = 100;
            break;
        }
        case SpawnKind::SacredSite: {
            Entity& e = w->spawn_entity(EntityKind::SacredSite, kNeutralSlot, 0u, NavLayer::Land, fx, fy);
            e.hp = 1000;
            e.max_hp = 1000;
            break;
        }
        case SpawnKind::TradePost: {
            Entity& e = w->spawn_entity(EntityKind::TradePost, kNeutralSlot, 0u, NavLayer::Land, fx, fy);
            e.hp = 1000;
            e.max_hp = 1000;
            break;
        }
        }
    }

    w->recompute_influence_auras();
    w->update_los_all_players();
    return w;
}

void World::set_command_observer(ICommandObserver* observer) noexcept {
    command_queue_.set_observer(observer);
}

Fixed32 World::tick_dt() const noexcept {
    return Fixed32::from_ratio(1, AOA_TICK_HZ);
}

bool World::is_game_over() const noexcept { return game_over_; }
int8_t World::winning_team() const noexcept { return winning_team_; }
VictoryReason World::victory_reason() const noexcept { return victory_reason_; }

int32_t World::market_price_gold(uint8_t resource_idx) const noexcept {
    const uint8_t idx = (resource_idx == RES_STONE) ? 2u : resource_idx;
    if (idx >= 3u) return 0;
    return market_.base_price[idx];
}

int32_t World::market_buy_price(uint8_t resource_idx) const noexcept {
    const uint8_t idx = (resource_idx == RES_STONE) ? 2u : resource_idx;
    return market_.buy_price(idx);
}

int32_t World::market_sell_price(uint8_t resource_idx) const noexcept {
    const uint8_t idx = (resource_idx == RES_STONE) ? 2u : resource_idx;
    return market_.sell_price(idx);
}

uint8_t World::player_ally_mask(PlayerSlot p) const noexcept {
    if (p >= player_count_) return 0u;
    const uint8_t my_team = players_[p].team;
    uint8_t mask = 0u;
    for (uint32_t i = 0u; i < player_count_; ++i) {
        if (players_[i].team == my_team) {
            mask = static_cast<uint8_t>(mask | (1u << i));
        }
    }
    return mask;
}

bool World::is_ally_or_self(PlayerSlot a, PlayerSlot b) const noexcept {
    if (a >= player_count_ || b >= player_count_) {
        return a == b;
    }
    return players_[a].team == players_[b].team;
}

bool World::is_enemy(PlayerSlot a, PlayerSlot b) const noexcept {
    if (a == kNeutralSlot || b == kNeutralSlot) {
        return false;
    }
    if (a >= player_count_ || b >= player_count_) {
        return false;
    }
    return players_[a].team != players_[b].team;
}

bool World::is_entity_visible_to(PlayerSlot viewer, const Entity& target) const noexcept {
    if (!target.alive || target.garrisoned_in_id != 0u) return false;
    if (viewer >= player_count_) return false;
    if (is_ally_or_self(viewer, target.owner_slot)) return true;

    if (target.kind == EntityKind::Building) {
        for (uint8_t dy = 0u; dy < target.footprint_h; ++dy) {
            for (uint8_t dx = 0u; dx < target.footprint_w; ++dx) {
                if (fog_state(viewer, static_cast<uint16_t>(target.tile_x + dx),
                              static_cast<uint16_t>(target.tile_y + dy)) == 2u) {
                    return true;
                }
            }
        }
        return false;
    }

    const uint16_t tx = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, target.x.floor_int())));
    const uint16_t ty = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, target.y.floor_int())));
    const uint8_t fs = fog_state(viewer, tx, ty);
    if (target.in_stealth) {
        if (fs == 2u) return true;
        if (target.stealth_revealed_until_tick > tick_) {
            const uint8_t tm = players_[viewer].team;
            if (los_cache_valid_ && tm < AOA_MAX_PLAYERS) {
                return is_tile_in_unstealth_los(map_w_, map_h_, tiles_, team_vision_sources_[tm], tx, ty);
            }
            vis_check_scratch_.clear();
            for (const Entity& e : entities_) {
                if (!e.alive || e.garrisoned_in_id != 0u) continue;
                if (!is_ally_or_self(viewer, e.owner_slot)) continue;
                if (e.kind == EntityKind::Building && !e.is_built) continue;
                VisionSource vs{};
                vs.x = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, e.x.floor_int())));
                vs.y = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, e.y.floor_int())));
                vs.elevation = tile(vs.x, vs.y).elevation;
                if (e.kind == EntityKind::Unit) {
                    const UnitDef* ud = ruleset_.find_unit(e.def_idx);
                    vs.radius = ud ? ud->los_radius : 6u;
                } else if (e.kind == EntityKind::Building) {
                    const BuildingDef* bd = ruleset_.find_building(e.def_idx);
                    vs.radius = bd ? bd->los_radius : 6u;
                }
                vis_check_scratch_.push_back(vs);
            }
            return is_tile_in_unstealth_los(map_w_, map_h_, tiles_, vis_check_scratch_, tx, ty);
        }
        return false;
    }

    if (target.kind == EntityKind::Relic || target.kind == EntityKind::SacredSite ||
        target.kind == EntityKind::TradePost) {
        return fs >= 1u;
    }
    return fs == 2u;
}

uint8_t World::entity_class_of(const Entity& e) const noexcept {
    if (e.kind == EntityKind::Unit) {
        const UnitDef* u = ruleset_.find_unit(e.def_idx);
        return u ? u->entity_class : 0u;
    }
    if (e.kind == EntityKind::Building) {
        const BuildingDef* b = ruleset_.find_building(e.def_idx);
        return b ? b->entity_class : 16u;
    }
    return 23u; // Objectives & Wildlife
}

Entity& World::spawn_entity(EntityKind kind,
                            PlayerSlot owner,
                            uint8_t def_idx,
                            NavLayer layer,
                            Fixed32 x,
                            Fixed32 y) {
    Entity e{};
    e.id = next_entity_id_++;
    e.owner_slot = owner;
    e.kind = kind;
    e.def_idx = def_idx;
    e.layer = layer;
    e.alive = true;
    e.x = x;
    e.y = y;
    e.prev_x = x;
    e.prev_y = y;
    e.yield_side = (e.id & 1u) ? int8_t{1} : int8_t{-1};

    if (kind == EntityKind::Unit) {
        if (const UnitDef* u = ruleset_.find_unit(def_idx)) {
            e.max_hp = u->max_hp;
            e.hp = u->max_hp;
            e.melee_armor = u->melee_armor;
            e.ranged_armor = u->ranged_armor;
            e.fire_armor = u->fire_armor;
            if ((u->attr_flags & ATTR_CHARGE) != 0u) {
                e.charge_state = ChargeState::Ready;
            }
            if ((u->attr_flags & ATTR_PACK_UNPACK) != 0u) {
                e.siege_pack_state = SiegePackState::Packed;
            }
        }
    }
    if (e.id >= id_to_idx_.size()) {
        id_to_idx_.resize(static_cast<size_t>(e.id) + 256u, -1);
    }
    id_to_idx_[e.id] = static_cast<int32_t>(entities_.size());
    entities_.push_back(std::move(e));
    actor_slots_cache_valid_.fill(false);
    return entities_.back();
}

bool World::can_afford(PlayerSlot p, const int32_t (&cost)[RES_COUNT]) const noexcept {
    if (p >= player_count_) return false;
    for (size_t i = 0u; i < RES_COUNT; ++i) {
        if (players_[p].resources[i] < cost[i]) {
            return false;
        }
    }
    return true;
}

void World::deduct_cost(PlayerSlot p, const int32_t (&cost)[RES_COUNT]) noexcept {
    if (p >= player_count_) return;
    for (size_t i = 0u; i < RES_COUNT; ++i) {
        players_[p].resources[i] -= cost[i];
    }
}

void World::grant_resource(PlayerSlot p, uint8_t res_type, int32_t amount) noexcept {
    if (p >= player_count_ || res_type >= RES_COUNT || amount <= 0) return;
    players_[p].resources[res_type] += amount;
    const size_t bucket = static_cast<size_t>((tick_ / AOA_TICK_HZ) % 60u);
    players_[p].income_buckets[res_type][bucket] += amount;
}

bool World::has_tech(PlayerSlot p, uint8_t tech_slot) const noexcept {
    if (p >= player_count_ || tech_slot >= 64u) return false;
    return (players_[p].tech_unlocked_mask & (1ULL << tech_slot)) != 0ULL;
}

int32_t World::tech_sum(PlayerSlot p, TechEffectType fx) const noexcept {
    if (p >= player_count_) return 0;
    int32_t total = 0;
    const uint64_t mask = players_[p].tech_unlocked_mask;
    for (const TechDef& t : ruleset_.techs) {
        if (t.slot < 64u && ((mask & (1ULL << t.slot)) != 0ULL) && t.effect_type == fx) {
            total += t.effect_value;
        }
    }
    return total;
}

void World::apply_tech_to_existing_entities(PlayerSlot p, const TechDef& tech) noexcept {
    for (Entity& e : entities_) {
        if (!e.alive || e.owner_slot != p) continue;
        if (e.kind == EntityKind::Unit) {
            const UnitDef* udef = ruleset_.find_unit(e.def_idx);
            if (!udef) continue;
            switch (tech.effect_type) {
            case TechEffectType::MeleeArm:
                e.melee_armor += tech.effect_value;
                break;
            case TechEffectType::RangedArm:
                e.ranged_armor += tech.effect_value;
                break;
            case TechEffectType::VillagerHp:
                if (e.def_idx == 0u) {
                    e.max_hp += tech.effect_value;
                    e.hp += tech.effect_value;
                }
                break;
            case TechEffectType::MonkHp:
                if (e.def_idx == 9u) {
                    e.max_hp += tech.effect_value;
                    e.hp += tech.effect_value;
                }
                break;
            case TechEffectType::Biology:
                if (udef->is_cavalry) {
                    const int32_t add = (udef->max_hp * tech.effect_value) / 100;
                    e.max_hp += add;
                    e.hp += add;
                }
                break;
            case TechEffectType::SiegeHp:
                if (udef->is_siege) {
                    const int32_t add = (udef->max_hp * tech.effect_value) / 100;
                    e.max_hp += add;
                    e.hp += add;
                }
                break;
            case TechEffectType::ShipArmor:
                if ((udef->attr_flags & ATTR_NAVAL) != 0u) {
                    e.melee_armor += tech.effect_value;
                    e.ranged_armor += tech.effect_value;
                }
                break;
            default:
                break;
            }
        } else if (e.kind == EntityKind::Building && tech.effect_type == TechEffectType::BuildingHp) {
            if (const BuildingDef* bdef = ruleset_.find_building(e.def_idx)) {
                const int32_t add = (bdef->max_hp * tech.effect_value) / 100;
                e.max_hp += add;
                e.hp += add;
            }
        }
    }
}

void World::recompute_pop_cap(PlayerSlot p) noexcept {
    if (p >= player_count_) return;
    uint32_t total = 0u;
    for (const Entity& e : entities_) {
        if (e.alive && e.owner_slot == p && e.kind == EntityKind::Building && e.is_built) {
            if (const BuildingDef* bdef = ruleset_.find_building(e.def_idx)) {
                total += bdef->pop_bonus;
            }
        }
    }
    players_[p].pop_cap = std::min(total, ruleset_.pop_hard_cap);
}

void World::recompute_influence_auras() noexcept {
    const size_t total = static_cast<size_t>(map_w_) * static_cast<size_t>(map_h_);
    for (uint32_t p = 0u; p < player_count_; ++p) {
        players_[p].influence_aura.assign(total, 0u);
    }

    for (const Entity& e : entities_) {
        if (!e.alive || e.kind != EntityKind::Building || !e.is_built || e.owner_slot >= player_count_) {
            continue;
        }
        const BuildingDef* bdef = ruleset_.find_building(e.def_idx);
        if (!bdef || bdef->influence_radius == 0u || bdef->influence_strength <= 0) {
            continue;
        }

        const int32_t rad = static_cast<int32_t>(bdef->influence_radius);
        const int32_t r2 = rad * rad;
        const int32_t cx = static_cast<int32_t>(e.tile_x) + static_cast<int32_t>(e.footprint_w) / 2;
        const int32_t cy = static_cast<int32_t>(e.tile_y) + static_cast<int32_t>(e.footprint_h) / 2;
        const uint8_t str_val = static_cast<uint8_t>(std::min<int32_t>(255, bdef->influence_strength));

        const int32_t y0 = std::max<int32_t>(0, cy - rad);
        const int32_t y1 = std::min<int32_t>(static_cast<int32_t>(map_h_) - 1, cy + rad);
        const int32_t x0 = std::max<int32_t>(0, cx - rad);
        const int32_t x1 = std::min<int32_t>(static_cast<int32_t>(map_w_) - 1, cx + rad);

        auto& grid = players_[e.owner_slot].influence_aura;
        for (int32_t y = y0; y <= y1; ++y) {
            for (int32_t x = x0; x <= x1; ++x) {
                const int32_t dx = x - cx;
                const int32_t dy = y - cy;
                if (dx * dx + dy * dy <= r2) {
                    const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(map_w_) + static_cast<size_t>(x);
                    if (grid[idx] < str_val) {
                        grid[idx] = str_val;
                    }
                }
            }
        }
    }
}

bool World::find_nearest_passable_tile(uint16_t sx,
                                       uint16_t sy,
                                       NavLayer layer,
                                       uint8_t gate_mask,
                                       uint16_t& out_x,
                                       uint16_t& out_y,
                                       uint16_t max_radius) const noexcept {
    if (sx < map_w_ && sy < map_h_ && nav_grid_.is_passable(sx, sy, layer, gate_mask)) {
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
        const int32_t y1 = std::min<int32_t>(static_cast<int32_t>(map_h_) - 1, static_cast<int32_t>(sy) + r);
        const int32_t x0 = std::max<int32_t>(0, static_cast<int32_t>(sx) - r);
        const int32_t x1 = std::min<int32_t>(static_cast<int32_t>(map_w_) - 1, static_cast<int32_t>(sx) + r);

        for (int32_t y = y0; y <= y1; ++y) {
            for (int32_t x = x0; x <= x1; ++x) {
                const uint16_t ux = static_cast<uint16_t>(x);
                const uint16_t uy = static_cast<uint16_t>(y);
                if (!nav_grid_.is_passable(ux, uy, layer, gate_mask)) {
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

void World::update_los_all_players() {
    los_cache_valid_ = false;
    los_live_ent_indices_.clear();
    los_live_ent_indices_.reserve(entities_.size());

    // 1. Update in_stealth flag for every alive unit standing on stealth_forest,
    //    and collect live non-garrisoned player-owned entities for LOS/enemy tracking.
    for (uint32_t idx = 0u; idx < static_cast<uint32_t>(entities_.size()); ++idx) {
        Entity& e = entities_[idx];
        if (!e.alive || e.garrisoned_in_id != 0u) {
            e.in_stealth = false;
            continue;
        }
        if (e.owner_slot < player_count_) {
            los_live_ent_indices_.push_back(idx);
        }
        if (e.kind != EntityKind::Unit) {
            e.in_stealth = false;
            continue;
        }
        const UnitDef* ud = ruleset_.find_unit(e.def_idx);
        const bool can_stealth = (ud != nullptr) && ((ud->attr_flags & ATTR_NAVAL) == 0u) && !ud->is_siege;
        if (!can_stealth) {
            e.in_stealth = false;
            continue;
        }
        const uint16_t tx = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, e.x.floor_int())));
        const uint16_t ty = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, e.y.floor_int())));
        e.in_stealth = tile(tx, ty).stealth_forest;
    }

    // 2. Compute team-shared LOS per distinct team (with VisionSource deduplication & caching)
    los_teams_done_.clear();

    for (uint32_t p = 0u; p < player_count_; ++p) {
        const uint8_t tm = players_[p].team;
        if (std::find(los_teams_done_.begin(), los_teams_done_.end(), tm) != los_teams_done_.end()) {
            continue;
        }
        los_teams_done_.push_back(tm);
        los_sources_scratch_.clear();

        for (uint32_t idx : los_live_ent_indices_) {
            const Entity& e = entities_[idx];
            if (players_[e.owner_slot].team != tm) continue;
            if (e.kind == EntityKind::Building && !e.is_built) continue;

            VisionSource vs{};
            if (e.kind == EntityKind::Building) {
                vs.x = static_cast<uint16_t>(std::min<int32_t>(map_w_ - 1, e.tile_x + e.footprint_w / 2));
                vs.y = static_cast<uint16_t>(std::min<int32_t>(map_h_ - 1, e.tile_y + e.footprint_h / 2));
                const BuildingDef* bdef = ruleset_.find_building(e.def_idx);
                vs.radius = bdef ? bdef->los_radius : 6u;
                vs.is_scout_or_tower = (e.def_idx == 0u || e.def_idx == 15u ||
                                        e.def_idx == 16u || e.def_idx == 28u);
                vs.elevation = tile(vs.x, vs.y).elevation;
                vs.in_stealth_forest = false;
            } else if (e.kind == EntityKind::Unit) {
                vs.x = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, e.x.floor_int())));
                vs.y = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, e.y.floor_int())));
                const UnitDef* udef = ruleset_.find_unit(e.def_idx);
                vs.radius = udef ? udef->los_radius : 6u;
                vs.is_scout_or_tower = (e.def_idx == 1u); // Scout
                const Tile& t = tile(vs.x, vs.y);
                vs.elevation = t.elevation;
                vs.in_stealth_forest = t.stealth_forest;
            } else {
                continue;
            }
            los_sources_scratch_.push_back(vs);
        }

        // Sort & deduplicate identical (x, y, elevation, is_scout_or_tower, in_stealth_forest), keeping max radius
        std::sort(los_sources_scratch_.begin(), los_sources_scratch_.end(),
                  [](const VisionSource& a, const VisionSource& b) {
                      if (a.y != b.y) return a.y < b.y;
                      if (a.x != b.x) return a.x < b.x;
                      if (a.elevation != b.elevation) return a.elevation < b.elevation;
                      if (a.is_scout_or_tower != b.is_scout_or_tower) {
                          return a.is_scout_or_tower < b.is_scout_or_tower;
                      }
                      if (a.in_stealth_forest != b.in_stealth_forest) {
                          return a.in_stealth_forest < b.in_stealth_forest;
                      }
                      return a.radius > b.radius; // largest radius first!
                  });
        if (!los_sources_scratch_.empty()) {
            size_t write = 1u;
            for (size_t i = 1u; i < los_sources_scratch_.size(); ++i) {
                const VisionSource& prev = los_sources_scratch_[write - 1u];
                const VisionSource& cur = los_sources_scratch_[i];
                if (cur.x == prev.x && cur.y == prev.y && cur.elevation == prev.elevation &&
                    cur.is_scout_or_tower == prev.is_scout_or_tower &&
                    cur.in_stealth_forest == prev.in_stealth_forest) {
                    continue; // prev has >= cur.radius
                }
                los_sources_scratch_[write++] = cur;
            }
            los_sources_scratch_.resize(write);
        }

        team_vision_sources_[tm] = los_sources_scratch_;
        if (prev_team_vis_[tm].size() != tiles_.size() ||
            team_vision_sources_[tm] != prev_team_vision_sources_[tm]) {
            compute_team_los_cached(map_w_, map_h_, tiles_, team_vision_sources_[tm],
                                    los_stamp_cache_, prev_team_vis_[tm]);
            prev_team_vision_sources_[tm] = team_vision_sources_[tm];
        }
        const std::vector<uint8_t>& team_vis = prev_team_vis_[tm];

        // Apply team_vis to all players on team `tm`
        for (uint32_t q = 0u; q < player_count_; ++q) {
            if (players_[q].team != tm) continue;
            PlayerState& ps = players_[q];
            uint8_t* fog_ptr = ps.fog_state.data();
            const uint8_t* vis_ptr = team_vis.data();
            const size_t n_tiles = team_vis.size();
            for (size_t i = 0u; i < n_tiles; ++i) {
                const uint8_t v = vis_ptr[i];
                const uint8_t old = fog_ptr[i];
                const uint8_t explored = static_cast<uint8_t>((old | (old >> 1u)) & 1u);
                fog_ptr[i] = static_cast<uint8_t>((v << 1u) | (static_cast<uint8_t>(v ^ 1u) & explored));
            }

            // Update last_seen_enemy_tick and fog_buildings
            for (uint32_t idx : los_live_ent_indices_) {
                const Entity& cand = entities_[idx];
                if (players_[cand.owner_slot].team == tm) continue;
                // Inline fast visibility check (cache is valid for team `tm`!)
                bool visible = false;
                if (cand.kind == EntityKind::Building) {
                    for (uint8_t dy = 0u; dy < cand.footprint_h && !visible; ++dy) {
                        for (uint8_t dx = 0u; dx < cand.footprint_w; ++dx) {
                            if (fog_state(static_cast<uint8_t>(q),
                                          static_cast<uint16_t>(cand.tile_x + dx),
                                          static_cast<uint16_t>(cand.tile_y + dy)) == 2u) {
                                visible = true;
                                break;
                            }
                        }
                    }
                } else {
                    const uint16_t cx = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, cand.x.floor_int())));
                    const uint16_t cy = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, cand.y.floor_int())));
                    const uint8_t fs = fog_ptr[static_cast<size_t>(cy) * static_cast<size_t>(map_w_) +
                                               static_cast<size_t>(cx)];
                    if (!cand.in_stealth) {
                        visible = (fs == 2u);
                    } else if (fs == 2u) {
                        visible = true;
                    } else if (cand.stealth_revealed_until_tick > tick_) {
                        visible = is_tile_in_unstealth_los(map_w_, map_h_, tiles_,
                                                           team_vision_sources_[tm], cx, cy);
                    }
                }
                if (!visible) continue;

                const uint16_t ex = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, cand.x.floor_int())));
                const uint16_t ey = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, cand.y.floor_int())));
                ps.last_seen_enemy_tick[static_cast<size_t>(ey) * static_cast<size_t>(map_w_) +
                                        static_cast<size_t>(ex)] = tick_;

                if (cand.kind == EntityKind::Building) {
                    auto it = std::lower_bound(ps.fog_buildings.begin(), ps.fog_buildings.end(), cand.id,
                                               [](const FogBuildingSnapshot& s, uint32_t id) { return s.entity_id < id; });
                    FogBuildingSnapshot snap{};
                    snap.entity_id = cand.id;
                    snap.owner_slot = cand.owner_slot;
                    snap.def_idx = cand.def_idx;
                    snap.tile_x = cand.tile_x;
                    snap.tile_y = cand.tile_y;
                    snap.footprint_w = cand.footprint_w;
                    snap.footprint_h = cand.footprint_h;
                    snap.gate_open = cand.gate_open;
                    snap.gate_orient_ns = cand.gate_orient_ns;
                    snap.last_seen_tick = tick_;
                    if (it != ps.fog_buildings.end() && it->entity_id == cand.id) {
                        *it = snap;
                    } else {
                        ps.fog_buildings.insert(it, snap);
                    }
                }
            }

            // Prune fog_buildings whose footprint is currently visible (== 2) and building is gone
            ps.fog_buildings.erase(
                std::remove_if(ps.fog_buildings.begin(), ps.fog_buildings.end(),
                               [&](const FogBuildingSnapshot& s) {
                                   bool any_vis = false;
                                   for (uint8_t dy = 0u; dy < s.footprint_h && !any_vis; ++dy) {
                                       for (uint8_t dx = 0u; dx < s.footprint_w; ++dx) {
                                           if (fog_state(static_cast<uint8_t>(q),
                                                         static_cast<uint16_t>(s.tile_x + dx),
                                                         static_cast<uint16_t>(s.tile_y + dy)) == 2u) {
                                               any_vis = true;
                                               break;
                                           }
                                       }
                                   }
                                   if (!any_vis) return false;
                                   const Entity* live = find_entity(s.entity_id);
                                   return (live == nullptr || !live->alive);
                               }),
                ps.fog_buildings.end());
        }
    }
    los_cache_valid_ = true;
}

void World::compute_actor_entity_slots(uint8_t viewer_slot,
                                       uint32_t out_entity_ids[AOA_MAX_ENTITIES]) const noexcept {
    if (viewer_slot >= player_count_) {
        for (uint32_t i = 0u; i < AOA_MAX_ENTITIES; ++i) {
            out_entity_ids[i] = 0u;
        }
        return;
    }
    if (actor_slots_cache_valid_[viewer_slot]) {
        std::memcpy(out_entity_ids, actor_slots_cache_[viewer_slot].data(),
                    AOA_MAX_ENTITIES * sizeof(uint32_t));
        return;
    }
    for (uint32_t i = 0u; i < AOA_MAX_ENTITIES; ++i) {
        out_entity_ids[i] = 0u;
    }

    slot_cands_scratch_.clear();
    slot_cands_scratch_.reserve(entities_.size());

    slot_own_units_scratch_.clear();
    for (uint32_t idx = 0u; idx < static_cast<uint32_t>(entities_.size()); ++idx) {
        const Entity& own = entities_[idx];
        if (own.alive && own.owner_slot == viewer_slot && own.kind == EntityKind::Unit) {
            slot_own_units_scratch_.push_back(idx);
        }
    }

    const uint64_t near_enemy_r2 = static_cast<uint64_t>(8 * Fixed32::kScale) * static_cast<uint64_t>(8 * Fixed32::kScale);

    for (const Entity& e : entities_) {
        if (!e.alive || is_slot_excluded_from_actor_slots(e)) {
            continue;
        }
        if (!is_entity_visible_to(viewer_slot, e)) {
            continue;
        }

        uint8_t tier = 4u;
        if (e.owner_slot == viewer_slot) {
            if (e.kind == EntityKind::Building) {
                if (e.def_idx == 0u || e.def_idx == 14u || e.def_idx == 23u ||
                    e.def_idx == 25u || e.def_idx == 27u || e.def_idx == 28u || e.def_idx == 29u ||
                    (e.def_idx >= 17u && e.def_idx <= 22u)) {
                    tier = 1u;
                } else if (e.def_idx == 16u || e.def_idx == 15u ||
                           e.def_idx == 6u || e.def_idx == 7u || e.def_idx == 8u || e.def_idx == 9u) {
                    tier = 3u;
                } else {
                    tier = 4u;
                }
            } else if (e.kind == EntityKind::Unit) {
                const UnitDef* udef = ruleset_.find_unit(e.def_idx);
                if (e.def_idx == 9u || e.def_idx == 19u || (udef && udef->is_siege)) {
                    tier = 1u;
                } else if (e.def_idx == 0u) {
                    if (e.order_type == OrderType::None || e.order_type == OrderType::Build ||
                        e.order_type == OrderType::Repair || (e.last_hit_tick > 0u && tick_ - e.last_hit_tick <= 32u)) {
                        tier = 1u;
                    } else {
                        tier = 4u;
                    }
                } else {
                    const bool active = (e.order_type != OrderType::None) || e.in_stealth ||
                                        (e.last_hit_tick > 0u && tick_ - e.last_hit_tick <= 32u);
                    if (active) {
                        tier = 2u;
                    } else {
                        tier = 3u;
                    }
                }
            }
        } else if (is_ally_or_self(viewer_slot, e.owner_slot)) {
            tier = (e.kind == EntityKind::Unit) ? 3u : 4u;
        } else if (is_enemy(viewer_slot, e.owner_slot)) {
            if (e.kind == EntityKind::Building) {
                if (e.def_idx == 0u || e.def_idx == 14u || e.def_idx == 16u ||
                    e.def_idx == 23u || e.def_idx == 25u || e.def_idx == 27u ||
                    (e.def_idx >= 17u && e.def_idx <= 22u)) {
                    tier = 2u;
                } else {
                    tier = 3u;
                }
            } else {
                const UnitDef* udef = ruleset_.find_unit(e.def_idx);
                if (e.def_idx == 9u || e.def_idx == 19u || (udef && udef->is_siege)) {
                    tier = 2u;
                } else {
                    tier = 3u;
                }
            }
        } else {
            // Neutral objectives & wildlife
            if (e.kind == EntityKind::Relic || e.kind == EntityKind::SacredSite || e.kind == EntityKind::TradePost) {
                tier = 3u;
            } else if (e.kind == EntityKind::Sheep || e.kind == EntityKind::DeerCarcass) {
                tier = 3u;
            } else {
                bool near_own = false;
                for (uint32_t oidx : slot_own_units_scratch_) {
                    const Entity& own = entities_[oidx];
                    if (detail::dist2_raw_pts(own.x, own.y, e.x, e.y) <= near_enemy_r2) {
                        near_own = true;
                        break;
                    }
                }
                tier = near_own ? 3u : 4u;
            }
        }

        slot_cands_scratch_.push_back(SlotCand{tier, e.id});
    }

    auto cmp = [](const SlotCand& a, const SlotCand& b) {
        if (a.tier != b.tier) return a.tier < b.tier;
        return a.id < b.id;
    };
    const size_t limit = std::min<size_t>(AOA_MAX_ENTITIES, slot_cands_scratch_.size());
    if (slot_cands_scratch_.size() > AOA_MAX_ENTITIES) {
        std::partial_sort(slot_cands_scratch_.begin(),
                          slot_cands_scratch_.begin() + AOA_MAX_ENTITIES,
                          slot_cands_scratch_.end(), cmp);
    } else {
        std::sort(slot_cands_scratch_.begin(), slot_cands_scratch_.end(), cmp);
    }

    for (size_t i = 0u; i < limit; ++i) {
        out_entity_ids[i] = slot_cands_scratch_[i].id;
    }
    std::memcpy(actor_slots_cache_[viewer_slot].data(), out_entity_ids,
                AOA_MAX_ENTITIES * sizeof(uint32_t));
    actor_slots_cache_valid_[viewer_slot] = true;
}

void World::query_entities_in_area(uint8_t player_slot,
                                   uint8_t entity_class,
                                   uint16_t src_coarse_xy,
                                   uint8_t area_radius_idx,
                                   std::vector<uint32_t>& out_ids) const {
    out_ids.clear();
    if (player_slot >= player_count_ || entity_class >= AOA_NUM_ENTITY_CLASSES) {
        return;
    }
    static constexpr int32_t kCoarseRadii[AOA_NUM_AREA_RADII] = {1, 2, 4, 8};
    const uint8_t r_idx = (area_radius_idx < AOA_NUM_AREA_RADII) ? area_radius_idx : 0u;
    const int32_t fine_rad = kCoarseRadii[r_idx] * static_cast<int32_t>(AOA_SUBTILE_DIM);
    const Fixed32 fine_rad_fx = Fixed32::from_int(fine_rad);
    const uint64_t r2 = static_cast<uint64_t>(fine_rad_fx.raw()) * static_cast<uint64_t>(fine_rad_fx.raw());

    const uint16_t cx = static_cast<uint16_t>(src_coarse_xy % AOA_SPATIAL_GRID_DIM);
    const uint16_t cy = static_cast<uint16_t>(src_coarse_xy / AOA_SPATIAL_GRID_DIM);
    const Fixed32 center_x = Fixed32::from_int(static_cast<int32_t>(cx) * 4 + 2);
    const Fixed32 center_y = Fixed32::from_int(static_cast<int32_t>(cy) * 4 + 2);

    for (const Entity& e : entities_) {
        if (!e.alive || e.owner_slot != player_slot || e.garrisoned_in_id != 0u) continue;
        if (entity_class_of(e) != entity_class) continue;
        if (detail::dist2_raw_pts(e.x, e.y, center_x, center_y) <= r2) {
            out_ids.push_back(e.id);
        }
    }
}

void World::resolve_selection(const SimCommand& cmd, std::vector<EntityID>& out_ids) const {
    out_ids.clear();
    if (!cmd.selected_entity_ids.empty()) {
        for (EntityID id : cmd.selected_entity_ids) {
            const Entity* e = find_entity(id);
            if (e && e->alive && e->owner_slot == cmd.player_slot) {
                out_ids.push_back(id);
            }
        }
        return;
    }

    switch (cmd.select_mode) {
    case AOA_SEL_NONE:
    case AOA_SEL_SINGLE_ENTITY:
        break;
    case AOA_SEL_TYPE_IN_AREA:
        query_entities_in_area(cmd.player_slot, cmd.entity_class,
                               cmd.src_coarse_xy, cmd.area_radius_idx, out_ids);
        break;
    case AOA_SEL_CONTROL_GROUP:
        if (cmd.player_slot < player_count_ && cmd.control_group_idx < AOA_NUM_CONTROL_GROUPS) {
            for (EntityID id : players_[cmd.player_slot].control_groups[cmd.control_group_idx]) {
                const Entity* e = find_entity(id);
                if (e && e->alive && e->owner_slot == cmd.player_slot) {
                    out_ids.push_back(id);
                }
            }
        }
        break;
    case AOA_SEL_IDLE_VILLAGER:
        for (const Entity& e : entities_) {
            if (e.alive && e.owner_slot == cmd.player_slot &&
                e.kind == EntityKind::Unit && e.def_idx == 0u &&
                e.garrisoned_in_id == 0u && e.order_type == OrderType::None) {
                out_ids.push_back(e.id);
            }
        }
        break;
    case AOA_SEL_ALL_IDLE_MILITARY:
        for (const Entity& e : entities_) {
            if (e.alive && e.owner_slot == cmd.player_slot &&
                e.kind == EntityKind::Unit && e.garrisoned_in_id == 0u &&
                e.order_type == OrderType::None &&
                e.def_idx != 0u && e.def_idx != 16u && e.def_idx != 17u && e.def_idx != 18u) {
                out_ids.push_back(e.id);
            }
        }
        break;
    }
}

AoaStatus World::submit_human_command(const AoaHumanCommand& cmd) {
    return command_queue_.submit_human_command(tick_, player_count_, cmd);
}

AoaStatus World::submit_ai_action(const AoaAiAction& act, bool strict_stagger) {
    return command_queue_.submit_ai_action(*this, act, strict_stagger);
}

AoaStatus World::submit_sim_command(const SimCommand& cmd) {
    return command_queue_.submit_normalized(cmd, tick_, player_count_);
}

void World::execute_command(const SimCommand& cmd) {
    if (cmd.player_slot >= player_count_ || !players_[cmd.player_slot].alive) {
        return;
    }
    const PlayerSlot p = cmd.player_slot;
    bool accepted = true;

    std::vector<EntityID>& sel = sel_scratch_;
    resolve_selection(cmd, sel);

    const uint16_t clamped_x = std::min<uint16_t>(cmd.target_tile_x, static_cast<uint16_t>(map_w_ - 1u));
    const uint16_t clamped_y = std::min<uint16_t>(cmd.target_tile_y, static_cast<uint16_t>(map_h_ - 1u));

    switch (cmd.verb) {
    case AOA_VERB_NO_OP:
        break;

    case AOA_VERB_MOVE:
    case AOA_VERB_ATTACK_MOVE: {
        if (sel.empty()) { accepted = false; break; }
        AoaFormation form = AOA_FORM_LINE;
        if (const Entity* first = find_entity(sel[0])) {
            form = first->formation;
        }
        assign_formation_offsets(sel, clamped_x, clamped_y, form);
        const OrderType ord = (cmd.verb == AOA_VERB_MOVE) ? OrderType::Move : OrderType::AttackMove;
        for (EntityID id : sel) {
            Entity* u = find_entity_mut(id);
            if (!u || u->kind != EntityKind::Unit || u->garrisoned_in_id != 0u) continue;
            undock_siege_tower(*u);
            u->order_type = ord;
            u->order_target_id = 0u;
            u->order_x = clamped_x;
            u->order_y = clamped_y;
            u->nav_goal_x = clamped_x;
            u->nav_goal_y = clamped_y;
            const UnitDef* ud = ruleset_.find_unit(u->def_idx);
            if (ud && (ud->attr_flags & ATTR_NAVAL) != 0u) {
                u->nav_goal_layer = NavLayer::Water;
            } else if ((nav_grid_.tile_flags(clamped_x, clamped_y) & aoa::nav::TILE_PASS_WALL_TOP) != 0u &&
                       ud && (ud->attr_flags & ATTR_WALL_BOARDABLE) != 0u) {
                u->nav_goal_layer = NavLayer::WallTop;
            } else {
                u->nav_goal_layer = NavLayer::Land;
            }
            u->brace_active = false;
        }
        break;
    }

    case AOA_VERB_ATTACK_TARGET: {
        const Entity* tgt = find_entity(cmd.target_entity_id);
        if (sel.empty() || !tgt || !tgt->alive || !is_enemy(p, tgt->owner_slot)) {
            accepted = false;
            break;
        }
        for (EntityID id : sel) {
            Entity* u = find_entity_mut(id);
            if (!u || u->kind != EntityKind::Unit || u->garrisoned_in_id != 0u) continue;
            undock_siege_tower(*u);
            u->order_type = OrderType::AttackTarget;
            u->order_target_id = tgt->id;
            u->brace_active = false;
        }
        break;
    }

    case AOA_VERB_GATHER_OR_INTERACT: {
        if (sel.empty()) { accepted = false; break; }
        Entity* tgt = find_entity_mut(cmd.target_entity_id);
        if (!tgt && in_bounds(clamped_x, clamped_y)) {
            const Tile& t = tile(clamped_x, clamped_y);
            if (t.occupant_building_id != 0u) {
                tgt = find_entity_mut(t.occupant_building_id);
            }
        }
        for (EntityID id : sel) {
            Entity* u = find_entity_mut(id);
            if (!u || u->kind != EntityKind::Unit || u->garrisoned_in_id != 0u) continue;
            undock_siege_tower(*u);
            if ((u->def_idx == 16u || u->def_idx == 18u) && tgt && tgt->alive) {
                // Trader / Trade Ship
                EntityID home_id = 0u;
                uint64_t best_d2 = UINT64_MAX;
                const uint8_t home_bldg = (u->def_idx == 16u) ? 11u : 14u;
                for (const Entity& cand : entities_) {
                    if (cand.alive && cand.owner_slot == p && cand.kind == EntityKind::Building &&
                        cand.is_built && cand.def_idx == home_bldg) {
                        const uint64_t d2 = detail::dist2_raw_pts(u->x, u->y, cand.x, cand.y);
                        if (d2 < best_d2) {
                            best_d2 = d2;
                            home_id = cand.id;
                        }
                    }
                }
                if (home_id == 0u && u->def_idx == 16u) {
                    for (const Entity& cand : entities_) {
                        if (cand.alive && cand.owner_slot == p && cand.kind == EntityKind::Building &&
                            cand.is_built && cand.def_idx == 0u) {
                            home_id = cand.id;
                            break;
                        }
                    }
                }
                if (home_id != 0u && tgt->id != home_id) {
                    u->order_type = OrderType::Trade;
                    u->trade_home_id = home_id;
                    u->trade_target_id = tgt->id;
                    u->trade_returning = false;
                    u->nav_goal_x = (tgt->kind == EntityKind::Building) ? tgt->tile_x
                                    : static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, tgt->x.floor_int())));
                    u->nav_goal_y = (tgt->kind == EntityKind::Building) ? tgt->tile_y
                                    : static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, tgt->y.floor_int())));
                    u->nav_goal_layer = u->layer;
                }
                continue;
            }

            u->order_type = OrderType::GatherInteract;
            if (tgt && tgt->alive) {
                u->order_target_id = tgt->id;
                u->nav_goal_x = (tgt->kind == EntityKind::Building) ? tgt->tile_x
                                : static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, tgt->x.floor_int())));
                u->nav_goal_y = (tgt->kind == EntityKind::Building) ? tgt->tile_y
                                : static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, tgt->y.floor_int())));
                u->order_x = u->nav_goal_x;
                u->order_y = u->nav_goal_y;
            } else {
                u->order_target_id = 0u;
                u->order_x = clamped_x;
                u->order_y = clamped_y;
                u->nav_goal_x = clamped_x;
                u->nav_goal_y = clamped_y;
            }
            u->nav_goal_layer = u->layer;
        }
        break;
    }

    case AOA_VERB_BUILD_STRUCTURE: {
        const uint8_t bslot = cmd.catalog_slot;
        const BuildingDef* bdef = ruleset_.find_building(bslot);
        if (!bdef) { accepted = false; break; }
        const bool is_gate = (bdef->attr_flags & ATTR_GATE) != 0u;
        const bool gate_ns = is_gate ? decide_gate_orientation(p, clamped_x, clamped_y) : false;
        const bool allow_replace = is_gate || (bslot == 28u);

        if (!can_afford(p, bdef->cost) ||
            !can_place_building(p, bslot, clamped_x, clamped_y, gate_ns, allow_replace)) {
            accepted = false;
            break;
        }

        // Validate eligible builders before deducting resources or placing blueprint
        const bool is_field_siege = (bdef->spawns_unit_slot != 255u);
        std::vector<EntityID> valid_builders;
        if (!sel.empty()) {
            valid_builders.reserve(sel.size());
            for (EntityID bid : sel) {
                const Entity* u = find_entity(bid);
                if (!u || !u->alive || u->owner_slot != p || u->kind != EntityKind::Unit || u->garrisoned_in_id != 0u) {
                    continue;
                }
                const UnitDef* ud = ruleset_.find_unit(u->def_idx);
                const bool valid = is_field_siege
                                       ? (ud && (ud->attr_flags & ATTR_FIELD_BUILD_SIEGE) != 0u)
                                       : (u->def_idx == 0u);
                if (valid) {
                    valid_builders.push_back(bid);
                }
            }
        } else {
            EntityID best_b = 0u;
            uint64_t best_d2 = UINT64_MAX;
            const Fixed32 gx = Fixed32::from_int(clamped_x) + Fixed32::half();
            const Fixed32 gy = Fixed32::from_int(clamped_y) + Fixed32::half();
            for (const Entity& cand : entities_) {
                if (!cand.alive || cand.owner_slot != p || cand.kind != EntityKind::Unit || cand.garrisoned_in_id != 0u) {
                    continue;
                }
                const UnitDef* cud = ruleset_.find_unit(cand.def_idx);
                if (!cud) continue;
                const bool valid_builder = is_field_siege
                                               ? ((cud->attr_flags & ATTR_FIELD_BUILD_SIEGE) != 0u)
                                               : (cand.def_idx == 0u);
                if (!valid_builder) continue;
                const uint64_t d2 = detail::dist2_raw_pts(cand.x, cand.y, gx, gy);
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best_b = cand.id;
                }
            }
            if (best_b != 0u) valid_builders.push_back(best_b);
        }

        if (valid_builders.empty()) {
            accepted = false;
            break;
        }

        deduct_cost(p, bdef->cost);
        Entity* bp = place_building_blueprint(p, bslot, clamped_x, clamped_y, gate_ns, false);
        if (!bp) { accepted = false; break; }
        const EntityID bp_id = bp->id;
        for (EntityID bid : valid_builders) {
            Entity* u = find_entity_mut(bid);
            if (!u || !u->alive || u->owner_slot != p || u->kind != EntityKind::Unit || u->garrisoned_in_id != 0u) {
                continue;
            }
            u->order_type = OrderType::Build;
            u->order_target_id = bp_id;
            u->nav_goal_x = clamped_x;
            u->nav_goal_y = clamped_y;
            u->nav_goal_layer = NavLayer::Land;
        }
        break;
    }

    case AOA_VERB_BUILD_WALL: {
        std::vector<EntityID> builders;
        if (!sel.empty()) {
            builders.reserve(sel.size());
            for (EntityID bid : sel) {
                const Entity* u = find_entity(bid);
                if (u && u->alive && u->owner_slot == p && u->kind == EntityKind::Unit &&
                    u->def_idx == 0u && u->garrisoned_in_id == 0u && u->layer == NavLayer::Land) {
                    builders.push_back(bid);
                }
            }
        } else {
            EntityID best_v = 0u;
            uint64_t best_d2 = UINT64_MAX;
            const Fixed32 gx = Fixed32::from_int(clamped_x) + Fixed32::half();
            const Fixed32 gy = Fixed32::from_int(clamped_y) + Fixed32::half();
            for (const Entity& cand : entities_) {
                if (cand.alive && cand.owner_slot == p && cand.kind == EntityKind::Unit &&
                    cand.def_idx == 0u && cand.garrisoned_in_id == 0u && cand.layer == NavLayer::Land) {
                    const uint64_t d2 = detail::dist2_raw_pts(cand.x, cand.y, gx, gy);
                    if (d2 < best_d2) {
                        best_d2 = d2;
                        best_v = cand.id;
                    }
                }
            }
            if (best_v != 0u) builders.push_back(best_v);
        }
        if (builders.empty()) {
            accepted = false;
            break;
        }
        accepted = build_wall_line(p, cmd.catalog_slot, clamped_x, clamped_y,
                                   cmd.param_u8, cmd.wall_len, builders);
        break;
    }

    case AOA_VERB_TRAIN_UNIT_X1:
    case AOA_VERB_TRAIN_UNIT_X5: {
        if (sel.empty()) { accepted = false; break; }
        Entity* b = find_entity_mut(sel[0]);
        const uint8_t cnt = (cmd.verb == AOA_VERB_TRAIN_UNIT_X5) ? 5u : 1u;
        accepted = (b != nullptr) && queue_train_unit(p, *b, cmd.catalog_slot, cnt);
        break;
    }

    case AOA_VERB_RESEARCH_TECH: {
        if (sel.empty()) { accepted = false; break; }
        Entity* b = find_entity_mut(sel[0]);
        accepted = (b != nullptr) && queue_research_tech(p, *b, cmd.catalog_slot);
        break;
    }

    case AOA_VERB_SET_RALLY_POINT: {
        if (sel.empty()) { accepted = false; break; }
        for (EntityID id : sel) {
            Entity* b = find_entity_mut(id);
            if (b && b->kind == EntityKind::Building && b->owner_slot == p) {
                b->rally_x = clamped_x;
                b->rally_y = clamped_y;
                b->has_rally = true;
            }
        }
        break;
    }

    case AOA_VERB_GARRISON_OR_BOARD: {
        const Entity* dest = find_entity(cmd.target_entity_id);
        if (sel.empty() || !dest || !dest->alive || !is_ally_or_self(p, dest->owner_slot)) {
            accepted = false;
            break;
        }
        for (EntityID id : sel) {
            Entity* u = find_entity_mut(id);
            if (!u || u->kind != EntityKind::Unit || u->garrisoned_in_id != 0u || u->id == dest->id) {
                continue;
            }
            undock_siege_tower(*u);
            u->order_type = OrderType::Garrison;
            u->order_target_id = dest->id;
            u->nav_goal_x = (dest->kind == EntityKind::Building) ? dest->tile_x
                            : static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, dest->x.floor_int())));
            u->nav_goal_y = (dest->kind == EntityKind::Building) ? dest->tile_y
                            : static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, dest->y.floor_int())));
            u->nav_goal_layer = u->layer;
        }
        break;
    }

    case AOA_VERB_UNGARRISON_OR_UNLOAD: {
        if (sel.empty()) { accepted = false; break; }
        for (EntityID id : sel) {
            Entity* cont = find_entity_mut(id);
            if (!cont || !cont->alive || cont->owner_slot != p || cont->garrison_ids.empty()) {
                continue;
            }
            // Monastery holds Relics, don't eject relics via generic ungarrison unless intended
            if (cont->kind == EntityKind::Building && cont->def_idx == 12u) {
                continue;
            }
            if (cont->kind == EntityKind::Unit && cont->def_idx == 19u) {
                // Transport Ship: beach-unload at (clamped_x, clamped_y)
                uint16_t lx = clamped_x;
                uint16_t ly = clamped_y;
                if (!find_nearest_passable_tile(clamped_x, clamped_y, NavLayer::Land,
                                                player_ally_mask(p), lx, ly, 2u)) {
                    accepted = false;
                    continue;
                }
                const Fixed32 beach_dist = Fixed32::from_ratio(5, 2);
                const uint64_t bd2 = static_cast<uint64_t>(beach_dist.raw()) * static_cast<uint64_t>(beach_dist.raw());
                if (detail::dist2_raw_pts(cont->x, cont->y,
                                          Fixed32::from_int(lx) + Fixed32::half(),
                                          Fixed32::from_int(ly) + Fixed32::half()) <= bd2) {
                    std::vector<EntityID> cargo = cont->garrison_ids;
                    cont->garrison_ids.clear();
                    for (EntityID pid : cargo) {
                        if (Entity* pass = find_entity_mut(pid)) {
                            pass->garrisoned_in_id = 0u;
                            pass->layer = NavLayer::Land;
                            pass->x = Fixed32::from_int(lx) + Fixed32::half();
                            pass->y = Fixed32::from_int(ly) + Fixed32::half();
                            pass->order_type = OrderType::None;
                            pass->order_target_id = 0u;
                        }
                    }
                } else {
                    cont->order_type = OrderType::Ability;
                    cont->order_x = clamped_x;
                    cont->order_y = clamped_y;
                    cont->nav_goal_x = clamped_x;
                    cont->nav_goal_y = clamped_y;
                    cont->nav_goal_layer = NavLayer::Water;
                }
            } else {
                // Building / Battering Ram / Siege Tower unload
                const uint16_t sx = (cont->kind == EntityKind::Building) ? cont->tile_x
                                    : static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, cont->x.floor_int())));
                const uint16_t sy = (cont->kind == EntityKind::Building) ? cont->tile_y
                                    : static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, cont->y.floor_int())));
                uint16_t dx = sx;
                uint16_t dy = sy;
                find_nearest_passable_tile(sx, sy, NavLayer::Land, player_ally_mask(p), dx, dy, 8u);
                std::vector<EntityID> cargo = cont->garrison_ids;
                cont->garrison_ids.clear();
                for (EntityID pid : cargo) {
                    if (Entity* pass = find_entity_mut(pid)) {
                        pass->garrisoned_in_id = 0u;
                        pass->layer = NavLayer::Land;
                        pass->x = Fixed32::from_int(dx) + Fixed32::half();
                        pass->y = Fixed32::from_int(dy) + Fixed32::half();
                        if (clamped_x != dx || clamped_y != dy) {
                            pass->order_type = OrderType::Move;
                            pass->nav_goal_x = clamped_x;
                            pass->nav_goal_y = clamped_y;
                            pass->nav_goal_layer = NavLayer::Land;
                        } else {
                            pass->order_type = OrderType::None;
                            pass->order_target_id = 0u;
                        }
                    }
                }
            }
        }
        break;
    }

    case AOA_VERB_CLIMB_WALL: {
        if (sel.empty()) { accepted = false; break; }
        const Entity* tgt = find_entity(cmd.target_entity_id);
        uint16_t gx = clamped_x;
        uint16_t gy = clamped_y;
        NavLayer dst_layer = NavLayer::WallTop;

        if (tgt && tgt->alive) {
            if (tgt->kind == EntityKind::Unit && tgt->def_idx == 11u && tgt->docked) {
                gx = tgt->docked_wall_x;
                gy = tgt->docked_wall_y;
                dst_layer = NavLayer::WallTop;
            } else if (tgt->kind == EntityKind::Building) {
                gx = tgt->tile_x;
                gy = tgt->tile_y;
            }
        }
        for (EntityID id : sel) {
            Entity* u = find_entity_mut(id);
            if (!u || u->kind != EntityKind::Unit || u->garrisoned_in_id != 0u) continue;
            const UnitDef* ud = ruleset_.find_unit(u->def_idx);
            if (!ud || (ud->attr_flags & ATTR_WALL_BOARDABLE) == 0u) continue;

            if (u->layer == NavLayer::WallTop &&
                (nav_grid_.tile_flags(gx, gy) & aoa::nav::TILE_PASS_WALL_TOP) == 0u) {
                dst_layer = NavLayer::Land;
            } else if (tgt && tgt->kind == EntityKind::Building &&
                       (tgt->def_idx == 29u || (tgt->def_idx == 27u && is_ally_or_self(p, tgt->owner_slot))) &&
                       u->layer == NavLayer::WallTop) {
                dst_layer = NavLayer::Land;
            } else {
                dst_layer = (u->layer == NavLayer::WallTop && !tgt) ? NavLayer::Land : NavLayer::WallTop;
            }
            u->order_type = OrderType::ClimbWall;
            u->order_target_id = 0u;
            u->nav_goal_x = gx;
            u->nav_goal_y = gy;
            u->nav_goal_layer = dst_layer;
        }
        break;
    }

    case AOA_VERB_DOCK_SIEGE_TOWER: {
        if (sel.empty()) { accepted = false; break; }
        Entity* st = find_entity_mut(sel[0]);
        if (!st || st->kind != EntityKind::Unit || st->def_idx != 11u || st->garrisoned_in_id != 0u) {
            accepted = false;
            break;
        }
        undock_siege_tower(*st);
        st->order_type = OrderType::DockTower;
        st->order_x = clamped_x;
        st->order_y = clamped_y;
        st->nav_goal_x = clamped_x;
        st->nav_goal_y = clamped_y;
        st->nav_goal_layer = NavLayer::Land;
        break;
    }

    case AOA_VERB_TOGGLE_GATE: {
        accepted = toggle_gate(p, cmd.target_entity_id);
        break;
    }

    case AOA_VERB_REPAIR: {
        if (sel.empty()) { accepted = false; break; }
        EntityID tid = cmd.target_entity_id;
        if (tid == 0u && in_bounds(clamped_x, clamped_y)) {
            tid = tile(clamped_x, clamped_y).occupant_building_id;
        }
        const Entity* tgt = find_entity(tid);
        if (!tgt || !tgt->alive || !is_ally_or_self(p, tgt->owner_slot)) {
            accepted = false;
            break;
        }
        for (EntityID id : sel) {
            Entity* u = find_entity_mut(id);
            if (!u || u->kind != EntityKind::Unit || u->def_idx != 0u || u->garrisoned_in_id != 0u) {
                continue;
            }
            u->order_type = OrderType::Repair;
            u->order_target_id = tgt->id;
            u->nav_goal_x = (tgt->kind == EntityKind::Building) ? tgt->tile_x
                            : static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, tgt->x.floor_int())));
            u->nav_goal_y = (tgt->kind == EntityKind::Building) ? tgt->tile_y
                            : static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, tgt->y.floor_int())));
            u->nav_goal_layer = NavLayer::Land;
        }
        break;
    }

    case AOA_VERB_STOP_OR_HOLD: {
        for (EntityID id : sel) {
            Entity* u = find_entity_mut(id);
            if (!u || u->kind != EntityKind::Unit) continue;
            u->order_type = OrderType::Hold;
            u->order_target_id = 0u;
            u->vx = Fixed32::zero();
            u->vy = Fixed32::zero();
            u->wololo_channel_ticks = 0u;
            if (const UnitDef* ud = ruleset_.find_unit(u->def_idx)) {
                if ((ud->attr_flags & ATTR_BRACING) != 0u && u->stun_ticks == 0u) {
                    u->brace_active = true;
                }
            }
        }
        break;
    }

    case AOA_VERB_ASSIGN_CONTROL_GROUP: {
        const uint8_t cg = static_cast<uint8_t>(cmd.param_u8 % AOA_NUM_CONTROL_GROUPS);
        players_[p].control_groups[cg] = sel;
        break;
    }

    case AOA_VERB_MARKET_EXCHANGE: {
        accepted = execute_market_op(p, cmd.catalog_slot);
        break;
    }

    case AOA_VERB_SET_FORMATION: {
        if (sel.empty() || cmd.param_u8 >= AOA_NUM_FORMATIONS) {
            accepted = false;
            break;
        }
        const AoaFormation form = static_cast<AoaFormation>(cmd.param_u8);
        uint16_t gx = clamped_x;
        uint16_t gy = clamped_y;
        if (const Entity* first = find_entity(sel[0])) {
            gx = (first->order_type != OrderType::None) ? first->nav_goal_x
                 : static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, first->x.floor_int())));
            gy = (first->order_type != OrderType::None) ? first->nav_goal_y
                 : static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, first->y.floor_int())));
        }
        assign_formation_offsets(sel, gx, gy, form);
        break;
    }

    case AOA_VERB_CONVERT_WOLOLO: {
        if (sel.empty()) { accepted = false; break; }
        Entity* monk = find_entity_mut(sel[0]);
        if (!monk || monk->kind != EntityKind::Unit || monk->def_idx != 9u ||
            monk->carrying_relic_id == 0u || monk->wololo_cooldown_ticks > 0u ||
            monk->wololo_channel_ticks > 0u) {
            accepted = false;
            break;
        }
        monk->order_type = OrderType::Wololo;
        monk->wololo_channel_ticks = kWololoChannelTicks;
        monk->vx = Fixed32::zero();
        monk->vy = Fixed32::zero();
        monk->stealth_revealed_until_tick = tick_ + kStealthRevealDurationTicks;
        break;
    }

    case AOA_VERB_PACK_OR_UNPACK_SIEGE: {
        if (sel.empty()) { accepted = false; break; }
        bool any = false;
        for (EntityID id : sel) {
            Entity* u = find_entity_mut(id);
            if (!u || u->kind != EntityKind::Unit) continue;
            const UnitDef* ud = ruleset_.find_unit(u->def_idx);
            if (!ud || (ud->attr_flags & ATTR_PACK_UNPACK) == 0u) continue;
            if (u->siege_pack_state == SiegePackState::Packed ||
                u->siege_pack_state == SiegePackState::Packing) {
                u->siege_pack_state = SiegePackState::Unpacking;
                u->pack_timer_ticks = ud->pack_ticks;
                u->order_type = OrderType::None;
                u->order_target_id = 0u;
                u->vx = Fixed32::zero();
                u->vy = Fixed32::zero();
            } else {
                u->siege_pack_state = SiegePackState::Packing;
                u->pack_timer_ticks = ud->pack_ticks;
            }
            any = true;
        }
        accepted = any;
        break;
    }

    case AOA_VERB_USE_UNIT_ABILITY: {
        if (sel.empty()) { accepted = false; break; }
        for (EntityID id : sel) {
            Entity* u = find_entity_mut(id);
            if (!u || u->kind != EntityKind::Unit || u->garrisoned_in_id != 0u) continue;
            if (u->def_idx == 9u) { // Monk Heal
                u->order_type = OrderType::Ability;
                u->heal_target_id = cmd.target_entity_id;
                u->order_target_id = cmd.target_entity_id;
                u->nav_goal_x = clamped_x;
                u->nav_goal_y = clamped_y;
                u->nav_goal_layer = NavLayer::Land;
            }
        }
        break;
    }

    default:
        accepted = false;
        break;
    }

    players_[p].last_action_receipt.last_verb = static_cast<uint8_t>(cmd.verb);
    players_[p].last_action_receipt.last_cmd_tick = tick_;
    players_[p].last_action_receipt.was_rejected = !accepted;
}

void World::step_gaia_and_deaths() {
    // 1. Neutral Sheep capture when a player unit is within 3 tiles and no other team within 3 tiles
    const uint64_t cap_r2 = static_cast<uint64_t>(3 * Fixed32::kScale) * static_cast<uint64_t>(3 * Fixed32::kScale);
    for (Entity& s : entities_) {
        if (!s.alive || s.kind != EntityKind::Sheep || s.owner_slot != kNeutralSlot) {
            continue;
        }
        int8_t found_team = -1;
        PlayerSlot found_owner = kNeutralSlot;
        bool contested = false;
        for (const Entity& u : entities_) {
            if (!u.alive || u.kind != EntityKind::Unit || u.owner_slot >= player_count_ || u.garrisoned_in_id != 0u) {
                continue;
            }
            if (detail::dist2_raw_pts(s.x, s.y, u.x, u.y) <= cap_r2) {
                const int8_t tm = static_cast<int8_t>(players_[u.owner_slot].team);
                if (found_team == -1) {
                    found_team = tm;
                    found_owner = u.owner_slot;
                } else if (found_team != tm) {
                    contested = true;
                    break;
                }
            }
        }
        if (!contested && found_owner < player_count_) {
            s.owner_slot = found_owner;
        }
    }

    // 2. Process newly dead entities (cleanup footprints, relics, garrison, pop, etc.)
    bool any_dead = false;
    std::array<bool, AOA_MAX_PLAYERS> pop_dirty{};
    bool aura_dirty = false;

    for (size_t i = 0u; i < entities_.size(); ++i) {
        Entity& e = entities_[i];
        if (e.alive) continue;
        any_dead = true;

        const PlayerSlot p = e.owner_slot;
        if (e.kind == EntityKind::Unit) {
            if (p < player_count_) {
                if (const UnitDef* ud = ruleset_.find_unit(e.def_idx)) {
                    if (players_[p].pop >= ud->pop_cost) {
                        players_[p].pop -= ud->pop_cost;
                    } else {
                        players_[p].pop = 0u;
                    }
                }
            }
            // Drop carried Relic if Monk dies
            if (e.carrying_relic_id != 0u) {
                if (Entity* rel = find_entity_mut(e.carrying_relic_id)) {
                    rel->garrisoned_in_id = 0u;
                    rel->x = e.x;
                    rel->y = e.y;
                    rel->layer = NavLayer::Land;
                }
                e.carrying_relic_id = 0u;
            }
            if (e.def_idx == 11u && e.docked) {
                undock_siege_tower(e);
            }
            // Drop carried DeerCarcass if Scout dies
            if (e.carrying_carcass) {
                const uint16_t food_amt = (e.carcass_food_amount > 0u) ? e.carcass_food_amount : 350u;
                uint16_t cx = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_w_ - 1, e.x.floor_int())));
                uint16_t cy = static_cast<uint16_t>(std::max<int32_t>(0, std::min<int32_t>(map_h_ - 1, e.y.floor_int())));
                e.carrying_carcass = false;
                e.carcass_food_amount = 0u;
                find_nearest_passable_tile(cx, cy, NavLayer::Land, 0xFFu, cx, cy, 4u);
                Entity& carcass = spawn_entity(EntityKind::DeerCarcass, kNeutralSlot, 0u, NavLayer::Land,
                                               Fixed32::from_int(cx) + Fixed32::half(),
                                               Fixed32::from_int(cy) + Fixed32::half());
                carcass.hp = 50;
                carcass.max_hp = 50;
                carcass.resource_amount = static_cast<int32_t>(food_amt);
            }
            Entity& e_cur = entities_[i];
            if (!e_cur.garrison_ids.empty()) {
                eject_garrisoned_on_death(e_cur, e_cur.def_idx == 19u);
            }
        } else if (e.kind == EntityKind::Building) {
            const BuildingDef* bdef = ruleset_.find_building(e.def_idx);
            if (!e.garrison_ids.empty()) {
                eject_garrisoned_on_death(e, false);
            }
            remove_building_footprint(e);
            if (p < player_count_) {
                pop_dirty[p] = true;
                if (bdef && bdef->spawns_unit_slot != 255u && !e.is_built) {
                    if (const UnitDef* ud = ruleset_.find_unit(bdef->spawns_unit_slot)) {
                        if (players_[p].queued_pop >= ud->pop_cost) {
                            players_[p].queued_pop -= ud->pop_cost;
                        } else {
                            players_[p].queued_pop = 0u;
                        }
                    }
                }
                for (const TrainOrder& ord : e.train_queue) {
                    if (!ord.is_tech) {
                        if (players_[p].queued_pop >= ord.pop_reserved) {
                            players_[p].queued_pop -= ord.pop_reserved;
                        } else {
                            players_[p].queued_pop = 0u;
                        }
                    }
                }
                if (bdef && (bdef->attr_flags & ATTR_LANDMARK) != 0u && !e.is_built) {
                    const uint8_t target_age = static_cast<uint8_t>(bdef->min_age + 1u);
                    if (players_[p].age < target_age) {
                        players_[p].age_up_claimed_mask =
                            static_cast<uint8_t>(players_[p].age_up_claimed_mask & ~(1u << target_age));
                    }
                }
                if (bdef && (bdef->attr_flags & ATTR_WONDER) != 0u &&
                    players_[p].wonder_entity_id == e.id) {
                    players_[p].wonder_entity_id = 0u;
                    players_[p].wonder_countdown_ticks = 0u;
                }
                if (bdef && bdef->influence_radius > 0u && e.is_built) {
                    aura_dirty = true;
                }
            }
        }
    }

    if (any_dead) {
        for (const Entity& e : entities_) {
            if (!e.alive && e.id < id_to_idx_.size()) {
                id_to_idx_[e.id] = -1;
            }
        }
        entities_.erase(
            std::remove_if(entities_.begin(), entities_.end(),
                           [](const Entity& e) { return !e.alive; }),
            entities_.end());
        for (size_t idx = 0u; idx < entities_.size(); ++idx) {
            const uint32_t eid = entities_[idx].id;
            if (eid < id_to_idx_.size()) {
                id_to_idx_[eid] = static_cast<int32_t>(idx);
            }
        }
        for (uint32_t p = 0u; p < player_count_; ++p) {
            if (pop_dirty[p]) {
                recompute_pop_cap(static_cast<PlayerSlot>(p));
            }
        }
        if (aura_dirty) {
            recompute_influence_auras();
        }
    }
}

void World::check_victory() {
    if (game_over_) {
        return;
    }

    // 1. Conquest: player eliminated when all counts_as_landmark entities are destroyed
    uint8_t alive_teams_mask = 0u;
    int8_t last_alive_team = -1;
    uint32_t alive_team_count = 0u;

    for (uint32_t p = 0u; p < player_count_; ++p) {
        if (!players_[p].alive) continue;
        bool has_landmark = false;
        for (const Entity& e : entities_) {
            if (e.alive && e.owner_slot == p && e.counts_as_landmark && e.is_built) {
                has_landmark = true;
                break;
            }
        }
        if (!has_landmark) {
            players_[p].alive = false;
            continue;
        }
        const uint8_t tm = players_[p].team;
        if ((alive_teams_mask & (1u << tm)) == 0u) {
            alive_teams_mask = static_cast<uint8_t>(alive_teams_mask | (1u << tm));
            last_alive_team = static_cast<int8_t>(tm);
            ++alive_team_count;
        }
    }

    if (player_count_ > 1u && alive_team_count <= 1u) {
        game_over_ = true;
        winning_team_ = (alive_team_count == 1u) ? last_alive_team : int8_t{-1};
        victory_reason_ = VictoryReason::Conquest;
        return;
    }

    // 2. Sacred Sites Victory
    const Fixed32 cap_r = Fixed32::from_int(3);
    const uint64_t cap_r2 = static_cast<uint64_t>(cap_r.raw()) * static_cast<uint64_t>(cap_r.raw());
    const Fixed32 contest_r = Fixed32::from_int(4);
    const uint64_t contest_r2 = static_cast<uint64_t>(contest_r.raw()) * static_cast<uint64_t>(contest_r.raw());

    uint32_t site_count = 0u;
    int8_t common_owner_team = -1;
    bool all_same_team = true;
    bool any_contested = false;

    for (Entity& site : entities_) {
        if (!site.alive || site.kind != EntityKind::SacredSite) continue;
        ++site_count;

        uint8_t monk_teams = 0u;
        int8_t monk_team_id = -1;
        uint8_t unit_teams = 0u;

        for (const Entity& u : entities_) {
            if (!u.alive || u.kind != EntityKind::Unit || u.owner_slot >= player_count_ || u.garrisoned_in_id != 0u) {
                continue;
            }
            const uint64_t d2 = detail::dist2_raw_pts(site.x, site.y, u.x, u.y);
            const uint8_t tm = players_[u.owner_slot].team;
            if (d2 <= contest_r2) {
                unit_teams = static_cast<uint8_t>(unit_teams | (1u << tm));
            }
            if (u.def_idx == 9u && d2 <= cap_r2) {
                monk_teams = static_cast<uint8_t>(monk_teams | (1u << tm));
                monk_team_id = static_cast<int8_t>(tm);
            }
        }

        const bool multiple_teams = (unit_teams & static_cast<uint8_t>(unit_teams - 1u)) != 0u;
        if (multiple_teams) {
            any_contested = true;
        }
        if (!multiple_teams) {
            if (site.sacred_owner_team >= 0 && unit_teams != 0u &&
                (unit_teams & (1u << static_cast<uint8_t>(site.sacred_owner_team))) == 0u) {
                site.sacred_owner_team = -1;
                site.sacred_progress_ticks = 0u;
                site.sacred_capturing_team = -1;
            }

            if (monk_team_id >= 0 && monk_teams == (1u << static_cast<uint8_t>(monk_team_id)) &&
                unit_teams == (1u << static_cast<uint8_t>(monk_team_id))) {
                if (site.sacred_owner_team == monk_team_id) {
                    site.sacred_progress_ticks = kSacredCaptureTicks;
                    site.sacred_capturing_team = -1;
                } else {
                    if (site.sacred_capturing_team != monk_team_id) {
                        site.sacred_capturing_team = monk_team_id;
                        site.sacred_progress_ticks = 0u;
                    }
                    ++site.sacred_progress_ticks;
                    if (site.sacred_progress_ticks >= kSacredCaptureTicks) {
                        site.sacred_owner_team = monk_team_id;
                        site.sacred_capturing_team = -1;
                    }
                }
            }
        }

        if (site.sacred_owner_team < 0) {
            all_same_team = false;
        } else if (common_owner_team == -1) {
            common_owner_team = site.sacred_owner_team;
        } else if (common_owner_team != site.sacred_owner_team) {
            all_same_team = false;
        }
    }

    if (site_count > 0u && all_same_team && common_owner_team >= 0) {
        if (sacred_hold_team_ == common_owner_team) {
            if (!any_contested) {
                if (sacred_countdown_ticks_ > 0u) {
                    --sacred_countdown_ticks_;
                }
                if (sacred_countdown_ticks_ == 0u) {
                    game_over_ = true;
                    winning_team_ = common_owner_team;
                    victory_reason_ = VictoryReason::SacredSites;
                    return;
                }
            }
        } else {
            sacred_hold_team_ = common_owner_team;
            sacred_countdown_ticks_ = ruleset_.sacred_victory_ticks;
        }
    } else {
        sacred_hold_team_ = -1;
        sacred_countdown_ticks_ = ruleset_.sacred_victory_ticks;
    }

    // 3. Wonder Victory
    for (uint32_t p = 0u; p < player_count_; ++p) {
        PlayerState& ps = players_[p];
        if (!ps.alive || ps.wonder_entity_id == 0u) continue;
        const Entity* w = find_entity(ps.wonder_entity_id);
        if (!w || !w->alive) {
            ps.wonder_entity_id = 0u;
            ps.wonder_countdown_ticks = 0u;
            continue;
        }
        if (w->is_built) {
            if (ps.wonder_countdown_ticks > 0u) {
                --ps.wonder_countdown_ticks;
            }
            if (ps.wonder_countdown_ticks == 0u) {
                game_over_ = true;
                winning_team_ = static_cast<int8_t>(ps.team);
                victory_reason_ = VictoryReason::Wonder;
                return;
            }
        }
    }
}

AoaStatus World::step_tick() {
    los_cache_valid_ = false;
    actor_slots_cache_valid_.fill(false);
    if (game_over_) {
        ++tick_;
        return AOA_OK;
    }

    command_queue_.pop_due_commands(tick_, cmds_scratch_);
    for (const SimCommand& cmd : cmds_scratch_) {
        execute_command(cmd);
    }

    step_economy_and_production();
    step_combat_and_abilities();
    step_movement_and_steering();
    step_naval_and_walls();
    step_gaia_and_deaths();
    update_los_all_players();
    check_victory();

    ++tick_;
    return AOA_OK;
}

uint64_t World::state_hash() const noexcept {
    using namespace detail;
    aoa::math::XXH64State h(0ULL);

    hash_u32_le(h, tick_);
    hash_u64_le(h, seed_);
    hash_u64_le(h, ruleset_hash_);
    hash_u32_le(h, player_count_);
    hash_u16_le(h, map_w_);
    hash_u16_le(h, map_h_);
    hash_u32_le(h, next_entity_id_);

    hash_u8(h, game_over_ ? 1u : 0u);
    hash_u8(h, static_cast<uint8_t>(winning_team_));
    hash_u8(h, static_cast<uint8_t>(victory_reason_));
    hash_u8(h, static_cast<uint8_t>(sacred_hold_team_));
    hash_u32_le(h, sacred_countdown_ticks_);

    for (size_t i = 0u; i < 3u; ++i) {
        hash_i32_le(h, market_.base_price[i]);
    }

    // Tiles
    hash_u32_le(h, static_cast<uint32_t>(tiles_.size()));
    for (const Tile& t : tiles_) {
        hash_u8(h, static_cast<uint8_t>(t.terrain));
        hash_u8(h, t.elevation);
        hash_u8(h, t.stealth_forest ? 1u : 0u);
        hash_u8(h, t.coast_buildable ? 1u : 0u);
        hash_u8(h, static_cast<uint8_t>(t.resource_type));
        hash_u16_le(h, t.resource_amount);
        hash_u32_le(h, t.occupant_building_id);
        hash_u8(h, t.occupant_wall_owner);
    }

    // NavGrid
    hash_u16_le(h, nav_grid_.width());
    hash_u16_le(h, nav_grid_.height());
    hash_u32_le(h, nav_grid_.terrain_version());
    hash_u32_le(h, nav_grid_.gate_version());
    hash_u32_le(h, nav_grid_.portal_version());
    for (uint16_t y = 0u; y < nav_grid_.height(); ++y) {
        for (uint16_t x = 0u; x < nav_grid_.width(); ++x) {
            hash_u8(h, nav_grid_.tile_flags(x, y));
            hash_u8(h, nav_grid_.gate_owner(x, y));
        }
    }
    const auto& portals = nav_grid_.portals();
    hash_u32_le(h, static_cast<uint32_t>(portals.size()));
    for (const auto& pl : portals) {
        hash_u16_le(h, pl.ax);
        hash_u16_le(h, pl.ay);
        hash_u8(h, static_cast<uint8_t>(pl.alayer));
        hash_u16_le(h, pl.bx);
        hash_u16_le(h, pl.by);
        hash_u8(h, static_cast<uint8_t>(pl.blayer));
        hash_u8(h, pl.allowed_player_mask);
    }

    // Players
    for (uint32_t p = 0u; p < player_count_; ++p) {
        const PlayerState& ps = players_[p];
        hash_u8(h, ps.alive ? 1u : 0u);
        hash_u8(h, ps.team);
        hash_u8(h, ps.age);
        for (size_t r = 0u; r < RES_COUNT; ++r) {
            hash_i32_le(h, ps.resources[r]);
        }
        hash_u32_le(h, ps.pop);
        hash_u32_le(h, ps.queued_pop);
        hash_u32_le(h, ps.pop_cap);
        hash_u64_le(h, ps.tech_unlocked_mask);
        hash_u8(h, ps.age_up_claimed_mask);
        for (size_t cg = 0u; cg < AOA_NUM_CONTROL_GROUPS; ++cg) {
            hash_u32_le(h, static_cast<uint32_t>(ps.control_groups[cg].size()));
            for (uint32_t eid : ps.control_groups[cg]) {
                hash_u32_le(h, eid);
            }
        }
        for (size_t r = 0u; r < RES_COUNT; ++r) {
            for (size_t b = 0u; b < 60u; ++b) {
                hash_i32_le(h, ps.income_buckets[r][b]);
            }
        }
        hash_u8(h, ps.last_action_receipt.last_verb);
        hash_u32_le(h, ps.last_action_receipt.last_cmd_tick);
        hash_u8(h, ps.last_action_receipt.was_rejected ? 1u : 0u);

        hash_u32_le(h, static_cast<uint32_t>(ps.fog_state.size()));
        if (!ps.fog_state.empty()) {
            h.update(ps.fog_state.data(), ps.fog_state.size());
        }
        hash_u32_le(h, static_cast<uint32_t>(ps.last_seen_enemy_tick.size()));
        for (uint32_t tval : ps.last_seen_enemy_tick) {
            hash_u32_le(h, tval);
        }
        hash_u32_le(h, static_cast<uint32_t>(ps.fog_buildings.size()));
        for (const FogBuildingSnapshot& fb : ps.fog_buildings) {
            hash_u32_le(h, fb.entity_id);
            hash_u8(h, fb.owner_slot);
            hash_u8(h, fb.def_idx);
            hash_u16_le(h, fb.tile_x);
            hash_u16_le(h, fb.tile_y);
            hash_u8(h, fb.footprint_w);
            hash_u8(h, fb.footprint_h);
            hash_u8(h, fb.gate_open ? 1u : 0u);
            hash_u8(h, fb.gate_orient_ns ? 1u : 0u);
            hash_u32_le(h, fb.last_seen_tick);
        }
        hash_u32_le(h, static_cast<uint32_t>(ps.influence_aura.size()));
        if (!ps.influence_aura.empty()) {
            h.update(ps.influence_aura.data(), ps.influence_aura.size());
        }
        hash_u32_le(h, ps.wonder_entity_id);
        hash_u32_le(h, ps.wonder_countdown_ticks);
    }

    // Entities (sorted by EntityID ascending)
    hash_u32_le(h, static_cast<uint32_t>(entities_.size()));
    for (const Entity& e : entities_) {
        hash_u32_le(h, e.id);
        hash_u8(h, e.owner_slot);
        hash_u8(h, static_cast<uint8_t>(e.kind));
        hash_u8(h, e.def_idx);
        hash_u8(h, static_cast<uint8_t>(e.layer));
        hash_u8(h, e.alive ? 1u : 0u);
        hash_u8(h, e.counts_as_landmark ? 1u : 0u);
        hash_u8(h, e.is_built ? 1u : 0u);

        hash_i32_le(h, e.x.raw());
        hash_i32_le(h, e.y.raw());
        hash_i32_le(h, e.vx.raw());
        hash_i32_le(h, e.vy.raw());
        hash_i32_le(h, e.prev_x.raw());
        hash_i32_le(h, e.prev_y.raw());
        hash_u16_le(h, e.facing_brad);
        hash_u16_le(h, e.stall_ticks);
        hash_u8(h, e.yield_ticks);
        hash_u8(h, static_cast<uint8_t>(e.yield_side));
        hash_i32_le(h, e.form_offset_x.raw());
        hash_i32_le(h, e.form_offset_y.raw());

        hash_u16_le(h, e.tile_x);
        hash_u16_le(h, e.tile_y);
        hash_u8(h, e.footprint_w);
        hash_u8(h, e.footprint_h);

        hash_i32_le(h, e.hp);
        hash_i32_le(h, e.max_hp);
        hash_i32_le(h, e.melee_armor);
        hash_i32_le(h, e.ranged_armor);
        hash_i32_le(h, e.fire_armor);
        hash_u16_le(h, e.attack_cd_ticks);
        hash_u32_le(h, e.last_hit_tick);
        hash_u16_le(h, e.oil_cd_ticks);

        hash_u8(h, static_cast<uint8_t>(e.charge_state));
        hash_u16_le(h, e.charge_cd_ticks);
        hash_u16_le(h, e.stun_ticks);
        hash_u8(h, e.brace_active ? 1u : 0u);

        hash_u8(h, static_cast<uint8_t>(e.siege_pack_state));
        hash_u16_le(h, e.pack_timer_ticks);
        hash_u8(h, static_cast<uint8_t>(e.formation));

        hash_u8(h, e.in_stealth ? 1u : 0u);
        hash_u32_le(h, e.stealth_revealed_until_tick);

        hash_u8(h, e.carry_type);
        hash_i32_le(h, e.carry_amount);
        hash_u16_le(h, e.gather_accum);
        hash_u32_le(h, e.carrying_relic_id);
        hash_u8(h, e.carrying_carcass ? 1u : 0u);
        hash_u16_le(h, e.carcass_food_amount);

        hash_u32_le(h, static_cast<uint32_t>(e.garrison_ids.size()));
        for (uint32_t gid : e.garrison_ids) {
            hash_u32_le(h, gid);
        }
        hash_u32_le(h, e.garrisoned_in_id);
        hash_u16_le(h, e.docked_land_x);
        hash_u16_le(h, e.docked_land_y);
        hash_u16_le(h, e.docked_wall_x);
        hash_u16_le(h, e.docked_wall_y);
        hash_u8(h, e.docked ? 1u : 0u);
        hash_i32_le(h, e.resource_amount);
        hash_u16_le(h, e.gather_target_x);
        hash_u16_le(h, e.gather_target_y);
        hash_u8(h, e.gather_res_kind);

        hash_u16_le(h, e.build_progress_ticks);
        hash_u16_le(h, e.build_total_ticks);
        hash_u32_le(h, static_cast<uint32_t>(e.train_queue.size()));
        for (const TrainOrder& to : e.train_queue) {
            hash_u8(h, to.is_tech ? 1u : 0u);
            hash_u8(h, to.slot);
            hash_u16_le(h, to.remaining_ticks);
            hash_u16_le(h, to.total_ticks);
            hash_u8(h, to.pop_reserved);
            hash_u8(h, to.target_landmark_slot);
            hash_u32_le(h, to.linked_building_id);
        }
        hash_u16_le(h, e.rally_x);
        hash_u16_le(h, e.rally_y);
        hash_u8(h, e.has_rally ? 1u : 0u);
        hash_u8(h, e.gate_open ? 1u : 0u);
        hash_u8(h, e.gate_orient_ns ? 1u : 0u);

        hash_u16_le(h, e.wololo_channel_ticks);
        hash_u16_le(h, e.wololo_cooldown_ticks);
        hash_u32_le(h, e.heal_target_id);
        hash_u16_le(h, e.relic_gold_accum);

        hash_u32_le(h, e.trade_home_id);
        hash_u32_le(h, e.trade_target_id);
        hash_u8(h, e.trade_returning ? 1u : 0u);

        hash_u8(h, static_cast<uint8_t>(e.sacred_owner_team));
        hash_u8(h, static_cast<uint8_t>(e.sacred_capturing_team));
        hash_u16_le(h, e.sacred_progress_ticks);

        hash_u8(h, static_cast<uint8_t>(e.order_type));
        hash_u32_le(h, e.order_target_id);
        hash_u16_le(h, e.order_x);
        hash_u16_le(h, e.order_y);
        hash_u16_le(h, e.nav_goal_x);
        hash_u16_le(h, e.nav_goal_y);
        hash_u8(h, static_cast<uint8_t>(e.nav_goal_layer));
    }

    return h.digest();
}

} // namespace sim
} // namespace aoa
