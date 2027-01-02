#include "capi/aoa_capi_v1.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

float fp16_to_float(uint16_t h) noexcept {
    const uint32_t sign = static_cast<uint32_t>(h & 0x8000u) << 16;
    const uint32_t exp = (h >> 10) & 0x1Fu;
    const uint32_t mant = h & 0x3FFu;
    uint32_t bits = 0u;
    if (exp == 0u) {
        if (mant == 0u) {
            bits = sign;
        } else {
            // Subnormal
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

// Build a deterministic ruleset JSON with high starting resources (50000 each)
// and fast build/train/research ticks (8) for rapid 200v200 skirmish warmup.
// Mangonel (slot 12) uses pop_cost=1 so 200 mixed units fit inside pop_hard_cap=200.
std::string make_bench_ruleset_json() {
    std::string j;
    j.reserve(24576);
    j += "{\n";
    j += "  \"civ_id\": \"standard_universal_v1\",\n";
    j += "  \"start_food\": 50000,\n";
    j += "  \"start_wood\": 50000,\n";
    j += "  \"start_gold\": 50000,\n";
    j += "  \"start_stone\": 50000,\n";
    j += "  \"sacred_victory_ticks\": 9600,\n";
    j += "  \"wonder_victory_ticks\": 14400,\n";
    j += "  \"pop_hard_cap\": 200,\n";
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
            "\"train_ticks\":8,\"max_hp\":%d,\"attack_damage\":%d,\"bonus_damage\":%d,"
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
            "\"cost\":[%d,%d,%d,%d],\"build_ticks\":8,\"max_hp\":%d,\"melee_armor\":%d,"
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
            "\"req_tech_slot\":%d,\"cost\":[%d,%d,%d,%d],\"research_ticks\":8,"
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

#define CHECK_OK(expr)                                                                         \
    do {                                                                                       \
        const AoaStatus st_ = (expr);                                                          \
        if (st_ != AOA_OK) {                                                                   \
            std::fprintf(stderr, "CAPI error %d at line %d: %s\n", static_cast<int>(st_),      \
                         __LINE__, #expr);                                                     \
            return false;                                                                      \
        }                                                                                      \
    } while (0)

struct PlayerWarmupState {
    float tc_x = 0.0f;
    float tc_y = 0.0f;
    bool feudal_queued = false;
    bool castle_queued = false;
    int houses_placed = 0;
    int barracks_placed = 0;
    int archery_placed = 0;
    int stable_placed = 0;
    int siege_placed = 0;
    int vil_queued = 0;
    int spear_queued = 0;
    int maa_queued = 0;
    int archer_queued = 0;
    int knight_queued = 0;
    int mangonel_queued = 0;
    int total_queued = 7; // 6 Villagers + 1 Scout at start
    uint32_t rr_cursor = 0;
    std::vector<uint8_t> used_coarse_xy;
};

bool setup_400_unit_skirmish(AoaWorld* w, uint16_t map_dim) {
    auto obs = std::make_unique<AoaActorObs>();
    PlayerWarmupState pstate[2];
    const uint16_t map_wc = map_dim / AOA_SUBTILE_DIM;
    const uint16_t map_hc = map_dim / AOA_SUBTILE_DIM;

    for (uint8_t p = 0u; p < 2u; ++p) {
        pstate[p].used_coarse_xy.assign(AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM, 0u);
        CHECK_OK(aoa_get_actor_obs(w, p, obs.get()));
        AoaMaskStage1 m1{};
        CHECK_OK(aoa_mask_stage1(w, p, &m1));
        AoaStage1Choice s1{AOA_VERB_TRAIN_UNIT_X1, 0u, {0u, 0u}};
        AoaMaskStage2 m2{};
        CHECK_OK(aoa_mask_stage2(w, p, &s1, &m2));
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            if (test_bit(m2.entity_slot_mask, s)) {
                pstate[p].tc_x = fp16_to_float(obs->entities_fp16[s][6]) * 256.0f;
                pstate[p].tc_y = fp16_to_float(obs->entities_fp16[s][7]) * 256.0f;
                break;
            }
        }
    }

    auto place_building = [&](uint8_t p, uint8_t bslot, const AoaMaskStage1& m1,
                              uint16_t builder_slot, bool has_builder_slot) -> bool {
        if ((m1.build_slot_mask & (1u << bslot)) == 0u) return false;
        AoaStage1Choice s1{AOA_VERB_BUILD_STRUCTURE, bslot, {0u, 0u}};
        AoaMaskStage2 m2{};
        if (aoa_mask_stage2(w, p, &s1, &m2) != AOA_OK) return false;
        if ((m2.select_mode_mask & (1u << AOA_SEL_NONE)) == 0u) return false;

        std::vector<std::pair<float, uint16_t>> cands;
        for (uint16_t cy = 0u; cy < map_hc; ++cy) {
            for (uint16_t cx = 0u; cx < map_wc; ++cx) {
                const uint16_t cxy = static_cast<uint16_t>(cy * AOA_SPATIAL_GRID_DIM + cx);
                if (!test_bit(m2.coarse_xy_mask, cxy) || pstate[p].used_coarse_xy[cxy]) continue;
                // Require at least some open walkable land (Ch 3 >= 64) so we don't place in solid forests
                if (obs->spatial[3][cy][cx] < 64u) continue;
                const float dx = static_cast<float>(cx * 4u + 2u) - pstate[p].tc_x;
                const float dy = static_cast<float>(cy * 4u + 2u) - pstate[p].tc_y;
                cands.emplace_back(dx * dx + dy * dy, cxy);
            }
        }
        if (cands.empty()) return false;
        std::sort(cands.begin(), cands.end(),
                  [](const auto& a, const auto& b) {
                      if (a.first != b.first) return a.first < b.first;
                      return a.second < b.second;
                  });

        for (const auto& c : cands) {
            AoaStage2Choice s2{};
            s2.select_mode = static_cast<uint8_t>(
                (has_builder_slot && test_bit(m2.entity_slot_mask, builder_slot))
                    ? AOA_SEL_SINGLE_ENTITY
                    : AOA_SEL_NONE);
            s2.src_entity_slot = (s2.select_mode == AOA_SEL_SINGLE_ENTITY) ? builder_slot : 0u;
            s2.coarse_xy = c.second;

            AoaMaskStage3 m3{};
            if (aoa_mask_stage3(w, p, &s1, &s2, &m3) != AOA_OK) continue;
            // Prefer fine_4x4_idx == 0 (top-left of 4x4 coarse cell) so 2x2 and 3x3 buildings
            // always leave at least a 1-tile walkable gap between adjacent coarse cells.
            if ((m3.fine_4x4_mask & 1u) == 0u) {
                continue;
            }
            const uint8_t fine_idx = 0u;

            AoaAiAction act{};
            act.exec_tick = aoa_get_tick(w);
            act.player_slot = p;
            act.verb = AOA_VERB_BUILD_STRUCTURE;
            act.catalog_slot = bslot;
            act.select_mode = s2.select_mode;
            act.src_entity_slot = s2.src_entity_slot;
            act.src_coarse_xy = c.second;
            act.fine_4x4_idx = fine_idx;
            if (aoa_submit_ai_action(w, &act) == AOA_OK) {
                pstate[p].used_coarse_xy[c.second] = 1u;
                return true;
            }
        }
        return false;
    };

    auto try_train_batch = [&](uint8_t p, uint8_t uslot, int& queued_counter, int target,
                               const AoaMaskStage1& m1, int pop_cap) {
        if (queued_counter >= target) return;
        if ((m1.train_slot_mask & (1u << uslot)) == 0u) return;
        const int rem = target - queued_counter;
        const int cap_left = pop_cap - pstate[p].total_queued;
        if (cap_left <= 0) return;

        const bool use_x5 = (rem >= 5 && cap_left >= 5);
        const int batch = use_x5 ? 5 : 1;
        if (!use_x5 && rem >= 5 && cap_left < 5) return; // wait for pop_cap room

        const uint8_t verb = static_cast<uint8_t>(
            use_x5 ? AOA_VERB_TRAIN_UNIT_X5 : AOA_VERB_TRAIN_UNIT_X1);
        AoaStage1Choice s1{verb, uslot, {0u, 0u}};
        AoaMaskStage2 m2{};
        if (aoa_mask_stage2(w, p, &s1, &m2) != AOA_OK) return;

        std::vector<uint16_t> bslots;
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            if (test_bit(m2.entity_slot_mask, s)) {
                // Only queue on buildings whose queue has < 2 orders (queue_busy_ratio <= 0.15)
                if (fp16_to_float(obs->entities_fp16[s][32]) < 0.15f) {
                    bslots.push_back(s);
                }
            }
        }
        if (bslots.empty()) return;

        const uint16_t chosen = bslots[pstate[p].rr_cursor % bslots.size()];
        ++pstate[p].rr_cursor;

        AoaAiAction act{};
        act.exec_tick = aoa_get_tick(w);
        act.player_slot = p;
        act.verb = verb;
        act.catalog_slot = uslot;
        act.select_mode = AOA_SEL_SINGLE_ENTITY;
        act.src_entity_slot = chosen;
        if (aoa_submit_ai_action(w, &act) == AOA_OK) {
            queued_counter += batch;
            pstate[p].total_queued += batch;
        }
    };

    bool both_ready = false;
    for (uint32_t wt = 0u; wt < 2500u; ++wt) {
        int pop_arr[2]{0, 0};
        for (uint8_t p = 0u; p < 2u; ++p) {
            CHECK_OK(aoa_get_actor_obs(w, p, obs.get()));
            const int cur_pop = static_cast<int>(std::lround(obs->global_state[8] * 200.0f));
            const int pop_cap = static_cast<int>(std::lround(obs->global_state[9] * 200.0f));
            pop_arr[p] = cur_pop;

            AoaMaskStage1 m1{};
            CHECK_OK(aoa_mask_stage1(w, p, &m1));

            // Age up: Feudal (38) then Castle (40)
            if (!pstate[p].feudal_queued && (m1.tech_slot_mask & (1ULL << 38)) != 0ULL) {
                AoaStage1Choice s1{AOA_VERB_RESEARCH_TECH, 38u, {0u, 0u}};
                AoaMaskStage2 m2{};
                if (aoa_mask_stage2(w, p, &s1, &m2) == AOA_OK) {
                    for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
                        if (test_bit(m2.entity_slot_mask, s)) {
                            AoaAiAction act{};
                            act.exec_tick = aoa_get_tick(w);
                            act.player_slot = p;
                            act.verb = AOA_VERB_RESEARCH_TECH;
                            act.catalog_slot = 38u;
                            act.select_mode = AOA_SEL_SINGLE_ENTITY;
                            act.src_entity_slot = s;
                            if (aoa_submit_ai_action(w, &act) == AOA_OK) {
                                pstate[p].feudal_queued = true;
                            }
                            break;
                        }
                    }
                }
            } else if (!pstate[p].castle_queued && (m1.tech_slot_mask & (1ULL << 40)) != 0ULL) {
                AoaStage1Choice s1{AOA_VERB_RESEARCH_TECH, 40u, {0u, 0u}};
                AoaMaskStage2 m2{};
                if (aoa_mask_stage2(w, p, &s1, &m2) == AOA_OK) {
                    for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
                        if (test_bit(m2.entity_slot_mask, s)) {
                            AoaAiAction act{};
                            act.exec_tick = aoa_get_tick(w);
                            act.player_slot = p;
                            act.verb = AOA_VERB_RESEARCH_TECH;
                            act.catalog_slot = 40u;
                            act.select_mode = AOA_SEL_SINGLE_ENTITY;
                            act.src_entity_slot = s;
                            if (aoa_submit_ai_action(w, &act) == AOA_OK) {
                                pstate[p].castle_queued = true;
                            }
                            break;
                        }
                    }
                }
            }

            // Collect idle villager slots (f[1]==1 self, f[15]==1 eco, f[33]==1 idle)
            std::vector<uint16_t> idle_vils;
            for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
                if (obs->entity_ids[s] == 0u) break;
                const float is_self = fp16_to_float(obs->entities_fp16[s][1]);
                const float is_eco = fp16_to_float(obs->entities_fp16[s][15]);
                const float is_idle = fp16_to_float(obs->entities_fp16[s][33]);
                if (is_self > 0.5f && is_eco > 0.5f && is_idle > 0.5f) {
                    idle_vils.push_back(s);
                }
            }

            size_t iv_idx = 0u;
            auto next_builder = [&](uint16_t& out_slot) -> bool {
                if (iv_idx < idle_vils.size()) {
                    out_slot = idle_vils[iv_idx++];
                    return true;
                }
                return false;
            };

            // Build initial 6 Houses, then production buildings, then remaining Houses to reach 200 pop_cap
            while (pstate[p].houses_placed < 6 && iv_idx < idle_vils.size()) {
                uint16_t bs = 0u;
                const bool has_b = next_builder(bs);
                if (!place_building(p, 1u, m1, bs, has_b)) break;
                ++pstate[p].houses_placed;
            }
            while (pstate[p].barracks_placed < 4 && iv_idx < idle_vils.size()) {
                uint16_t bs = 0u;
                const bool has_b = next_builder(bs);
                if (!place_building(p, 6u, m1, bs, has_b)) break;
                ++pstate[p].barracks_placed;
            }
            while (pstate[p].archery_placed < 4 && iv_idx < idle_vils.size()) {
                uint16_t bs = 0u;
                const bool has_b = next_builder(bs);
                if (!place_building(p, 7u, m1, bs, has_b)) break;
                ++pstate[p].archery_placed;
            }
            while (pstate[p].stable_placed < 4 && iv_idx < idle_vils.size()) {
                uint16_t bs = 0u;
                const bool has_b = next_builder(bs);
                if (!place_building(p, 8u, m1, bs, has_b)) break;
                ++pstate[p].stable_placed;
            }
            while (pstate[p].siege_placed < 2 && iv_idx < idle_vils.size()) {
                uint16_t bs = 0u;
                const bool has_b = next_builder(bs);
                if (!place_building(p, 9u, m1, bs, has_b)) break;
                ++pstate[p].siege_placed;
            }
            const int target_houses = (wt > 120u && pop_cap < 200) ? 24 : 19;
            while (pop_cap < 200 && pstate[p].houses_placed < target_houses && iv_idx < idle_vils.size()) {
                uint16_t bs = 0u;
                const bool has_b = next_builder(bs);
                if (!place_building(p, 1u, m1, bs, has_b)) break;
                ++pstate[p].houses_placed;
            }

            // Train mixed 200 units per player (7 starting + 193 trained)
            try_train_batch(p, 0u, pstate[p].vil_queued, 10, m1, pop_cap);
            try_train_batch(p, 2u, pstate[p].spear_queued, 40, m1, pop_cap);
            try_train_batch(p, 3u, pstate[p].maa_queued, 40, m1, pop_cap);
            try_train_batch(p, 4u, pstate[p].archer_queued, 45, m1, pop_cap);
            try_train_batch(p, 8u, pstate[p].knight_queued, 40, m1, pop_cap);
            try_train_batch(p, 12u, pstate[p].mangonel_queued, 18, m1, pop_cap);
        }

        if (pop_arr[0] == 200 && pop_arr[1] == 200) {
            both_ready = true;
            break;
        }
        CHECK_OK(aoa_step_tick(w));
    }

    if (!both_ready) {
        for (uint8_t p = 0u; p < 2u; ++p) {
            aoa_get_actor_obs(w, p, obs.get());
            const int cur_pop = static_cast<int>(std::lround(obs->global_state[8] * 200.0f));
            const int pop_cap = static_cast<int>(std::lround(obs->global_state[9] * 200.0f));
            const int idle_vil = static_cast<int>(std::lround(obs->global_state[10] * 50.0f));
            const int tot_vil = static_cast<int>(std::lround(obs->global_state[12] * 120.0f));
            std::fprintf(stderr,
                "P%u: pop=%d/%d vils=%d(idle=%d) queued=%d feudal=%d castle=%d bldgs=(H=%d B=%d A=%d S=%d W=%d) "
                "units=(V=%d Sp=%d M=%d Ar=%d Kn=%d Mg=%d)\n",
                static_cast<unsigned>(p), cur_pop, pop_cap, tot_vil, idle_vil, pstate[p].total_queued,
                pstate[p].feudal_queued ? 1 : 0, pstate[p].castle_queued ? 1 : 0,
                pstate[p].houses_placed, pstate[p].barracks_placed, pstate[p].archery_placed,
                pstate[p].stable_placed, pstate[p].siege_placed,
                pstate[p].vil_queued, pstate[p].spear_queued, pstate[p].maa_queued,
                pstate[p].archer_queued, pstate[p].knight_queued, pstate[p].mangonel_queued);
        }
        std::fprintf(stderr, "Failed to reach 400 units during warmup!\n");
        return false;
    }

    // Issue ATTACK_MOVE toward map center for all idle military units of both players
    const uint8_t center_cx = static_cast<uint8_t>((map_dim / 2u) / AOA_SUBTILE_DIM);
    const uint8_t center_cy = static_cast<uint8_t>((map_dim / 2u) / AOA_SUBTILE_DIM);
    const uint16_t center_cxy = static_cast<uint16_t>(center_cy * AOA_SPATIAL_GRID_DIM + center_cx);

    for (uint8_t p = 0u; p < 2u; ++p) {
        AoaMaskStage1 m1{};
        CHECK_OK(aoa_mask_stage1(w, p, &m1));
        AoaStage1Choice s1{AOA_VERB_ATTACK_MOVE, 0u, {0u, 0u}};
        AoaMaskStage2 m2{};
        CHECK_OK(aoa_mask_stage2(w, p, &s1, &m2));
        if ((m2.select_mode_mask & (1u << AOA_SEL_ALL_IDLE_MILITARY)) != 0u) {
            AoaStage2Choice s2{};
            s2.select_mode = AOA_SEL_ALL_IDLE_MILITARY;
            AoaMaskStage3 m3{};
            CHECK_OK(aoa_mask_stage3(w, p, &s1, &s2, &m3));
            uint16_t dst_cxy = center_cxy;
            if (!test_bit(m3.target_coarse_xy_mask, dst_cxy)) {
                for (uint16_t c = 0u; c < AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM; ++c) {
                    if (test_bit(m3.target_coarse_xy_mask, c)) {
                        dst_cxy = c;
                        break;
                    }
                }
            }
            AoaAiAction act{};
            act.exec_tick = aoa_get_tick(w);
            act.player_slot = p;
            act.verb = AOA_VERB_ATTACK_MOVE;
            act.select_mode = AOA_SEL_ALL_IDLE_MILITARY;
            act.dst_coarse_xy = dst_cxy;
            act.fine_4x4_idx = 5u;
            CHECK_OK(aoa_submit_ai_action(w, &act));
        }
    }

    // Step 1 tick so ATTACK_MOVE executes and verify total_units == 400 (200 per player)
    CHECK_OK(aoa_step_tick(w));

    int total_units = 0;
    for (uint8_t p = 0u; p < 2u; ++p) {
        CHECK_OK(aoa_get_actor_obs(w, p, obs.get()));
        const int pop = static_cast<int>(std::lround(obs->global_state[8] * 200.0f));
        if (pop != 200) {
            std::fprintf(stderr, "Player %u unit pop mismatch at start of window: %d != 200\n",
                         static_cast<unsigned>(p), pop);
            return false;
        }
        total_units += pop;
    }
    if (total_units != 400) {
        std::fprintf(stderr, "Total units mismatch: %d != 400\n", total_units);
        return false;
    }
    return true;
}

