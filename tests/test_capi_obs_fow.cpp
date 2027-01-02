#include "capi/aoa_capi_v1.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void check_impl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, line, expr);
        ++g_failures;
    }
}

#define EXPECT(cond) check_impl(static_cast<bool>(cond), #cond, __LINE__)

float fp16_to_float(uint16_t h) noexcept {
    const uint32_t sign = static_cast<uint32_t>(h & 0x8000u) << 16;
    const uint32_t exp = (h >> 10) & 0x1Fu;
    const uint32_t mant = h & 0x3FFu;
    uint32_t bits = 0u;
    if (exp == 0u) {
        if (mant == 0u) {
            bits = sign;
        } else {
            uint32_t m = mant;
            uint32_t e = 127u - 14u;
            while ((m & 0x400u) == 0u) {
                m <<= 1;
                --e;
            }
            m &= 0x3FFu;
            bits = sign | (e << 23) | (m << 13);
        }
    } else if (exp == 31u) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 112u) << 23) | (mant << 13);
    }
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

bool test_bit(const uint8_t* mask, size_t idx) noexcept {
    return (mask[idx >> 3] & (1u << (idx & 7u))) != 0u;
}

void step_n(AoaWorld* w, uint32_t n) {
    for (uint32_t i = 0u; i < n; ++i) {
        EXPECT(aoa_step_tick(w) == AOA_OK);
    }
}

AoaStatus submit_human(AoaWorld* w,
                       uint8_t player,
                       AoaVerb verb,
                       uint8_t catalog_slot,
                       uint32_t target_entity_id,
                       uint16_t tx,
                       uint16_t ty,
                       const std::vector<uint32_t>& sel) {
    AoaHumanCommand cmd{};
    cmd.exec_tick = aoa_get_tick(w);
    cmd.player_slot = player;
    cmd.verb = static_cast<uint8_t>(verb);
    cmd.catalog_slot = catalog_slot;
    cmd.target_entity_id = target_entity_id;
    cmd.target_tile_x = tx;
    cmd.target_tile_y = ty;
    cmd.selected_count = static_cast<uint32_t>(sel.size());
    cmd.selected_entity_ids = sel.empty() ? nullptr : sel.data();
    return aoa_submit_human_command(w, &cmd);
}

