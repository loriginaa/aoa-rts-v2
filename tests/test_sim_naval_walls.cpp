#include "capi/aoa_capi_v1.h"
#include "core/nav/nav_types.hpp"
#include "math/fixed32.hpp"
#include "sim/ruleset.hpp"
#include "sim/sim_types.hpp"
#include "sim/world.hpp"

#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

using aoa::math::Fixed32;
using aoa::nav::NavLayer;
using aoa::sim::Entity;
using aoa::sim::EntityKind;
using aoa::sim::TileResourceType;
using aoa::sim::TileTerrain;
using aoa::sim::World;

int g_failures = 0;

void check_impl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, line, expr);
        ++g_failures;
    }
}

#define EXPECT(cond) check_impl(static_cast<bool>(cond), #cond, __LINE__)

const char* kRichArchipelagoJson =
    R"({"map":"archipelago","ruleset":{"start_food":30000,"start_wood":30000,"start_gold":30000,"start_stone":30000}})";
const char* kRichDryArabiaJson =
    R"({"map":"dry_arabia","ruleset":{"start_food":30000,"start_wood":30000,"start_gold":30000,"start_stone":30000}})";

AoaStatus submit_human(World& w,
                       uint8_t player,
                       AoaVerb verb,
                       uint8_t catalog_slot,
                       uint32_t target_id,
                       uint16_t tx,
                       uint16_t ty,
                       const std::vector<uint32_t>& sel = {},
                       uint8_t param_u8 = 0u,
                       uint8_t wall_len = 0u) {
    AoaHumanCommand cmd{};
    cmd.exec_tick = w.tick();
    cmd.player_slot = player;
    cmd.verb = static_cast<uint8_t>(verb);
    cmd.catalog_slot = catalog_slot;
    cmd.param_u8 = param_u8;
    cmd.wall_len = wall_len;
    cmd.target_entity_id = target_id;
    cmd.target_tile_x = tx;
    cmd.target_tile_y = ty;
    cmd.selected_count = static_cast<uint32_t>(sel.size());
    cmd.selected_entity_ids = sel.empty() ? nullptr : sel.data();
    return w.submit_human_command(cmd);
}

void step_n(World& w, uint32_t n) {
    for (uint32_t i = 0u; i < n; ++i) {
        EXPECT(w.step_tick() == AOA_OK);
    }
}

const Entity* find_first_building(const World& w, uint8_t player, uint8_t build_slot) {
    for (const Entity& e : w.entities()) {
        if (e.alive && e.owner_slot == player && e.kind == EntityKind::Building &&
            e.def_idx == build_slot) {
            return &e;
        }
    }
    return nullptr;
}

std::vector<uint32_t> collect_units(const World& w, uint8_t player, uint8_t unit_slot) {
    std::vector<uint32_t> ids;
    for (const Entity& e : w.entities()) {
        if (e.alive && e.owner_slot == player && e.kind == EntityKind::Unit &&
            e.def_idx == unit_slot) {
            ids.push_back(e.id);
        }
    }
    return ids;
}

bool is_footprint_clear_land(const World& w, uint16_t tx, uint16_t ty, uint8_t fw, uint8_t fh) {
    if (tx + fw > w.map_w() || ty + fh > w.map_h()) return false;
    for (uint16_t dy = 0u; dy < fh; ++dy) {
        for (uint16_t dx = 0u; dx < fw; ++dx) {
            const auto& t = w.tile(static_cast<uint16_t>(tx + dx), static_cast<uint16_t>(ty + dy));
            if (t.terrain != TileTerrain::Land && t.terrain != TileTerrain::Ramp) return false;
            if (t.resource_type != TileResourceType::None) return false;
            if (t.occupant_building_id != 0u) return false;
        }
    }
    return true;
}

bool find_dock_spot_near(const World& w, uint16_t cx, uint16_t cy, uint16_t& ox, uint16_t& oy) {
    uint64_t best_d2 = UINT64_MAX;
    bool found = false;
    for (uint16_t y = 2u; y + 3u < w.map_h(); ++y) {
        for (uint16_t x = 2u; x + 3u < w.map_w(); ++x) {
            bool ok = true;
            bool has_coast = false;
            bool has_water_adj = false;
            for (uint16_t dy = 0u; dy < 3u && ok; ++dy) {
                for (uint16_t dx = 0u; dx < 3u && ok; ++dx) {
                    const auto& t = w.tile(static_cast<uint16_t>(x + dx), static_cast<uint16_t>(y + dy));
                    if (t.terrain != TileTerrain::Land && t.terrain != TileTerrain::ShallowWater) {
                        ok = false;
                    }
                    if (t.resource_type != TileResourceType::None || t.occupant_building_id != 0u) {
                        ok = false;
                    }
                    if (t.coast_buildable || t.terrain == TileTerrain::ShallowWater) {
                        has_coast = true;
                    }
                }
            }
            if (!ok || !has_coast) continue;
            // Ensure adjacent water tile for spawned ships to navigate cleanly.
            for (int32_t ny = static_cast<int32_t>(y) - 1; ny <= static_cast<int32_t>(y) + 3; ++ny) {
                for (int32_t nx = static_cast<int32_t>(x) - 1; nx <= static_cast<int32_t>(x) + 3; ++nx) {
                    if (nx >= 0 && ny >= 0 && nx < w.map_w() && ny < w.map_h()) {
                        const auto ter = w.tile(static_cast<uint16_t>(nx), static_cast<uint16_t>(ny)).terrain;
                        if (ter == TileTerrain::ShallowWater || ter == TileTerrain::DeepWater) {
                            has_water_adj = true;
                        }
                    }
                }
            }
            if (!has_water_adj) continue;
            const int64_t dx = static_cast<int64_t>(x) - cx;
            const int64_t dy = static_cast<int64_t>(y) - cy;
            const uint64_t d2 = static_cast<uint64_t>(dx * dx + dy * dy);
            if (d2 < best_d2) {
                best_d2 = d2;
                ox = x;
                oy = y;
                found = true;
            }
        }
    }
    return found;
}

