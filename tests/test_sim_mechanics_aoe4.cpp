#include "capi/aoa_capi_v1.h"
#include "math/fixed32.hpp"
#include "sim/los.hpp"
#include "sim/map_gen.hpp"
#include "sim/ruleset.hpp"
#include "sim/sim_types.hpp"
#include "sim/world.hpp"

#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

using aoa::math::Fixed32;
using aoa::sim::Entity;
using aoa::sim::EntityKind;
using aoa::sim::Tile;
using aoa::sim::TileResourceType;
using aoa::sim::TileTerrain;
using aoa::sim::VictoryReason;
using aoa::sim::VisionSource;
using aoa::sim::World;

int g_failures = 0;

void check_impl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, line, expr);
        ++g_failures;
    }
}

#define EXPECT(cond) check_impl(static_cast<bool>(cond), #cond, __LINE__)

const char* kFastVictoryJson =
    R"({"map":"dry_arabia","ruleset":{"start_food":30000,"start_wood":30000,"start_gold":30000,"start_stone":30000,"sacred_victory_ticks":80,"wonder_victory_ticks":80}})";

AoaStatus submit_human(World& w,
                       uint8_t player,
                       AoaVerb verb,
                       uint8_t catalog_slot,
                       uint32_t target_id,
                       uint16_t tx,
                       uint16_t ty,
                       const std::vector<uint32_t>& sel = {}) {
    AoaHumanCommand cmd{};
    cmd.exec_tick = w.tick();
    cmd.player_slot = player;
    cmd.verb = static_cast<uint8_t>(verb);
    cmd.catalog_slot = catalog_slot;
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

std::vector<uint32_t> collect_by_kind(const World& w, EntityKind kind) {
    std::vector<uint32_t> ids;
    for (const Entity& e : w.entities()) {
        if (e.alive && e.kind == kind) ids.push_back(e.id);
    }
    return ids;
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
    for (int pass = 0; pass < 2; ++pass) {
        const uint8_t pad = (pass == 0) ? 1u : 0u;
        uint64_t best_d2 = UINT64_MAX;
        bool found = false;
        const int32_t min_x = (cx > 26u) ? static_cast<int32_t>(cx) - 26 : 2;
        const int32_t max_x = std::min<int32_t>(w.map_w() - fw - 2, static_cast<int32_t>(cx) + 26);
        const int32_t min_y = (cy > 26u) ? static_cast<int32_t>(cy) - 26 : 2;
        const int32_t max_y = std::min<int32_t>(w.map_h() - fh - 2, static_cast<int32_t>(cy) + 26);
        for (int32_t y = min_y; y <= max_y; ++y) {
            for (int32_t x = min_x; x <= max_x; ++x) {
                if (x < pad || y < pad) continue;
                if (is_footprint_clear(w,
                                       static_cast<uint16_t>(x - pad),
                                       static_cast<uint16_t>(y - pad),
                                       static_cast<uint8_t>(fw + 2u * pad),
                                       static_cast<uint8_t>(fh + 2u * pad))) {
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
        if (found) return true;
    }
    return false;
}

bool build_and_wait(World& w, uint8_t player, uint8_t build_slot,
                    uint16_t near_x, uint16_t near_y,
                    const std::vector<uint32_t>& builders,
                    uint32_t& out_id) {
    const auto* bdef = w.ruleset().find_building(build_slot);
    if (!bdef) return false;
    const uint8_t spawn_slot = bdef->spawns_unit_slot;
    std::vector<uint32_t> prev_units =
        (spawn_slot != 255u) ? collect_units(w, player, spawn_slot) : std::vector<uint32_t>{};
    const uint32_t prev_u_max = prev_units.empty() ? 0u : prev_units.back();
    uint16_t bx = 0u, by = 0u;
    if (!find_build_spot_near(w, near_x, near_y, bdef->footprint_w, bdef->footprint_h, bx, by)) {
        return false;
    }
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
    for (uint32_t t = 0u; t < 3600u; ++t) {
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

void move_units_wait(World& w, uint8_t player, const std::vector<uint32_t>& ids,
                     uint16_t tx, uint16_t ty, uint32_t max_ticks = 800u) {
    EXPECT(submit_human(w, player, AOA_VERB_MOVE, 0u, 0u, tx, ty, ids) == AOA_OK);
    for (uint32_t t = 0u; t < max_ticks; ++t) {
        step_n(w, 1u);
        bool all_close = true;
        for (uint32_t id : ids) {
            const Entity* e = w.find_entity(id);
            if (!e || !e->alive) continue;
            const Fixed32 gx = Fixed32::from_int(tx) + Fixed32::half();
            const Fixed32 gy = Fixed32::from_int(ty) + Fixed32::half();
            if (aoa::sim::detail::dist_fx(e->x, e->y, gx, gy) > Fixed32::half()) {
                all_close = false;
                break;
            }
        }
        if (all_close) break;
    }
}

void test_los_shadowcasting_cliffs_and_stealth_forests() {
    // Direct 8-octant shadowcasting unit check: elevation cliff & stealth forest rules.
    const uint16_t W = 32u, H = 32u;
    std::vector<Tile> tiles(static_cast<size_t>(W) * H);

    // Cliff wall at x=15, y=12..20 with elevation=2.
    for (uint16_t y = 12u; y <= 20u; ++y) {
        tiles[static_cast<size_t>(y) * W + 15u].terrain = TileTerrain::Cliff;
        tiles[static_cast<size_t>(y) * W + 15u].elevation = 2u;
    }
    // Stealth Forest cluster at x=6..9, y=15..17.
    for (uint16_t y = 15u; y <= 17u; ++y) {
        for (uint16_t x = 6u; x <= 9u; ++x) {
            tiles[static_cast<size_t>(y) * W + x].stealth_forest = true;
        }
    }

    // Viewer at (12, 16), elevation 0, radius 8 (normal unit): occluded behind cliff (x=18,y=16)
    // and cannot see deep into stealth forest beyond radius 2.
    std::vector<uint8_t> vis;
    VisionSource normal_src{12u, 16u, 8u, 0u, false, false};
    aoa::sim::compute_team_los(W, H, tiles, {normal_src}, vis);
    EXPECT(vis[16u * W + 13u] == 1u); // open tile visible
    EXPECT(vis[16u * W + 18u] == 0u); // occluded behind elevation-2 cliff!
    EXPECT(vis[16u * W + 7u] == 0u);  // distance 5 into stealth forest -> hidden from normal viewer

    // Close-range reveal: distance 2 -> visible; Scout (is_scout_or_tower=true) reveals at distance 3.
    VisionSource close_normal{11u, 16u, 8u, 0u, false, false};
    aoa::sim::compute_team_los(W, H, tiles, {close_normal}, vis);
    EXPECT(vis[16u * W + 9u] == 1u);  // dist 2 stealth edge revealed
    EXPECT(vis[16u * W + 8u] == 0u);  // dist 3 still hidden for non-Scout

    VisionSource close_scout{11u, 16u, 9u, 0u, true, false};
    aoa::sim::compute_team_los(W, H, tiles, {close_scout}, vis);
    EXPECT(vis[16u * W + 8u] == 1u);  // dist 3 revealed by Scout!

    // Viewer INSIDE Stealth Forest sees through it.
    VisionSource inside_src{8u, 16u, 6u, 0u, false, true};
    aoa::sim::compute_team_los(W, H, tiles, {inside_src}, vis);
    EXPECT(vis[16u * W + 6u] == 1u);

    // Attack-reveal helper ignores Stealth Forest occlusion (still blocked by higher cliffs).
    EXPECT(aoa::sim::is_tile_in_unstealth_los(W, H, tiles, {normal_src}, 7u, 16u));
    EXPECT(!aoa::sim::is_tile_in_unstealth_los(W, H, tiles, {normal_src}, 18u, 16u));

    // Integration check in World: unit entering a Stealth Forest gets in_stealth == true
    // and attacking sets stealth_revealed_until_tick == current_tick + 32.
    auto w = World::create(701ULL, kFastVictoryJson, 2u, 104u, 104u);
    EXPECT(w != nullptr);
    const Entity* tc0 = find_first_building(*w, 0u, 0u);
    const uint32_t tc0_id = tc0->id;
    const uint16_t tc0_tx = tc0->tile_x, tc0_ty = tc0->tile_y;
    uint16_t sx = 0u, sy = 0u;
    bool found_sf = false;
    uint64_t best_sf_d2 = UINT64_MAX;
    for (uint16_t y = 8u; y + 8u < w->map_h(); ++y) {
        for (uint16_t x = 8u; x + 8u < w->map_w(); ++x) {
            if (w->tile(x, y).stealth_forest &&
                w->tile(static_cast<uint16_t>(x - 1u), y).stealth_forest &&
                w->tile(static_cast<uint16_t>(x + 1u), y).stealth_forest &&
                w->tile(x, static_cast<uint16_t>(y - 1u)).stealth_forest &&
                w->tile(x, static_cast<uint16_t>(y + 1u)).stealth_forest &&
                w->tile(x, y).terrain == TileTerrain::Land &&
                w->tile(x, y).resource_type == TileResourceType::None &&
                w->tile(x, y).occupant_building_id == 0u) {
                const int64_t dx = static_cast<int64_t>(x) - tc0_tx;
                const int64_t dy = static_cast<int64_t>(y) - tc0_ty;
                const uint64_t d2 = static_cast<uint64_t>(dx * dx + dy * dy);
                if (d2 < best_sf_d2) {
                    best_sf_d2 = d2; sx = x; sy = y; found_sf = true;
                }
            }
        }
    }
    if (!found_sf) {
        for (uint16_t y = 8u; y + 8u < w->map_h(); ++y) {
            for (uint16_t x = 8u; x + 8u < w->map_w(); ++x) {
                if (w->tile(x, y).stealth_forest && w->tile(x, y).terrain == TileTerrain::Land &&
                    w->tile(x, y).resource_type == TileResourceType::None &&
                    w->tile(x, y).occupant_building_id == 0u) {
                    sx = x; sy = y; found_sf = true; break;
                }
            }
            if (found_sf) break;
        }
    }
    EXPECT(found_sf);
    EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
    step_n(*w, 1100u);
    std::vector<uint32_t> vils0 = collect_units(*w, 0u, 0u);
    uint32_t ar0 = 0u, archer_id = 0u;
    EXPECT(build_and_wait(*w, 0u, 7u, tc0_tx, tc0_ty, vils0, ar0));
    EXPECT(train_and_wait(*w, 0u, ar0, 4u, archer_id));
    EXPECT(submit_human(*w, 0u, AOA_VERB_MOVE, 0u, 0u, sx, sy, {archer_id}) == AOA_OK);
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        const Entity* cur = w->find_entity(archer_id);
        if (cur && cur->in_stealth) break;
    }
    const Entity* ar = w->find_entity(archer_id);
    EXPECT(ar && ar->in_stealth);

    // Move enemy scout toward stealth grove & shoot it to verify 32-tick attack-reveal.
    std::vector<uint32_t> sc1 = collect_units(*w, 1u, 1u);
    EXPECT(!sc1.empty());
    EXPECT(submit_human(*w, 1u, AOA_VERB_MOVE, 0u, 0u, sx, sy, {sc1[0]}) == AOA_OK);
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        const Entity* s1 = w->find_entity(sc1[0]);
        ar = w->find_entity(archer_id);
        if (s1 && ar && aoa::sim::detail::dist_fx(s1->x, s1->y, ar->x, ar->y) <= Fixed32::from_int(4)) {
            EXPECT(submit_human(*w, 1u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, {sc1[0]}) == AOA_OK);
            break;
        }
    }
    EXPECT(submit_human(*w, 0u, AOA_VERB_ATTACK_TARGET, 0u, sc1[0], 0u, 0u, {archer_id}) == AOA_OK);
    bool revealed_on_attack = false;
    for (uint32_t t = 0u; t < 120u; ++t) {
        step_n(*w, 1u);
        ar = w->find_entity(archer_id);
        if (ar->stealth_revealed_until_tick > w->tick()) {
            EXPECT(ar->stealth_revealed_until_tick <= w->tick() + 32u);
            revealed_on_attack = true;
            break;
        }
    }
    EXPECT(revealed_on_attack);
}

void test_monk_relics_wololo_heal_and_pro_scouts() {
    auto w = World::create(702ULL, kFastVictoryJson, 2u, 104u, 104u);
    EXPECT(w != nullptr);
    const Entity* tc0 = find_first_building(*w, 0u, 0u);
    const Entity* tc1 = find_first_building(*w, 1u, 0u);
    const uint32_t tc0_id = tc0->id, tc1_id = tc1->id;
    const uint16_t tc0_tx = tc0->tile_x, tc0_ty = tc0->tile_y;
    const uint16_t tc1_tx = tc1->tile_x, tc1_ty = tc1->tile_y;
    std::vector<uint32_t> vils0 = collect_units(*w, 0u, 0u);
    std::vector<uint32_t> vils1 = collect_units(*w, 1u, 0u);

    // Advance Player 0 to Castle Age (age 2) and Player 1 to Feudal (age 1).
    EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
    EXPECT(submit_human(*w, 1u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc1_id}) == AOA_OK);
    step_n(*w, 1100u);
    EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 40u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
    step_n(*w, 1600u);
    EXPECT(w->player(0u).age == 2u);

    // Pro Scouts (tech 16 at Mill slot 3, 720 ticks): research and fetch a Deer carcass.
    uint32_t mill0 = 0u;
    EXPECT(build_and_wait(*w, 0u, 3u, tc0_tx, tc0_ty, {vils0[0]}, mill0));
    EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 16u, 0u, 0u, 0u, {mill0}) == AOA_OK);
    step_n(*w, 800u);
    EXPECT((w->player(0u).tech_unlocked_mask & (1ULL << 16u)) != 0ULL);

    std::vector<uint32_t> scouts0 = collect_units(*w, 0u, 1u);
    std::vector<uint32_t> deer = collect_by_kind(*w, EntityKind::Deer);
    EXPECT(!scouts0.empty() && !deer.empty());
    EXPECT(submit_human(*w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, deer[0], 0u, 0u, {scouts0[0]}) == AOA_OK);
    bool saw_carcass = false;
    bool delivered_carcass = false;
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        const Entity* sc = w->find_entity(scouts0[0]);
        if (sc->carrying_carcass) saw_carcass = true;
        if (saw_carcass && !sc->carrying_carcass &&
            !collect_by_kind(*w, EntityKind::DeerCarcass).empty()) {
            delivered_carcass = true;
            break;
        }
    }
    EXPECT(saw_carcass);
    EXPECT(delivered_carcass);

    // Build Monastery (slot 12) and train 2 Monks (slot 9).
    uint32_t mon0 = 0u;
    EXPECT(build_and_wait(*w, 0u, 12u, tc0_tx, tc0_ty, {vils0[1]}, mon0));
    uint32_t monk_relic = 0u, monk_wololo = 0u;
    EXPECT(train_and_wait(*w, 0u, mon0, 9u, monk_relic));
    EXPECT(train_and_wait(*w, 0u, mon0, 9u, monk_wololo));

    // Monk 1 picks up a Relic and deposits it into Monastery -> passive gold trickles in!
    std::vector<uint32_t> relics = collect_by_kind(*w, EntityKind::Relic);
    EXPECT(relics.size() >= 2u);
    EXPECT(submit_human(*w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, relics[0], 0u, 0u, {monk_relic}) == AOA_OK);
    for (uint32_t t = 0u; t < 1400u; ++t) {
        step_n(*w, 1u);
        if (w->find_entity(monk_relic)->carrying_relic_id == relics[0]) break;
    }
    EXPECT(w->find_entity(monk_relic)->carrying_relic_id == relics[0]);

    EXPECT(submit_human(*w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, mon0, 0u, 0u, {monk_relic}) == AOA_OK);
    for (uint32_t t = 0u; t < 1400u; ++t) {
        step_n(*w, 1u);
        if (!w->find_entity(mon0)->garrison_ids.empty()) break;
    }
    EXPECT(!w->find_entity(mon0)->garrison_ids.empty());
    const int32_t gold_at_deposit = w->player(0u).resources[aoa::sim::RES_GOLD];
    step_n(*w, 64u);
    EXPECT(w->player(0u).resources[aoa::sim::RES_GOLD] > gold_at_deposit);

    // Monk 2 picks up Relic 1 for CONVERT_WOLOLO against an enemy Spearman, plus USE_UNIT_ABILITY heal.
    EXPECT(submit_human(*w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, relics[1], 0u, 0u, {monk_wololo}) == AOA_OK);
    for (uint32_t t = 0u; t < 1400u; ++t) {
        step_n(*w, 1u);
        if (w->find_entity(monk_wololo)->carrying_relic_id == relics[1]) break;
    }
    EXPECT(w->find_entity(monk_wololo)->carrying_relic_id == relics[1]);

    uint32_t bar1 = 0u, enemy_spear = 0u;
    EXPECT(build_and_wait(*w, 1u, 6u, tc1_tx, tc1_ty, {vils1[0]}, bar1));
    EXPECT(train_and_wait(*w, 1u, bar1, 2u, enemy_spear));

    const Entity* mw = w->find_entity(monk_wololo);
    const uint16_t mx = static_cast<uint16_t>(mw->x.floor_int());
    const uint16_t my = static_cast<uint16_t>(mw->y.floor_int());
    move_units_wait(*w, 1u, {enemy_spear}, static_cast<uint16_t>(mx + 3u), my, 1200u);

    // Verify USE_UNIT_ABILITY healing: have enemy_spear hit scout once, then heal scout via monk.
    move_units_wait(*w, 0u, {scouts0[0]}, static_cast<uint16_t>(mx + 2u), my, 1000u);
    EXPECT(submit_human(*w, 1u, AOA_VERB_ATTACK_TARGET, 0u, scouts0[0], 0u, 0u, {enemy_spear}) == AOA_OK);
    for (uint32_t t = 0u; t < 120u; ++t) {
        step_n(*w, 1u);
        if (w->find_entity(scouts0[0])->hp < w->find_entity(scouts0[0])->max_hp) break;
    }
    EXPECT(submit_human(*w, 1u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, {enemy_spear}) == AOA_OK);
    const int32_t damaged_hp = w->find_entity(scouts0[0])->hp;
    EXPECT(damaged_hp < w->find_entity(scouts0[0])->max_hp);

    EXPECT(submit_human(*w, 0u, AOA_VERB_USE_UNIT_ABILITY, 0u, scouts0[0], 0u, 0u, {monk_wololo}) == AOA_OK);
    step_n(*w, 32u);
    EXPECT(w->find_entity(scouts0[0])->hp > damaged_hp);

    // CONVERT_WOLOLO channels 72 ticks, converts enemy_spear to player 0, sets cooldown = 1920 ticks!
    EXPECT(submit_human(*w, 0u, AOA_VERB_CONVERT_WOLOLO, 0u, 0u, 0u, 0u, {monk_wololo}) == AOA_OK);
    step_n(*w, 2u);
    EXPECT(w->find_entity(monk_wololo)->wololo_channel_ticks > 0u);
    step_n(*w, 75u);
    EXPECT(w->find_entity(enemy_spear)->owner_slot == 0u);
    EXPECT(w->find_entity(monk_wololo)->wololo_cooldown_ticks > 1800u);

    // Monk ground Relic drop via GATHER_OR_INTERACT (target_id == 0).
    uint16_t drop_rx = 0u, drop_ry = 0u;
    EXPECT(find_build_spot_near(*w, mx, my, 1u, 1u, drop_rx, drop_ry));
    EXPECT(w->find_entity(monk_wololo)->carrying_relic_id == relics[1]);
    EXPECT(submit_human(*w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, 0u, drop_rx, drop_ry, {monk_wololo}) == AOA_OK);
    for (uint32_t t = 0u; t < 400u; ++t) {
        step_n(*w, 1u);
        if (w->find_entity(monk_wololo)->carrying_relic_id == 0u) break;
    }
    EXPECT(w->find_entity(monk_wololo)->carrying_relic_id == 0u);
    const Entity* dropped_relic = w->find_entity(relics[1]);
    EXPECT(dropped_relic && dropped_relic->alive && dropped_relic->garrisoned_in_id == 0u);

    // Scout manual Deer carcass drop-off onto Mill via GATHER_OR_INTERACT.
    auto find_nearest_deer = [&](uint16_t sx, uint16_t sy) -> uint32_t {
        uint32_t best_id = 0u;
        uint64_t best_d2 = UINT64_MAX;
        const Fixed32 fx = Fixed32::from_int(sx) + Fixed32::half();
        const Fixed32 fy = Fixed32::from_int(sy) + Fixed32::half();
        for (const Entity& e : w->entities()) {
            if (e.alive && e.kind == EntityKind::Deer) {
                const uint64_t d2 = aoa::sim::detail::dist2_raw_pts(fx, fy, e.x, e.y);
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best_id = e.id;
                }
            }
        }
        return best_id;
    };

    uint32_t h0 = 0u, scout_manual = 0u, scout_die = 0u;
    EXPECT(build_and_wait(*w, 0u, 1u, tc0_tx, tc0_ty, {vils0[0]}, h0));
    EXPECT(train_and_wait(*w, 0u, tc0_id, 1u, scout_manual));
    EXPECT(train_and_wait(*w, 0u, tc0_id, 1u, scout_die));

    const uint32_t deer_manual = find_nearest_deer(tc0_tx, tc0_ty);
    EXPECT(deer_manual != 0u);
    EXPECT(submit_human(*w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, deer_manual, 0u, 0u, {scout_manual}) == AOA_OK);
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        const Entity* sm = w->find_entity(scout_manual);
        if (!sm || !sm->alive || sm->carrying_carcass) break;
    }
    EXPECT(w->find_entity(scout_manual) && w->find_entity(scout_manual)->carrying_carcass);
    // Interrupt auto-DropOff with Hold, then manually drop off onto Mill via GATHER_OR_INTERACT.
    EXPECT(submit_human(*w, 0u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, {scout_manual}) == AOA_OK);
    step_n(*w, 2u);
    EXPECT(w->find_entity(scout_manual) && w->find_entity(scout_manual)->carrying_carcass);
    const size_t carcasses_before_manual = collect_by_kind(*w, EntityKind::DeerCarcass).size();
    EXPECT(submit_human(*w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, mill0, 0u, 0u, {scout_manual}) == AOA_OK);
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        const Entity* sm = w->find_entity(scout_manual);
        if (!sm || !sm->alive || !sm->carrying_carcass) break;
    }
    EXPECT(w->find_entity(scout_manual) && !w->find_entity(scout_manual)->carrying_carcass);
    EXPECT(collect_by_kind(*w, EntityKind::DeerCarcass).size() == carcasses_before_manual + 1u);

    // Scout death while carrying_carcass drops a DeerCarcass.
    const uint32_t deer_die = find_nearest_deer(tc0_tx, tc0_ty);
    EXPECT(deer_die != 0u);
    EXPECT(submit_human(*w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, deer_die, 0u, 0u, {scout_die}) == AOA_OK);
    for (uint32_t t = 0u; t < 1600u; ++t) {
        step_n(*w, 1u);
        const Entity* sd = w->find_entity(scout_die);
        if (!sd || !sd->alive || sd->carrying_carcass) break;
    }
    EXPECT(w->find_entity(scout_die) && w->find_entity(scout_die)->carrying_carcass);
    EXPECT(submit_human(*w, 0u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, {scout_die}) == AOA_OK);
    step_n(*w, 1u);

    uint32_t sp_killer1 = 0u, sp_killer2 = 0u;
    EXPECT(train_and_wait(*w, 1u, bar1, 2u, sp_killer1));
    EXPECT(train_and_wait(*w, 1u, bar1, 2u, sp_killer2));
    const size_t carcasses_before_death = collect_by_kind(*w, EntityKind::DeerCarcass).size();
    EXPECT(submit_human(*w, 1u, AOA_VERB_ATTACK_TARGET, 0u, scout_die, 0u, 0u,
                        {sp_killer1, sp_killer2}) == AOA_OK);
    for (uint32_t t = 0u; t < 2000u; ++t) {
        step_n(*w, 1u);
        const Entity* sd = w->find_entity(scout_die);
        if (!sd || !sd->alive) break;
    }
    EXPECT(w->find_entity(scout_die) == nullptr || !w->find_entity(scout_die)->alive);
    EXPECT(collect_by_kind(*w, EntityKind::DeerCarcass).size() == carcasses_before_death + 1u);
}

