#include "capi/aoa_capi_v1.h"
#include "math/fixed32.hpp"
#include "math/trig_lut.hpp"
#include "sim/command_queue.hpp"
#include "sim/ruleset.hpp"
#include "sim/sim_types.hpp"
#include "sim/world.hpp"

#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

using aoa::math::Fixed32;
using aoa::sim::ChargeState;
using aoa::sim::Entity;
using aoa::sim::EntityKind;
using aoa::sim::SiegePackState;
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

const char* kRichDryArabiaJson =
    R"({"map":"dry_arabia","ruleset":{"start_food":20000,"start_wood":20000,"start_gold":20000,"start_stone":20000}})";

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

bool find_nearest_resource(const World& w, uint16_t sx, uint16_t sy,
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

bool is_footprint_clear(const World& w, uint16_t tx, uint16_t ty, uint8_t fw, uint8_t fh) {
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

bool find_build_spot_near(const World& w, uint16_t cx, uint16_t cy,
                          uint8_t fw, uint8_t fh, uint16_t& ox, uint16_t& oy) {
    uint64_t best_d2 = UINT64_MAX;
    bool found = false;
    const int32_t min_x = (cx > 24u) ? static_cast<int32_t>(cx) - 24 : 2;
    const int32_t max_x = std::min<int32_t>(w.map_w() - fw - 1, static_cast<int32_t>(cx) + 24);
    const int32_t min_y = (cy > 24u) ? static_cast<int32_t>(cy) - 24 : 2;
    const int32_t max_y = std::min<int32_t>(w.map_h() - fh - 1, static_cast<int32_t>(cy) + 24);
    for (int32_t y = min_y; y <= max_y; ++y) {
        for (int32_t x = min_x; x <= max_x; ++x) {
            if (is_footprint_clear(w, static_cast<uint16_t>(x), static_cast<uint16_t>(y), fw, fh)) {
                const int64_t dx = x - static_cast<int64_t>(cx);
                const int64_t dy = y - static_cast<int64_t>(cy);
                const uint64_t d2 = static_cast<uint64_t>(dx * dx + dy * dy);
                if (d2 < best_d2) {
                    best_d2 = d2;
                    ox = static_cast<uint16_t>(x);
                    oy = static_cast<uint16_t>(y);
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
            if (!was_old) {
                out_id = e.id;
                break;
            }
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

bool build_and_wait(World& w, uint8_t player, uint8_t build_slot,
                    uint16_t near_x, uint16_t near_y,
                    const std::vector<uint32_t>& builders,
                    uint32_t& out_id) {
    const auto* bdef = w.ruleset().find_building(build_slot);
    if (!bdef) return false;
    uint16_t bx = 0u, by = 0u;
    if (!find_build_spot_near(w, near_x, near_y, bdef->footprint_w, bdef->footprint_h, bx, by)) {
        return false;
    }
    return build_at_and_wait(w, player, build_slot, bx, by, builders, out_id);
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

bool find_open_patch(const World& w, uint16_t cx, uint16_t cy,
                     uint16_t pw, uint16_t ph, uint16_t& ox, uint16_t& oy) {
    uint64_t best_d2 = UINT64_MAX;
    bool found = false;
    for (uint16_t y = 4u; y + ph + 4u < w.map_h(); ++y) {
        for (uint16_t x = 4u; x + pw + 4u < w.map_w(); ++x) {
            if (is_footprint_clear(w, x, y, static_cast<uint8_t>(pw), static_cast<uint8_t>(ph))) {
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

void move_units_wait(World& w, uint8_t player, const std::vector<uint32_t>& ids,
                     uint16_t tx, uint16_t ty, uint32_t max_ticks = 600u) {
    EXPECT(submit_human(w, player, AOA_VERB_MOVE, 0u, 0u, tx, ty, ids) == AOA_OK);
    for (uint32_t t = 0u; t < max_ticks; ++t) {
        step_n(w, 1u);
        bool all_close = true;
        for (uint32_t id : ids) {
            const Entity* e = w.find_entity(id);
            if (!e || !e->alive) continue;
            const Fixed32 gx = Fixed32::from_int(tx) + Fixed32::half() + e->form_offset_x;
            const Fixed32 gy = Fixed32::from_int(ty) + Fixed32::half() + e->form_offset_y;
            if (aoa::sim::detail::dist_fx(e->x, e->y, gx, gy) > Fixed32::one()) {
                all_close = false;
                break;
            }
        }
        if (all_close) break;
    }
}

void test_world_create_and_determinism() {
    EXPECT(World::create(1u, nullptr, 2u, 104u, 104u) != nullptr);
    EXPECT(World::create(1u, "", 2u, 104u, 104u) != nullptr);
    EXPECT(World::create(1u, "{}", 2u, 104u, 104u) != nullptr);
    EXPECT(World::create(1u, R"({"map":"dry_arabia"})", 2u, 104u, 104u) != nullptr);
    EXPECT(World::create(1u, R"({"map":"archipelago","teams":[0,1,0,1]})", 4u, 128u, 128u) != nullptr);

    EXPECT(World::create(1u, "{bad_json", 2u, 104u, 104u) == nullptr);
    EXPECT(World::create(1u, R"({"map":"unknown_map"})", 2u, 104u, 104u) == nullptr);
    EXPECT(World::create(1u, "{}", 0u, 104u, 104u) == nullptr);
    EXPECT(World::create(1u, "{}", 9u, 104u, 104u) == nullptr);
    EXPECT(World::create(1u, "{}", 2u, 105u, 105u) == nullptr);

    auto w1 = World::create(42ULL, nullptr, 2u, 104u, 104u);
    auto w2 = World::create(42ULL, nullptr, 2u, 104u, 104u);
    EXPECT(w1->state_hash() == w2->state_hash());
    step_n(*w1, 32u);
    step_n(*w2, 32u);
    EXPECT(w1->state_hash() == w2->state_hash());
}

void test_villager_gathering_dropoffs_and_farms() {
    auto w = World::create(101ULL, nullptr, 2u, 104u, 104u);
    EXPECT(w != nullptr);
    const Entity* tc = find_first_building(*w, 0u, 0u);
    EXPECT(tc != nullptr);
    std::vector<uint32_t> vils = collect_units(*w, 0u, 0u);
    EXPECT(vils.size() == 6u);

    const int32_t start_food = w->player(0u).resources[aoa::sim::RES_FOOD];
    const int32_t start_wood = w->player(0u).resources[aoa::sim::RES_WOOD];
    const int32_t start_gold = w->player(0u).resources[aoa::sim::RES_GOLD];
    const int32_t start_stone = w->player(0u).resources[aoa::sim::RES_STONE];

    uint16_t bx = 0u, by = 0u, tx = 0u, ty = 0u, gx = 0u, gy = 0u, sx = 0u, sy = 0u;
    EXPECT(find_nearest_resource(*w, tc->tile_x, tc->tile_y, TileResourceType::BerryBush, bx, by));
    EXPECT(find_nearest_resource(*w, tc->tile_x, tc->tile_y, TileResourceType::Tree, tx, ty));
    EXPECT(find_nearest_resource(*w, tc->tile_x, tc->tile_y, TileResourceType::GoldMine, gx, gy));
    EXPECT(find_nearest_resource(*w, tc->tile_x, tc->tile_y, TileResourceType::StoneMine, sx, sy));

    EXPECT(submit_human(*w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, 0u, bx, by, {vils[0]}) == AOA_OK);
    EXPECT(submit_human(*w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, 0u, tx, ty, {vils[1]}) == AOA_OK);
    EXPECT(submit_human(*w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, 0u, gx, gy, {vils[2]}) == AOA_OK);
    EXPECT(submit_human(*w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, 0u, sx, sy, {vils[3]}) == AOA_OK);

    uint32_t farm_id = 0u;
    EXPECT(build_and_wait(*w, 0u, 2u, tc->tile_x, tc->tile_y, {vils[4]}, farm_id));
    // Note: farm costs 75W; step enough ticks for all 4 resources + farm food to be dropped off.
    step_n(*w, 700u);

    EXPECT(w->player(0u).resources[aoa::sim::RES_FOOD] > start_food);
    EXPECT(w->player(0u).resources[aoa::sim::RES_WOOD] > start_wood - 75);
    EXPECT(w->player(0u).resources[aoa::sim::RES_GOLD] > start_gold);
    EXPECT(w->player(0u).resources[aoa::sim::RES_STONE] > start_stone);
}

void test_pop_cap_200_and_market_exchange() {
    auto w = World::create(202ULL, kRichDryArabiaJson, 2u, 104u, 104u);
    EXPECT(w != nullptr);
    const Entity* tc = find_first_building(*w, 0u, 0u);
    std::vector<uint32_t> vils = collect_units(*w, 0u, 0u);
    EXPECT(tc != nullptr && vils.size() == 6u);

    // Pop cap enforcement at initial 10 cap (pop=7: 6 vil + 1 scout -> 3 headroom).
    EXPECT(w->player(0u).pop == 7u);
    EXPECT(w->player(0u).pop_cap == 10u);
    const uint32_t tc_id = tc->id;
    const uint16_t tc_tx = tc->tile_x;
    const uint16_t tc_ty = tc->tile_y;

    // TRAIN_UNIT_X5 fills up to pop_cap (3 queued), then TRAIN_UNIT_X1 at cap is rejected!
    EXPECT(submit_human(*w, 0u, AOA_VERB_TRAIN_UNIT_X5, 0u, 0u, 0u, 0u, {tc_id}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(!w->player(0u).last_action_receipt.was_rejected);
    EXPECT(w->player(0u).pop + w->player(0u).queued_pop == 10u);

    EXPECT(submit_human(*w, 0u, AOA_VERB_TRAIN_UNIT_X1, 0u, 0u, 0u, 0u, {tc_id}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(w->player(0u).last_action_receipt.was_rejected);
    EXPECT(w->player(0u).pop + w->player(0u).queued_pop == 10u);

    // Age up to Feudal (min_age=1) via Landmark A (slot 17) so Market (slot 11) can be built
    // without waiting behind the 3 queued Villagers at TC.
    uint32_t lm_id = 0u;
    EXPECT(build_and_wait(*w, 0u, 17u, tc_tx, tc_ty, {vils[0]}, lm_id));
    EXPECT(w->player(0u).age == 1u);

    // Build Market (slot 11) and verify Market Exchange 6 ops + spread + [20, 999] clamp.
    uint32_t mkt_id = 0u;
    EXPECT(build_and_wait(*w, 0u, 11u, tc_tx, tc_ty, {vils[0]}, mkt_id));

    EXPECT(w->market_price_gold(aoa::sim::RES_FOOD) == 100);
    EXPECT(w->market_buy_price(aoa::sim::RES_FOOD) == 130);
    EXPECT(w->market_sell_price(aoa::sim::RES_FOOD) == 70);

    const int32_t gold_before = w->player(0u).resources[aoa::sim::RES_GOLD];
    const int32_t food_before = w->player(0u).resources[aoa::sim::RES_FOOD];
    EXPECT(submit_human(*w, 0u, AOA_VERB_MARKET_EXCHANGE, 0u, 0u, 0u, 0u, {mkt_id}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(!w->player(0u).last_action_receipt.was_rejected);
    EXPECT(w->player(0u).resources[aoa::sim::RES_GOLD] == gold_before - 130);
    EXPECT(w->player(0u).resources[aoa::sim::RES_FOOD] == food_before + 100);
    EXPECT(w->market_price_gold(aoa::sim::RES_FOOD) == 103);
    EXPECT(w->market_buy_price(aoa::sim::RES_FOOD) == 133);
    EXPECT(w->market_sell_price(aoa::sim::RES_FOOD) == 73);

    // Sell Wood (op 4).
    const int32_t wood_before = w->player(0u).resources[aoa::sim::RES_WOOD];
    const int32_t gold_mid = w->player(0u).resources[aoa::sim::RES_GOLD];
    EXPECT(submit_human(*w, 0u, AOA_VERB_MARKET_EXCHANGE, 4u, 0u, 0u, 0u, {mkt_id}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(w->player(0u).resources[aoa::sim::RES_WOOD] == wood_before - 100);
    EXPECT(w->player(0u).resources[aoa::sim::RES_GOLD] == gold_mid + 70);
    EXPECT(w->market_price_gold(aoa::sim::RES_WOOD) == 97);

    // Repeated sells clamp Stone base_price down to 20 (sell price >= 14).
    for (int i = 0; i < 40; ++i) {
        EXPECT(submit_human(*w, 0u, AOA_VERB_MARKET_EXCHANGE, 5u, 0u, 0u, 0u, {mkt_id}) == AOA_OK);
        step_n(*w, 1u);
    }
    EXPECT(w->market_price_gold(aoa::sim::RES_STONE) == 20);
    EXPECT(w->market_sell_price(aoa::sim::RES_STONE) >= 14);
    EXPECT(w->market_buy_price(aoa::sim::RES_STONE) >= 25);

    // Build 20 Houses (slot 1, +10 pop each) -> total raw = 210, clamped to pop_hard_cap = 200!
    for (int h = 0; h < 20; ++h) {
        uint32_t house_id = 0u;
        EXPECT(build_and_wait(*w, 0u, 1u, tc_tx, tc_ty, {vils[0]}, house_id));
    }
    EXPECT(w->player(0u).pop_cap == 200u);
}

void test_age_up_dual_landmarks_and_mutual_exclusion() {
    auto w = World::create(303ULL, kRichDryArabiaJson, 2u, 104u, 104u);
    EXPECT(w != nullptr);

    // Player 0: BUILD_STRUCTURE landmark_feudal_a (17), mutual exclusion rejects 18 and tech 39.
    const Entity* tc0 = find_first_building(*w, 0u, 0u);
    const uint32_t tc0_id = tc0->id;
    const uint16_t tc0_tx = tc0->tile_x;
    const uint16_t tc0_ty = tc0->tile_y;
    std::vector<uint32_t> vils0 = collect_units(*w, 0u, 0u);
    uint16_t lx = 0u, ly = 0u;
    EXPECT(find_build_spot_near(*w, tc0_tx, tc0_ty, 4u, 4u, lx, ly));
    EXPECT(submit_human(*w, 0u, AOA_VERB_BUILD_STRUCTURE, 17u, 0u, lx, ly, vils0) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(!w->player(0u).last_action_receipt.was_rejected);

    // Mutual exclusion: second feudal landmark via BUILD_STRUCTURE or TC RESEARCH_TECH must reject!
    uint16_t lx2 = 0u, ly2 = 0u;
    EXPECT(find_build_spot_near(*w, tc0_tx, tc0_ty, 4u, 4u, lx2, ly2));
    EXPECT(submit_human(*w, 0u, AOA_VERB_BUILD_STRUCTURE, 18u, 0u, lx2, ly2, vils0) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(w->player(0u).last_action_receipt.was_rejected);

    EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 39u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(w->player(0u).last_action_receipt.was_rejected);

    // Wait for Player 0's Feudal landmark to finish -> Age becomes 1.
    step_n(*w, 1200u);
    EXPECT(w->player(0u).age == 1u);

    // Player 1: RESEARCH_TECH TC shortcut age_feudal_b (slot 39) auto-places landmark_feudal_b (18).
    const Entity* tc1 = find_first_building(*w, 1u, 0u);
    const uint32_t tc1_id = tc1->id;
    const uint16_t tc1_tx = tc1->tile_x;
    const uint16_t tc1_ty = tc1->tile_y;
    EXPECT(submit_human(*w, 1u, AOA_VERB_RESEARCH_TECH, 39u, 0u, 0u, 0u, {tc1_id}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(!w->player(1u).last_action_receipt.was_rejected);
    EXPECT(find_first_building(*w, 1u, 18u) != nullptr);

    // Mutual exclusion rejects age_feudal_a (slot 38).
    EXPECT(submit_human(*w, 1u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc1_id}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(w->player(1u).last_action_receipt.was_rejected);

    step_n(*w, 1200u);
    EXPECT(w->player(1u).age == 1u);

    // Destroying a TC-linked Landmark mid-construction cancels TC age-up research
    // without advancing age or unlocking the tech.
    // Build House, Blacksmith, Barracks & Siege Eng for Player 0 so 3 Battering Rams destroy Player 1's landmark quickly.
    uint32_t house0 = 0u, house0b = 0u, bs0 = 0u, bar0 = 0u;
    EXPECT(build_and_wait(*w, 0u, 1u, tc0_tx, tc0_ty, {vils0[0]}, house0));
    EXPECT(build_and_wait(*w, 0u, 1u, tc0_tx, tc0_ty, {vils0[0]}, house0b));
    EXPECT(build_and_wait(*w, 0u, 10u, tc0_tx, tc0_ty, {vils0[0]}, bs0));
    EXPECT(build_and_wait(*w, 0u, 6u, tc0_tx, tc0_ty, {vils0[1]}, bar0));
    EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 12u, 0u, 0u, 0u, {bs0}) == AOA_OK);
    step_n(*w, 520u);
    uint32_t sp0 = 0u;
    EXPECT(train_and_wait(*w, 0u, bar0, 2u, sp0));
    for (int r = 0; r < 5; ++r) {
        uint32_t ram_bldg = 0u;
        EXPECT(build_and_wait(*w, 0u, 30u, tc0_tx, tc0_ty, {sp0}, ram_bldg));
    }
    step_n(*w, 2u);
    std::vector<uint32_t> rams0 = collect_units(*w, 0u, 10u);
    EXPECT(rams0.size() == 5u);

    // Move Rams in LINE formation just outside tc1's 8-tile range before starting tc1's Castle Age landmark research.
    uint16_t stage_x = 0u, stage_y = 0u;
    const uint16_t approx_x = (tc1_tx > 10u) ? static_cast<uint16_t>(tc1_tx - 10u)
                                             : static_cast<uint16_t>(tc1_tx + 12u);
    EXPECT(find_build_spot_near(*w, approx_x, tc1_ty, 1u, 1u, stage_x, stage_y));
    EXPECT(submit_human(*w, 0u, AOA_VERB_SET_FORMATION, 0u, 0u, stage_x, stage_y,
                        rams0, static_cast<uint8_t>(AOA_FORM_LINE)) == AOA_OK);
    move_units_wait(*w, 0u, rams0, stage_x, stage_y, 2600u);

    // Player 1 starts TC-linked Castle Age research (tech 40 -> landmark_castle_a slot 19).
    EXPECT(submit_human(*w, 1u, AOA_VERB_RESEARCH_TECH, 40u, 0u, 0u, 0u, {tc1_id}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(!w->player(1u).last_action_receipt.was_rejected);
    const Entity* lm19 = find_first_building(*w, 1u, 19u);
    EXPECT(lm19 != nullptr && !lm19->is_built);
    EXPECT(!w->find_entity(tc1_id)->train_queue.empty());
    const uint32_t lm19_id = lm19->id;

    // Player 0's Rams destroy the linked Landmark blueprint mid-construction.
    EXPECT(submit_human(*w, 0u, AOA_VERB_ATTACK_TARGET, 0u, lm19_id, 0u, 0u, rams0) == AOA_OK);
    for (uint32_t t = 0u; t < 1200u; ++t) {
        step_n(*w, 1u);
        const Entity* cur_lm = w->find_entity(lm19_id);
        if (!cur_lm || !cur_lm->alive) break;
    }
    EXPECT(w->find_entity(lm19_id) == nullptr || !w->find_entity(lm19_id)->alive);
    step_n(*w, 2u);
    EXPECT(w->find_entity(tc1_id)->train_queue.empty());
    EXPECT(w->player(1u).age == 1u);
    EXPECT((w->player(1u).tech_unlocked_mask & (1ULL << 40u)) == 0ULL);

    // Step past the original Castle research duration and confirm age & tech remain ungranted.
    step_n(*w, 1500u);
    EXPECT(w->player(1u).age == 1u);
    EXPECT((w->player(1u).tech_unlocked_mask & (1ULL << 40u)) == 0ULL);
}

void test_command_queue_stagger_and_ai_selection() {
    auto w = World::create(404ULL, kRichDryArabiaJson, 4u, 128u, 128u);
    EXPECT(w != nullptr);

    // Stagger rule: exec_tick >= current_tick + K(4) and (exec_tick - 4) % 8 == player_slot.
    // Advance to tick 9 (decision tick for player 1).

    // Human validation checks.
    AoaHumanCommand bad_h{};
    bad_h.exec_tick = 0u;
    bad_h.player_slot = 4u; // out of range
    EXPECT(w->submit_human_command(bad_h) != AOA_OK);

    bad_h.player_slot = 0u;
    bad_h.selected_count = 1u;
    bad_h.selected_entity_ids = nullptr;
    EXPECT(w->submit_human_command(bad_h) != AOA_OK);

    // Advance to tick 9 (decision tick for player 1).
    step_n(*w, 9u);
    EXPECT(w->tick() == 9u);

    // Strict stagger: wrong exec_tick (9 + 4 + 1 = 14) must be rejected; valid (9 + 4 = 13) accepted.
    const Entity* tc1 = find_first_building(*w, 1u, 0u);
    const uint16_t src_cx = static_cast<uint16_t>(tc1->tile_x / 4u);
    const uint16_t src_cy = static_cast<uint16_t>(tc1->tile_y / 4u);
    const uint16_t dst_cx = static_cast<uint16_t>(std::min<uint16_t>(31u, src_cx + 2u));

    AoaAiAction act{};
    act.player_slot = 1u;
    act.verb = AOA_VERB_MOVE;
    act.select_mode = AOA_SEL_TYPE_IN_AREA;
    act.entity_class = 0u; // Villager
    act.area_radius_idx = 2u; // 16 fine tiles
    act.src_coarse_xy = static_cast<uint16_t>(src_cy * 64u + src_cx);
    act.dst_coarse_xy = static_cast<uint16_t>(src_cy * 64u + dst_cx);
    act.fine_4x4_idx = 0u;
    act.exec_tick = 14u;
    EXPECT(w->submit_ai_action(act, true) != AOA_OK);

    act.exec_tick = 13u; // tick 9 + K=4
    EXPECT(w->submit_ai_action(act, true) == AOA_OK);

    // Also test submission-time src_entity_slot resolution for SINGLE_ENTITY.
    uint32_t slots[AOA_MAX_ENTITIES]{};
    w->compute_actor_entity_slots(1u, slots);
    uint16_t tc_slot = AOA_MAX_ENTITIES;
    for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (slots[s] == tc1->id) { tc_slot = s; break; }
    }
    EXPECT(tc_slot < AOA_MAX_ENTITIES);

    AoaAiAction train_act{};
    train_act.exec_tick = 13u;
    train_act.player_slot = 1u;
    train_act.verb = AOA_VERB_TRAIN_UNIT_X1;
    train_act.catalog_slot = 0u; // Villager
    train_act.select_mode = AOA_SEL_SINGLE_ENTITY;
    train_act.src_entity_slot = tc_slot;
    EXPECT(w->submit_ai_action(train_act, true) == AOA_OK);

    step_n(*w, 6u); // tick reaches 15 -> both actions at tick 13 executed
    std::vector<uint32_t> vils1 = collect_units(*w, 1u, 0u);
    EXPECT(!vils1.empty());
    bool any_moved = false;
    for (uint32_t id : vils1) {
        const Entity* v = w.get()->find_entity(id);
        if (v && v->order_type == aoa::sim::OrderType::Move) {
            any_moved = true;
            break;
        }
    }
    EXPECT(any_moved);
    EXPECT(!tc1->train_queue.empty());

    // Zero-eligible-builders BUILD_STRUCTURE check:
    // Selecting only a Scout (not Villager 0) for House (slot 1) must reject with zero cost/blueprint.
    std::vector<uint32_t> sc1 = collect_units(*w, 1u, 1u);
    EXPECT(!sc1.empty());
    uint16_t hx = 0u, hy = 0u;
    EXPECT(find_build_spot_near(*w, tc1->tile_x, tc1->tile_y, 2u, 2u, hx, hy));
    const int32_t p1_wood_before = w->player(1u).resources[aoa::sim::RES_WOOD];
    const size_t p1_bldgs_before = [&]() {
        size_t cnt = 0u;
        for (const Entity& e : w->entities()) {
            if (e.alive && e.owner_slot == 1u && e.kind == EntityKind::Building) ++cnt;
        }
        return cnt;
    }();
    EXPECT(submit_human(*w, 1u, AOA_VERB_BUILD_STRUCTURE, 1u, 0u, hx, hy, {sc1[0]}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(w->player(1u).last_action_receipt.was_rejected);
    EXPECT(w->player(1u).resources[aoa::sim::RES_WOOD] == p1_wood_before);
    {
        size_t cnt = 0u;
        for (const Entity& e : w->entities()) {
            if (e.alive && e.owner_slot == 1u && e.kind == EntityKind::Building) ++cnt;
        }
        EXPECT(cnt == p1_bldgs_before);
    }

    // Advance to tick 17 (next decision tick for player 1: (21 - 4) % 8 == 1) and test
    // AOA_VERB_ASSIGN_CONTROL_GROUP with dst_entity_slot == 0 & control_group_idx = 3,
    // plus AOA_SEL_CONTROL_GROUP disambiguation.
    step_n(*w, 1u);
    EXPECT(w->tick() == 17u);
    {
        AoaAiAction cg_act{};
        cg_act.exec_tick = 21u; // 17 + 4
        cg_act.player_slot = 1u;
        cg_act.verb = AOA_VERB_ASSIGN_CONTROL_GROUP;
        cg_act.select_mode = AOA_SEL_TYPE_IN_AREA;
        cg_act.entity_class = 0u; // Villagers
        cg_act.area_radius_idx = 2u;
        cg_act.src_coarse_xy = static_cast<uint16_t>(src_cy * 64u + src_cx);
        cg_act.dst_entity_slot = 0u;   // zero-initialized dst_entity_slot
        cg_act.control_group_idx = 3u; // must assign group 3, NOT clobber group 0!
        EXPECT(w->submit_ai_action(cg_act, true) == AOA_OK);
    }
    step_n(*w, 5u); // tick 22 -> exec_tick 21 executed
    EXPECT(!w->player(1u).control_groups[3].empty());
    EXPECT(w->player(1u).control_groups[0].empty());

    // Advance to tick 25 (29 - 4 = 25, 25 % 8 == 1) and test AOA_SEL_CONTROL_GROUP disambiguation:
    // copy control_group_idx=3 into dst_entity_slot=5 (< 10) AND fallback >= 10 -> group 3.
    step_n(*w, 3u);
    EXPECT(w->tick() == 25u);
    {
        AoaAiAction copy_act{};
        copy_act.exec_tick = 29u;
        copy_act.player_slot = 1u;
        copy_act.verb = AOA_VERB_ASSIGN_CONTROL_GROUP;
        copy_act.select_mode = AOA_SEL_CONTROL_GROUP;
        copy_act.control_group_idx = 3u;
        copy_act.dst_entity_slot = 5u; // destination group 5
        EXPECT(w->submit_ai_action(copy_act, true) == AOA_OK);

        // Also test select_mode == AOA_SEL_CONTROL_GROUP with dst_entity_slot == 0 -> dest group 0
        copy_act.dst_entity_slot = 0u;
        EXPECT(w->submit_ai_action(copy_act, true) == AOA_OK);

        // And dst_entity_slot >= 10 falls back to control_group_idx (group 3 -> group 3)
        copy_act.control_group_idx = 3u;
        copy_act.dst_entity_slot = AOA_MAX_ENTITIES;
        EXPECT(w->submit_ai_action(copy_act, true) == AOA_OK);
    }
    step_n(*w, 5u); // tick 30 -> exec_tick 29 executed
    EXPECT(w->player(1u).control_groups[5] == w->player(1u).control_groups[3]);
    EXPECT(w->player(1u).control_groups[0] == w->player(1u).control_groups[3]);
}

void test_cavalry_charge_spearman_bracing_and_backstab() {
    auto w = World::create(505ULL, kRichDryArabiaJson, 2u, 104u, 104u);
    EXPECT(w != nullptr);

    // Age both players to Feudal (age 1) via TC tech 38.
    const Entity* tc0 = find_first_building(*w, 0u, 0u);
    const Entity* tc1 = find_first_building(*w, 1u, 0u);
    const uint32_t tc0_id = tc0->id, tc1_id = tc1->id;
    const uint16_t tc0_tx = tc0->tile_x, tc0_ty = tc0->tile_y;
    const uint16_t tc1_tx = tc1->tile_x, tc1_ty = tc1->tile_y;
    EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
    EXPECT(submit_human(*w, 1u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc1_id}) == AOA_OK);
    step_n(*w, 1100u);
    EXPECT(w->player(0u).age == 1u && w->player(1u).age == 1u);

    std::vector<uint32_t> vils0 = collect_units(*w, 0u, 0u);
    std::vector<uint32_t> vils1 = collect_units(*w, 1u, 0u);
    uint32_t stable_id = 0u, barracks_id = 0u;
    EXPECT(build_and_wait(*w, 0u, 8u, tc0_tx, tc0_ty, vils0, stable_id));
    EXPECT(build_and_wait(*w, 1u, 6u, tc1_tx, tc1_ty, vils1, barracks_id));

    uint32_t horse1_id = 0u, spear1_id = 0u;
    EXPECT(train_and_wait(*w, 0u, stable_id, 7u, horse1_id));
    EXPECT(train_and_wait(*w, 1u, barracks_id, 2u, spear1_id));

    uint16_t ox = 0u, oy = 0u;
    EXPECT(find_open_patch(*w, 52u, 52u, 14u, 8u, ox, oy));

    // Position Spearman from east so facing_brad points WEST toward Horseman.
    move_units_wait(*w, 0u, {horse1_id}, static_cast<uint16_t>(ox + 1u), static_cast<uint16_t>(oy + 4u));
    move_units_wait(*w, 1u, {spear1_id}, static_cast<uint16_t>(ox + 10u), static_cast<uint16_t>(oy + 4u));
    move_units_wait(*w, 1u, {spear1_id}, static_cast<uint16_t>(ox + 6u), static_cast<uint16_t>(oy + 4u));
    EXPECT(submit_human(*w, 1u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, {spear1_id}) == AOA_OK);
    step_n(*w, 3u);

    const Entity* sp1 = w->find_entity(spear1_id);
    const Entity* h1 = w->find_entity(horse1_id);
    EXPECT(sp1 && h1 && sp1->brace_active);
    const int32_t sp1_hp_before = sp1->hp;

    // Charge from 5 tiles west into braced Spearman's front hemisphere.
    EXPECT(submit_human(*w, 0u, AOA_VERB_ATTACK_TARGET, 0u, spear1_id, 0u, 0u, {horse1_id}) == AOA_OK);
    bool saw_charging = false;
    bool saw_stunned = false;
    for (uint32_t t = 0u; t < 120u; ++t) {
        step_n(*w, 1u);
        h1 = w->find_entity(horse1_id);
        sp1 = w->find_entity(spear1_id);
        if (h1->charge_state == ChargeState::Charging) saw_charging = true;
        if (h1->charge_state == ChargeState::Stunned && h1->stun_ticks > 0u) {
            saw_stunned = true;
            break;
        }
    }
    h1 = w->find_entity(horse1_id);
    sp1 = w->find_entity(spear1_id);
    EXPECT(saw_charging);
    EXPECT(saw_stunned);
    EXPECT(h1->stun_ticks == aoa::sim::kBraceStunTicks); // exact 40 ticks (2.5s @ 16 Hz)
    EXPECT(h1->hp < h1->max_hp); // Took anti-cavalry counter-hit!
    EXPECT(sp1->hp == sp1_hp_before); // Charge bonus negated!

    // Verify exact 40-tick stun duration and expiration back to None (then Ready after 160-tick charge CD).
    step_n(*w, aoa::sim::kBraceStunTicks - 1u); // 39 ticks elapsed -> 1 stun tick remaining
    h1 = w->find_entity(horse1_id);
    EXPECT(h1 && h1->charge_state == ChargeState::Stunned && h1->stun_ticks == 1u);
    step_n(*w, 1u); // 40th tick -> stun expires to None while charge_cd_ticks > 0
    h1 = w->find_entity(horse1_id);
    EXPECT(h1 && h1->stun_ticks == 0u && h1->charge_state == ChargeState::None);
    // Pull horse1 far away (tc0) and hold spear1 so neither dies or re-aggros during remaining 120-tick charge cooldown.
    EXPECT(submit_human(*w, 0u, AOA_VERB_MOVE, 0u, 0u, tc0_tx, tc0_ty, {horse1_id}) == AOA_OK);
    EXPECT(submit_human(*w, 1u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, {spear1_id}) == AOA_OK);
    step_n(*w, aoa::sim::kChargeCooldownTicks - aoa::sim::kBraceStunTicks + 2u);
    h1 = w->find_entity(horse1_id);
    EXPECT(h1 && h1->alive && h1->charge_cd_ticks == 0u && h1->charge_state == ChargeState::Ready);

    // Backstab exemption: train fresh Horseman & Spearman; Spearman faces EAST attacking a dummy
    // enemy unit/wall to its east so its facing is locked EAST while Horseman charges from WEST!
    uint32_t horse2_id = 0u, spear2_id = 0u;
    EXPECT(train_and_wait(*w, 0u, stable_id, 7u, horse2_id));
    EXPECT(train_and_wait(*w, 1u, barracks_id, 2u, spear2_id));
    if (horse2_id == 0u || spear2_id == 0u) return;

    // Place a friendly palisade segment for Player 0 at (ox+8, oy+2) as a stationary east-facing target for spear2.
    uint32_t decoy_wall = 0u;
    EXPECT(build_at_and_wait(*w, 0u, 24u, static_cast<uint16_t>(ox + 8u), static_cast<uint16_t>(oy + 2u), {vils0[0]}, decoy_wall));
    move_units_wait(*w, 0u, {horse2_id}, static_cast<uint16_t>(ox + 1u), static_cast<uint16_t>(oy + 2u));
    move_units_wait(*w, 1u, {spear2_id}, static_cast<uint16_t>(ox + 7u), static_cast<uint16_t>(oy + 2u));
    EXPECT(submit_human(*w, 1u, AOA_VERB_ATTACK_TARGET, 0u, decoy_wall, 0u, 0u, {spear2_id}) == AOA_OK);
    step_n(*w, 8u); // spear2 is stationary and locked facing EAST (~0 brads)

    const Entity* sp2 = w->find_entity(spear2_id);
    const int32_t sp2_hp_before = sp2->hp;
    EXPECT(submit_human(*w, 0u, AOA_VERB_ATTACK_TARGET, 0u, spear2_id, 0u, 0u, {horse2_id}) == AOA_OK);

    bool backstab_stunned = false;
    bool backstab_hit = false;
    for (uint32_t t = 0u; t < 120u; ++t) {
        step_n(*w, 1u);
        const Entity* h2 = w->find_entity(horse2_id);
        sp2 = w->find_entity(spear2_id);
        if (h2->charge_state == ChargeState::Stunned) backstab_stunned = true;
        if (sp2->hp < sp2_hp_before) {
            backstab_hit = true;
            // Full charge hit: 9 base + 6 charge bonus = 15 dmg.
            EXPECT(sp2_hp_before - sp2->hp >= 15);
            break;
        }
    }
    EXPECT(!backstab_stunned);
    EXPECT(backstab_hit);

    // Rear backstab against a braced Hold Spearman must succeed WITHOUT needing any decoy target.
    uint32_t house0 = 0u, house1 = 0u;
    EXPECT(build_and_wait(*w, 0u, 1u, tc0_tx, tc0_ty, {vils0[0]}, house0));
    EXPECT(build_and_wait(*w, 1u, 1u, tc1_tx, tc1_ty, {vils1[0]}, house1));
    uint32_t horse3_id = 0u, spear3_id = 0u;
    EXPECT(train_and_wait(*w, 0u, stable_id, 7u, horse3_id));
    EXPECT(train_and_wait(*w, 1u, barracks_id, 2u, spear3_id));
    if (horse3_id == 0u || spear3_id == 0u) return;

    move_units_wait(*w, 0u, {horse3_id}, static_cast<uint16_t>(ox + 1u), static_cast<uint16_t>(oy + 6u), 1200u);
    move_units_wait(*w, 1u, {spear3_id}, static_cast<uint16_t>(ox + 3u), static_cast<uint16_t>(oy + 6u), 1200u);
    move_units_wait(*w, 1u, {spear3_id}, static_cast<uint16_t>(ox + 7u), static_cast<uint16_t>(oy + 6u), 1200u);
    EXPECT(submit_human(*w, 1u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, {spear3_id}) == AOA_OK);
    step_n(*w, 3u);
    const Entity* sp3 = w->find_entity(spear3_id);
    EXPECT(sp3 && sp3->brace_active);
    EXPECT(aoa::sim::detail::abs_brad_diff(sp3->facing_brad, 0u) < 4096u); // Facing EAST
    const int32_t sp3_hp_before = sp3->hp;

    EXPECT(submit_human(*w, 0u, AOA_VERB_ATTACK_TARGET, 0u, spear3_id, 0u, 0u, {horse3_id}) == AOA_OK);
    bool hold_backstab_stunned = false;
    bool hold_backstab_hit = false;
    for (uint32_t t = 0u; t < 120u; ++t) {
        step_n(*w, 1u);
        const Entity* h3 = w->find_entity(horse3_id);
        sp3 = w->find_entity(spear3_id);
        if (h3->charge_state == ChargeState::Stunned) hold_backstab_stunned = true;
        if (sp3->hp < sp3_hp_before) {
            hold_backstab_hit = true;
            EXPECT(sp3_hp_before - sp3->hp >= 15);
            break;
        }
    }
    EXPECT(!hold_backstab_stunned);
    EXPECT(hold_backstab_hit);
}

void test_formations_splash_torch_and_field_siege() {
    auto w = World::create(606ULL, kRichDryArabiaJson, 2u, 104u, 104u);
    EXPECT(w != nullptr);
    const Entity* tc0 = find_first_building(*w, 0u, 0u);
    const Entity* tc1 = find_first_building(*w, 1u, 0u);
    const uint32_t tc0_id = tc0->id, tc1_id = tc1->id;
    const uint16_t tc0_tx = tc0->tile_x, tc0_ty = tc0->tile_y;
    const uint16_t tc1_tx = tc1->tile_x, tc1_ty = tc1->tile_y;
    std::vector<uint32_t> vils0 = collect_units(*w, 0u, 0u);
    std::vector<uint32_t> vils1 = collect_units(*w, 1u, 0u);

    // Advance Player 0 to Castle Age (age 2) via Feudal (38) then Castle (40).
    EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
    EXPECT(submit_human(*w, 1u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc1_id}) == AOA_OK);
    step_n(*w, 1100u);
    EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 40u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
    step_n(*w, 1600u);
    EXPECT(w->player(0u).age == 2u);

    // Build Houses for pop headroom, Blacksmith (10), Barracks (6), Siege Workshop (9), Archery Range (7).
    for (int i = 0; i < 3; ++i) {
        uint32_t h0 = 0u, h1 = 0u;
        EXPECT(build_and_wait(*w, 0u, 1u, tc0_tx, tc0_ty, {vils0[0]}, h0));
        EXPECT(build_and_wait(*w, 1u, 1u, tc1_tx, tc1_ty, {vils1[0]}, h1));
    }
    uint32_t bs0 = 0u, bar0 = 0u, sw0 = 0u, ar1 = 0u;
    EXPECT(build_and_wait(*w, 0u, 10u, tc0_tx, tc0_ty, vils0, bs0));
    EXPECT(build_and_wait(*w, 0u, 6u, tc0_tx, tc0_ty, vils0, bar0));
    EXPECT(build_and_wait(*w, 0u, 9u, tc0_tx, tc0_ty, vils0, sw0));
    EXPECT(build_and_wait(*w, 1u, 7u, tc1_tx, tc1_ty, vils1, ar1));

    // Train 4 Archers for Player 1 and test all 4 Formations.
    std::vector<uint32_t> arch1;
    for (int i = 0; i < 4; ++i) {
        uint32_t aid = 0u;
        EXPECT(train_and_wait(*w, 1u, ar1, 4u, aid));
        arch1.push_back(aid);
    }
    static constexpr AoaFormation kForms[4] = {
        AOA_FORM_LINE, AOA_FORM_SPREAD, AOA_FORM_BOX, AOA_FORM_WEDGE
    };
    int32_t line_span = 0, spread_span = 0;
    for (AoaFormation f : kForms) {
        EXPECT(submit_human(*w, 1u, AOA_VERB_SET_FORMATION, 0u, 0u, 52u, 52u,
                            arch1, static_cast<uint8_t>(f)) == AOA_OK);
        step_n(*w, 1u);
        int32_t min_off = INT32_MAX, max_off = INT32_MIN;
        for (uint32_t aid : arch1) {
            const Entity* a = w->find_entity(aid);
            EXPECT(a->formation == f);
            const int32_t mag = a->form_offset_x.abs().raw() + a->form_offset_y.abs().raw();
            if (mag < min_off) min_off = mag;
            if (mag > max_off) max_off = mag;
        }
        if (f == AOA_FORM_LINE) line_span = max_off;
        if (f == AOA_FORM_SPREAD) spread_span = max_off;
    }
    EXPECT(spread_span > line_span);

    // Train Mangonel (12) -> test PACK_OR_UNPACK_SIEGE & splash damage vs LINE Archers.
    uint32_t mango_id = 0u;
    EXPECT(train_and_wait(*w, 0u, sw0, 12u, mango_id));
    EXPECT(w->find_entity(mango_id)->siege_pack_state == SiegePackState::Packed);

    EXPECT(submit_human(*w, 0u, AOA_VERB_PACK_OR_UNPACK_SIEGE, 0u, 0u, 0u, 0u, {mango_id}) == AOA_OK);
    step_n(*w, 40u);
    EXPECT(w->find_entity(mango_id)->siege_pack_state == SiegePackState::Unpacked);

    // Issuing MOVE while Unpacked automatically packs before moving.
    uint16_t ox = 0u, oy = 0u;
    EXPECT(find_open_patch(*w, 52u, 52u, 16u, 10u, ox, oy));
    EXPECT(submit_human(*w, 0u, AOA_VERB_MOVE, 0u, 0u, static_cast<uint16_t>(ox + 1u),
                        static_cast<uint16_t>(oy + 5u), {mango_id}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(w->find_entity(mango_id)->siege_pack_state == SiegePackState::Packing);
    move_units_wait(*w, 0u, {mango_id}, static_cast<uint16_t>(ox + 1u), static_cast<uint16_t>(oy + 5u));

    // Line up Archers in tight LINE 6 tiles away and fire Mangonel splash.
    EXPECT(submit_human(*w, 1u, AOA_VERB_SET_FORMATION, 0u, 0u, 0u, 0u,
                        arch1, static_cast<uint8_t>(AOA_FORM_LINE)) == AOA_OK);
    move_units_wait(*w, 1u, arch1, static_cast<uint16_t>(ox + 7u), static_cast<uint16_t>(oy + 5u));
    EXPECT(submit_human(*w, 0u, AOA_VERB_ATTACK_TARGET, 0u, arch1[0], 0u, 0u, {mango_id}) == AOA_OK);
    uint32_t damaged_count = 0u;
    for (uint32_t t = 0u; t < 160u; ++t) {
        step_n(*w, 1u);
        damaged_count = 0u;
        for (uint32_t aid : arch1) {
            const Entity* a = w->find_entity(aid);
            if (!a || !a->alive || a->hp < a->max_hp) ++damaged_count;
        }
        if (damaged_count >= 2u) break;
    }
    EXPECT(damaged_count >= 2u); // Mangonel splash hit multiple units!

    // Infantry field-building Ram/Siege Tower + siege_engineering prerequisite + Torch attack.
    uint32_t spear_id = 0u;
    EXPECT(train_and_wait(*w, 0u, bar0, 2u, spear_id));

    // Before siege_engineering (tech 12), field_battering_ram (30) must be rejected.
    uint16_t fx = 0u, fy = 0u;
    EXPECT(find_build_spot_near(*w, tc0_tx, tc0_ty, 1u, 1u, fx, fy));
    EXPECT(submit_human(*w, 0u, AOA_VERB_BUILD_STRUCTURE, 30u, 0u, fx, fy, {spear_id}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(w->player(0u).last_action_receipt.was_rejected);

    // Research siege_engineering (tech 12, 480 ticks) at Blacksmith.
    EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 12u, 0u, 0u, 0u, {bs0}) == AOA_OK);
    step_n(*w, 520u);
    EXPECT((w->player(0u).tech_unlocked_mask & (1ULL << 12u)) != 0ULL);

    // Field-build Battering Ram (30) -> spawns unit.battering_ram (slot 10).
    const size_t rams_before = collect_units(*w, 0u, 10u).size();
    uint32_t ram_bldg_id = 0u;
    EXPECT(build_and_wait(*w, 0u, 30u, tc0_tx, tc0_ty, {spear_id}, ram_bldg_id));
    step_n(*w, 2u);
    EXPECT(collect_units(*w, 0u, 10u).size() == rams_before + 1u);

    // Torch attack vs enemy House (fire_armor=0) vs Stone Wall (fire_armor>0).
    // Build enemy Stone Wall segment (slot 26, fire_armor > 0) near (ox+12, oy+5) away from tc1 arrows.
    uint32_t enemy_wall_id = 0u;
    EXPECT(build_and_wait(*w, 1u, 26u, static_cast<uint16_t>(ox + 12u), static_cast<uint16_t>(oy + 5u),
                          {vils1[0]}, enemy_wall_id));
    const Entity* enemy_wall = w->find_entity(enemy_wall_id);
    EXPECT(enemy_wall != nullptr && enemy_wall->fire_armor > 0);
    const int32_t wall_hp_before = enemy_wall->hp;
    EXPECT(submit_human(*w, 0u, AOA_VERB_ATTACK_TARGET, 0u, enemy_wall_id, 0u, 0u, {spear_id}) == AOA_OK);
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        const Entity* ew = w->find_entity(enemy_wall_id);
        if (!ew || ew->hp < wall_hp_before) break;
    }
    const int32_t wall_torch_dmg = wall_hp_before - w->find_entity(enemy_wall_id)->hp;

    const Entity* enemy_house = find_first_building(*w, 1u, 1u);
    EXPECT(enemy_house != nullptr);
    const uint32_t enemy_house_id = enemy_house->id;
    const int32_t house_hp_before = enemy_house->hp;
    EXPECT(enemy_house->fire_armor == 0);
    EXPECT(submit_human(*w, 0u, AOA_VERB_ATTACK_TARGET, 0u, enemy_house_id, 0u, 0u, {spear_id}) == AOA_OK);
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        const Entity* eh = w->find_entity(enemy_house_id);
        const Entity* sp_cur = w->find_entity(spear_id);
        if (!eh || eh->hp < house_hp_before || !sp_cur || !sp_cur->alive) break;
    }
    const int32_t house_torch_dmg = house_hp_before - w->find_entity(enemy_house_id)->hp;
    EXPECT(house_torch_dmg > 0);
    EXPECT(wall_torch_dmg > 0 && wall_torch_dmg < house_torch_dmg);

    // Zero-eligible-builders checks for AOA_VERB_BUILD_STRUCTURE:
    // (a) Invalid builder selection (Villager for field_battering_ram slot 30) -> rejected, 0 cost, no blueprint.
    uint16_t zbx = 0u, zby = 0u;
    EXPECT(find_build_spot_near(*w, tc0_tx, tc0_ty, 1u, 1u, zbx, zby));
    const int32_t wood_before_bad = w->player(0u).resources[aoa::sim::RES_WOOD];
    const size_t ram_bldgs_before = [&]() {
        size_t cnt = 0u;
        for (const Entity& e : w->entities()) {
            if (e.alive && e.owner_slot == 0u && e.kind == EntityKind::Building && e.def_idx == 30u) ++cnt;
        }
        return cnt;
    }();
    EXPECT(submit_human(*w, 0u, AOA_VERB_BUILD_STRUCTURE, 30u, 0u, zbx, zby, {vils0[0]}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(w->player(0u).last_action_receipt.was_rejected);
    EXPECT(w->player(0u).resources[aoa::sim::RES_WOOD] == wood_before_bad);
    {
        size_t cnt = 0u;
        for (const Entity& e : w->entities()) {
            if (e.alive && e.owner_slot == 0u && e.kind == EntityKind::Building && e.def_idx == 30u) ++cnt;
        }
        EXPECT(cnt == ram_bldgs_before);
    }

    // (b) OrderType::Build auto-chaining builder eligibility:
    //     1) Villager completing a House (slot 1) must NOT auto-chain onto adjacent unfinished field_battering_ram (slot 30).
    //     2) Infantry (ATTR_FIELD_BUILD_SIEGE) completing a field_battering_ram (slot 30) must NOT auto-chain onto adjacent unfinished House (slot 1).
    uint32_t spear_tmp = spear_id;
    if (!w->find_entity(spear_tmp) || !w->find_entity(spear_tmp)->alive) {
        EXPECT(train_and_wait(*w, 0u, bar0, 2u, spear_tmp));
    }
    uint16_t acx1 = 0u, acy1 = 0u;
    EXPECT(find_open_patch(*w, tc0_tx, tc0_ty, 4u, 3u, acx1, acy1));
    // Place unfinished field_battering_ram (30) at (acx1+2, acy1), then immediately stop spear_tmp.
    EXPECT(submit_human(*w, 0u, AOA_VERB_BUILD_STRUCTURE, 30u, 0u,
                        static_cast<uint16_t>(acx1 + 2u), acy1, {spear_tmp}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(!w->player(0u).last_action_receipt.was_rejected);
    uint32_t unfinished_ram_id = 0u;
    for (const Entity& e : w->entities()) {
        if (e.alive && e.owner_slot == 0u && e.kind == EntityKind::Building &&
            e.def_idx == 30u && !e.is_built && e.tile_x == acx1 + 2u && e.tile_y == acy1) {
            unfinished_ram_id = e.id;
            break;
        }
    }
    EXPECT(unfinished_ram_id != 0u);
    EXPECT(submit_human(*w, 0u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, {spear_tmp}) == AOA_OK);

    // Villager builds adjacent House (slot 1, 2x2) at (acx1, acy1) -> must NOT auto-chain onto unfinished_ram_id.
    uint32_t chain_house_id = 0u;
    EXPECT(build_at_and_wait(*w, 0u, 1u, acx1, acy1, {vils0[0]}, chain_house_id));
    step_n(*w, 5u);
    const Entity* vil0_after = w->find_entity(vils0[0]);
    const Entity* uram_after = w->find_entity(unfinished_ram_id);
    EXPECT(vil0_after && vil0_after->order_type == aoa::sim::OrderType::None);
    EXPECT(uram_after && uram_after->alive && !uram_after->is_built && uram_after->build_progress_ticks == 0u);

    // Find a second disjoint 4x3 open patch >= 8 tiles from (acx1, acy1) for the reverse direction.
    uint16_t acx2 = 0u, acy2 = 0u;
    bool found_ac2 = false;
    for (uint16_t y = 6u; y + 7u < w->map_h() && !found_ac2; ++y) {
        for (uint16_t x = 6u; x + 8u < w->map_w() && !found_ac2; ++x) {
            const int32_t dx = static_cast<int32_t>(x) - static_cast<int32_t>(acx1);
            const int32_t dy = static_cast<int32_t>(y) - static_cast<int32_t>(acy1);
            if (dx * dx + dy * dy < 64) continue;
            if (is_footprint_clear(*w, x, y, 4u, 3u)) {
                acx2 = x; acy2 = y; found_ac2 = true;
            }
        }
    }
    EXPECT(found_ac2);
    // Place unfinished House (slot 1) at (acx2, acy2), then immediately stop vils0[0].
    EXPECT(submit_human(*w, 0u, AOA_VERB_BUILD_STRUCTURE, 1u, 0u, acx2, acy2, {vils0[0]}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(!w->player(0u).last_action_receipt.was_rejected);
    uint32_t unfinished_house_id = 0u;
    for (const Entity& e : w->entities()) {
        if (e.alive && e.owner_slot == 0u && e.kind == EntityKind::Building &&
            e.def_idx == 1u && !e.is_built && e.tile_x == acx2 && e.tile_y == acy2) {
            unfinished_house_id = e.id;
            break;
        }
    }
    EXPECT(unfinished_house_id != 0u);
    EXPECT(submit_human(*w, 0u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, {vils0[0]}) == AOA_OK);

    // Infantry (spear_tmp) builds adjacent field_battering_ram (30) at (acx2+2, acy2) -> must NOT auto-chain onto unfinished House.
    uint32_t chain_ram_bldg_id = 0u;
    EXPECT(build_at_and_wait(*w, 0u, 30u, static_cast<uint16_t>(acx2 + 2u), acy2, {spear_tmp}, chain_ram_bldg_id));
    step_n(*w, 5u);
    const Entity* sp_after = w->find_entity(spear_tmp);
    const Entity* uhouse_after = w->find_entity(unfinished_house_id);
    EXPECT(sp_after && sp_after->order_type == aoa::sim::OrderType::None);
    EXPECT(uhouse_after && uhouse_after->alive && !uhouse_after->is_built && uhouse_after->build_progress_ticks == 0u);

    // (c) Empty selection when only field-siege builder (spear_tmp) is garrisoned -> rejected, 0 cost, no blueprint.
    std::vector<uint32_t> rams0 = collect_units(*w, 0u, 10u);
    EXPECT(!rams0.empty());
    EXPECT(submit_human(*w, 0u, AOA_VERB_GARRISON_OR_BOARD, 0u, rams0[0], 0u, 0u, {spear_tmp}) == AOA_OK);
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        const Entity* sp_cur = w->find_entity(spear_tmp);
        if (!sp_cur || sp_cur->garrisoned_in_id != 0u) break;
    }
    EXPECT(w->find_entity(spear_tmp) && w->find_entity(spear_tmp)->garrisoned_in_id == rams0[0]);
    const int32_t wood_before_empty = w->player(0u).resources[aoa::sim::RES_WOOD];
    const size_t ram_bldgs_before_empty = [&]() {
        size_t cnt = 0u;
        for (const Entity& e : w->entities()) {
            if (e.alive && e.owner_slot == 0u && e.kind == EntityKind::Building && e.def_idx == 30u) ++cnt;
        }
        return cnt;
    }();
    EXPECT(submit_human(*w, 0u, AOA_VERB_BUILD_STRUCTURE, 30u, 0u, zbx, zby, {}) == AOA_OK);
    step_n(*w, 1u);
    EXPECT(w->player(0u).last_action_receipt.was_rejected);
    EXPECT(w->player(0u).resources[aoa::sim::RES_WOOD] == wood_before_empty);
    {
        size_t cnt = 0u;
        for (const Entity& e : w->entities()) {
            if (e.alive && e.owner_slot == 0u && e.kind == EntityKind::Building && e.def_idx == 30u) ++cnt;
        }
        EXPECT(cnt == ram_bldgs_before_empty);
    }
}

} // namespace

int main() {
    test_world_create_and_determinism();
    test_villager_gathering_dropoffs_and_farms();
    test_pop_cap_200_and_market_exchange();
    test_age_up_dual_landmarks_and_mutual_exclusion();
    test_command_queue_stagger_and_ai_selection();
    test_cavalry_charge_spearman_bracing_and_backstab();
    test_formations_splash_torch_and_field_siege();
    return (g_failures == 0) ? 0 : 1;
}