bool find_build_spot_near(const World& w, uint16_t cx, uint16_t cy,
                          uint8_t fw, uint8_t fh, uint16_t& ox, uint16_t& oy) {
    uint64_t best_d2 = UINT64_MAX;
    bool found = false;
    for (uint16_t y = 2u; y + fh + 2u < w.map_h(); ++y) {
        for (uint16_t x = 2u; x + fw + 2u < w.map_w(); ++x) {
            if (is_footprint_clear_land(w, x, y, fw, fh)) {
                const int64_t dx = static_cast<int64_t>(x) - cx;
                const int64_t dy = static_cast<int64_t>(y) - cy;
                const uint64_t d2 = static_cast<uint64_t>(dx * dx + dy * dy);
                if (d2 < best_d2) {
                    best_d2 = d2;
                    ox = x;
                    oy = y;
                    found = true;
                }
            }
        }
    }
    return found;
}

bool build_at_and_wait(World& w, uint8_t player, uint8_t build_slot,
                       uint16_t bx, uint16_t by,
                       const std::vector<uint32_t>& builders,
                       uint32_t& out_id) {
    const auto* bdef = w.ruleset().find_building(build_slot);
    const uint8_t spawn_slot = bdef ? bdef->spawns_unit_slot : 255u;
    std::vector<uint32_t> prev_units =
        (spawn_slot != 255u) ? collect_units(w, player, spawn_slot) : std::vector<uint32_t>{};
    const uint32_t prev_u_max = prev_units.empty() ? 0u : prev_units.back();

    std::vector<uint32_t> existing;
    for (const Entity& e : w.entities()) {
        if (e.alive && e.owner_slot == player && e.kind == EntityKind::Building &&
            e.def_idx == build_slot) {
            existing.push_back(e.id);
        }
    }
    if (submit_human(w, player, AOA_VERB_BUILD_STRUCTURE, build_slot, 0u, bx, by, builders) != AOA_OK) {
        return false;
    }
    step_n(w, 1u);
    out_id = 0u;
    for (const Entity& e : w.entities()) {
        if (e.alive && e.owner_slot == player && e.kind == EntityKind::Building &&
            e.def_idx == build_slot) {
            bool was_old = false;
            for (uint32_t id : existing) {
                if (id == e.id) { was_old = true; break; }
            }
            if (!was_old) { out_id = e.id; break; }
        }
    }
    if (out_id == 0u) return false;
    for (uint32_t t = 0u; t < 2400u; ++t) {
        if (spawn_slot != 255u) {
            const auto cur_u = collect_units(w, player, spawn_slot);
            if (!cur_u.empty() && cur_u.back() > prev_u_max) return true;
        } else {
            const Entity* b = w.find_entity(out_id);
            if (b && b->alive && b->is_built) return true;
        }
        step_n(w, 1u);
    }
    return false;
}

bool train_and_wait(World& w, uint8_t player, uint32_t bldg_id, uint8_t unit_slot, uint32_t& out_id) {
    std::vector<uint32_t> before = collect_units(w, player, unit_slot);
    const uint32_t prev_max = before.empty() ? 0u : before.back();
    if (submit_human(w, player, AOA_VERB_TRAIN_UNIT_X1, unit_slot, 0u, 0u, 0u, {bldg_id}) != AOA_OK) {
        return false;
    }
    for (uint32_t t = 0u; t < 1200u; ++t) {
        step_n(w, 1u);
        std::vector<uint32_t> after = collect_units(w, player, unit_slot);
        if (!after.empty() && after.back() > prev_max) {
            out_id = after.back();
            return true;
        }
    }
    return false;
}

bool find_nearest_water_resource(const World& w, uint16_t sx, uint16_t sy,
                                 TileResourceType rtype, uint16_t& ox, uint16_t& oy) {
    uint64_t best_d2 = UINT64_MAX;
    bool found = false;
    for (uint16_t y = 0u; y < w.map_h(); ++y) {
        for (uint16_t x = 0u; x < w.map_w(); ++x) {
            if (w.tile(x, y).resource_type == rtype) {
                const int64_t dx = static_cast<int64_t>(x) - sx;
                const int64_t dy = static_cast<int64_t>(y) - sy;
                const uint64_t d2 = static_cast<uint64_t>(dx * dx + dy * dy);
                if (d2 < best_d2) {
                    best_d2 = d2;
                    ox = x;
                    oy = y;
                    found = true;
                }
            }
        }
    }
    return found;
}