struct BenchResult {
    bool ok = false;
    double sim_tps = 0.0;
    double sim_ms = 0.0;
    double combined_tps = 0.0;
    double combined_ms = 0.0;
    double ai_steps_per_sec = 0.0;
    uint32_t ai_steps = 0;
    uint64_t sim_hash = 0;
    uint64_t combined_hash = 0;
};

BenchResult run_benchmark(uint64_t seed, uint32_t num_ticks, uint16_t map_dim,
                          const std::string& ruleset_json) {
    BenchResult res{};

    // 1. Sim-only benchmark
    {
        AoaWorld* w = aoa_create(seed, ruleset_json.c_str(), 2u, map_dim, map_dim);
        if (!w) {
            std::fprintf(stderr, "aoa_create failed\n");
            return res;
        }
        if (!setup_400_unit_skirmish(w, map_dim)) {
            aoa_destroy(w);
            return res;
        }

        const auto t0 = std::chrono::steady_clock::now();
        for (uint32_t t = 0u; t < num_ticks; ++t) {
            if (aoa_step_tick(w) != AOA_OK) {
                std::fprintf(stderr, "aoa_step_tick failed at tick %u\n", t);
                aoa_destroy(w);
                return res;
            }
        }
        const auto t1 = std::chrono::steady_clock::now();
        const double secs = std::chrono::duration<double>(t1 - t0).count();
        res.sim_ms = secs * 1000.0;
        res.sim_tps = (secs > 0.0) ? (static_cast<double>(num_ticks) / secs) : 0.0;
        res.sim_hash = aoa_state_hash(w);
        aoa_destroy(w);
    }

    // 2. Sim + AI Obs + 3-Stage Masking benchmark
    {
        AoaWorld* w = aoa_create(seed, ruleset_json.c_str(), 2u, map_dim, map_dim);
        if (!w) {
            std::fprintf(stderr, "aoa_create failed\n");
            return res;
        }
        if (!setup_400_unit_skirmish(w, map_dim)) {
            aoa_destroy(w);
            return res;
        }

        auto obs = std::make_unique<AoaActorObs>();
        auto patch = std::make_unique<AoaFinePatch>();
        const uint8_t center_cx = static_cast<uint8_t>((map_dim / 2u) / AOA_SUBTILE_DIM);
        const uint8_t center_cy = static_cast<uint8_t>((map_dim / 2u) / AOA_SUBTILE_DIM);
        const uint16_t center_cxy = static_cast<uint16_t>(center_cy * AOA_SPATIAL_GRID_DIM + center_cx);
        uint32_t ai_steps = 0u;

        const auto t0 = std::chrono::steady_clock::now();
        for (uint32_t i = 0u; i < num_ticks; ++i) {
            const uint32_t cur_tick = aoa_get_tick(w);
            for (uint8_t p = 0u; p < 2u; ++p) {
                if (!aoa_is_ai_decision_tick(cur_tick, p)) continue;

                if (aoa_get_actor_obs(w, p, obs.get()) != AOA_OK) {
                    std::fprintf(stderr, "aoa_get_actor_obs failed\n");
                    aoa_destroy(w);
                    return res;
                }
                AoaMaskStage1 m1{};
                if (aoa_mask_stage1(w, p, &m1) != AOA_OK) {
                    std::fprintf(stderr, "aoa_mask_stage1 failed\n");
                    aoa_destroy(w);
                    return res;
                }

                AoaStage1Choice s1{};
                if ((m1.verb_mask & (1u << AOA_VERB_ATTACK_MOVE)) != 0u) {
                    s1.verb = AOA_VERB_ATTACK_MOVE;
                } else {
                    s1.verb = AOA_VERB_NO_OP;
                }

                AoaMaskStage2 m2{};
                if (aoa_mask_stage2(w, p, &s1, &m2) != AOA_OK) {
                    std::fprintf(stderr, "aoa_mask_stage2 failed\n");
                    aoa_destroy(w);
                    return res;
                }

                AoaStage2Choice s2{};
                if (s1.verb == AOA_VERB_ATTACK_MOVE) {
                    if ((m2.select_mode_mask & (1u << AOA_SEL_ALL_IDLE_MILITARY)) != 0u) {
                        s2.select_mode = AOA_SEL_ALL_IDLE_MILITARY;
                    } else if ((m2.select_mode_mask & (1u << AOA_SEL_SINGLE_ENTITY)) != 0u) {
                        s2.select_mode = AOA_SEL_SINGLE_ENTITY;
                        for (uint16_t slot = 0u; slot < AOA_MAX_ENTITIES; ++slot) {
                            if (test_bit(m2.entity_slot_mask, slot)) {
                                s2.src_entity_slot = slot;
                                break;
                            }
                        }
                    } else {
                        for (uint8_t mode = 0u; mode <= AOA_SEL_ALL_IDLE_MILITARY; ++mode) {
                            if ((m2.select_mode_mask & (1u << mode)) != 0u) {
                                s2.select_mode = mode;
                                break;
                            }
                        }
                    }
                } else {
                    s2.select_mode = AOA_SEL_NONE;
                }

                AoaMaskStage3 m3{};
                if (aoa_mask_stage3(w, p, &s1, &s2, &m3) != AOA_OK) {
                    std::fprintf(stderr, "aoa_mask_stage3 failed\n");
                    aoa_destroy(w);
                    return res;
                }

                if (aoa_extract_fine_patch(w, p, center_cx, center_cy, &s1, patch.get()) != AOA_OK) {
                    std::fprintf(stderr, "aoa_extract_fine_patch failed\n");
                    aoa_destroy(w);
                    return res;
                }

                AoaAiAction act{};
                act.exec_tick = cur_tick + AOA_AI_CMD_DELAY_TICKS;
                act.player_slot = p;
                if (s1.verb == AOA_VERB_ATTACK_MOVE && s2.select_mode == AOA_SEL_ALL_IDLE_MILITARY) {
                    uint16_t dst_cxy = center_cxy;
                    if (!test_bit(m3.target_coarse_xy_mask, dst_cxy)) {
                        for (uint16_t c = 0u; c < AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM; ++c) {
                            if (test_bit(m3.target_coarse_xy_mask, c)) {
                                dst_cxy = c;
                                break;
                            }
                        }
                    }
                    act.verb = AOA_VERB_ATTACK_MOVE;
                    act.select_mode = AOA_SEL_ALL_IDLE_MILITARY;
                    act.dst_coarse_xy = dst_cxy;
                    act.fine_4x4_idx = 5u;
                } else {
                    act.verb = AOA_VERB_NO_OP;
                    act.select_mode = AOA_SEL_NONE;
                }

                if (aoa_submit_ai_action(w, &act) != AOA_OK) {
                    std::fprintf(stderr, "aoa_submit_ai_action failed\n");
                    aoa_destroy(w);
                    return res;
                }
                ++ai_steps;
            }

            if (aoa_step_tick(w) != AOA_OK) {
                std::fprintf(stderr, "aoa_step_tick failed at combined tick %u\n", i);
                aoa_destroy(w);
                return res;
            }
        }
        const auto t1 = std::chrono::steady_clock::now();
        const double secs = std::chrono::duration<double>(t1 - t0).count();
        res.combined_ms = secs * 1000.0;
        res.combined_tps = (secs > 0.0) ? (static_cast<double>(num_ticks) / secs) : 0.0;
        res.ai_steps = ai_steps;
        res.ai_steps_per_sec = (secs > 0.0) ? (static_cast<double>(ai_steps) / secs) : 0.0;
        res.combined_hash = aoa_state_hash(w);
        aoa_destroy(w);
    }

    res.ok = true;
    return res;
}

} // namespace