void test_keep_garrison_boiling_oil_and_influence_aura() {
    auto w = World::create(703ULL, kFastVictoryJson, 2u, 104u, 104u);
    EXPECT(w != nullptr);
    const Entity* tc0 = find_first_building(*w, 0u, 0u);
    const Entity* tc1 = find_first_building(*w, 1u, 0u);
    const uint32_t tc0_id = tc0->id, tc1_id = tc1->id;
    const uint16_t tc0_tx = tc0->tile_x, tc0_ty = tc0->tile_y;
    const uint16_t tc1_tx = tc1->tile_x, tc1_ty = tc1->tile_y;
    std::vector<uint32_t> vils0 = collect_units(*w, 0u, 0u);
    std::vector<uint32_t> vils1 = collect_units(*w, 1u, 0u);

    // Advance Player 0 to Imperial Age (age 3) & Player 1 to Feudal (age 1) so University (13) + boiling_oil (32) can be researched.
    EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
    EXPECT(submit_human(*w, 1u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc1_id}) == AOA_OK);
    step_n(*w, 1100u);
    EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 40u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
    step_n(*w, 1600u);
    EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 42u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
    step_n(*w, 2100u);

    // Blacksmith (10) updates influence_aura grid when built and clears when destroyed.
    uint32_t bs0 = 0u, uni0 = 0u;
    EXPECT(build_and_wait(*w, 0u, 10u, tc0_tx, tc0_ty, {vils0[0]}, bs0));
    EXPECT(build_and_wait(*w, 0u, 13u, tc0_tx, tc0_ty, {vils0[1]}, uni0));
    EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 32u, 0u, 0u, 0u, {uni0}) == AOA_OK); // boiling_oil (640 ticks)
    step_n(*w, 680u);
    EXPECT((w->player(0u).tech_unlocked_mask & (1ULL << 32u)) != 0ULL);
    const Entity* bs_ent = w->find_entity(bs0);
    EXPECT(bs_ent != nullptr);
    EXPECT(w->influence_aura(0u, bs_ent->tile_x + 1u, bs_ent->tile_y + 1u) >= 15u);

    // Build Keep (16) -> influence_aura >= 20; also build Archery Range (7) + Barracks (6) for garrison & targets.
    uint32_t keep0 = 0u, ar0 = 0u, bar1 = 0u;
    EXPECT(build_and_wait(*w, 0u, 16u, tc0_tx, tc0_ty, vils0, keep0));
    const Entity* kp = w->find_entity(keep0);
    EXPECT(kp != nullptr);
    const uint16_t kp_tx = kp->tile_x, kp_ty = kp->tile_y;
    EXPECT(w->influence_aura(0u, kp_tx + 2u, kp_ty + 2u) >= 20u);

    EXPECT(build_and_wait(*w, 0u, 7u, tc0_tx, tc0_ty, {vils0[0]}, ar0));
    uint32_t h1_keep = 0u;
    EXPECT(build_and_wait(*w, 1u, 1u, tc1_tx, tc1_ty, {vils1[0]}, h1_keep));
    EXPECT(build_and_wait(*w, 1u, 6u, tc1_tx, tc1_ty, {vils1[0]}, bar1));

    // Garrison 3 Archers in Keep + verify garrison arrow bonus, Boiling Oil AoE (zero friendly fire), & ungarrison.
    std::vector<uint32_t> arch0;
    for (int i = 0; i < 3; ++i) {
        uint32_t aid = 0u;
        EXPECT(train_and_wait(*w, 0u, ar0, 4u, aid));
        arch0.push_back(aid);
    }
    EXPECT(submit_human(*w, 0u, AOA_VERB_GARRISON_OR_BOARD, 0u, keep0, 0u, 0u, arch0) == AOA_OK);
    for (uint32_t t = 0u; t < 800u; ++t) {
        step_n(*w, 1u);
        if (w->find_entity(keep0)->garrison_ids.size() == 3u) break;
    }
    EXPECT(w->find_entity(keep0)->garrison_ids.size() == 3u);

    // Find a passable Land tile within Keep arrow range (4..6 tiles) and well outside tc0's 8-tile range.
    uint16_t probe_x = 0u, probe_y = 0u;
    bool found_probe = false;
    const Entity* kp_ref = w->find_entity(keep0);
    const Entity* tc0_ref = w->find_entity(tc0_id);
    for (int32_t dy = -8; dy <= 11 && !found_probe; ++dy) {
        for (int32_t dx = -8; dx <= 11 && !found_probe; ++dx) {
            const int32_t tx = static_cast<int32_t>(kp_tx) + dx;
            const int32_t ty = static_cast<int32_t>(kp_ty) + dy;
            if (tx < 2 || ty < 2 || tx >= static_cast<int32_t>(w->map_w()) - 2 ||
                ty >= static_cast<int32_t>(w->map_h()) - 2) continue;
            const uint16_t utx = static_cast<uint16_t>(tx);
            const uint16_t uty = static_cast<uint16_t>(ty);
            if (!w->nav_grid().is_passable(utx, uty, aoa::nav::NavLayer::Land, 0xFFu)) continue;
            const Fixed32 px = Fixed32::from_int(utx) + Fixed32::half();
            const Fixed32 py = Fixed32::from_int(uty) + Fixed32::half();
            const Fixed32 d_keep = aoa::sim::detail::dist_to_entity_edge(px, py, *kp_ref);
            const Fixed32 d_tc0 = aoa::sim::detail::dist_to_entity_edge(px, py, *tc0_ref);
            if (d_keep >= Fixed32::from_int(4) && d_keep <= Fixed32::from_int(6) &&
                d_tc0 > Fixed32::from_int(9)) {
                probe_x = utx;
                probe_y = uty;
                found_probe = true;
            }
        }
    }
    EXPECT(found_probe);

    // Probe volley damage with 3 garrisoned Archers (1 base arrow + 3 extra garrison arrows).
    uint32_t probe_garr = 0u;
    EXPECT(train_and_wait(*w, 1u, bar1, 2u, probe_garr));
    const int32_t probe_max_hp = w->find_entity(probe_garr)->max_hp;
    EXPECT(submit_human(*w, 1u, AOA_VERB_MOVE, 0u, 0u, probe_x, probe_y, {probe_garr}) == AOA_OK);
    int32_t garr_volley_dmg = 0;
    int32_t prev_pg_hp = probe_max_hp;
    for (uint32_t t = 0u; t < 1200u; ++t) {
        step_n(*w, 1u);
        const Entity* pg = w->find_entity(probe_garr);
        const Entity* kp_now = w->find_entity(keep0);
        if (!pg || !pg->alive) {
            garr_volley_dmg = prev_pg_hp;
            break;
        }
        if (pg->hp < prev_pg_hp) {
            if (kp_now && kp_now->attack_cd_ticks == 20u) {
                garr_volley_dmg = prev_pg_hp - pg->hp;
                break;
            }
            prev_pg_hp = pg->hp;
        }
    }
    EXPECT(garr_volley_dmg >= 25); // 12 base + 3*6 garrison arrows = 30
    // Move probe_garr away so it doesn't interfere with subsequent tests.
    EXPECT(submit_human(*w, 1u, AOA_VERB_MOVE, 0u, 0u, tc1_tx, tc1_ty, {probe_garr}) == AOA_OK);

    // Friendly unit standing right next to Keep takes zero friendly fire from Boiling Oil.
    uint32_t friendly_vil = vils0[1];
    move_units_wait(*w, 0u, {friendly_vil}, static_cast<uint16_t>(kp_tx + 4u), kp_ty, 300u);
    const int32_t friendly_hp_before = w->find_entity(friendly_vil)->hp;

    // 3 Enemy Spearmen run up to Keep edge -> at least one reaches <= 2.5 tiles and triggers Boiling Oil!
    std::vector<uint32_t> enemy_sps;
    for (int i = 0; i < 3; ++i) {
        uint32_t esp = 0u;
        EXPECT(train_and_wait(*w, 1u, bar1, 2u, esp));
        enemy_sps.push_back(esp);
    }
    EXPECT(submit_human(*w, 1u, AOA_VERB_ATTACK_TARGET, 0u, keep0, 0u, 0u, enemy_sps) == AOA_OK);
    bool oil_fired = false;
    for (uint32_t t = 0u; t < 1200u; ++t) {
        step_n(*w, 1u);
        if (w->find_entity(keep0)->oil_cd_ticks > 0u) {
            oil_fired = true;
            break;
        }
    }
    EXPECT(oil_fired);
    EXPECT(w->find_entity(friendly_vil)->hp == friendly_hp_before); // Zero friendly fire!

    // Wait for enemy_sps to clear or finish dying, then ungarrison Archers from Keep.
    step_n(*w, 180u);
    EXPECT(submit_human(*w, 0u, AOA_VERB_UNGARRISON_OR_UNLOAD, 0u, 0u,
                        static_cast<uint16_t>(kp_tx + 4u), kp_ty, {keep0}) == AOA_OK);
    step_n(*w, 2u);
    EXPECT(w->find_entity(keep0)->garrison_ids.empty());

    // Probe volley damage on empty Keep and assert garrisoned DPS > empty DPS.
    uint32_t probe_empty = 0u;
    EXPECT(train_and_wait(*w, 1u, bar1, 2u, probe_empty));
    step_n(*w, 25u); // ensure Keep attack_cd_ticks == 0
    EXPECT(submit_human(*w, 1u, AOA_VERB_MOVE, 0u, 0u, probe_x, probe_y, {probe_empty}) == AOA_OK);
    int32_t empty_volley_dmg = 0;
    int32_t prev_pe_hp = probe_max_hp;
    for (uint32_t t = 0u; t < 1200u; ++t) {
        step_n(*w, 1u);
        const Entity* pe = w->find_entity(probe_empty);
        const Entity* kp_now = w->find_entity(keep0);
        if (!pe || !pe->alive) {
            empty_volley_dmg = prev_pe_hp;
            break;
        }
        if (pe->hp < prev_pe_hp) {
            if (kp_now && kp_now->attack_cd_ticks == 20u) {
                empty_volley_dmg = prev_pe_hp - pe->hp;
                break;
            }
            prev_pe_hp = pe->hp;
        }
    }
    EXPECT(empty_volley_dmg > 0);
    EXPECT(garr_volley_dmg > empty_volley_dmg);
}