void test_naval_counter_inertia_fishing_trade_and_transport() {
    auto w = World::create(801ULL, kRichArchipelagoJson, 2u, 104u, 104u);
    EXPECT(w != nullptr);

    const Entity* tc0 = find_first_building(*w, 0u, 0u);
    const Entity* tc1 = find_first_building(*w, 1u, 0u);
    const uint32_t tc0_id = tc0->id, tc1_id = tc1->id;
    const uint16_t tc0_tx = tc0->tile_x, tc0_ty = tc0->tile_y;
    const uint16_t tc1_tx = tc1->tile_x, tc1_ty = tc1->tile_y;
    std::vector<uint32_t> vils0 = collect_units(*w, 0u, 0u);
    std::vector<uint32_t> vils1 = collect_units(*w, 1u, 0u);

    // Advance both players to Castle Age (age 2) & build Houses for pop headroom.
    EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
    EXPECT(submit_human(*w, 1u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc1_id}) == AOA_OK);
    step_n(*w, 1100u);
    EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 40u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
    EXPECT(submit_human(*w, 1u, AOA_VERB_RESEARCH_TECH, 40u, 0u, 0u, 0u, {tc1_id}) == AOA_OK);
    step_n(*w, 1600u);

    for (int i = 0; i < 4; ++i) {
        uint16_t hx = 0u, hy = 0u;
        uint32_t hid = 0u;
        EXPECT(find_build_spot_near(*w, tc0_tx, tc0_ty, 2u, 2u, hx, hy));
        EXPECT(build_at_and_wait(*w, 0u, 1u, hx, hy, {vils0[0]}, hid));
        EXPECT(find_build_spot_near(*w, tc1_tx, tc1_ty, 2u, 2u, hx, hy));
        EXPECT(build_at_and_wait(*w, 1u, 1u, hx, hy, {vils1[0]}, hid));
    }

    // Build Docks (slot 14) on coast for both players (+ second Player-0 Dock near center for Trade Ship).
    uint16_t d0x = 0u, d0y = 0u, d0bx = 0u, d0by = 0u, d1x = 0u, d1y = 0u;
    EXPECT(find_dock_spot_near(*w, tc0_tx, tc0_ty, d0x, d0y));
    EXPECT(find_dock_spot_near(*w, static_cast<uint16_t>(w->map_w() / 2u),
                               static_cast<uint16_t>(w->map_h() / 2u), d0bx, d0by));
    EXPECT(find_dock_spot_near(*w, tc1_tx, tc1_ty, d1x, d1y));
    uint32_t dock0 = 0u, dock0_b = 0u, dock1 = 0u;
    EXPECT(build_at_and_wait(*w, 0u, 14u, d0x, d0y, {vils0[1]}, dock0));
    EXPECT(build_at_and_wait(*w, 0u, 14u, d0bx, d0by, {vils0[2]}, dock0_b));
    EXPECT(build_at_and_wait(*w, 1u, 14u, d1x, d1y, {vils1[1]}, dock1));

    // 1. Fishing Boat gathers FishShore / FishDeep and drops off at Dock.
    uint32_t fish_boat = 0u;
    EXPECT(train_and_wait(*w, 0u, dock0, 17u, fish_boat));
    uint16_t fx = 0u, fy = 0u;
    if (!find_nearest_water_resource(*w, d0x, d0y, TileResourceType::FishShore, fx, fy)) {
        EXPECT(find_nearest_water_resource(*w, d0x, d0y, TileResourceType::FishDeep, fx, fy));
    }
    const int32_t food_before = w->player(0u).resources[aoa::sim::RES_FOOD];
    EXPECT(submit_human(*w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, 0u, fx, fy, {fish_boat}) == AOA_OK);
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        if (w->player(0u).resources[aoa::sim::RES_FOOD] > food_before) break;
    }
    EXPECT(w->player(0u).resources[aoa::sim::RES_FOOD] > food_before);

    // 2. Trade Ship (slot 18) runs round-trip trade between dock0 and dock0_b and generates Gold.
    uint32_t trade_ship = 0u;
    EXPECT(train_and_wait(*w, 0u, dock0, 18u, trade_ship));
    const int32_t gold_before = w->player(0u).resources[aoa::sim::RES_GOLD];
    EXPECT(submit_human(*w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, dock0_b, 0u, 0u, {trade_ship}) == AOA_OK);
    for (uint32_t t = 0u; t < 3200u; ++t) {
        step_n(*w, 1u);
        if (w->player(0u).resources[aoa::sim::RES_GOLD] > gold_before) break;
    }
    EXPECT(w->player(0u).resources[aoa::sim::RES_GOLD] > gold_before);

    // 3. Ship turning inertia + Transport Ship Man-the-Sails & beach unload.
    uint32_t bar0 = 0u, ar0 = 0u;
    uint16_t bx = 0u, by = 0u;
    EXPECT(find_build_spot_near(*w, tc0_tx, tc0_ty, 3u, 3u, bx, by));
    EXPECT(build_at_and_wait(*w, 0u, 7u, bx, by, {vils0[0]}, ar0));
    uint32_t archer0 = 0u;
    EXPECT(train_and_wait(*w, 0u, ar0, 4u, archer0));
    (void)bar0;

    uint32_t transport0 = 0u;
    EXPECT(train_and_wait(*w, 0u, dock0, 19u, transport0));
    const Entity* tr = w->find_entity(transport0);
    EXPECT(tr && tr->layer == NavLayer::Water);

    // Verify turning inertia: commanding move opposite to current facing turns gradually (<= 1024 brads/tick).
    const uint16_t initial_facing = tr->facing_brad;
    const uint16_t opp_x = static_cast<uint16_t>(w->map_w() / 2u);
    const uint16_t opp_y = static_cast<uint16_t>(w->map_h() / 2u);
    EXPECT(submit_human(*w, 0u, AOA_VERB_MOVE, 0u, 0u, opp_x, opp_y, {transport0}) == AOA_OK);
    step_n(*w, 1u);
    const uint16_t diff_after_1 = aoa::sim::detail::abs_brad_diff(
        w->find_entity(transport0)->facing_brad, initial_facing);
    EXPECT(diff_after_1 <= 1024u);

    // Board Archer into Transport Ship -> Man-the-Sails fires extra arrows against enemy vessel.
    EXPECT(submit_human(*w, 0u, AOA_VERB_GARRISON_OR_BOARD, 0u, transport0, 0u, 0u, {archer0}) == AOA_OK);
    for (uint32_t t = 0u; t < 800u; ++t) {
        step_n(*w, 1u);
        if (!w->find_entity(transport0)->garrison_ids.empty()) break;
    }
    EXPECT(w->find_entity(transport0)->garrison_ids.size() == 1u);

    uint32_t enemy_fish_boat = 0u;
    EXPECT(train_and_wait(*w, 1u, dock1, 17u, enemy_fish_boat));
    const Entity* efb0 = w->find_entity(enemy_fish_boat);
    EXPECT(efb0 != nullptr);
    const int32_t efb_hp_before = efb0->hp;
    const uint16_t efb_tx = static_cast<uint16_t>(efb0->x.floor_int());
    const uint16_t efb_ty = static_cast<uint16_t>(efb0->y.floor_int());
    const uint16_t tr_tx = static_cast<uint16_t>(w->find_entity(transport0)->x.floor_int());
    const uint16_t tr_ty = static_cast<uint16_t>(w->find_entity(transport0)->y.floor_int());
    EXPECT(submit_human(*w, 0u, AOA_VERB_MOVE, 0u, 0u, efb_tx, efb_ty, {transport0}) == AOA_OK);
    EXPECT(submit_human(*w, 1u, AOA_VERB_MOVE, 0u, 0u, tr_tx, tr_ty, {enemy_fish_boat}) == AOA_OK);
    bool man_the_sails_hit = false;
    for (uint32_t t = 0u; t < 2400u; ++t) {
        step_n(*w, 1u);
        const Entity* efb = w->find_entity(enemy_fish_boat);
        const Entity* tr_now = w->find_entity(transport0);
        if (!efb || !efb->alive || efb->hp < efb_hp_before) {
            EXPECT(tr_now && tr_now->attack_cd_ticks > 0u);
            man_the_sails_hit = true;
            break;
        }
    }
    EXPECT(man_the_sails_hit);

    // Unload onto coastal land near Dock 0 (wait for transport to reach shore).
    uint16_t beach_x = tc0_tx, beach_y = tc0_ty;
    EXPECT(find_build_spot_near(*w, d0x, d0y, 1u, 1u, beach_x, beach_y));
    EXPECT(submit_human(*w, 0u, AOA_VERB_UNGARRISON_OR_UNLOAD, 0u, 0u,
                        beach_x, beach_y, {transport0}) == AOA_OK);
    for (uint32_t t = 0u; t < 800u; ++t) {
        step_n(*w, 1u);
        if (w->find_entity(transport0)->garrison_ids.empty()) break;
    }
    EXPECT(w->find_entity(transport0)->garrison_ids.empty());
    EXPECT(w->find_entity(archer0)->garrisoned_in_id == 0u);

    // 4. Season 3 naval counter triangle: Arrow Ship (20) > Demo Ship (21) > War Galley (22) > Arrow Ship (20).
    // Verify Arrow Ship beats Demo Ship at range, and Demo Ship blast damages War Galley severely.
    uint32_t arrow0 = 0u, demo1 = 0u, galley0 = 0u, demo1_b = 0u;
    EXPECT(train_and_wait(*w, 0u, dock0, 20u, arrow0));
    EXPECT(train_and_wait(*w, 1u, dock1, 21u, demo1));
    EXPECT(submit_human(*w, 0u, AOA_VERB_ATTACK_TARGET, 0u, demo1, 0u, 0u, {arrow0}) == AOA_OK);
    EXPECT(submit_human(*w, 1u, AOA_VERB_ATTACK_TARGET, 0u, arrow0, 0u, 0u, {demo1}) == AOA_OK);
    for (uint32_t t = 0u; t < 2400u; ++t) {
        step_n(*w, 1u);
        const Entity* d_ptr = w->find_entity(demo1);
        const Entity* a_ptr = w->find_entity(arrow0);
        if (!d_ptr || !d_ptr->alive || !a_ptr || !a_ptr->alive) break;
    }
    {
        const Entity* d_ptr = w->find_entity(demo1);
        const Entity* a_ptr = w->find_entity(arrow0);
        EXPECT(!d_ptr || !d_ptr->alive);
        EXPECT(a_ptr && a_ptr->alive);
    }

    // Demo Ship blasts War Galley (+100 bonus vs War Galley) and self-destructs.
    EXPECT(train_and_wait(*w, 0u, dock0, 22u, galley0));
    EXPECT(train_and_wait(*w, 1u, dock1, 21u, demo1_b));
    EXPECT(submit_human(*w, 1u, AOA_VERB_ATTACK_TARGET, 0u, galley0, 0u, 0u, {demo1_b}) == AOA_OK);
    for (uint32_t t = 0u; t < 2400u; ++t) {
        step_n(*w, 1u);
        const Entity* d_ptr = w->find_entity(demo1_b);
        if (!d_ptr || !d_ptr->alive) break;
    }
    {
        const Entity* d_ptr = w->find_entity(demo1_b);
        const Entity* g_ptr = w->find_entity(galley0);
        EXPECT(!d_ptr || !d_ptr->alive);
        EXPECT(g_ptr && g_ptr->hp < g_ptr->max_hp - 100);
    }

    // Complete Season 3 counter triangle: War Galley (22) > Arrow Ship (20).
    uint32_t galley0_tri = 0u, arrow1_tri = 0u;
    EXPECT(train_and_wait(*w, 0u, dock0, 22u, galley0_tri));
    EXPECT(train_and_wait(*w, 1u, dock1, 20u, arrow1_tri));
    EXPECT(submit_human(*w, 0u, AOA_VERB_ATTACK_TARGET, 0u, arrow1_tri, 0u, 0u, {galley0_tri}) == AOA_OK);
    EXPECT(submit_human(*w, 1u, AOA_VERB_ATTACK_TARGET, 0u, galley0_tri, 0u, 0u, {arrow1_tri}) == AOA_OK);
    for (uint32_t t = 0u; t < 2400u; ++t) {
        step_n(*w, 1u);
        const Entity* a_ptr = w->find_entity(arrow1_tri);
        const Entity* g_ptr = w->find_entity(galley0_tri);
        if (!a_ptr || !a_ptr->alive || !g_ptr || !g_ptr->alive) break;
    }
    {
        const Entity* a_ptr = w->find_entity(arrow1_tri);
        const Entity* g_ptr = w->find_entity(galley0_tri);
        EXPECT(!a_ptr || !a_ptr->alive);
        EXPECT(g_ptr && g_ptr->alive);
    }
}