int main(int argc, char** argv) {
    uint32_t num_ticks = 2000u;
    uint16_t map_dim = 104u;
    uint64_t seed = 0xA0A20260400ULL;
    bool verify_det = false;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--ticks") == 0 && i + 1 < argc) {
            num_ticks = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--map-dim") == 0 && i + 1 < argc) {
            const long d = std::strtol(argv[++i], nullptr, 10);
            if (d != 104 && d != 128) {
                std::fprintf(stderr, "Invalid --map-dim (expected 104 or 128): %ld\n", d);
                return 2;
            }
            map_dim = static_cast<uint16_t>(d);
        } else if (std::strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            seed = static_cast<uint64_t>(std::strtoull(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--verify-determinism") == 0) {
            verify_det = true;
        } else {
            std::fprintf(stderr, "Unknown argument: %s\n", argv[i]);
            return 2;
        }
    }

    if (num_ticks == 0u) {
        std::fprintf(stderr, "--ticks must be > 0\n");
        return 2;
    }

    const std::string ruleset_json = make_bench_ruleset_json();

    std::printf("aoa_skirmish_bench: 400-unit (200v200) skirmish, map=%ux%u, ticks=%u, seed=%llu\n",
                static_cast<unsigned>(map_dim), static_cast<unsigned>(map_dim),
                static_cast<unsigned>(num_ticks), static_cast<unsigned long long>(seed));

    const BenchResult r1 = run_benchmark(seed, num_ticks, map_dim, ruleset_json);
    if (!r1.ok) {
        return 1;
    }

    std::printf("  Sim-only:                    %9.1f ticks/s  (%.2f ms for %u ticks, hash=%016llx)\n",
                r1.sim_tps, r1.sim_ms, static_cast<unsigned>(num_ticks),
                static_cast<unsigned long long>(r1.sim_hash));
    std::printf("  Sim + AI Obs + 3-Stage Mask: %9.1f ticks/s  (%.1f AI steps/s/core, %u steps in %.2f ms, hash=%016llx)\n",
                r1.combined_tps, r1.ai_steps_per_sec, static_cast<unsigned>(r1.ai_steps),
                r1.combined_ms, static_cast<unsigned long long>(r1.combined_hash));

    if (verify_det) {
        const BenchResult r2 = run_benchmark(seed, num_ticks, map_dim, ruleset_json);
        if (!r2.ok) {
            return 1;
        }
        if (r1.sim_hash != r2.sim_hash || r1.combined_hash != r2.combined_hash) {
            std::fprintf(stderr,
                         "Determinism MISMATCH! sim=(%016llx vs %016llx) combined=(%016llx vs %016llx)\n",
                         static_cast<unsigned long long>(r1.sim_hash),
                         static_cast<unsigned long long>(r2.sim_hash),
                         static_cast<unsigned long long>(r1.combined_hash),
                         static_cast<unsigned long long>(r2.combined_hash));
            return 1;
        }
        std::printf("  Determinism verified: PASS (sim=%016llx, combined=%016llx)\n",
                    static_cast<unsigned long long>(r1.sim_hash),
                    static_cast<unsigned long long>(r1.combined_hash));
    }

    return 0;
}