void test_victory_conditions_conquest_sacred_wonder() {
    // 1. Landmark Conquest (destroying Capital TC eliminates player 1 and ends game).
    {
        auto w = World::create(704ULL, kFastVictoryJson, 2u, 104u, 104u);
        const Entity* tc0 = find_first_building(*w, 0u, 0u);
        const Entity* tc1 = find_first_building(*w, 1u, 0u);
        const uint32_t tc0_id = tc0->id, tc1_id = tc1->id;
        const uint16_t tc0_tx = tc0->tile_x, tc0_ty = tc0->tile_y;
        std::vector<uint32_t> vils0 = collect_units(*w, 0u, 0u);

        // Advance to Feudal + Siege Eng + build 3 field Battering Rams to crush enemy TC quickly.
        EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
        step_n(*w, 1100u);
        uint32_t bs0 = 0u, bar0 = 0u;
        EXPECT(build_and_wait(*w, 0u, 10u, tc0_tx, tc0_ty, {vils0[0]}, bs0));
        EXPECT(build_and_wait(*w, 0u, 6u, tc0_tx, tc0_ty, {vils0[1]}, bar0));
        EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 12u, 0u, 0u, 0u, {bs0}) == AOA_OK);
        step_n(*w, 520u);
        uint32_t h0 = 0u;
        EXPECT(build_and_wait(*w, 0u, 1u, tc0_tx, tc0_ty, {vils0[0]}, h0));
        uint32_t sp0 = 0u;
        EXPECT(train_and_wait(*w, 0u, bar0, 2u, sp0));

        uint32_t ram_bldg = 0u;
        EXPECT(build_and_wait(*w, 0u, 30u, tc0_tx, tc0_ty, {sp0}, ram_bldg));
        step_n(*w, 2u);
        std::vector<uint32_t> rams = collect_units(*w, 0u, 10u);
        EXPECT(!rams.empty());
        EXPECT(submit_human(*w, 0u, AOA_VERB_ATTACK_TARGET, 0u, tc1_id, 0u, 0u, rams) == AOA_OK);
        for (uint32_t t = 0u; t < 2400u; ++t) {
            step_n(*w, 1u);
            if (w->is_game_over()) break;
        }
        EXPECT(w->is_game_over());
        EXPECT(w->victory_reason() == VictoryReason::Conquest);
        EXPECT(w->winning_team() == 0);
    }

    // 2. Sacred Site Victory + contest reset + full capture hold.
    {
        const char* kSacredResetJson =
            R"({"map":"dry_arabia","ruleset":{"start_food":30000,"start_wood":30000,"start_gold":30000,"start_stone":30000,"sacred_victory_ticks":240,"wonder_victory_ticks":80}})";
        auto w = World::create(705ULL, kSacredResetJson, 2u, 104u, 104u);
        const Entity* tc0 = find_first_building(*w, 0u, 0u);
        const uint32_t tc0_id = tc0->id;
        const uint16_t tc0_tx = tc0->tile_x, tc0_ty = tc0->tile_y;
        std::vector<uint32_t> vils0 = collect_units(*w, 0u, 0u);
        EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
        step_n(*w, 1100u);
        EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 40u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
        step_n(*w, 1600u);

        uint32_t h0 = 0u, mon0 = 0u;
        EXPECT(build_and_wait(*w, 0u, 1u, tc0_tx, tc0_ty, {vils0[0]}, h0));
        EXPECT(build_and_wait(*w, 0u, 12u, tc0_tx, tc0_ty, {vils0[1]}, mon0));

        std::vector<uint32_t> sites = collect_by_kind(*w, EntityKind::SacredSite);
        EXPECT(sites.size() == 3u);

        // Move enemy Scout onto Sacred Site 0 to test enemy contest pause.
        std::vector<uint32_t> sc1 = collect_units(*w, 1u, 1u);
        EXPECT(!sc1.empty());
        const Entity* s0 = w->find_entity(sites[0]);
        const uint16_t s0_tx = static_cast<uint16_t>(s0->x.floor_int());
        const uint16_t s0_ty = static_cast<uint16_t>(s0->y.floor_int());
        uint16_t away_x = 0u, away_y = 0u;
        EXPECT(find_build_spot_near(*w, static_cast<uint16_t>(std::min<int32_t>(w->map_w() - 10, s0_tx + 10)),
                                    s0_ty, 1u, 1u, away_x, away_y));
        move_units_wait(*w, 1u, {sc1[0]}, s0_tx, s0_ty, 1200u);
        EXPECT(submit_human(*w, 1u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, {sc1[0]}) == AOA_OK);

        std::vector<uint32_t> monks;
        for (size_t i = 0u; i < sites.size(); ++i) {
            uint32_t mid = 0u;
            EXPECT(train_and_wait(*w, 0u, mon0, 9u, mid));
            monks.push_back(mid);
            EXPECT(submit_human(*w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, sites[i], 0u, 0u, {mid}) == AOA_OK);
        }

        // Wait until sites[1] and sites[2] are captured while sites[0] remains paused by contest.
        for (uint32_t t = 0u; t < 1200u; ++t) {
            step_n(*w, 1u);
            if (w->find_entity(sites[1])->sacred_owner_team == 0 &&
                w->find_entity(sites[2])->sacred_owner_team == 0) {
                break;
            }
        }
        EXPECT(w->find_entity(sites[1])->sacred_owner_team == 0);
        EXPECT(w->find_entity(sites[2])->sacred_owner_team == 0);
        // Step another 200 ticks (> 160 capture ticks) -> site 0 stays paused & uncaptured!
        step_n(*w, 200u);
        EXPECT(w->find_entity(sites[0])->sacred_owner_team == -1);
        EXPECT(w->find_entity(sites[0])->sacred_progress_ticks == 0u);
        EXPECT(!w->is_game_over());

        // Move enemy Scout away -> Player 0 captures site 0 and begins 80-tick hold countdown.
        const Fixed32 s0_fx = w->find_entity(sites[0])->x;
        const Fixed32 s0_fy = w->find_entity(sites[0])->y;
        EXPECT(submit_human(*w, 1u, AOA_VERB_MOVE, 0u, 0u, away_x, away_y, {sc1[0]}) == AOA_OK);
        for (uint32_t t = 0u; t < 200u; ++t) {
            step_n(*w, 1u);
            const Entity* sc = w->find_entity(sc1[0]);
            if (sc && aoa::sim::detail::dist_fx(sc->x, sc->y, s0_fx, s0_fy) > Fixed32::from_int(5)) {
                EXPECT(submit_human(*w, 1u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, {sc1[0]}) == AOA_OK);
                break;
            }
        }
        for (uint32_t t = 0u; t < 400u; ++t) {
            step_n(*w, 1u);
            if (w->find_entity(sites[0])->sacred_owner_team == 0) break;
        }
        EXPECT(w->find_entity(sites[0])->sacred_owner_team == 0);

        // Advance 30 ticks into the 240-tick countdown (210 ticks remaining).
        step_n(*w, 30u);
        EXPECT(!w->is_game_over());

        // Active contest pause: while Team 0 defender (monks[0]) stays inside contest_r (<= 4.0),
        // move Team 1 Scout (sc1[0]) inside contest_r -> countdown pauses (> 240 ticks without victory/neutralization).
        EXPECT(submit_human(*w, 1u, AOA_VERB_MOVE, 0u, 0u, s0_tx, s0_ty, {sc1[0]}) == AOA_OK);
        for (uint32_t t = 0u; t < 200u; ++t) {
            step_n(*w, 1u);
            const Entity* sc = w->find_entity(sc1[0]);
            if (sc && aoa::sim::detail::dist_fx(sc->x, sc->y, s0_fx, s0_fy) <= Fixed32::from_ratio(7, 2)) {
                EXPECT(submit_human(*w, 1u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, {sc1[0]}) == AOA_OK);
                break;
            }
        }
        step_n(*w, 260u);
        EXPECT(!w->is_game_over());
        EXPECT(w->find_entity(sites[0])->sacred_owner_team == 0);

        // Enemy leaves contest_r -> countdown resumes (step 20 ticks, still not game over), then test unopposed neutralization.
        EXPECT(submit_human(*w, 1u, AOA_VERB_MOVE, 0u, 0u, away_x, away_y, {sc1[0]}) == AOA_OK);
        for (uint32_t t = 0u; t < 200u; ++t) {
            step_n(*w, 1u);
            const Entity* sc = w->find_entity(sc1[0]);
            if (sc && aoa::sim::detail::dist_fx(sc->x, sc->y, s0_fx, s0_fy) > Fixed32::from_int(5)) {
                EXPECT(submit_human(*w, 1u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, {sc1[0]}) == AOA_OK);
                break;
            }
        }
        step_n(*w, 20u);
        EXPECT(!w->is_game_over());

        // Pull Monk 0 away from site 0, then send enemy Scout into contest_r (<= 4 tiles) unopposed.
        uint16_t monk_away_x = 0u, monk_away_y = 0u;
        EXPECT(find_build_spot_near(*w, s0_tx, static_cast<uint16_t>(std::max<int32_t>(8, s0_ty - 8)),
                                    1u, 1u, monk_away_x, monk_away_y));
        EXPECT(submit_human(*w, 0u, AOA_VERB_MOVE, 0u, 0u, monk_away_x, monk_away_y, {monks[0]}) == AOA_OK);
        for (uint32_t t = 0u; t < 200u; ++t) {
            step_n(*w, 1u);
            const Entity* mk = w->find_entity(monks[0]);
            if (mk && aoa::sim::detail::dist_fx(mk->x, mk->y, s0_fx, s0_fy) > Fixed32::from_int(5)) {
                EXPECT(submit_human(*w, 0u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, {monks[0]}) == AOA_OK);
                break;
            }
        }
        EXPECT(!w->is_game_over());
        EXPECT(submit_human(*w, 1u, AOA_VERB_MOVE, 0u, 0u, s0_tx, s0_ty, {sc1[0]}) == AOA_OK);
        for (uint32_t t = 0u; t < 600u; ++t) {
            step_n(*w, 1u);
            if (w->find_entity(sites[0])->sacred_owner_team == -1) break;
        }
        EXPECT(w->find_entity(sites[0])->sacred_owner_team == -1);
        EXPECT(w->find_entity(sites[0])->sacred_progress_ticks == 0u);

        // Move enemy Scout away and return Monk 0 to recapture site 0 -> countdown must have reset to full 80!
        EXPECT(submit_human(*w, 1u, AOA_VERB_MOVE, 0u, 0u, away_x, away_y, {sc1[0]}) == AOA_OK);
        for (uint32_t t = 0u; t < 200u; ++t) {
            step_n(*w, 1u);
            const Entity* sc = w->find_entity(sc1[0]);
            if (sc && aoa::sim::detail::dist_fx(sc->x, sc->y, s0_fx, s0_fy) > Fixed32::from_int(5)) {
                EXPECT(submit_human(*w, 1u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, {sc1[0]}) == AOA_OK);
                break;
            }
        }
        EXPECT(submit_human(*w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, sites[0], 0u, 0u, {monks[0]}) == AOA_OK);
        for (uint32_t t = 0u; t < 600u; ++t) {
            step_n(*w, 1u);
            if (w->find_entity(sites[0])->sacred_owner_team == 0) break;
        }
        EXPECT(w->find_entity(sites[0])->sacred_owner_team == 0);
        // After 180 ticks (< 240), game must NOT be over (verifies countdown reset from ~210 back to 240).
        step_n(*w, 180u);
        EXPECT(!w->is_game_over());

        // Complete the remaining ticks of the reset 240-tick hold -> Sacred Sites Victory!
        for (uint32_t t = 0u; t < 100u; ++t) {
            step_n(*w, 1u);
            if (w->is_game_over()) break;
        }
        EXPECT(w->is_game_over());
        EXPECT(w->victory_reason() == VictoryReason::SacredSites);
        EXPECT(w->winning_team() == 0);
    }

    // 3. Wonder Victory: max-1 Wonder enforced, destruction resets timer, rebuilt Wonder wins!
    {
        const char* kWonderResetJson =
            R"({"map":"dry_arabia","ruleset":{"start_food":30000,"start_wood":30000,"start_gold":30000,"start_stone":30000,"sacred_victory_ticks":80,"wonder_victory_ticks":600}})";
        auto w = World::create(706ULL, kWonderResetJson, 2u, 104u, 104u);
        const Entity* tc0 = find_first_building(*w, 0u, 0u);
        const Entity* tc1 = find_first_building(*w, 1u, 0u);
        const uint32_t tc0_id = tc0->id, tc1_id = tc1->id;
        const uint16_t tc0_tx = tc0->tile_x, tc0_ty = tc0->tile_y;
        const uint16_t tc1_tx = tc1->tile_x, tc1_ty = tc1->tile_y;
        std::vector<uint32_t> vils0 = collect_units(*w, 0u, 0u);
        std::vector<uint32_t> vils1 = collect_units(*w, 1u, 0u);

        // Player 1 prepares Siege Eng + 6 Battering Rams to destroy Player 0's first Wonder.
        EXPECT(submit_human(*w, 1u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc1_id}) == AOA_OK);
        // Age up Player 0 to Imperial (age 3): 38 -> 40 -> 42.
        EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
        step_n(*w, 1100u);

        uint32_t h1 = 0u, h1b = 0u, bs1 = 0u, bar1 = 0u;
        EXPECT(build_and_wait(*w, 1u, 1u, tc1_tx, tc1_ty, {vils1[0]}, h1));
        EXPECT(build_and_wait(*w, 1u, 1u, tc1_tx, tc1_ty, {vils1[0]}, h1b));
        EXPECT(build_and_wait(*w, 1u, 10u, tc1_tx, tc1_ty, {vils1[1]}, bs1));
        EXPECT(build_and_wait(*w, 1u, 6u, tc1_tx, tc1_ty, {vils1[2]}, bar1));
        EXPECT(submit_human(*w, 1u, AOA_VERB_RESEARCH_TECH, 12u, 0u, 0u, 0u, {bs1}) == AOA_OK);

        EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 40u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
        step_n(*w, 1600u);

        uint32_t sp1 = 0u;
        EXPECT(train_and_wait(*w, 1u, bar1, 2u, sp1));
        for (int r = 0; r < 6; ++r) {
            uint32_t ram_b = 0u;
            EXPECT(build_and_wait(*w, 1u, 30u, tc1_tx, tc1_ty, {sp1}, ram_b));
        }
        step_n(*w, 2u);
        std::vector<uint32_t> rams1 = collect_units(*w, 1u, 10u);
        EXPECT(rams1.size() == 6u);
        // Stage Rams outside tc0's 8-tile range.
        const uint16_t stage_x = (tc0_tx + 12u < w->map_w()) ? static_cast<uint16_t>(tc0_tx + 12u)
                                                             : static_cast<uint16_t>(tc0_tx - 12u);
        move_units_wait(*w, 1u, rams1, stage_x, tc0_ty, 1600u);

        EXPECT(submit_human(*w, 0u, AOA_VERB_RESEARCH_TECH, 42u, 0u, 0u, 0u, {tc0_id}) == AOA_OK);
        step_n(*w, 2100u);
        EXPECT(w->player(0u).age == 3u);

        uint32_t wonder1_id = 0u;
        EXPECT(build_and_wait(*w, 0u, 23u, tc0_tx, tc0_ty, vils0, wonder1_id));
        EXPECT(w->player(0u).wonder_entity_id == wonder1_id);
        EXPECT(w->player(0u).wonder_countdown_ticks == 599u); // ticked once on completion tick

        // Max-1 Wonder enforced: attempting a 2nd Wonder is rejected.
        uint16_t wx = 0u, wy = 0u;
        EXPECT(find_build_spot_near(*w, tc0_tx, tc0_ty, 5u, 5u, wx, wy));
        EXPECT(submit_human(*w, 0u, AOA_VERB_BUILD_STRUCTURE, 23u, 0u, wx, wy, {vils0[0]}) == AOA_OK);
        step_n(*w, 1u);
        EXPECT(w->player(0u).last_action_receipt.was_rejected);

        // Let countdown tick partway, then destroy Wonder 1 with Player 1's 6 Rams -> timer resets!
        step_n(*w, 60u);
        EXPECT(w->player(0u).wonder_countdown_ticks == 538u);
        EXPECT(submit_human(*w, 1u, AOA_VERB_ATTACK_TARGET, 0u, wonder1_id, 0u, 0u, rams1) == AOA_OK);
        for (uint32_t t = 0u; t < 500u; ++t) {
            step_n(*w, 1u);
            const Entity* w1 = w->find_entity(wonder1_id);
            if (!w1 || !w1->alive) break;
        }
        EXPECT(w->find_entity(wonder1_id) == nullptr || !w->find_entity(wonder1_id)->alive);
        EXPECT(!w->is_game_over());
        EXPECT(w->player(0u).wonder_entity_id == 0u);
        EXPECT(w->player(0u).wonder_countdown_ticks == 0u);

        // Pull Rams back and rebuild a second Wonder -> full 600-tick countdown wins!
        EXPECT(submit_human(*w, 1u, AOA_VERB_MOVE, 0u, 0u, tc1_tx, tc1_ty, rams1) == AOA_OK);
        step_n(*w, 200u);

        uint32_t wonder2_id = 0u;
        EXPECT(build_and_wait(*w, 0u, 23u, tc0_tx, tc0_ty, vils0, wonder2_id));
        EXPECT(wonder2_id != 0u && wonder2_id != wonder1_id);
        EXPECT(w->player(0u).wonder_entity_id == wonder2_id);
        EXPECT(w->player(0u).wonder_countdown_ticks == 599u);

        step_n(*w, 550u);
        EXPECT(!w->is_game_over());
        step_n(*w, 60u);
        EXPECT(w->is_game_over());
        EXPECT(w->victory_reason() == VictoryReason::Wonder);
        EXPECT(w->winning_team() == 0);
    }
}

} // namespace

int main() {
    test_los_shadowcasting_cliffs_and_stealth_forests();
    test_monk_relics_wololo_heal_and_pro_scouts();
    test_keep_garrison_boiling_oil_and_influence_aura();
    test_victory_conditions_conquest_sacred_wonder();
    return (g_failures == 0) ? 0 : 1;
}