void test_walls_gates_ramps_siege_tower_and_ejection() {
    auto w = World::create(802ULL, kRichDryArabiaJson, 2u, 104u, 104u);
    EXPECT(w != nullptr);

    const Entity* tc0 = find_first_building(*w, 0u, 0u);
    const Entity* tc1 = find_first_building(*w, 1u, 0u);
    const uint32_t tc0_id = tc0->id, tc1_id = tc1->id;
    const uint16_t tc0_tx = tc0->tile_x, tc0_ty = tc0->tile_y;
    const uint16_t tc1_tx = tc1->tile_x, tc1_ty = tc1->tile_y;
    std::vector<uint32_t> vils0 = collect_units(*w, 0u, 0u);
    std::vector<uint32_t> vils1 = collect_units(*w, 1u, 0u);

    // Advance both players to Feudal Age (age 1).
    EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
    EXPECT(submit_human(*w, 1u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc1_id}) == AOA_OK);
    step_n(*w, 1100u);

    // Find an open 18x18 patch near center for walls, gates, ramp, and siege tower assault.
    uint16_t px = 0u, py = 0u;
    bool found_patch = false;
    for (uint16_t y = 30u; y + 18u < 74u && !found_patch; ++y) {
        for (uint16_t x = 30u; x + 18u < 74u && !found_patch; ++x) {
            if (is_footprint_clear_land(*w, x, y, 18u, 18u)) {
                px = x; py = y; found_patch = true;
            }
        }
    }
    EXPECT(found_patch);

    // 1. BUILD_WALL: East-West stone_segment wall line (slot 26, dir=0 East, len=10) at (px+2, py+8).
    EXPECT(submit_human(*w, 0u, AOA_VERB_BUILD_WALL, 26u, 0u,
                        static_cast<uint16_t>(px + 2u), static_cast<uint16_t>(py + 8u),
                        {vils0[0], vils0[1]}, 0u, 10u) == AOA_OK);
    // Also build a North-South palisade_segment wall line (slot 24, dir=6 South, len=8) at (px+14, py+2).
    EXPECT(submit_human(*w, 0u, AOA_VERB_BUILD_WALL, 24u, 0u,
                        static_cast<uint16_t>(px + 14u), static_cast<uint16_t>(py + 2u),
                        {vils0[2]}, 6u, 8u) == AOA_OK);
    step_n(*w, 1200u);

    // Check NavGrid: stone wall blocks Land and allows WallTop.
    EXPECT(!w->nav_grid().is_passable(static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 8u),
                                      NavLayer::Land, 0x01u));
    EXPECT(w->nav_grid().is_passable(static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 8u),
                                     NavLayer::WallTop, 0x01u));

    // 2. Gate auto-orientation (4x1 on E-W stone wall, 1x4 on N-S palisade wall) & TOGGLE_GATE.
    uint32_t sgate_id = 0u, pgate_id = 0u;
    EXPECT(build_at_and_wait(*w, 0u, 27u, static_cast<uint16_t>(px + 5u),
                             static_cast<uint16_t>(py + 8u), {vils0[0]}, sgate_id));
    const Entity* sgate = w->find_entity(sgate_id);
    EXPECT(sgate != nullptr && !sgate->gate_orient_ns); // 4x1 E-W!
    EXPECT(sgate->footprint_w == 4u && sgate->footprint_h == 1u);
    const uint16_t sgate_tx = sgate->tile_x, sgate_ty = sgate->tile_y;
    EXPECT(w->nav_grid().is_passable(sgate_tx, sgate_ty, NavLayer::Land, 0x01u));
    EXPECT(!w->nav_grid().is_passable(sgate_tx, sgate_ty, NavLayer::Land, 0x02u));

    // Toggle gate locked -> NavGrid immediately blocks allied Land passage.
    EXPECT(submit_human(*w, 0u, AOA_VERB_TOGGLE_GATE, 0u, sgate_id, 0u, 0u) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(!w->find_entity(sgate_id)->gate_open);
    EXPECT(!w->nav_grid().is_passable(sgate_tx, sgate_ty, NavLayer::Land, 0x01u));
    EXPECT(submit_human(*w, 0u, AOA_VERB_TOGGLE_GATE, 0u, sgate_id, 0u, 0u) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(w->find_entity(sgate_id)->gate_open);

    // 1x4 N-S palisade gate on vertical palisade wall.
    EXPECT(build_at_and_wait(*w, 0u, 25u, static_cast<uint16_t>(px + 14u),
                             static_cast<uint16_t>(py + 4u), {vils0[2]}, pgate_id));
    const Entity* pgate = w->find_entity(pgate_id);
    EXPECT(pgate != nullptr && pgate->gate_orient_ns); // 1x4 N-S!
    EXPECT(pgate->footprint_w == 1u && pgate->footprint_h == 4u);

    // 3. Stone Ramp (29) + CLIMB_WALL onto WallTop, plus Stone Tower (28).
    uint32_t ramp_id = 0u, stower_bldg_id = 0u;
    EXPECT(build_at_and_wait(*w, 0u, 29u, static_cast<uint16_t>(px + 2u),
                             static_cast<uint16_t>(py + 9u), {vils0[0]}, ramp_id));
    EXPECT(build_at_and_wait(*w, 0u, 28u, static_cast<uint16_t>(px + 2u),
                             static_cast<uint16_t>(py + 8u), {vils0[1]}, stower_bldg_id));

    uint32_t bar0 = 0u, ar0 = 0u, bs1 = 0u, bar1 = 0u;
    uint16_t b0x = 0u, b0y = 0u, a0x = 0u, a0y = 0u, bs1x = 0u, bs1y = 0u, b1x = 0u, b1y = 0u;
    EXPECT(find_build_spot_near(*w, tc0_tx, tc0_ty, 3u, 3u, b0x, b0y));
    EXPECT(build_at_and_wait(*w, 0u, 6u, b0x, b0y, {vils0[3]}, bar0));
    EXPECT(find_build_spot_near(*w, tc0_tx, tc0_ty, 3u, 3u, a0x, a0y));
    EXPECT(build_at_and_wait(*w, 0u, 7u, a0x, a0y, {vils0[3]}, ar0));

    uint32_t archer0 = 0u, sp0_tower = 0u, sp0_kill = 0u;
    EXPECT(train_and_wait(*w, 0u, ar0, 4u, archer0));
    EXPECT(train_and_wait(*w, 0u, bar0, 2u, sp0_tower));
    EXPECT(train_and_wait(*w, 0u, bar0, 2u, sp0_kill));

    // Climb onto WallTop via Stone Wall Tower (def_idx == 28), verify post-climb movement along WallTop,
    // then descend via friendly Stone Gate (def_idx == 27) using AOA_VERB_CLIMB_WALL.
    EXPECT(submit_human(*w, 0u, AOA_VERB_CLIMB_WALL, 0u, stower_bldg_id,
                        static_cast<uint16_t>(px + 2u), static_cast<uint16_t>(py + 8u), {sp0_tower}) == AOA_OK);
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        if (w->find_entity(sp0_tower)->layer == NavLayer::WallTop) break;
    }
    EXPECT(w->find_entity(sp0_tower)->layer == NavLayer::WallTop);
    EXPECT(submit_human(*w, 0u, AOA_VERB_MOVE, 0u, 0u,
                        static_cast<uint16_t>(px + 4u), static_cast<uint16_t>(py + 8u), {sp0_tower}) == AOA_OK);
    for (uint32_t t = 0u; t < 240u; ++t) {
        step_n(*w, 1u);
        const Entity* s0t = w->find_entity(sp0_tower);
        if (s0t->layer == NavLayer::WallTop && s0t->x >= Fixed32::from_int(px + 3) + Fixed32::half()) break;
    }
    EXPECT(w->find_entity(sp0_tower)->layer == NavLayer::WallTop);
    EXPECT(w->find_entity(sp0_tower)->x >= Fixed32::from_int(px + 3) + Fixed32::half());

    EXPECT(submit_human(*w, 0u, AOA_VERB_CLIMB_WALL, 0u, sgate_id,
                        sgate_tx, sgate_ty, {sp0_tower}) == AOA_OK);
    for (uint32_t t = 0u; t < 400u; ++t) {
        step_n(*w, 1u);
        if (w->find_entity(sp0_tower)->layer == NavLayer::Land) break;
    }
    EXPECT(w->find_entity(sp0_tower)->layer == NavLayer::Land);

    // Player 1 builds Blacksmith (10) -> Siege Engineering (12) + Barracks (6) -> Spearman + Field Siege Tower (31) + Ram (30).
    EXPECT(find_build_spot_near(*w, tc1_tx, tc1_ty, 3u, 3u, bs1x, bs1y));
    EXPECT(build_at_and_wait(*w, 1u, 10u, bs1x, bs1y, {vils1[0]}, bs1));
    EXPECT(submit_human(*w, 1u, AOA_VERB_RESEARCH_TECH, 12u, 0u, 0u, 0u, {bs1}) == AOA_OK);
    step_n(*w, 300u);

    uint32_t h1 = 0u;
    uint16_t h1x = 0u, h1y = 0u;
    EXPECT(find_build_spot_near(*w, tc1_tx, tc1_ty, 2u, 2u, h1x, h1y));
    EXPECT(build_at_and_wait(*w, 1u, 1u, h1x, h1y, {vils1[0]}, h1));

    EXPECT(find_build_spot_near(*w, tc1_tx, tc1_ty, 3u, 3u, b1x, b1y));
    EXPECT(build_at_and_wait(*w, 1u, 6u, b1x, b1y, {vils1[1]}, bar1));
    uint32_t sp1 = 0u;
    EXPECT(train_and_wait(*w, 1u, bar1, 2u, sp1));

    uint32_t st_bldg = 0u, ram_bldg = 0u;
    uint16_t stx = 0u, sty = 0u, rmx = 0u, rmy = 0u;
    EXPECT(find_build_spot_near(*w, tc1_tx, tc1_ty, 1u, 1u, stx, sty));
    EXPECT(build_at_and_wait(*w, 1u, 31u, stx, sty, {sp1}, st_bldg));
    EXPECT(find_build_spot_near(*w, tc1_tx, tc1_ty, 1u, 1u, rmx, rmy));
    EXPECT(build_at_and_wait(*w, 1u, 30u, rmx, rmy, {sp1}, ram_bldg));
    step_n(*w, 2u);

    std::vector<uint32_t> towers = collect_units(*w, 1u, 11u);
    std::vector<uint32_t> rams = collect_units(*w, 1u, 10u);
    EXPECT(!towers.empty() && !rams.empty());

    // DOCK_SIEGE_TOWER against enemy wall segment at (px+11, py+8).
    EXPECT(submit_human(*w, 1u, AOA_VERB_DOCK_SIEGE_TOWER, 0u, 0u,
                        static_cast<uint16_t>(px + 11u), static_cast<uint16_t>(py + 8u), {towers[0]}) == AOA_OK);
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        if (w->find_entity(towers[0])->docked) break;
    }
    EXPECT(w->find_entity(towers[0])->docked);

    // Enemy Spearman climbs docked Siege Tower onto WallTop and moves along WallTop!
    EXPECT(submit_human(*w, 1u, AOA_VERB_CLIMB_WALL, 0u, towers[0],
                        static_cast<uint16_t>(px + 11u), static_cast<uint16_t>(py + 8u), {sp1}) == AOA_OK);
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        const Entity* sp1_cur = w->find_entity(sp1);
        if (!sp1_cur || !sp1_cur->alive || sp1_cur->layer == NavLayer::WallTop) break;
    }
    EXPECT(w->find_entity(sp1) && w->find_entity(sp1)->layer == NavLayer::WallTop);
    EXPECT(submit_human(*w, 1u, AOA_VERB_MOVE, 0u, 0u,
                        static_cast<uint16_t>(px + 9u), static_cast<uint16_t>(py + 8u), {sp1}) == AOA_OK);
    for (uint32_t t = 0u; t < 240u; ++t) {
        step_n(*w, 1u);
        const Entity* sp1_cur = w->find_entity(sp1);
        if (!sp1_cur || !sp1_cur->alive ||
            (sp1_cur->layer == NavLayer::WallTop && sp1_cur->x < Fixed32::from_int(px + 11))) break;
    }
    EXPECT(w->find_entity(sp1) && w->find_entity(sp1)->layer == NavLayer::WallTop);
    EXPECT(w->find_entity(sp1) && w->find_entity(sp1)->x < Fixed32::from_int(px + 11));

    // Targeted Siege Tower portal cleanup on re-DOCK_SIEGE_TOWER, MOVE, and death,
    // preserving co-located Stone Ramp / WallTop portals.
    auto has_portal_link = [&](uint16_t ax, uint16_t ay, NavLayer al,
                               uint16_t bx, uint16_t by, NavLayer bl) -> bool {
        for (const auto& pl : w->nav_grid().portals()) {
            const bool fwd = (pl.ax == ax && pl.ay == ay && pl.alayer == al &&
                              pl.bx == bx && pl.by == by && pl.blayer == bl);
            const bool rev = (pl.ax == bx && pl.ay == by && pl.alayer == bl &&
                              pl.bx == ax && pl.by == ay && pl.blayer == al);
            if (fwd || rev) return true;
        }
        return false;
    };

    const uint16_t st_lx1 = w->find_entity(towers[0])->docked_land_x;
    const uint16_t st_ly1 = w->find_entity(towers[0])->docked_land_y;
    EXPECT(has_portal_link(st_lx1, st_ly1, NavLayer::Land,
                           static_cast<uint16_t>(px + 11u), static_cast<uint16_t>(py + 8u), NavLayer::WallTop));
    EXPECT(has_portal_link(static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 9u), NavLayer::Land,
                           static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 9u), NavLayer::WallTop));
    EXPECT(has_portal_link(static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 8u), NavLayer::WallTop,
                           static_cast<uint16_t>(px + 2u), static_cast<uint16_t>(py + 9u), NavLayer::WallTop));

    // (a) Re-DOCK_SIEGE_TOWER onto Stone Ramp tile (px+3, py+9) immediately removes old portal link.
    EXPECT(submit_human(*w, 1u, AOA_VERB_DOCK_SIEGE_TOWER, 0u, 0u,
                        static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 9u), {towers[0]}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(!w->find_entity(towers[0])->docked);
    EXPECT(!has_portal_link(st_lx1, st_ly1, NavLayer::Land,
                            static_cast<uint16_t>(px + 11u), static_cast<uint16_t>(py + 8u), NavLayer::WallTop));
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        if (w->find_entity(towers[0])->docked) break;
    }
    EXPECT(w->find_entity(towers[0])->docked);
    const uint16_t st_lx2 = w->find_entity(towers[0])->docked_land_x;
    const uint16_t st_ly2 = w->find_entity(towers[0])->docked_land_y;
    EXPECT(st_lx2 != static_cast<uint16_t>(px + 3u) || st_ly2 != static_cast<uint16_t>(py + 9u));
    EXPECT(has_portal_link(st_lx2, st_ly2, NavLayer::Land,
                           static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 9u), NavLayer::WallTop));

    // (b) MOVE undocks Siege Tower and removes its portal link while preserving Stone Ramp / WallTop portals.
    EXPECT(submit_human(*w, 1u, AOA_VERB_MOVE, 0u, 0u,
                        static_cast<uint16_t>(px + 5u), static_cast<uint16_t>(py + 10u), {towers[0]}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(!w->find_entity(towers[0])->docked);
    EXPECT(!has_portal_link(st_lx2, st_ly2, NavLayer::Land,
                            static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 9u), NavLayer::WallTop));
    EXPECT(has_portal_link(static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 9u), NavLayer::Land,
                           static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 9u), NavLayer::WallTop));
    EXPECT(has_portal_link(static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 8u), NavLayer::WallTop,
                           static_cast<uint16_t>(px + 2u), static_cast<uint16_t>(py + 9u), NavLayer::WallTop));

    // (c) Re-dock onto (px+3, py+9) then ATTACK_TARGET undocks Siege Tower and removes its portal link
    //     while preserving Stone Ramp & WallTop portals.
    EXPECT(submit_human(*w, 1u, AOA_VERB_DOCK_SIEGE_TOWER, 0u, 0u,
                        static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 9u), {towers[0]}) == AOA_OK);
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        if (w->find_entity(towers[0])->docked) break;
    }
    EXPECT(w->find_entity(towers[0])->docked);
    const uint16_t st_lx_atk = w->find_entity(towers[0])->docked_land_x;
    const uint16_t st_ly_atk = w->find_entity(towers[0])->docked_land_y;
    EXPECT(has_portal_link(st_lx_atk, st_ly_atk, NavLayer::Land,
                           static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 9u), NavLayer::WallTop));

    EXPECT(submit_human(*w, 1u, AOA_VERB_ATTACK_TARGET, 0u, stower_bldg_id, 0u, 0u, {towers[0]}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(!w->find_entity(towers[0])->docked);
    EXPECT(!has_portal_link(st_lx_atk, st_ly_atk, NavLayer::Land,
                            static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 9u), NavLayer::WallTop));
    EXPECT(has_portal_link(static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 9u), NavLayer::Land,
                           static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 9u), NavLayer::WallTop));
    EXPECT(has_portal_link(static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 8u), NavLayer::WallTop,
                           static_cast<uint16_t>(px + 2u), static_cast<uint16_t>(py + 9u), NavLayer::WallTop));

    // (d) Re-dock onto (px+3, py+9) and destroy Siege Tower -> targeted cleanup preserves Stone Ramp & WallTop portals!
    EXPECT(submit_human(*w, 1u, AOA_VERB_DOCK_SIEGE_TOWER, 0u, 0u,
                        static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 9u), {towers[0]}) == AOA_OK);
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        if (w->find_entity(towers[0])->docked) break;
    }
    EXPECT(w->find_entity(towers[0])->docked);
    const uint16_t st_lx3 = w->find_entity(towers[0])->docked_land_x;
    const uint16_t st_ly3 = w->find_entity(towers[0])->docked_land_y;
    EXPECT(has_portal_link(st_lx3, st_ly3, NavLayer::Land,
                           static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 9u), NavLayer::WallTop));

    EXPECT(submit_human(*w, 0u, AOA_VERB_ATTACK_TARGET, 0u, towers[0], 0u, 0u,
                        {sp0_tower, sp0_kill}) == AOA_OK);
    for (uint32_t t = 0u; t < 2400u; ++t) {
        step_n(*w, 1u);
        const Entity* st_dead = w->find_entity(towers[0]);
        if (!st_dead || !st_dead->alive) break;
    }
    EXPECT(w->find_entity(towers[0]) == nullptr || !w->find_entity(towers[0])->alive);
    EXPECT(!has_portal_link(st_lx3, st_ly3, NavLayer::Land,
                            static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 9u), NavLayer::WallTop));
    EXPECT(has_portal_link(static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 9u), NavLayer::Land,
                           static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 9u), NavLayer::WallTop));
    EXPECT(has_portal_link(static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 8u), NavLayer::WallTop,
                           static_cast<uint16_t>(px + 2u), static_cast<uint16_t>(py + 9u), NavLayer::WallTop));

    // Archer climbs Stone Ramp (29) onto WallTop and walks to (px+10, py+8), then Ram destroys wall segment
    // -> archer0 ejected to Land with 25% max_hp fall damage (hp >= 1)!
    EXPECT(submit_human(*w, 0u, AOA_VERB_CLIMB_WALL, 0u, ramp_id,
                        static_cast<uint16_t>(px + 3u), static_cast<uint16_t>(py + 8u), {archer0}) == AOA_OK);
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        if (w->find_entity(archer0)->layer == NavLayer::WallTop) break;
    }
    EXPECT(w->find_entity(archer0)->layer == NavLayer::WallTop);
    EXPECT(submit_human(*w, 0u, AOA_VERB_MOVE, 0u, 0u,
                        static_cast<uint16_t>(px + 10u), static_cast<uint16_t>(py + 8u), {archer0}) == AOA_OK);
    for (uint32_t t = 0u; t < 240u; ++t) {
        step_n(*w, 1u);
        const Entity* a0_cur = w->find_entity(archer0);
        if (a0_cur->layer == NavLayer::WallTop && a0_cur->x >= Fixed32::from_int(px + 9) + Fixed32::half()) break;
    }
    EXPECT(w->find_entity(archer0)->layer == NavLayer::WallTop);
    EXPECT(w->find_entity(archer0)->x >= Fixed32::from_int(px + 9) + Fixed32::half());

    // Destroy wall segment at archer0's tile -> archer0 ejected to Land with 25% max_hp fall damage (hp >= 1)!
    const Entity* a0 = w->find_entity(archer0);
    const uint16_t wall_tx = static_cast<uint16_t>(a0->x.floor_int());
    const uint16_t wall_ty = static_cast<uint16_t>(a0->y.floor_int());
    const uint32_t wall_seg_id = w->tile(wall_tx, wall_ty).occupant_building_id;
    EXPECT(wall_seg_id != 0u);
    const int32_t a0_hp_before = a0->hp;
    EXPECT(submit_human(*w, 1u, AOA_VERB_ATTACK_TARGET, 0u, wall_seg_id, 0u, 0u, {rams[0]}) == AOA_OK);
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        const Entity* ws = w->find_entity(wall_seg_id);
        if (!ws || !ws->alive) break;
    }
    const Entity* ws_end = w->find_entity(wall_seg_id);
    EXPECT(!ws_end || !ws_end->alive);
    a0 = w->find_entity(archer0);
    EXPECT(a0->alive);
    EXPECT(a0->layer == NavLayer::Land);
    EXPECT(a0->hp < a0_hp_before && a0->hp >= 1);

    // 4. AOA_VERB_BUILD_WALL zero valid builders rejection:
    // (a) Non-Villager selection (archer0) rejected with zero Stone deducted and no blueprint placed.
    const uint16_t bw_x = static_cast<uint16_t>(px + 2u);
    const uint16_t bw_y = static_cast<uint16_t>(py + 2u);
    const int32_t stone_before_bad = w->player(0u).resources[aoa::sim::RES_STONE];
    const auto count_p0_walls = [&]() {
        size_t cnt = 0u;
        for (const Entity& e : w->entities()) {
            if (e.alive && e.owner_slot == 0u && e.kind == EntityKind::Building &&
                (e.def_idx == 24u || e.def_idx == 26u)) {
                ++cnt;
            }
        }
        return cnt;
    };
    const size_t walls_before_bad = count_p0_walls();
    EXPECT(submit_human(*w, 0u, AOA_VERB_BUILD_WALL, 26u, 0u, bw_x, bw_y, {archer0}, 0u, 3u) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(w->player(0u).last_action_receipt.was_rejected);
    EXPECT(w->player(0u).resources[aoa::sim::RES_STONE] == stone_before_bad);
    EXPECT(count_p0_walls() == walls_before_bad);

    // (b) Empty selection when all Villagers are garrisoned inside TC (zero eligible Land Villagers).
    {
        auto w_empty = World::create(803ULL, kRichDryArabiaJson, 2u, 104u, 104u);
        EXPECT(w_empty != nullptr);
        const Entity* tc0_e = find_first_building(*w_empty, 0u, 0u);
        EXPECT(tc0_e != nullptr);
        const uint32_t tc0_e_id = tc0_e->id;
        const uint16_t tc0_e_tx = tc0_e->tile_x, tc0_e_ty = tc0_e->tile_y;
        std::vector<uint32_t> vils_e = collect_units(*w_empty, 0u, 0u);
        EXPECT(vils_e.size() == 6u);
        EXPECT(submit_human(*w_empty, 0u, AOA_VERB_GARRISON_OR_BOARD, 0u, tc0_e_id, 0u, 0u, vils_e) == AOA_OK);
        for (uint32_t t = 0u; t < 400u; ++t) {
            step_n(*w_empty, 1u);
            if (w_empty->find_entity(tc0_e_id)->garrison_ids.size() == vils_e.size()) break;
        }
        EXPECT(w_empty->find_entity(tc0_e_id)->garrison_ids.size() == vils_e.size());

        uint16_t wx_e = 0u, wy_e = 0u;
        EXPECT(find_build_spot_near(*w_empty, tc0_e_tx, tc0_e_ty, 3u, 1u, wx_e, wy_e));
        const int32_t wood_before_empty = w_empty->player(0u).resources[aoa::sim::RES_WOOD];
        const size_t walls_before_empty = [&]() {
            size_t cnt = 0u;
            for (const Entity& e : w_empty->entities()) {
                if (e.alive && e.owner_slot == 0u && e.kind == EntityKind::Building &&
                    (e.def_idx == 24u || e.def_idx == 26u)) {
                    ++cnt;
                }
            }
            return cnt;
        }();
        EXPECT(submit_human(*w_empty, 0u, AOA_VERB_BUILD_WALL, 24u, 0u, wx_e, wy_e, {}, 0u, 3u) == AOA_OK);
        step_n(*w_empty, 1u);
        EXPECT(w_empty->player(0u).last_action_receipt.was_rejected);
        EXPECT(w_empty->player(0u).resources[aoa::sim::RES_WOOD] == wood_before_empty);
        size_t walls_after_empty = 0u;
        for (const Entity& e : w_empty->entities()) {
            if (e.alive && e.owner_slot == 0u && e.kind == EntityKind::Building &&
                (e.def_idx == 24u || e.def_idx == 26u)) {
                ++walls_after_empty;
            }
        }
        EXPECT(walls_after_empty == walls_before_empty);
    }
}

} // namespace

int main() {
    test_naval_counter_inertia_fishing_trade_and_transport();
    test_walls_gates_ramps_siege_tower_and_ejection();
    return (g_failures == 0) ? 0 : 1;
}