std::string make_fast_overflow_ruleset_json(uint32_t pop_cap) {
    std::string j;
    j.reserve(24576);
    j += "{\n";
    j += "  \"civ_id\": \"standard_universal_v1\",\n";
    j += "  \"start_food\": 100000,\n";
    j += "  \"start_wood\": 100000,\n";
    j += "  \"start_gold\": 100000,\n";
    j += "  \"start_stone\": 100000,\n";
    j += "  \"sacred_victory_ticks\": 9600,\n";
    j += "  \"wonder_victory_ticks\": 14400,\n";
    j += "  \"pop_hard_cap\": " + std::to_string(pop_cap) + ",\n";
    j += "  \"civ_trait_fx\": [1.0,1.0,1.0,1.0,1.0,1.0,1.0,1.0,1.0,1.0,1.0,1.0,1.0,0.0,1.0,0.0],\n";

    auto add_unit = [&](int slot, const char* id, int ec, int min_age, int trained_at, int pop,
                        int f, int w, int g, int s, int hp, int atk, int bonus, const char* cm,
                        int ma, int ra, int fa, int cd, const char* spd, const char* rng,
                        const char* mrng, const char* spl, const char* col, int los, int gcap,
                        int turn, int pack, int chg, const char* attrs, int req_t,
                        bool heavy, bool ranged, bool cav, bool siege, bool last = false) {
        char buf[1024];
        std::snprintf(buf, sizeof(buf),
            "    {\"slot\":%d,\"id\":\"%s\",\"entity_class\":%d,\"min_age\":%d,"
            "\"trained_at_build_slot\":%d,\"pop_cost\":%d,\"cost\":[%d,%d,%d,%d],"
            "\"train_ticks\":1,\"max_hp\":%d,\"attack_damage\":%d,\"bonus_damage\":%d,"
            "\"counter_mask\":[%s],\"melee_armor\":%d,\"ranged_armor\":%d,\"fire_armor\":%d,"
            "\"attack_cd_ticks\":%d,\"move_speed\":%s,\"attack_range\":%s,\"min_range\":%s,"
            "\"splash_radius\":%s,\"collision_radius\":%s,\"los_radius\":%d,\"garrison_cap\":%d,"
            "\"turn_rate_brad\":%d,\"pack_ticks\":%d,\"charge_bonus_damage\":%d,"
            "\"attr_flags\":[%s],\"req_tech_slot\":%d,\"is_heavy\":%s,\"is_ranged\":%s,"
            "\"is_cavalry\":%s,\"is_siege\":%s}%s\n",
            slot, id, ec, min_age, trained_at, pop, f, w, g, s, hp, atk, bonus, cm,
            ma, ra, fa, cd, spd, rng, mrng, spl, col, los, gcap, turn, pack, chg, attrs,
            req_t, heavy ? "true" : "false", ranged ? "true" : "false",
            cav ? "true" : "false", siege ? "true" : "false", last ? "" : ",");
        j += buf;
    };

    j += "  \"units\": [\n";
    add_unit(0, "unit.villager", 0, 0, 0, 1, 50, 0, 0, 0, 50, 6, 0, "", 0, 0, 0, 24, "1.125", "0.85", "0.0", "0.0", "0.35", 6, 0, 0, 0, 0, "", 255, false, false, false, false);
    add_unit(1, "unit.scout", 1, 0, 0, 1, 60, 0, 0, 0, 85, 4, 0, "", 0, 0, 0, 24, "1.625", "0.85", "0.0", "0.0", "0.45", 9, 0, 0, 0, 0, "\"ATTR_PRO_SCOUTS\",\"ATTR_STEALTH_CAPABLE\"", 255, false, false, true, false);
    add_unit(2, "unit.spearman", 2, 0, 6, 1, 60, 20, 0, 0, 90, 7, 15, "\"COUNTER_ANTI_CAV\"", 0, 0, 0, 24, "1.25", "1.0", "0.0", "0.0", "0.35", 6, 0, 0, 0, 0, "\"ATTR_BRACING\",\"ATTR_FIELD_BUILD_SIEGE\",\"ATTR_WALL_BOARDABLE\"", 255, false, false, false, false);
    add_unit(3, "unit.man_at_arms", 3, 2, 6, 1, 100, 0, 20, 0, 155, 12, 0, "", 4, 4, 0, 22, "1.125", "0.85", "0.0", "0.0", "0.35", 6, 0, 0, 0, 0, "\"ATTR_FIELD_BUILD_SIEGE\",\"ATTR_WALL_BOARDABLE\"", 255, true, false, false, false);
    add_unit(4, "unit.archer", 4, 1, 7, 1, 30, 50, 0, 0, 70, 5, 5, "", 0, 0, 0, 24, "1.25", "5.0", "0.0", "0.0", "0.35", 7, 0, 0, 0, 0, "\"ATTR_WALL_BOARDABLE\"", 255, false, true, false, false);
    add_unit(5, "unit.crossbowman", 5, 2, 7, 1, 80, 0, 40, 0, 80, 12, 9, "\"COUNTER_ANTI_ARMOR\"", 0, 0, 0, 30, "1.125", "5.0", "0.0", "0.0", "0.35", 7, 0, 0, 0, 0, "\"ATTR_WALL_BOARDABLE\"", 255, false, true, false, false);
    add_unit(6, "unit.handcannoneer", 6, 3, 7, 1, 120, 0, 120, 0, 130, 35, 0, "", 0, 0, 0, 32, "1.125", "4.0", "0.0", "0.0", "0.35", 7, 0, 0, 0, 0, "\"ATTR_WALL_BOARDABLE\"", 255, false, true, false, false);
    add_unit(7, "unit.horseman", 7, 1, 8, 1, 100, 20, 0, 0, 125, 9, 9, "", 0, 2, 0, 24, "1.875", "0.90", "0.0", "0.0", "0.45", 7, 0, 0, 0, 6, "\"ATTR_CHARGE\"", 255, false, false, true, false);
    add_unit(8, "unit.knight", 8, 2, 8, 1, 140, 0, 100, 0, 230, 20, 0, "", 4, 4, 0, 24, "1.625", "0.90", "0.0", "0.0", "0.45", 7, 0, 0, 0, 12, "\"ATTR_CHARGE\"", 255, true, false, true, false);
    add_unit(9, "unit.monk", 9, 2, 12, 1, 0, 0, 150, 0, 90, 0, 0, "", 0, 0, 0, 24, "1.125", "5.0", "0.0", "0.0", "0.35", 7, 0, 0, 0, 0, "\"ATTR_CONVERT_WOLOLO\",\"ATTR_HEAL\"", 255, false, false, false, false);
    add_unit(10, "unit.battering_ram", 10, 1, 9, 3, 0, 250, 0, 0, 420, 200, 150, "\"COUNTER_ANTI_BUILDING\"", 0, 45, 0, 80, "0.75", "1.25", "0.0", "0.0", "0.65", 5, 16, 0, 0, 0, "\"ATTR_GARRISONABLE\",\"ATTR_FIRE_ARMOR\"", 12, false, false, false, true);
    add_unit(11, "unit.siege_tower", 10, 1, 9, 1, 0, 100, 0, 0, 320, 0, 0, "", 0, 45, 0, 32, "0.875", "1.25", "0.0", "0.0", "0.65", 6, 8, 0, 0, 0, "\"ATTR_SIEGE_TOWER\",\"ATTR_GARRISONABLE\",\"ATTR_FIRE_ARMOR\"", 12, false, false, false, true);
    add_unit(12, "unit.mangonel", 11, 2, 9, 1, 0, 400, 200, 0, 240, 36, 0, "", 0, 10, 0, 80, "0.75", "8.0", "2.0", "1.5", "0.65", 9, 0, 0, 32, 0, "\"ATTR_PACK_UNPACK\",\"ATTR_FIRE_ARMOR\"", 255, false, true, false, true);
    add_unit(13, "unit.springald", 11, 2, 9, 3, 0, 250, 250, 0, 200, 30, 40, "\"COUNTER_ANTI_ARMOR\"", 0, 10, 0, 48, "0.875", "12.0", "0.0", "0.0", "0.65", 12, 0, 0, 24, 0, "\"ATTR_PACK_UNPACK\",\"ATTR_FIRE_ARMOR\"", 255, false, true, false, true);
    add_unit(14, "unit.trebuchet", 11, 2, 9, 3, 0, 400, 350, 0, 210, 50, 150, "\"COUNTER_ANTI_BUILDING\"", 0, 10, 0, 128, "0.625", "16.0", "4.0", "0.75", "0.65", 14, 0, 0, 48, 0, "\"ATTR_PACK_UNPACK\",\"ATTR_FIRE_ARMOR\"", 255, false, true, false, true);
    add_unit(15, "unit.bombard", 11, 3, 9, 3, 0, 400, 600, 0, 360, 85, 120, "\"COUNTER_ANTI_BUILDING\"", 0, 12, 0, 96, "0.625", "10.0", "0.0", "0.0", "0.65", 11, 0, 0, 32, 0, "\"ATTR_PACK_UNPACK\",\"ATTR_FIRE_ARMOR\"", 255, false, true, false, true);
    add_unit(16, "unit.trader", 12, 1, 11, 1, 0, 60, 60, 0, 90, 0, 0, "", 0, 0, 0, 24, "1.5", "0.0", "0.0", "0.0", "0.45", 6, 0, 0, 0, 0, "", 255, false, false, false, false);
    add_unit(17, "naval.fishing_boat", 13, 0, 14, 1, 0, 75, 0, 0, 120, 0, 0, "", 0, 2, 0, 24, "1.375", "0.0", "0.0", "0.0", "0.65", 7, 0, 2048, 0, 0, "\"ATTR_NAVAL\",\"ATTR_FIRE_ARMOR\"", 255, false, false, false, false);
    add_unit(18, "naval.trade_ship", 13, 1, 14, 2, 0, 100, 100, 0, 180, 0, 0, "", 0, 4, 0, 24, "1.5", "0.0", "0.0", "0.0", "0.65", 7, 0, 1024, 0, 0, "\"ATTR_NAVAL\",\"ATTR_FIRE_ARMOR\"", 255, false, false, false, false);
    add_unit(19, "naval.transport_ship", 14, 0, 14, 1, 0, 100, 0, 0, 250, 0, 0, "", 0, 4, 0, 24, "1.5", "5.0", "0.0", "0.0", "0.65", 7, 16, 1024, 0, 0, "\"ATTR_NAVAL\",\"ATTR_GARRISONABLE\",\"ATTR_MAN_THE_SAILS\",\"ATTR_FIRE_ARMOR\"", 255, false, false, false, false);
    add_unit(20, "naval.arrow_ship", 15, 1, 14, 3, 0, 120, 60, 0, 280, 14, 12, "\"COUNTER_ANTI_SHIP\"", 0, 5, 2, 32, "1.625", "6.0", "0.0", "0.0", "0.65", 8, 0, 2048, 0, 0, "\"ATTR_NAVAL\",\"ATTR_FIRE_ARMOR\"", 255, false, true, false, false);
    add_unit(21, "naval.demolition_ship", 15, 2, 14, 2, 0, 80, 80, 0, 170, 120, 100, "\"COUNTER_ANTI_SHIP\",\"COUNTER_ANTI_BUILDING\"", 0, 2, 0, 16, "1.875", "1.25", "0.0", "2.5", "0.65", 7, 0, 2048, 0, 0, "\"ATTR_NAVAL\",\"ATTR_DEMOLITION_BLAST\",\"ATTR_FIRE_ARMOR\"", 255, false, false, false, false);
    add_unit(22, "naval.war_galley", 15, 2, 14, 4, 0, 200, 200, 0, 480, 30, 25, "\"COUNTER_ANTI_SHIP\"", 0, 8, 3, 48, "1.25", "9.0", "0.0", "0.0", "0.65", 10, 0, 1024, 0, 0, "\"ATTR_NAVAL\",\"ATTR_FIRE_ARMOR\"", 255, true, true, false, false, true);
    j += "  ],\n";

    auto add_bldg = [&](int slot, const char* id, int ec, int fw, int fh,
                        int f, int w, int g, int s, int hp, int ma, int ra, int fa,
                        int los, int min_age, int gcap, int atk, const char* rng, int cd,
                        int pop_b, const char* attrs, int ir, int it, int is, int req_t, int sp_u,
                        bool last = false) {
        char buf[1024];
        std::snprintf(buf, sizeof(buf),
            "    {\"slot\":%d,\"id\":\"%s\",\"entity_class\":%d,\"footprint_w\":%d,\"footprint_h\":%d,"
            "\"cost\":[%d,%d,%d,%d],\"build_ticks\":1,\"max_hp\":%d,\"melee_armor\":%d,"
            "\"ranged_armor\":%d,\"fire_armor\":%d,\"los_radius\":%d,\"min_age\":%d,"
            "\"garrison_cap\":%d,\"attack_damage\":%d,\"attack_range\":%s,\"attack_cd_ticks\":%d,"
            "\"pop_bonus\":%d,\"attr_flags\":[%s],\"influence_radius\":%d,\"influence_type\":%d,"
            "\"influence_strength\":%d,\"req_tech_slot\":%d,\"spawns_unit_slot\":%d}%s\n",
            slot, id, ec, fw, fh, f, w, g, s, hp, ma, ra, fa, los, min_age, gcap, atk, rng, cd,
            pop_b, attrs, ir, it, is, req_t, sp_u, last ? "" : ",");
        j += buf;
    };

    j += "  \"buildings\": [\n";
    add_bldg(0, "building.town_center", 16, 4, 4, 0, 400, 0, 300, 2400, 5, 5, 5, 10, 1, 15, 8, "6.0", 24, 10, "\"ATTR_DROP_OFF_FOOD\",\"ATTR_DROP_OFF_WOOD\",\"ATTR_DROP_OFF_GOLD_STONE\",\"ATTR_GARRISONABLE\",\"ATTR_FIRE_ARMOR\",\"ATTR_INFLUENCE_AURA\"", 6, 1, 10, 255, 255);
    add_bldg(1, "building.house", 19, 2, 2, 0, 50, 0, 0, 450, 0, 2, 0, 4, 0, 0, 0, "0.0", 0, 10, "\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(2, "building.farm", 19, 2, 2, 0, 75, 0, 0, 300, 0, 0, 0, 3, 0, 0, 0, "0.0", 0, 0, "\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(3, "building.mill", 19, 2, 2, 0, 50, 0, 0, 550, 0, 3, 0, 5, 0, 0, 0, "0.0", 0, 0, "\"ATTR_DROP_OFF_FOOD\",\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(4, "building.lumber_camp", 19, 2, 2, 0, 50, 0, 0, 550, 0, 3, 0, 5, 0, 0, 0, "0.0", 0, 0, "\"ATTR_DROP_OFF_WOOD\",\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(5, "building.mining_camp", 19, 2, 2, 0, 50, 0, 0, 550, 0, 3, 0, 5, 0, 0, 0, "0.0", 0, 0, "\"ATTR_DROP_OFF_GOLD_STONE\",\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(6, "building.barracks", 18, 3, 3, 0, 150, 0, 0, 1200, 3, 5, 0, 6, 0, 0, 0, "0.0", 0, 0, "\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(7, "building.archery_range", 18, 3, 3, 0, 150, 0, 0, 1200, 3, 5, 0, 6, 1, 0, 0, "0.0", 0, 0, "\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(8, "building.stable", 18, 3, 3, 0, 150, 0, 0, 1200, 3, 5, 0, 6, 1, 0, 0, "0.0", 0, 0, "\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(9, "building.siege_workshop", 18, 3, 3, 0, 250, 0, 0, 1500, 3, 5, 0, 6, 2, 0, 0, "0.0", 0, 0, "\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(10, "building.blacksmith", 19, 3, 3, 0, 150, 0, 0, 1200, 3, 5, 0, 6, 1, 0, 0, "0.0", 0, 0, "\"ATTR_FIRE_ARMOR\",\"ATTR_INFLUENCE_AURA\"", 4, 2, 15, 255, 255);
    add_bldg(11, "building.market", 19, 3, 3, 0, 100, 0, 0, 1000, 2, 4, 0, 6, 1, 0, 0, "0.0", 0, 0, "\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(12, "building.monastery", 19, 3, 3, 0, 200, 0, 0, 1200, 2, 4, 0, 6, 2, 0, 0, "0.0", 0, 0, "\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(13, "building.university", 19, 3, 3, 0, 450, 0, 0, 1800, 3, 5, 0, 6, 3, 0, 0, "0.0", 0, 0, "\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(14, "building.dock", 20, 3, 3, 0, 150, 0, 0, 1400, 3, 5, 0, 8, 0, 0, 0, "0.0", 0, 0, "\"ATTR_NAVAL\",\"ATTR_DROP_OFF_FOOD\",\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(15, "building.outpost", 16, 2, 2, 0, 100, 0, 0, 750, 2, 4, 0, 11, 0, 5, 6, "6.0", 24, 0, "\"ATTR_GARRISONABLE\",\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(16, "building.keep", 16, 4, 4, 0, 0, 0, 900, 5000, 6, 8, 5, 10, 2, 15, 12, "8.0", 20, 0, "\"ATTR_GARRISONABLE\",\"ATTR_BOILING_OIL\",\"ATTR_FIRE_ARMOR\",\"ATTR_INFLUENCE_AURA\"", 6, 3, 20, 255, 255);
    add_bldg(17, "building.landmark_feudal_a", 17, 4, 4, 400, 0, 200, 0, 3500, 5, 6, 4, 8, 0, 0, 0, "0.0", 0, 0, "\"ATTR_LANDMARK\",\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(18, "building.landmark_feudal_b", 17, 4, 4, 400, 0, 200, 0, 3500, 5, 6, 4, 8, 0, 8, 8, "7.0", 24, 0, "\"ATTR_LANDMARK\",\"ATTR_GARRISONABLE\",\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(19, "building.landmark_castle_a", 17, 4, 4, 1200, 0, 600, 0, 4500, 5, 7, 5, 8, 1, 0, 0, "0.0", 0, 0, "\"ATTR_LANDMARK\",\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(20, "building.landmark_castle_b", 17, 4, 4, 1200, 0, 600, 0, 4500, 5, 7, 5, 9, 1, 12, 10, "8.0", 22, 0, "\"ATTR_LANDMARK\",\"ATTR_GARRISONABLE\",\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(21, "building.landmark_imperial_a", 17, 4, 4, 2400, 0, 1200, 0, 5500, 6, 8, 6, 9, 2, 0, 0, "0.0", 0, 0, "\"ATTR_LANDMARK\",\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(22, "building.landmark_imperial_b", 17, 4, 4, 2400, 0, 1200, 0, 5500, 6, 8, 6, 10, 2, 15, 12, "8.0", 20, 0, "\"ATTR_LANDMARK\",\"ATTR_GARRISONABLE\",\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(23, "building.wonder", 17, 5, 5, 3000, 3000, 3000, 3000, 6000, 6, 8, 6, 10, 3, 0, 0, "0.0", 0, 0, "\"ATTR_WONDER\",\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(24, "wall.palisade_segment", 22, 1, 1, 0, 5, 0, 0, 450, 0, 3, 0, 4, 0, 0, 0, "0.0", 0, 0, "\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(25, "wall.palisade_gate", 21, 4, 1, 0, 25, 0, 0, 900, 0, 4, 0, 4, 0, 0, 0, "0.0", 0, 0, "\"ATTR_GATE\",\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(26, "wall.stone_segment", 22, 1, 1, 0, 0, 0, 15, 1200, 5, 10, 4, 5, 1, 0, 0, "0.0", 0, 0, "\"ATTR_WALL_BOARDABLE\",\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(27, "wall.stone_gate", 21, 4, 1, 0, 0, 0, 75, 2400, 5, 10, 4, 5, 1, 0, 0, "0.0", 0, 0, "\"ATTR_WALL_BOARDABLE\",\"ATTR_GATE\",\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(28, "wall.stone_tower", 22, 1, 1, 0, 0, 0, 300, 2000, 5, 10, 4, 9, 1, 4, 10, "8.0", 24, 0, "\"ATTR_WALL_BOARDABLE\",\"ATTR_BOILING_OIL\",\"ATTR_GARRISONABLE\",\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(29, "wall.stone_ramp", 22, 2, 2, 0, 0, 0, 50, 1400, 4, 8, 4, 5, 1, 0, 0, "0.0", 0, 0, "\"ATTR_WALL_BOARDABLE\",\"ATTR_WALL_RAMP\",\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 255, 255);
    add_bldg(30, "building.field_battering_ram", 10, 1, 1, 0, 250, 0, 0, 420, 0, 45, 0, 5, 1, 16, 0, "0.0", 0, 0, "\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 12, 10);
    add_bldg(31, "building.field_siege_tower", 10, 1, 1, 0, 100, 0, 0, 320, 0, 45, 0, 6, 1, 8, 0, "0.0", 0, 0, "\"ATTR_FIRE_ARMOR\"", 0, 0, 0, 12, 11, true);
    j += "  ],\n";

    auto add_tech = [&](int slot, const char* id, int at, int min_age, int req_t,
                        int f, int w, int g, int s, const char* fx, int val, int lm, bool last = false) {
        char buf[512];
        std::snprintf(buf, sizeof(buf),
            "    {\"slot\":%d,\"id\":\"%s\",\"researched_at_build_slot\":%d,\"min_age\":%d,"
            "\"req_tech_slot\":%d,\"cost\":[%d,%d,%d,%d],\"research_ticks\":1,"
            "\"effect_type\":\"%s\",\"effect_value\":%d,\"target_landmark_build_slot\":%d}%s\n",
            slot, id, at, min_age, req_t, f, w, g, s, fx, val, lm, last ? "" : ",");
        j += buf;
    };

    j += "  \"techs\": [\n";
    add_tech(0, "tech.melee_atk_1", 10, 1, 255, 25, 0, 75, 0, "MeleeAtk", 1, 255);
    add_tech(1, "tech.melee_atk_2", 10, 2, 0, 100, 0, 250, 0, "MeleeAtk", 1, 255);
    add_tech(2, "tech.melee_atk_3", 10, 3, 1, 250, 0, 500, 0, "MeleeAtk", 1, 255);
    add_tech(3, "tech.melee_arm_1", 10, 1, 255, 25, 0, 75, 0, "MeleeArm", 1, 255);
    add_tech(4, "tech.melee_arm_2", 10, 2, 3, 100, 0, 250, 0, "MeleeArm", 1, 255);
    add_tech(5, "tech.melee_arm_3", 10, 3, 4, 250, 0, 500, 0, "MeleeArm", 1, 255);
    add_tech(6, "tech.ranged_atk_1", 10, 1, 255, 25, 0, 75, 0, "RangedAtk", 1, 255);
    add_tech(7, "tech.ranged_atk_2", 10, 2, 6, 100, 0, 250, 0, "RangedAtk", 1, 255);
    add_tech(8, "tech.ranged_atk_3", 10, 3, 7, 250, 0, 500, 0, "RangedAtk", 1, 255);
    add_tech(9, "tech.ranged_arm_1", 10, 1, 255, 25, 0, 75, 0, "RangedArm", 1, 255);
    add_tech(10, "tech.ranged_arm_2", 10, 2, 9, 100, 0, 250, 0, "RangedArm", 1, 255);
    add_tech(11, "tech.ranged_arm_3", 10, 3, 10, 250, 0, 500, 0, "RangedArm", 1, 255);
    add_tech(12, "tech.siege_engineering", 10, 1, 255, 0, 50, 125, 0, "SiegeEngineering", 1, 255);
    add_tech(13, "tech.horticulture", 3, 1, 255, 0, 75, 175, 0, "FoodGather", 15, 255);
    add_tech(14, "tech.fertilization", 3, 2, 13, 0, 100, 250, 0, "FoodGather", 15, 255);
    add_tech(15, "tech.cross_breeding", 3, 3, 14, 0, 200, 500, 0, "FoodGather", 15, 255);
    add_tech(16, "tech.pro_scouts", 3, 1, 255, 0, 75, 275, 0, "ProScouts", 1, 255);
    add_tech(17, "tech.double_broadaxe", 4, 1, 255, 0, 75, 175, 0, "WoodGather", 15, 255);
    add_tech(18, "tech.lumber_preservation", 4, 2, 17, 0, 100, 250, 0, "WoodGather", 15, 255);
    add_tech(19, "tech.crosscut_saw", 4, 3, 18, 0, 200, 500, 0, "WoodGather", 15, 255);
    add_tech(20, "tech.specialized_pick", 5, 1, 255, 0, 75, 175, 0, "MiningGather", 15, 255);
    add_tech(21, "tech.shaft_mining", 5, 2, 20, 0, 100, 250, 0, "MiningGather", 15, 255);
    add_tech(22, "tech.cupellation", 5, 3, 21, 0, 200, 500, 0, "MiningGather", 15, 255);
    add_tech(23, "tech.textiles", 0, 1, 255, 50, 0, 100, 0, "VillagerHp", 25, 255);
    add_tech(24, "tech.wheelbarrow", 3, 0, 255, 0, 50, 150, 0, "CarryCap", 5, 255);
    add_tech(25, "tech.herbal_medicine", 12, 2, 255, 0, 0, 100, 0, "HealRate", 50, 255);
    add_tech(26, "tech.piety", 12, 2, 255, 0, 0, 200, 0, "MonkHp", 40, 255);
    add_tech(27, "tech.tithe_barns", 12, 3, 255, 0, 0, 350, 0, "RelicGold", 25, 255);
    add_tech(28, "tech.chemistry", 13, 3, 255, 300, 0, 700, 0, "Chemistry", 20, 255);
    add_tech(29, "tech.biology", 13, 3, 255, 300, 0, 700, 0, "Biology", 20, 255);
    add_tech(30, "tech.court_architects", 13, 3, 255, 0, 300, 700, 0, "BuildingHp", 30, 255);
    add_tech(31, "tech.ballistics", 13, 3, 255, 0, 300, 700, 0, "Ballistics", 1, 255);
    add_tech(32, "tech.boiling_oil", 13, 2, 255, 0, 100, 250, 0, "BoilingOil", 1, 255);
    add_tech(33, "tech.siege_works", 13, 3, 255, 0, 300, 700, 0, "SiegeHp", 20, 255);
    add_tech(34, "tech.armored_hull", 14, 2, 255, 0, 150, 350, 0, "ShipArmor", 2, 255);
    add_tech(35, "tech.naval_gunpowder", 14, 3, 255, 0, 250, 500, 0, "ShipGunpowder", 20, 255);
    add_tech(36, "tech.drift_nets", 14, 1, 255, 0, 75, 175, 0, "FishGather", 20, 255);
    add_tech(37, "tech.incendiaries", 14, 3, 255, 0, 200, 400, 0, "ShipDemoDamage", 40, 255);
    add_tech(38, "tech.age_feudal_a", 0, 0, 255, 400, 0, 200, 0, "AgeUpLandmark", 1, 17);
    add_tech(39, "tech.age_feudal_b", 0, 0, 255, 400, 0, 200, 0, "AgeUpLandmark", 1, 18);
    add_tech(40, "tech.age_castle_a", 0, 1, 255, 1200, 0, 600, 0, "AgeUpLandmark", 2, 19);
    add_tech(41, "tech.age_castle_b", 0, 1, 255, 1200, 0, 600, 0, "AgeUpLandmark", 2, 20);
    add_tech(42, "tech.age_imperial_a", 0, 2, 255, 2400, 0, 1200, 0, "AgeUpLandmark", 3, 21);
    add_tech(43, "tech.age_imperial_b", 0, 2, 255, 2400, 0, 1200, 0, "AgeUpLandmark", 3, 22, true);
    j += "  ]\n}\n";
    return j;
}

void test_civ_catalog_and_initial_fow() {
    AoaWorld* w = aoa_create(2026ULL, "{\"map\":\"dry_arabia\"}", 2u, 104u, 104u);
    EXPECT(w != nullptr);
    if (!w) return;

    auto cat = std::make_unique<AoaCivCatalog>();
    EXPECT(aoa_get_civ_catalog(w, 0u, cat.get()) == AOA_OK);
    EXPECT(cat->build_count == 32u);
    EXPECT(cat->train_count == 23u);
    EXPECT(cat->tech_count == 44u);

    for (size_t i = 0u; i < 16u; ++i) {
        const float expected = (i == 13u || i == 15u) ? 0.0f : 1.0f;
        EXPECT(std::fabs(cat->civ_trait_vector[i] - expected) < 1e-5f);
    }
    for (size_t i = 0u; i < 32u; ++i) {
        EXPECT(cat->build_attrs[i][30] == 1.0f);
        EXPECT(cat->build_attrs[i][31] == 0.0f);
    }
    // Building slot 14 = Dock needs coast; slot 0 = TC has dropoff food/wood/gold_stone + aura
    EXPECT(cat->build_attrs[14][26] == 1.0f);
    EXPECT(cat->build_attrs[0][22] == 1.0f && cat->build_attrs[0][23] == 1.0f &&
           cat->build_attrs[0][24] == 1.0f && cat->build_attrs[0][25] == 1.0f);
    // Padding slots in train and tech must have valid_slot == 0
    for (size_t i = 0u; i < AOA_MAX_TRAIN_SLOTS; ++i) {
        EXPECT(cat->train_attrs[i][30] == (i < 23u ? 1.0f : 0.0f));
    }
    for (size_t i = 0u; i < AOA_MAX_TECH_SLOTS; ++i) {
        EXPECT(cat->tech_attrs[i][30] == (i < 44u ? 1.0f : 0.0f));
    }
    // Spearman (slot 2) anti-cav; Knight (slot 8) charge; Monk (slot 9) special; Arrow Ship (20) naval
    EXPECT(cat->train_attrs[2][22] == 1.0f);
    EXPECT(cat->train_attrs[8][28] == 1.0f);
    EXPECT(cat->train_attrs[9][13] == 1.0f);
    EXPECT(cat->train_attrs[20][26] == 1.0f);

    auto obs0 = std::make_unique<AoaActorObs>();
    auto obs1 = std::make_unique<AoaActorObs>();
    auto priv = std::make_unique<AoaPrivilegedObs>();
    EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
    EXPECT(aoa_get_actor_obs(w, 1u, obs1.get()) == AOA_OK);
    EXPECT(aoa_get_privileged_obs(w, priv.get()) == AOA_OK);

    // Verify ZERO FOW leakage in obs0 entity slots
    bool p0_has_self = false;
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs0->entity_ids[s] == 0u) break;
        EXPECT(fp16_to_float(obs0->entities_fp16[s][0]) > 0.5f);
        EXPECT(fp16_to_float(obs0->entities_fp16[s][3]) == 0.0f); // rel_enemy MUST be 0
        if (fp16_to_float(obs0->entities_fp16[s][1]) > 0.5f) {
            p0_has_self = true;
        }
    }
    EXPECT(p0_has_self);

    // Verify ZERO enemy spatial leakage in Ch 18, 20, 23, 38..43 & zero OOB spatial channels
    for (uint32_t cy = 0u; cy < AOA_SPATIAL_GRID_DIM; ++cy) {
        for (uint32_t cx = 0u; cx < AOA_SPATIAL_GRID_DIM; ++cx) {
            if (cx >= obs0->map_w_coarse || cy >= obs0->map_h_coarse) {
                for (uint32_t ch = 0u; ch < AOA_ACTOR_SPATIAL_CH; ++ch) {
                    EXPECT(obs0->spatial[ch][cy][cx] == 0u);
                }
            } else {
                EXPECT(obs0->spatial[0][cy][cx] == 255u);
                EXPECT(obs0->spatial[18][cy][cx] == 0u);
                EXPECT(obs0->spatial[20][cy][cx] == 0u);
                EXPECT(obs0->spatial[23][cy][cx] == 0u);
                for (uint32_t ch = 38u; ch <= 43u; ++ch) {
                    EXPECT(obs0->spatial[ch][cy][cx] == 0u);
                }
            }
        }
    }

    // Locate Player 1 TC from obs1, verify Player 0's fine patch there has ZERO leakage
    uint8_t p1_tc_cx = 0u;
    uint8_t p1_tc_cy = 0u;
    bool found_p1_tc = false;
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs1->entity_ids[s] == 0u) break;
        if (fp16_to_float(obs1->entities_fp16[s][1]) > 0.5f &&
            fp16_to_float(obs1->entities_fp16[s][14]) > 0.5f) {
            const float wx = fp16_to_float(obs1->entities_fp16[s][6]) * 256.0f;
            const float wy = fp16_to_float(obs1->entities_fp16[s][7]) * 256.0f;
            p1_tc_cx = static_cast<uint8_t>(static_cast<uint32_t>(wx) / 4u);
            p1_tc_cy = static_cast<uint8_t>(static_cast<uint32_t>(wy) / 4u);
            found_p1_tc = true;
            break;
        }
    }
    EXPECT(found_p1_tc);
    if (found_p1_tc) {
        AoaStage1Choice s1{AOA_VERB_NO_OP, 0u, {0u, 0u}};
        AoaFinePatch fp0{};
        EXPECT(aoa_extract_fine_patch(w, 0u, p1_tc_cx, p1_tc_cy, &s1, &fp0) == AOA_OK);
        for (uint32_t py = 0u; py < AOA_FINE_PATCH_DIM; ++py) {
            for (uint32_t px = 0u; px < AOA_FINE_PATCH_DIM; ++px) {
                EXPECT(fp0.data[0][py][px] == 0u);
                EXPECT(fp0.data[7][py][px] == 0u);
                EXPECT(fp0.data[9][py][px] == 0u);
                EXPECT(fp0.data[10][py][px] == 0u);
            }
        }
        // Privileged obs DOES see Player 1's TC unmasked
        EXPECT(priv->spatial_unmasked[8][p1_tc_cy][p1_tc_cx] > 0u);
    }

    // Fine patch halo clamping at (0,0) and (map_w_coarse-1, map_h_coarse-1)
    {
        AoaStage1Choice s1{AOA_VERB_NO_OP, 0u, {0u, 0u}};
        AoaFinePatch fp_tl{};
        AoaFinePatch fp_br{};
        EXPECT(aoa_extract_fine_patch(w, 0u, 0u, 0u, &s1, &fp_tl) == AOA_OK);
        EXPECT(aoa_extract_fine_patch(w, 0u,
                                      static_cast<uint8_t>(obs0->map_w_coarse - 1u),
                                      static_cast<uint8_t>(obs0->map_h_coarse - 1u),
                                      &s1, &fp_br) == AOA_OK);
        for (uint32_t ch = 0u; ch < AOA_FINE_PATCH_CH; ++ch) {
            for (uint32_t i = 0u; i < AOA_FINE_PATCH_DIM; ++i) {
                EXPECT(fp_tl.data[ch][0][i] == 0u);
                EXPECT(fp_tl.data[ch][i][0] == 0u);
                EXPECT(fp_br.data[ch][5][i] == 0u);
                EXPECT(fp_br.data[ch][i][5] == 0u);
            }
        }

        // Fine patch around Player 0 TC: Ch 6 building footprint & Ch 11 placement hint
        uint8_t p0_tc_cx = 0u;
        uint8_t p0_tc_cy = 0u;
        for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            if (obs0->entity_ids[s] == 0u) break;
            if (fp16_to_float(obs0->entities_fp16[s][1]) > 0.5f &&
                fp16_to_float(obs0->entities_fp16[s][14]) > 0.5f) {
                p0_tc_cx = static_cast<uint8_t>(static_cast<uint32_t>(fp16_to_float(obs0->entities_fp16[s][6]) * 256.0f) / 4u);
                p0_tc_cy = static_cast<uint8_t>(static_cast<uint32_t>(fp16_to_float(obs0->entities_fp16[s][7]) * 256.0f) / 4u);
                break;
            }
        }
        AoaStage1Choice s1_house{AOA_VERB_BUILD_STRUCTURE, 1u, {0u, 0u}};
        AoaFinePatch fp_tc{};
        EXPECT(aoa_extract_fine_patch(w, 0u, p0_tc_cx, p0_tc_cy, &s1_house, &fp_tc) == AOA_OK);
        bool saw_self_bldg = false;
        for (uint32_t py = 1u; py <= 4u; ++py) {
            for (uint32_t px = 1u; px <= 4u; ++px) {
                if (fp_tc.data[6][py][px] == 255u) {
                    saw_self_bldg = true;
                    // Cannot place a House on top of own TC!
                    EXPECT(fp_tc.data[11][py][px] == 0u);
                }
            }
        }
        EXPECT(saw_self_bldg);
    }

    aoa_destroy(w);
}

void test_stealth_forest_invisibility() {
    AoaWorld* w = aoa_create(777ULL, "{\"map\":\"dry_arabia\"}", 2u, 104u, 104u);
    EXPECT(w != nullptr);
    if (!w) return;

    auto obs0 = std::make_unique<AoaActorObs>();
    auto obs1 = std::make_unique<AoaActorObs>();
    auto priv = std::make_unique<AoaPrivilegedObs>();

    // Find Player 1's Scout & Player 0's Scout + a Player 0 Villager
    EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
    EXPECT(aoa_get_actor_obs(w, 1u, obs1.get()) == AOA_OK);

    uint32_t p1_scout_id = 0u;
    uint32_t p0_scout_id = 0u;
    uint32_t p0_vil_id = 0u;
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs1->entity_ids[s] == 0u) break;
        if (fp16_to_float(obs1->entities_fp16[s][1]) > 0.5f &&
            fp16_to_float(obs1->entities_fp16[s][21]) > 0.5f) {
            p1_scout_id = obs1->entity_ids[s];
            break;
        }
    }
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs0->entity_ids[s] == 0u) break;
        if (fp16_to_float(obs0->entities_fp16[s][1]) > 0.5f) {
            if (fp16_to_float(obs0->entities_fp16[s][21]) > 0.5f && p0_scout_id == 0u) {
                p0_scout_id = obs0->entity_ids[s];
            } else if (fp16_to_float(obs0->entities_fp16[s][15]) > 0.5f && p0_vil_id == 0u) {
                p0_vil_id = obs0->entity_ids[s];
            }
        }
    }
    EXPECT(p1_scout_id != 0u && p0_scout_id != 0u && p0_vil_id != 0u);

    // Move Player 1's Scout across mid-map waypoints until it discovers a Stealth Forest tile
    // that is unexplored by Player 0.
    static constexpr uint16_t kWaypoints[][2] = {
        {36u, 52u}, {52u, 36u}, {68u, 52u}, {52u, 68u},
        {40u, 40u}, {64u, 40u}, {64u, 64u}, {40u, 64u}
    };
    uint16_t stealth_tx = 0u;
    uint16_t stealth_ty = 0u;
    bool found_stealth = false;

    AoaStage1Choice s1_noop{AOA_VERB_NO_OP, 0u, {0u, 0u}};
    for (size_t wp = 0u; wp < sizeof(kWaypoints) / sizeof(kWaypoints[0]) && !found_stealth; ++wp) {
        EXPECT(submit_human(w, 1u, AOA_VERB_MOVE, 0u, 0u,
                            kWaypoints[wp][0], kWaypoints[wp][1], {p1_scout_id}) == AOA_OK);
        for (uint32_t step = 0u; step < 30u && !found_stealth; ++step) {
            step_n(w, 2u);
            EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
            EXPECT(aoa_get_actor_obs(w, 1u, obs1.get()) == AOA_OK);
            for (uint8_t cy = 1u; cy + 1u < obs1->map_h_coarse && !found_stealth; ++cy) {
                for (uint8_t cx = 1u; cx + 1u < obs1->map_w_coarse && !found_stealth; ++cx) {
                    if (obs1->spatial[10][cy][cx] == 0u || obs0->spatial[1][cy][cx] != 0u) continue;
                    AoaFinePatch fp1{};
                    EXPECT(aoa_extract_fine_patch(w, 1u, cx, cy, &s1_noop, &fp1) == AOA_OK);
                    // Prefer an interior stealth tile with an open non-stealth tile 4..5 tiles away
                    for (uint8_t py = 1u; py <= 4u && !found_stealth; ++py) {
                        for (uint8_t px = 1u; px <= 4u && !found_stealth; ++px) {
                            if (fp1.data[4][py][px] == 127u && fp1.data[1][py][px] == 255u) {
                                stealth_tx = static_cast<uint16_t>(cx * 4u + px - 1u);
                                stealth_ty = static_cast<uint16_t>(cy * 4u + py - 1u);
                                found_stealth = true;
                            }
                        }
                    }
                }
            }
        }
    }
    EXPECT(found_stealth);
    if (!found_stealth) {
        aoa_destroy(w);
        return;
    }

    // Move Player 1's Scout directly onto (stealth_tx, stealth_ty) and wait until in_stealth
    EXPECT(submit_human(w, 1u, AOA_VERB_MOVE, 0u, 0u, stealth_tx, stealth_ty, {p1_scout_id}) == AOA_OK);
    bool p1_in_stealth = false;
    for (uint32_t t = 0u; t < 160u; ++t) {
        step_n(w, 1u);
        EXPECT(aoa_get_actor_obs(w, 1u, obs1.get()) == AOA_OK);
        for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            if (obs1->entity_ids[s] == p1_scout_id) {
                const float x = fp16_to_float(obs1->entities_fp16[s][6]) * 256.0f;
                const float y = fp16_to_float(obs1->entities_fp16[s][7]) * 256.0f;
                const float sp = fp16_to_float(obs1->entities_fp16[s][37]);
                if (sp > 0.5f && std::fabs(x - (static_cast<float>(stealth_tx) + 0.5f)) < 1.0f &&
                    std::fabs(y - (static_cast<float>(stealth_ty) + 0.5f)) < 1.0f) {
                    p1_in_stealth = true;
                }
                break;
            }
        }
        if (p1_in_stealth) break;
    }
    EXPECT(p1_in_stealth);

    // Find an open non-stealth tile 4 tiles away from (stealth_tx, stealth_ty) so Player 0's Villager
    // (los_radius=6, reveal_r=2) sees adjacent open ground but CANNOT see into the Stealth Forest.
    const uint8_t st_cx = static_cast<uint8_t>(stealth_tx / 4u);
    const uint8_t st_cy = static_cast<uint8_t>(stealth_ty / 4u);
    uint16_t watch_tx = static_cast<uint16_t>(stealth_tx + 4u);
    uint16_t watch_ty = stealth_ty;
    {
        static constexpr int kOffsets[][2] = {{4, 0}, {-4, 0}, {0, 4}, {0, -4}, {4, 4}, {-4, -4}};
        for (const auto& off : kOffsets) {
            const int wx = static_cast<int>(stealth_tx) + off[0];
            const int wy = static_cast<int>(stealth_ty) + off[1];
            if (wx < 2 || wy < 2 || wx >= 102 || wy >= 102) continue;
            AoaFinePatch fp1{};
            EXPECT(aoa_extract_fine_patch(w, 1u, static_cast<uint8_t>(wx / 4),
                                          static_cast<uint8_t>(wy / 4), &s1_noop, &fp1) == AOA_OK);
            const int px = (wx % 4) + 1;
            const int py = (wy % 4) + 1;
            if (fp1.data[0][py][px] > 0u && fp1.data[1][py][px] == 255u && fp1.data[4][py][px] == 0u) {
                watch_tx = static_cast<uint16_t>(wx);
                watch_ty = static_cast<uint16_t>(wy);
                break;
            }
        }
    }

    EXPECT(submit_human(w, 0u, AOA_VERB_MOVE, 0u, 0u, watch_tx, watch_ty, {p0_vil_id}) == AOA_OK);
    for (uint32_t t = 0u; t < 700u; ++t) {
        step_n(w, 1u);
        EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
        bool arrived = false;
        for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            if (obs0->entity_ids[s] == p0_vil_id) {
                const float x = fp16_to_float(obs0->entities_fp16[s][6]) * 256.0f;
                const float y = fp16_to_float(obs0->entities_fp16[s][7]) * 256.0f;
                if (std::fabs(x - (static_cast<float>(watch_tx) + 0.5f)) < 1.0f &&
                    std::fabs(y - (static_cast<float>(watch_ty) + 0.5f)) < 1.0f) {
                    arrived = true;
                }
                break;
            }
        }
        if (arrived) break;
    }

    EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
    EXPECT(aoa_get_privileged_obs(w, priv.get()) == AOA_OK);

    // 1. Stealth Forest enemy Scout MUST be omitted from Player 0's Ch 39, entity_ids, and fine_patch Ch 10!
    EXPECT(obs0->spatial[39][st_cy][st_cx] == 0u);
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs0->entity_ids[s] == 0u) break;
        EXPECT(obs0->entity_ids[s] != p1_scout_id);
    }
    {
        AoaFinePatch fp0{};
        EXPECT(aoa_extract_fine_patch(w, 0u, st_cx, st_cy, &s1_noop, &fp0) == AOA_OK);
        const uint32_t px = (stealth_tx % 4u) + 1u;
        const uint32_t py = (stealth_ty % 4u) + 1u;
        EXPECT(fp0.data[10][py][px] == 0u);
    }
    // 2. Privileged Critic DOES see the stealth unit unmasked!
    EXPECT(priv->spatial_unmasked[21][st_cy][st_cx] > 0u);
    EXPECT(priv->spatial_unmasked[14][st_cy][st_cx] > 0u);

    // 3. Now move Player 0's Scout directly into the Stealth Forest tile -> unit becomes visible!
    EXPECT(submit_human(w, 0u, AOA_VERB_MOVE, 0u, 0u, stealth_tx, stealth_ty, {p0_scout_id}) == AOA_OK);
    bool revealed = false;
    for (uint32_t t = 0u; t < 800u; ++t) {
        step_n(w, 1u);
        EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
        for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            if (obs0->entity_ids[s] == p1_scout_id) {
                EXPECT(fp16_to_float(obs0->entities_fp16[s][3]) > 0.5f);  // rel_enemy
                EXPECT(fp16_to_float(obs0->entities_fp16[s][37]) > 0.5f); // state_special_flag (in_stealth)
                EXPECT(fp16_to_float(obs0->entities_fp16[s][38]) == 0.0f); // no enemy control_group leak
                EXPECT(fp16_to_float(obs0->entities_fp16[s][32]) == 0.0f); // no queue leak
                revealed = true;
                break;
            }
        }
        if (revealed) break;
    }
    EXPECT(revealed);
    EXPECT(obs0->spatial[39][st_cy][st_cx] > 0u);
    {
        AoaFinePatch fp0{};
        EXPECT(aoa_extract_fine_patch(w, 0u, st_cx, st_cy, &s1_noop, &fp0) == AOA_OK);
        bool saw_enemy_occ = false;
        for (uint32_t py = 1u; py <= 4u; ++py) {
            for (uint32_t px = 1u; px <= 4u; ++px) {
                if (fp0.data[10][py][px] == 255u) saw_enemy_occ = true;
            }
        }
        EXPECT(saw_enemy_occ);
    }

    aoa_destroy(w);
}

void test_villager_channels_and_entity_truncation() {
    const std::string cfg = make_fast_overflow_ruleset_json(600u);
    AoaWorld* w = aoa_create(555ULL, cfg.c_str(), 2u, 104u, 104u);
    EXPECT(w != nullptr);
    if (!w) return;

    auto obs = std::make_unique<AoaActorObs>();
    EXPECT(aoa_get_actor_obs(w, 0u, obs.get()) == AOA_OK);

    // Collect starting TC and 6 Villagers
    uint32_t tc_id = 0u;
    uint16_t tc_cx = 0u;
    uint16_t tc_cy = 0u;
    std::vector<uint32_t> start_vils;
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs->entity_ids[s] == 0u) break;
        if (fp16_to_float(obs->entities_fp16[s][1]) > 0.5f) {
            if (fp16_to_float(obs->entities_fp16[s][14]) > 0.5f && tc_id == 0u) {
                tc_id = obs->entity_ids[s];
                tc_cx = static_cast<uint16_t>(static_cast<uint32_t>(fp16_to_float(obs->entities_fp16[s][6]) * 256.0f) / 4u);
                tc_cy = static_cast<uint16_t>(static_cast<uint32_t>(fp16_to_float(obs->entities_fp16[s][7]) * 256.0f) / 4u);
            } else if (fp16_to_float(obs->entities_fp16[s][15]) > 0.5f) {
                start_vils.push_back(obs->entity_ids[s]);
            }
        }
    }
    EXPECT(tc_id != 0u && start_vils.size() == 6u);

    // Find nearby Berry/Tree (Ch 9/11) and Gold/Stone (Ch 13/14) tiles via fine patch
    uint16_t fw_tx = 0u, fw_ty = 0u;
    uint16_t gs_tx = 0u, gs_ty = 0u;
    bool has_fw = false;
    bool has_gs = false;
    AoaStage1Choice s1_noop{AOA_VERB_NO_OP, 0u, {0u, 0u}};
    for (int dy = -3; dy <= 3 && (!has_fw || !has_gs); ++dy) {
        for (int dx = -3; dx <= 3 && (!has_fw || !has_gs); ++dx) {
            const int cx = static_cast<int>(tc_cx) + dx;
            const int cy = static_cast<int>(tc_cy) + dy;
            if (cx < 0 || cy < 0 || cx >= obs->map_w_coarse || cy >= obs->map_h_coarse) continue;
            if (obs->spatial[1][cy][cx] == 0u) continue;
            const bool cell_has_fw = (obs->spatial[9][cy][cx] > 0u);
            const bool cell_has_gs = (obs->spatial[13][cy][cx] > 0u || obs->spatial[14][cy][cx] > 0u);
            if (!cell_has_fw && !cell_has_gs) continue;
            AoaFinePatch fp{};
            EXPECT(aoa_extract_fine_patch(w, 0u, static_cast<uint8_t>(cx), static_cast<uint8_t>(cy),
                                          &s1_noop, &fp) == AOA_OK);
            for (uint8_t py = 1u; py <= 4u; ++py) {
                for (uint8_t px = 1u; px <= 4u; ++px) {
                    const uint16_t tx = static_cast<uint16_t>(cx * 4 + static_cast<int>(px) - 1);
                    const uint16_t ty = static_cast<uint16_t>(cy * 4 + static_cast<int>(py) - 1);
                    if (!has_fw && cell_has_fw && fp.data[4][py][px] == 64u) {
                        fw_tx = tx; fw_ty = ty; has_fw = true;
                    }
                    if (!has_gs && cell_has_gs && fp.data[4][py][px] == 170u) {
                        gs_tx = tx; gs_ty = ty; has_gs = true;
                    }
                }
            }
        }
    }
    EXPECT(has_fw && has_gs);

    // Assign 2 villagers to Wood (Ch 26), 2 villagers to Gold/Stone (Ch 27), leave 2 Idle (Ch 28)
    EXPECT(submit_human(w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, 0u, fw_tx, fw_ty,
                        {start_vils[0], start_vils[1]}) == AOA_OK);
    EXPECT(submit_human(w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, 0u, gs_tx, gs_ty,
                        {start_vils[2], start_vils[3]}) == AOA_OK);
    step_n(w, 60u);
    EXPECT(aoa_get_actor_obs(w, 0u, obs.get()) == AOA_OK);

    EXPECT(obs->spatial[26][fw_ty / 4u][fw_tx / 4u] > 0u);
    EXPECT(obs->spatial[27][gs_ty / 4u][gs_tx / 4u] > 0u);
    uint32_t idle_sum = 0u;
    for (uint32_t cy = 0u; cy < obs->map_h_coarse; ++cy) {
        for (uint32_t cx = 0u; cx < obs->map_w_coarse; ++cx) {
            idle_sum += obs->spatial[28][cy][cx];
        }
    }
    EXPECT(idle_sum > 0u);
    EXPECT(obs->global_state[18] > 0.0f); // proportion gathering Wood

    // Now test >448 entity 4-tier truncation:
    // Age up to Castle (tech 38 -> Feudal, tech 40 -> Castle), build 46 Houses (pop_cap = 470),
    // build Monastery (12) + Siege Workshop (9), train 2 Monks (Tier 1) + 2 Mangonels (Tier 1),
    // and train ~455 Villagers assigned to gather Wood (Tier 4), keeping start_vils[4..5] idle (Tier 1).
    EXPECT(submit_human(w, 0u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, {tc_id}) == AOA_OK);
    step_n(w, 3u);
    EXPECT(submit_human(w, 0u, AOA_VERB_RESEARCH_TECH, 40u, 0u, 0u, 0u, {tc_id}) == AOA_OK);
    step_n(w, 3u);

    auto build_near = [&](uint8_t bslot) -> uint32_t {
        AoaMaskStage1 m1{};
        AoaMaskStage2 m2{};
        AoaStage1Choice s1{AOA_VERB_BUILD_STRUCTURE, bslot, {0u, 0u}};
        EXPECT(aoa_mask_stage1(w, 0u, &m1) == AOA_OK);
        EXPECT((m1.build_slot_mask & (1u << bslot)) != 0u);
        EXPECT(aoa_mask_stage2(w, 0u, &s1, &m2) == AOA_OK);

        // Pick closest open coarse cell near TC
        uint16_t best_cxy = UINT16_MAX;
        int best_d2 = 1000000;
        for (uint16_t cy = 0u; cy < obs->map_h_coarse; ++cy) {
            for (uint16_t cx = 0u; cx < obs->map_w_coarse; ++cx) {
                const uint16_t cxy = static_cast<uint16_t>(cy * AOA_SPATIAL_GRID_DIM + cx);
                if (!test_bit(m2.coarse_xy_mask, cxy)) continue;
                if (obs->spatial[3][cy][cx] < 128u) continue;
                const int dx = static_cast<int>(cx) - static_cast<int>(tc_cx);
                const int dy = static_cast<int>(cy) - static_cast<int>(tc_cy);
                const int d2 = dx * dx + dy * dy;
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best_cxy = cxy;
                }
            }
        }
        EXPECT(best_cxy != UINT16_MAX);
        AoaStage2Choice s2{};
        s2.select_mode = AOA_SEL_SINGLE_ENTITY;
        // Find start_vils[4] slot
        EXPECT(aoa_get_actor_obs(w, 0u, obs.get()) == AOA_OK);
        uint16_t b_slot_idx = 0u;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            if (obs->entity_ids[s] == start_vils[4]) { b_slot_idx = s; break; }
        }
        s2.src_entity_slot = b_slot_idx;
        s2.coarse_xy = best_cxy;
        AoaMaskStage3 m3{};
        EXPECT(aoa_mask_stage3(w, 0u, &s1, &s2, &m3) == AOA_OK);
        uint8_t fidx = 0u;
        for (uint8_t f = 0u; f < 16u; ++f) {
            if ((m3.fine_4x4_mask & (1u << f)) != 0u) { fidx = f; break; }
        }
        const uint16_t tx = static_cast<uint16_t>((best_cxy % 64u) * 4u + (fidx % 4u));
        const uint16_t ty = static_cast<uint16_t>((best_cxy / 64u) * 4u + (fidx / 4u));
        std::vector<uint32_t> before_ids;
        EXPECT(aoa_get_actor_obs(w, 0u, obs.get()) == AOA_OK);
        for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            if (obs->entity_ids[s] == 0u) break;
            before_ids.push_back(obs->entity_ids[s]);
        }
        EXPECT(submit_human(w, 0u, AOA_VERB_BUILD_STRUCTURE, bslot, 0u, tx, ty, {start_vils[4]}) == AOA_OK);
        for (int wt = 0; wt < 200; ++wt) {
            step_n(w, 2u);
            EXPECT(aoa_get_actor_obs(w, 0u, obs.get()) == AOA_OK);
            for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
                const uint32_t cand_id = obs->entity_ids[s];
                if (cand_id == 0u) break;
                if (std::find(before_ids.begin(), before_ids.end(), cand_id) == before_ids.end() &&
                    fp16_to_float(obs->entities_fp16[s][1]) > 0.5f &&
                    fp16_to_float(obs->entities_fp16[s][14]) > 0.5f &&
                    fp16_to_float(obs->entities_fp16[s][30]) >= 0.99f) {
                    return cand_id;
                }
            }
        }
        return 0u;
    };

    const uint32_t mon_id = build_near(12u);
    const uint32_t siege_id = build_near(9u);
    EXPECT(mon_id != 0u && siege_id != 0u);

    // Build 5 initial Houses (5 iterations of 1 House each using idle/nearest builder so all 5 complete),
    // then train 45 extra villagers so we have >= 46 builders (1 dedicated builder per House!).
    {
        std::vector<uint8_t> used_cxy(AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM, 0u);
        auto place_spaced_houses = [&](int count, const std::vector<uint32_t>& blds) -> int {
            int placed = 0;
            AoaMaskStage1 m1{};
            AoaMaskStage2 m2{};
            AoaStage1Choice s1{AOA_VERB_BUILD_STRUCTURE, 1u, {0u, 0u}};
            EXPECT(aoa_mask_stage1(w, 0u, &m1) == AOA_OK);
            EXPECT(aoa_mask_stage2(w, 0u, &s1, &m2) == AOA_OK);
            EXPECT(aoa_get_actor_obs(w, 0u, obs.get()) == AOA_OK);
            std::vector<std::pair<int, uint16_t>> cands;
            for (int cy = 1; cy < obs->map_h_coarse - 1; ++cy) {
                for (int cx = 1; cx < obs->map_w_coarse - 1; ++cx) {
                    const uint16_t cxy = static_cast<uint16_t>(cy * AOA_SPATIAL_GRID_DIM + cx);
                    if (used_cxy[cxy] || !test_bit(m2.coarse_xy_mask, cxy)) continue;
                    if (obs->spatial[3][cy][cx] < 128u) continue;
                    const int dx = cx - static_cast<int>(tc_cx);
                    const int dy = cy - static_cast<int>(tc_cy);
                    cands.emplace_back(dx * dx + dy * dy, cxy);
                }
            }
            std::sort(cands.begin(), cands.end());
            for (const auto& c : cands) {
                if (placed >= count) break;
                const uint16_t cxy = c.second;
                const uint16_t cx = static_cast<uint16_t>(cxy % AOA_SPATIAL_GRID_DIM);
                const uint16_t cy = static_cast<uint16_t>(cxy / AOA_SPATIAL_GRID_DIM);
                AoaStage2Choice s2{};
                s2.select_mode = AOA_SEL_NONE;
                s2.coarse_xy = cxy;
                AoaMaskStage3 m3{};
                if (aoa_mask_stage3(w, 0u, &s1, &s2, &m3) != AOA_OK) continue;
                int fidx = -1;
                if ((m3.fine_4x4_mask & 1u) != 0u) {
                    fidx = 0;
                } else {
                    for (int f = 0; f < 16; ++f) {
                        if ((m3.fine_4x4_mask & (1u << f)) != 0u) { fidx = f; break; }
                    }
                }
                if (fidx < 0) continue;
                const uint32_t b_id = blds[static_cast<size_t>(placed) % blds.size()];
                if (submit_human(w, 0u, AOA_VERB_BUILD_STRUCTURE, 1u, 0u,
                                 static_cast<uint16_t>(cx * 4u + static_cast<uint16_t>(fidx % 4)),
                                 static_cast<uint16_t>(cy * 4u + static_cast<uint16_t>(fidx / 4)),
                                 {b_id}) == AOA_OK) {
                    used_cxy[cxy] = 1u;
                    ++placed;
                }
            }
            return placed;
        };

        auto collect_builders = [&]() {
            EXPECT(aoa_get_actor_obs(w, 0u, obs.get()) == AOA_OK);
            std::vector<uint32_t> blds;
            for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
                const uint32_t eid = obs->entity_ids[s];
                if (eid == 0u) break;
                if (fp16_to_float(obs->entities_fp16[s][1]) > 0.5f &&
                    fp16_to_float(obs->entities_fp16[s][15]) > 0.5f &&
                    eid != start_vils[0] && eid != start_vils[1] &&
                    eid != start_vils[2] && eid != start_vils[3] &&
                    eid != start_vils[5]) {
                    blds.push_back(eid);
                }
            }
            return blds;
        };

        // Wave 1: 1 House -> train 10 villagers -> ~11 builders
        EXPECT(place_spaced_houses(1, {start_vils[4]}) == 1);
        step_n(w, 120u);
        for (int i = 0; i < 2; ++i) {
            EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X5, 0u, 0u, 0u, 0u, {tc_id}) == AOA_OK);
        }
        step_n(w, 30u);

        // Wave 2: 10 Houses (1 per builder) -> train 55 villagers -> ~65 builders
        auto builders_w2 = collect_builders();
        EXPECT(builders_w2.size() >= 10u);
        EXPECT(place_spaced_houses(10, builders_w2) == 10);
        step_n(w, 240u);
        for (int i = 0; i < 11; ++i) {
            EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X5, 0u, 0u, 0u, 0u, {tc_id}) == AOA_OK);
        }
        step_n(w, 90u);

        // Explore with Scout so >= 44 open coarse cells are visible
        uint32_t scout_id = 0u;
        EXPECT(aoa_get_actor_obs(w, 0u, obs.get()) == AOA_OK);
        for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            if (obs->entity_ids[s] == 0u) break;
            if (fp16_to_float(obs->entities_fp16[s][1]) > 0.5f &&
                fp16_to_float(obs->entities_fp16[s][21]) > 0.5f) {
                scout_id = obs->entity_ids[s];
                break;
            }
        }
        if (scout_id != 0u) {
            static constexpr uint16_t kExplore[][2] = {
                {26u, 52u}, {52u, 26u}, {52u, 52u}, {78u, 52u},
                {26u, 26u}, {78u, 26u}, {26u, 78u}, {78u, 78u}
            };
            for (const auto& wp : kExplore) {
                EXPECT(submit_human(w, 0u, AOA_VERB_MOVE, 0u, 0u, wp[0], wp[1], {scout_id}) == AOA_OK);
                step_n(w, 160u);
            }
        }

        // Wave 3: 44 Houses (1 dedicated builder per House!) -> pop_cap >= 560
        auto builders = collect_builders();
        if (builders.size() < 44u) {
            std::fprintf(stderr, "builders.size()=%zu\n", builders.size());
        }
        EXPECT(builders.size() >= 44u);
        if (builders.empty()) {
            aoa_destroy(w);
            return;
        }
        const int houses_placed = place_spaced_houses(44, builders);
        if (houses_placed != 44) {
            std::fprintf(stderr, "houses_placed=%d\n", houses_placed);
        }
        EXPECT(houses_placed == 44);
        step_n(w, 450u);
        auto priv_chk = std::make_unique<AoaPrivilegedObs>();
        EXPECT(aoa_get_privileged_obs(w, priv_chk.get()) == AOA_OK);
        EXPECT(priv_chk->players_global[0][9] >= 0.99f); // clamped at 200/200 pop_cap

        // Send builders to gather Wood so only start_vils[5] remains idle Tier 1
        EXPECT(submit_human(w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, 0u, fw_tx, fw_ty, builders) == AOA_OK);
    }

    // Train 2 Monks + 2 Mangonels (Tier 1)
    EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X1, 9u, 0u, 0u, 0u, {mon_id}) == AOA_OK);
    EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X1, 9u, 0u, 0u, 0u, {mon_id}) == AOA_OK);
    EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X1, 12u, 0u, 0u, 0u, {siege_id}) == AOA_OK);
    EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X1, 12u, 0u, 0u, 0u, {siege_id}) == AOA_OK);
    step_n(w, 15u);

    // Record IDs of Tier 1 TC, Monks & Mangonels + keep start_vils[5] idle (Tier 1)
    EXPECT(aoa_get_actor_obs(w, 0u, obs.get()) == AOA_OK);
    std::vector<uint32_t> tier1_ids;
    tier1_ids.push_back(tc_id);
    tier1_ids.push_back(start_vils[5]);
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs->entity_ids[s] == 0u) break;
        if (fp16_to_float(obs->entities_fp16[s][1]) > 0.5f &&
            (fp16_to_float(obs->entities_fp16[s][19]) > 0.5f ||
             fp16_to_float(obs->entities_fp16[s][21]) > 0.5f)) {
            tier1_ids.push_back(obs->entity_ids[s]);
        }
    }
    EXPECT(tier1_ids.size() >= 6u);

    // Train 420 more Villagers rallied to the closest dense Wood tile near TC
    uint16_t rally_wx = fw_tx;
    uint16_t rally_wy = fw_ty;
    int best_wood_d2 = 1000000;
    for (int cy = 0; cy < obs->map_h_coarse; ++cy) {
        for (int cx = 0; cx < obs->map_w_coarse; ++cx) {
            if (obs->spatial[9][cy][cx] >= 128u) {
                const int dx = cx - static_cast<int>(tc_cx);
                const int dy = cy - static_cast<int>(tc_cy);
                const int d2 = dx * dx + dy * dy;
                if (d2 >= best_wood_d2) continue;
                AoaFinePatch fp{};
                EXPECT(aoa_extract_fine_patch(w, 0u, static_cast<uint8_t>(cx), static_cast<uint8_t>(cy),
                                              &s1_noop, &fp) == AOA_OK);
                for (int py = 1; py <= 4; ++py) {
                    for (int px = 1; px <= 4; ++px) {
                        if (fp.data[4][py][px] == 64u) {
                            rally_wx = static_cast<uint16_t>(cx * 4 + px - 1);
                            rally_wy = static_cast<uint16_t>(cy * 4 + py - 1);
                            best_wood_d2 = d2;
                            py = 5;
                            break;
                        }
                    }
                }
            }
        }
    }
    EXPECT(submit_human(w, 0u, AOA_VERB_SET_RALLY_POINT, 0u, 0u, rally_wx, rally_wy, {tc_id}) == AOA_OK);
    for (int i = 0; i < 46; ++i) {
        EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X5, 0u, 0u, 0u, 0u, {tc_id}) == AOA_OK);
    }
    step_n(w, 240u);
    EXPECT(submit_human(w, 0u, AOA_VERB_SET_RALLY_POINT, 0u, 0u, gs_tx, gs_ty, {tc_id}) == AOA_OK);
    for (int i = 0; i < 46; ++i) {
        EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X5, 0u, 0u, 0u, 0u, {tc_id}) == AOA_OK);
    }
    step_n(w, 245u);

    // Assign all villagers around explored coarse cells (except idle start_vils[5]) to GatherInteract
    {
        AoaMaskStage1 m1_g{};
        AoaStage1Choice s1_g{AOA_VERB_GATHER_OR_INTERACT, 0u, {0u, 0u}};
        auto m2_g = std::make_unique<AoaMaskStage2>();
        auto m3_g = std::make_unique<AoaMaskStage3>();
        EXPECT(aoa_mask_stage1(w, 0u, &m1_g) == AOA_OK);
        EXPECT(aoa_mask_stage2(w, 0u, &s1_g, m2_g.get()) == AOA_OK);
        for (uint16_t cy = 0u; cy < obs->map_h_coarse; ++cy) {
            for (uint16_t cx = 0u; cx < obs->map_w_coarse; ++cx) {
                const uint16_t cxy = static_cast<uint16_t>(cy * AOA_SPATIAL_GRID_DIM + cx);
                if (!test_bit(m2_g->coarse_xy_mask, cxy)) continue;
                AoaStage2Choice s2_g{};
                s2_g.select_mode = AOA_SEL_TYPE_IN_AREA;
                s2_g.entity_class = 0u;
                s2_g.area_radius_idx = 3u;
                s2_g.coarse_xy = cxy;
                EXPECT(aoa_mask_stage3(w, 0u, &s1_g, &s2_g, m3_g.get()) == AOA_OK);
                AoaAiAction gact{};
                gact.exec_tick = aoa_get_tick(w) + AOA_AI_CMD_DELAY_TICKS;
                gact.player_slot = 0u;
                gact.verb = AOA_VERB_GATHER_OR_INTERACT;
                gact.select_mode = AOA_SEL_TYPE_IN_AREA;
                gact.entity_class = 0u;
                gact.area_radius_idx = 3u;
                gact.src_coarse_xy = cxy;
                gact.dst_entity_slot = UINT16_MAX;
                gact.dst_coarse_xy = static_cast<uint16_t>((rally_wy / 4u) * AOA_SPATIAL_GRID_DIM + (rally_wx / 4u));
                gact.fine_4x4_idx = static_cast<uint8_t>((rally_wy % 4u) * 4u + (rally_wx % 4u));
                if (!test_bit(m3_g->target_coarse_xy_mask, gact.dst_coarse_xy)) {
                    for (uint16_t tc2 = 0u; tc2 < AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM; ++tc2) {
                        if (test_bit(m3_g->target_coarse_xy_mask, tc2)) {
                            gact.dst_coarse_xy = tc2;
                            break;
                        }
                    }
                }
                EXPECT(aoa_submit_ai_action(w, &gact) == AOA_OK);
            }
        }
        step_n(w, 8u);
        // Keep start_vils[5] idle (Tier 1)
        EXPECT(submit_human(w, 0u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, {start_vils[5]}) == AOA_OK);
        step_n(w, 2u);
    }

    // Confirm clamped global pop/vil indicators saturated at 1.0 (pop >= 200, vils >= 120)
    auto priv = std::make_unique<AoaPrivilegedObs>();
    EXPECT(aoa_get_privileged_obs(w, priv.get()) == AOA_OK);
    EXPECT(priv->players_global[0][8] >= 0.99f);
    EXPECT(priv->players_global[0][12] >= 0.99f);

    // Inspect ActorObs: all 448 slots must be filled, Tier 1 entities must NEVER be dropped,
    // and Tier 4 gathering villagers must be evicted first!
    EXPECT(aoa_get_actor_obs(w, 0u, obs.get()) == AOA_OK);
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        EXPECT(obs->entity_ids[s] != 0u);
    }

    for (uint32_t tid : tier1_ids) {
        bool present = false;
        for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            if (obs->entity_ids[s] == tid) {
                present = true;
                break;
            }
        }
        EXPECT(present);
    }

    // Verify gathering villagers still appear in Ch 26 even though some were truncated
    uint32_t ch26_sum = 0u;
    for (uint32_t cy = 0u; cy < obs->map_h_coarse; ++cy) {
        for (uint32_t cx = 0u; cx < obs->map_w_coarse; ++cx) {
            ch26_sum += obs->spatial[26][cy][cx];
        }
    }
    EXPECT(ch26_sum > 0u);

    // Verify deterministic ordering within Tier 4 tail: gathering villagers at the end have strictly ascending IDs
    uint32_t prev_tail_id = 0u;
    int tail_gather_cnt = 0;
    for (uint32_t s = 350u; s < AOA_MAX_ENTITIES; ++s) {
        const bool is_vil = fp16_to_float(obs->entities_fp16[s][15]) > 0.5f;
        const bool is_gath = fp16_to_float(obs->entities_fp16[s][34]) > 0.5f;
        if (is_vil && is_gath) {
            EXPECT(obs->entity_ids[s] > prev_tail_id);
            prev_tail_id = obs->entity_ids[s];
            ++tail_gather_cnt;
        }
    }
    EXPECT(tail_gather_cnt > 0);

    aoa_destroy(w);
}

void test_fog1_unrevealed_enemy_building_zero_leakage() {
    const std::string cfg = make_fast_overflow_ruleset_json(200u);
    AoaWorld* w = aoa_create(2026ULL, cfg.c_str(), 2u, 104u, 104u);
    EXPECT(w != nullptr);
    if (!w) return;

    auto obs0 = std::make_unique<AoaActorObs>();
    auto obs1 = std::make_unique<AoaActorObs>();
    auto priv = std::make_unique<AoaPrivilegedObs>();
    EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
    EXPECT(aoa_get_actor_obs(w, 1u, obs1.get()) == AOA_OK);

    uint16_t p0_tc_x = 0u, p0_tc_y = 0u;
    uint32_t p0_scout_id = 0u;
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs0->entity_ids[s] == 0u) break;
        if (fp16_to_float(obs0->entities_fp16[s][1]) > 0.5f) {
            if (fp16_to_float(obs0->entities_fp16[s][14]) > 0.5f) {
                p0_tc_x = static_cast<uint16_t>(fp16_to_float(obs0->entities_fp16[s][6]) * 256.0f);
                p0_tc_y = static_cast<uint16_t>(fp16_to_float(obs0->entities_fp16[s][7]) * 256.0f);
            } else if (fp16_to_float(obs0->entities_fp16[s][21]) > 0.5f && p0_scout_id == 0u) {
                p0_scout_id = obs0->entity_ids[s];
            }
        }
    }

    uint16_t p1_tc_x = 0u, p1_tc_y = 0u;
    uint32_t p1_vil_id = 0u;
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs1->entity_ids[s] == 0u) break;
        if (fp16_to_float(obs1->entities_fp16[s][1]) > 0.5f) {
            if (fp16_to_float(obs1->entities_fp16[s][14]) > 0.5f) {
                p1_tc_x = static_cast<uint16_t>(fp16_to_float(obs1->entities_fp16[s][6]) * 256.0f);
                p1_tc_y = static_cast<uint16_t>(fp16_to_float(obs1->entities_fp16[s][7]) * 256.0f);
            } else if (fp16_to_float(obs1->entities_fp16[s][15]) > 0.5f && p1_vil_id == 0u) {
                p1_vil_id = obs1->entity_ids[s];
            }
        }
    }
    EXPECT(p0_scout_id != 0u && p1_vil_id != 0u);

    // Find an open coarse cell near P1's base (outside P1 TC attack range 6, unexplored by P0)
    // where fine_4x4_idx=0 can fit a 2x2 House (slot 1) and Palisade (slot 24).
    const AoaStage1Choice s1_house{AOA_VERB_BUILD_STRUCTURE, 1u, {0u, 0u}};
    const AoaStage1Choice s1_palisade{AOA_VERB_BUILD_WALL, 24u, {0u, 0u}};
    const AoaStage1Choice s1_gather{AOA_VERB_GATHER_OR_INTERACT, 0u, {0u, 0u}};
    EXPECT(aoa_get_privileged_obs(w, priv.get()) == AOA_OK);

    uint8_t target_cx = 0u, target_cy = 0u;
    bool found_cell = false;
    int best_d2 = 1000000;
    for (uint8_t cy = 1u; cy + 1u < obs1->map_h_coarse; ++cy) {
        for (uint8_t cx = 1u; cx + 1u < obs1->map_w_coarse; ++cx) {
            if (obs0->spatial[1][cy][cx] != 0u) continue;
            if (priv->spatial_unmasked[2][cy][cx] != 255u) continue;
            if (priv->spatial_unmasked[7][cy][cx] != 0u || priv->spatial_unmasked[8][cy][cx] != 0u) continue;
            if (priv->spatial_unmasked[4][cy][cx] != 0u) continue;

            const int dx = static_cast<int>(cx * 4 + 1) - static_cast<int>(p1_tc_x);
            const int dy = static_cast<int>(cy * 4 + 1) - static_cast<int>(p1_tc_y);
            const int d2 = dx * dx + dy * dy;
            if (d2 < 10 * 10 || d2 > 16 * 16) continue;

            if (d2 < best_d2) {
                best_d2 = d2;
                target_cx = cx;
                target_cy = cy;
                found_cell = true;
            }
        }
    }
    EXPECT(found_cell);
    if (!found_cell) {
        aoa_destroy(w);
        return;
    }

    const uint16_t target_cxy = static_cast<uint16_t>(target_cy * AOA_SPATIAL_GRID_DIM + target_cx);
    const uint16_t tx0 = static_cast<uint16_t>(target_cx * 4u);
    const uint16_t ty0 = static_cast<uint16_t>(target_cy * 4u);

    // 1. Move P0's Scout to (tx0, ty0) (safely outside P1 TC attack range 6) to explore (target_cx, target_cy) fully (fog == 2).
    EXPECT(submit_human(w, 0u, AOA_VERB_MOVE, 0u, 0u, tx0, ty0, {p0_scout_id}) == AOA_OK);
    bool explored_vis = false;
    for (int t = 0; t < 800; ++t) {
        step_n(w, 2u);
        EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
        if (obs0->spatial[1][target_cy][target_cx] == 255u) {
            explored_vis = true;
            break;
        }
    }
    EXPECT(explored_vis);

    // 2. Move P0's Scout back to P0 TC and STOP_OR_HOLD so P0 has zero moving units and (target_cx, target_cy) is fog == 1 (127).
    EXPECT(submit_human(w, 0u, AOA_VERB_MOVE, 0u, 0u, p0_tc_x, p0_tc_y, {p0_scout_id}) == AOA_OK);
    bool returned_to_fog1 = false;
    for (int t = 0; t < 800; ++t) {
        step_n(w, 2u);
        EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
        if (obs0->spatial[1][target_cy][target_cx] == 127u) {
            step_n(w, 40u);
            EXPECT(submit_human(w, 0u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, {p0_scout_id}) == AOA_OK);
            step_n(w, 2u);
            EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
            if (obs0->spatial[1][target_cy][target_cx] == 127u) {
                returned_to_fog1 = true;
                break;
            }
        }
    }
    EXPECT(returned_to_fog1);

    // 3. Snapshot fine patches and Stage 1/2/3 masks at fog == 1 BEFORE enemy builds the House.
    AoaFinePatch fp_gather_before{};
    AoaFinePatch fp_build_before{};
    AoaFinePatch fp_wall_before{};
    EXPECT(aoa_extract_fine_patch(w, 0u, target_cx, target_cy, &s1_gather, &fp_gather_before) == AOA_OK);
    EXPECT(aoa_extract_fine_patch(w, 0u, target_cx, target_cy, &s1_house, &fp_build_before) == AOA_OK);
    EXPECT(aoa_extract_fine_patch(w, 0u, target_cx, target_cy, &s1_palisade, &fp_wall_before) == AOA_OK);

    AoaMaskStage1 m1_before{};
    auto m2_house_before = std::make_unique<AoaMaskStage2>();
    auto m3_house_before = std::make_unique<AoaMaskStage3>();
    auto m2_wall_before = std::make_unique<AoaMaskStage2>();
    auto m3_wall_before = std::make_unique<AoaMaskStage3>();
    const AoaStage2Choice s2_cell{AOA_SEL_NONE, 0u, 0u, 0u, 0u, target_cxy};

    EXPECT(aoa_mask_stage1(w, 0u, &m1_before) == AOA_OK);
    EXPECT((m1_before.verb_mask & (1u << AOA_VERB_BUILD_STRUCTURE)) != 0u);
    EXPECT((m1_before.verb_mask & (1u << AOA_VERB_BUILD_WALL)) != 0u);
    EXPECT((m1_before.build_slot_mask & (1u << 1u)) != 0u);
    EXPECT((m1_before.build_slot_mask & (1u << 24u)) != 0u);
    EXPECT(aoa_mask_stage2(w, 0u, &s1_house, m2_house_before.get()) == AOA_OK);
    EXPECT(aoa_mask_stage3(w, 0u, &s1_house, &s2_cell, m3_house_before.get()) == AOA_OK);
    EXPECT(aoa_mask_stage2(w, 0u, &s1_palisade, m2_wall_before.get()) == AOA_OK);
    EXPECT(aoa_mask_stage3(w, 0u, &s1_palisade, &s2_cell, m3_wall_before.get()) == AOA_OK);

    EXPECT(test_bit(m2_house_before->coarse_xy_mask, target_cxy));
    EXPECT((m3_house_before->fine_4x4_mask & 1u) != 0u);
    EXPECT(test_bit(m2_wall_before->coarse_xy_mask, target_cxy));
    EXPECT((m3_wall_before->fine_4x4_mask & 1u) != 0u);
    EXPECT(fp_build_before.data[11][1][1] == 255u);
    EXPECT(fp_wall_before.data[11][1][1] == 255u);
    EXPECT(fp_gather_before.data[7][1][1] == 0u);
    EXPECT(fp_gather_before.data[11][1][1] == 0u);

    // 4. Have Enemy (P1) build a House at (tx0, ty0) on the fog == 1 tile inside (target_cx, target_cy).
    // Houses (def_idx=1) are excluded from actor_slots, so verify completion via obs1->spatial[22] / [25] and priv.
    EXPECT(submit_human(w, 1u, AOA_VERB_BUILD_STRUCTURE, 1u, 0u, tx0, ty0, {p1_vil_id}) == AOA_OK);

    bool enemy_house_built = false;
    for (int t = 0; t < 200; ++t) {
        step_n(w, 2u);
        EXPECT(aoa_get_actor_obs(w, 1u, obs1.get()) == AOA_OK);
        if (obs1->spatial[22][target_cy][target_cx] > 0u &&
            obs1->spatial[25][target_cy][target_cx] == 0u) {
            enemy_house_built = true;
            break;
        }
    }
    EXPECT(enemy_house_built);
    EXPECT(aoa_get_privileged_obs(w, priv.get()) == AOA_OK);
    EXPECT(priv->spatial_unmasked[8][target_cy][target_cx] > 0u);
    EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
    EXPECT(obs0->spatial[1][target_cy][target_cx] == 127u);

    // 5. Assert ZERO FOW leakage in aoa_extract_fine_patch (Ch 0..11) and Stage 1/2/3 masks at fog == 1!
    AoaFinePatch fp_gather_after{};
    AoaFinePatch fp_build_after{};
    AoaFinePatch fp_wall_after{};
    EXPECT(aoa_extract_fine_patch(w, 0u, target_cx, target_cy, &s1_gather, &fp_gather_after) == AOA_OK);
    EXPECT(aoa_extract_fine_patch(w, 0u, target_cx, target_cy, &s1_house, &fp_build_after) == AOA_OK);
    EXPECT(aoa_extract_fine_patch(w, 0u, target_cx, target_cy, &s1_palisade, &fp_wall_after) == AOA_OK);

    EXPECT(std::memcmp(&fp_gather_before, &fp_gather_after, sizeof(AoaFinePatch)) == 0);
    EXPECT(std::memcmp(&fp_build_before, &fp_build_after, sizeof(AoaFinePatch)) == 0);
    EXPECT(std::memcmp(&fp_wall_before, &fp_wall_after, sizeof(AoaFinePatch)) == 0);

    AoaMaskStage1 m1_after{};
    auto m2_house_after = std::make_unique<AoaMaskStage2>();
    auto m3_house_after = std::make_unique<AoaMaskStage3>();
    auto m2_wall_after = std::make_unique<AoaMaskStage2>();
    auto m3_wall_after = std::make_unique<AoaMaskStage3>();
    EXPECT(aoa_mask_stage1(w, 0u, &m1_after) == AOA_OK);
    EXPECT(aoa_mask_stage2(w, 0u, &s1_house, m2_house_after.get()) == AOA_OK);
    EXPECT(aoa_mask_stage3(w, 0u, &s1_house, &s2_cell, m3_house_after.get()) == AOA_OK);
    EXPECT(aoa_mask_stage2(w, 0u, &s1_palisade, m2_wall_after.get()) == AOA_OK);
    EXPECT(aoa_mask_stage3(w, 0u, &s1_palisade, &s2_cell, m3_wall_after.get()) == AOA_OK);

    EXPECT(std::memcmp(m2_house_before->coarse_xy_mask, m2_house_after->coarse_xy_mask,
                       sizeof(m2_house_before->coarse_xy_mask)) == 0);
    EXPECT(m3_house_before->fine_4x4_mask == m3_house_after->fine_4x4_mask);
    EXPECT(std::memcmp(m2_wall_before->coarse_xy_mask, m2_wall_after->coarse_xy_mask,
                       sizeof(m2_wall_before->coarse_xy_mask)) == 0);
    EXPECT(m3_wall_before->fine_4x4_mask == m3_wall_after->fine_4x4_mask);
    EXPECT(m3_wall_before->wall_dir_mask == m3_wall_after->wall_dir_mask);
    EXPECT(std::memcmp(m3_wall_before->wall_len_mask, m3_wall_after->wall_len_mask,
                       sizeof(m3_wall_before->wall_len_mask)) == 0);

    // Submitting AI build actions on the fog == 1 tile must return AOA_OK (never AOA_ERR_ILLEGAL_ACTION).
    {
        AoaAiAction bact{};
        bact.exec_tick = aoa_get_tick(w) + AOA_AI_CMD_DELAY_TICKS;
        bact.player_slot = 0u;
        bact.verb = AOA_VERB_BUILD_STRUCTURE;
        bact.catalog_slot = 1u;
        bact.select_mode = AOA_SEL_NONE;
        bact.src_coarse_xy = target_cxy;
        bact.fine_4x4_idx = 0u;
        EXPECT(aoa_submit_ai_action(w, &bact) == AOA_OK);

        AoaAiAction wact{};
        wact.exec_tick = aoa_get_tick(w) + AOA_AI_CMD_DELAY_TICKS;
        wact.player_slot = 0u;
        wact.verb = AOA_VERB_BUILD_WALL;
        wact.catalog_slot = 24u;
        wact.select_mode = AOA_SEL_NONE;
        wact.src_coarse_xy = target_cxy;
        wact.fine_4x4_idx = 0u;
        wact.wall_dir = 0u;
        wact.wall_len = 1u;
        EXPECT(aoa_submit_ai_action(w, &wact) == AOA_OK);
        step_n(w, AOA_AI_CMD_DELAY_TICKS + 1u);
    }

    // 6. Move P0's Scout back to give fog == 2 vision of the enemy House -> now seen & blocked!
    EXPECT(submit_human(w, 0u, AOA_VERB_MOVE, 0u, 0u, tx0, ty0, {p0_scout_id}) == AOA_OK);
    bool re_revealed = false;
    for (int t = 0; t < 800; ++t) {
        step_n(w, 2u);
        EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
        if (obs0->spatial[1][target_cy][target_cx] == 255u) {
            re_revealed = true;
            break;
        }
    }
    EXPECT(re_revealed);

    AoaFinePatch fp_gather_vis{};
    AoaFinePatch fp_build_vis{};
    AoaFinePatch fp_wall_vis{};
    EXPECT(aoa_extract_fine_patch(w, 0u, target_cx, target_cy, &s1_gather, &fp_gather_vis) == AOA_OK);
    EXPECT(aoa_extract_fine_patch(w, 0u, target_cx, target_cy, &s1_house, &fp_build_vis) == AOA_OK);
    EXPECT(aoa_extract_fine_patch(w, 0u, target_cx, target_cy, &s1_palisade, &fp_wall_vis) == AOA_OK);

    EXPECT(fp_build_vis.data[7][1][1] == 255u);
    EXPECT(fp_build_vis.data[11][1][1] == 0u);
    EXPECT(fp_wall_vis.data[11][1][1] == 0u);
    EXPECT(fp_gather_vis.data[7][1][1] == 255u);
    EXPECT(fp_gather_vis.data[11][1][1] == 0u);

    auto m3_house_vis = std::make_unique<AoaMaskStage3>();
    auto m3_wall_vis = std::make_unique<AoaMaskStage3>();
    EXPECT(aoa_mask_stage3(w, 0u, &s1_house, &s2_cell, m3_house_vis.get()) == AOA_OK);
    EXPECT(aoa_mask_stage3(w, 0u, &s1_palisade, &s2_cell, m3_wall_vis.get()) == AOA_OK);
    EXPECT((m3_house_vis->fine_4x4_mask & 1u) == 0u);
    EXPECT((m3_wall_vis->fine_4x4_mask & 1u) == 0u);

    aoa_destroy(w);
}

} // namespace

int main() {
    test_civ_catalog_and_initial_fow();
    test_stealth_forest_invisibility();
    test_villager_channels_and_entity_truncation();
    test_fog1_unrevealed_enemy_building_zero_leakage();
    return (g_failures == 0) ? 0 : 1;
}
