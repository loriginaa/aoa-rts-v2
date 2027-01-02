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

std::string get_tmp_path(const char* filename) {
#ifdef AOA_TEST_TMP_DIR
    return std::string(AOA_TEST_TMP_DIR) + "/" + filename;
#else
    return std::string(filename);
#endif
}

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

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed ? seed : 1ULL) {}
    uint64_t next() noexcept {
        uint64_t x = s;
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        s = x;
        return x * 2685821657736338717ULL;
    }
    size_t pick(const std::vector<size_t>& v) noexcept {
        return v[static_cast<size_t>(next() % v.size())];
    }
};

std::vector<size_t> collect_bits_u32(uint32_t m, size_t limit) {
    std::vector<size_t> out;
    for (size_t i = 0u; i < limit; ++i) {
        if ((m & (1u << i)) != 0u) out.push_back(i);
    }
    return out;
}

std::vector<size_t> collect_bits_u64(uint64_t m, size_t limit) {
    std::vector<size_t> out;
    for (size_t i = 0u; i < limit; ++i) {
        if ((m & (1ULL << i)) != 0ULL) out.push_back(i);
    }
    return out;
}

std::vector<size_t> collect_bits_arr(const uint8_t* mask, size_t num_bits) {
    std::vector<size_t> out;
    for (size_t i = 0u; i < num_bits; ++i) {
        if (test_bit(mask, i)) out.push_back(i);
    }
    return out;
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
                       uint8_t param_u8,
                       uint8_t wall_len,
                       uint32_t target_id,
                       uint16_t tx,
                       uint16_t ty,
                       const std::vector<uint32_t>& sel) {
    AoaHumanCommand cmd{};
    cmd.exec_tick = aoa_get_tick(w);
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
    return aoa_submit_human_command(w, &cmd);
}

std::string make_fast_ruleset_json_with_cap(const char* map_name, uint32_t pop_cap) {
    std::string j;
    j.reserve(24576);
    j += "{\n";
    j += std::string("  \"map\": \"") + map_name + "\",\n";
    j += "  \"ruleset\": {\n";
    j += "    \"civ_id\": \"standard_universal_v1\",\n";
    j += "    \"start_food\": 60000,\n";
    j += "    \"start_wood\": 60000,\n";
    j += "    \"start_gold\": 60000,\n";
    j += "    \"start_stone\": 60000,\n";
    j += "    \"sacred_victory_ticks\": 9600,\n";
    j += "    \"wonder_victory_ticks\": 14400,\n";
    j += "    \"pop_hard_cap\": " + std::to_string(pop_cap) + ",\n";
    j += "    \"civ_trait_fx\": [1.0,1.0,1.0,1.0,1.0,1.0,1.0,1.0,1.0,1.0,1.0,1.0,1.0,0.0,1.0,0.0],\n";

    auto add_unit = [&](int slot, const char* id, int ec, int min_age, int trained_at, int pop,
                        int f, int w, int g, int s, int hp, int atk, int bonus, const char* cm,
                        int ma, int ra, int fa, int cd, const char* spd, const char* rng,
                        const char* mrng, const char* spl, const char* col, int los, int gcap,
                        int turn, int pack, int chg, const char* attrs, int req_t,
                        bool heavy, bool ranged, bool cav, bool siege, bool last = false) {
        char buf[1024];
        std::snprintf(buf, sizeof(buf),
            "      {\"slot\":%d,\"id\":\"%s\",\"entity_class\":%d,\"min_age\":%d,"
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

    j += "    \"units\": [\n";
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
    add_unit(12, "unit.mangonel", 11, 2, 9, 3, 0, 400, 200, 0, 240, 36, 0, "", 0, 10, 0, 80, "0.75", "8.0", "2.0", "1.5", "0.65", 9, 0, 0, 4, 0, "\"ATTR_PACK_UNPACK\",\"ATTR_FIRE_ARMOR\"", 255, false, true, false, true);
    add_unit(13, "unit.springald", 11, 2, 9, 3, 0, 250, 250, 0, 200, 30, 40, "\"COUNTER_ANTI_ARMOR\"", 0, 10, 0, 48, "0.875", "12.0", "0.0", "0.0", "0.65", 12, 0, 0, 4, 0, "\"ATTR_PACK_UNPACK\",\"ATTR_FIRE_ARMOR\"", 255, false, true, false, true);
    add_unit(14, "unit.trebuchet", 11, 2, 9, 3, 0, 400, 350, 0, 210, 50, 150, "\"COUNTER_ANTI_BUILDING\"", 0, 10, 0, 128, "0.625", "16.0", "4.0", "0.75", "0.65", 14, 0, 0, 4, 0, "\"ATTR_PACK_UNPACK\",\"ATTR_FIRE_ARMOR\"", 255, false, true, false, true);
    add_unit(15, "unit.bombard", 11, 3, 9, 3, 0, 400, 600, 0, 360, 85, 120, "\"COUNTER_ANTI_BUILDING\"", 0, 12, 0, 96, "0.625", "10.0", "0.0", "0.0", "0.65", 11, 0, 0, 4, 0, "\"ATTR_PACK_UNPACK\",\"ATTR_FIRE_ARMOR\"", 255, false, true, false, true);
    add_unit(16, "unit.trader", 12, 1, 11, 1, 0, 60, 60, 0, 90, 0, 0, "", 0, 0, 0, 24, "1.5", "0.0", "0.0", "0.0", "0.45", 6, 0, 0, 0, 0, "", 255, false, false, false, false);
    add_unit(17, "naval.fishing_boat", 13, 0, 14, 1, 0, 75, 0, 0, 120, 0, 0, "", 0, 2, 0, 24, "1.375", "0.0", "0.0", "0.0", "0.65", 7, 0, 2048, 0, 0, "\"ATTR_NAVAL\",\"ATTR_FIRE_ARMOR\"", 255, false, false, false, false);
    add_unit(18, "naval.trade_ship", 13, 1, 14, 2, 0, 100, 100, 0, 180, 0, 0, "", 0, 4, 0, 24, "1.5", "0.0", "0.0", "0.0", "0.65", 7, 0, 1024, 0, 0, "\"ATTR_NAVAL\",\"ATTR_FIRE_ARMOR\"", 255, false, false, false, false);
    add_unit(19, "naval.transport_ship", 14, 0, 14, 1, 0, 100, 0, 0, 250, 0, 0, "", 0, 4, 0, 24, "1.5", "5.0", "0.0", "0.0", "0.65", 7, 16, 1024, 0, 0, "\"ATTR_NAVAL\",\"ATTR_GARRISONABLE\",\"ATTR_MAN_THE_SAILS\",\"ATTR_FIRE_ARMOR\"", 255, false, false, false, false);
    add_unit(20, "naval.arrow_ship", 15, 1, 14, 3, 0, 120, 60, 0, 280, 14, 12, "\"COUNTER_ANTI_SHIP\"", 0, 5, 2, 32, "1.625", "6.0", "0.0", "0.0", "0.65", 8, 0, 2048, 0, 0, "\"ATTR_NAVAL\",\"ATTR_FIRE_ARMOR\"", 255, false, true, false, false);
    add_unit(21, "naval.demolition_ship", 15, 2, 14, 2, 0, 80, 80, 0, 170, 120, 100, "\"COUNTER_ANTI_SHIP\",\"COUNTER_ANTI_BUILDING\"", 0, 2, 0, 16, "1.875", "1.25", "0.0", "2.5", "0.65", 7, 0, 2048, 0, 0, "\"ATTR_NAVAL\",\"ATTR_DEMOLITION_BLAST\",\"ATTR_FIRE_ARMOR\"", 255, false, false, false, false);
    add_unit(22, "naval.war_galley", 15, 2, 14, 4, 0, 200, 200, 0, 480, 30, 25, "\"COUNTER_ANTI_SHIP\"", 0, 8, 3, 48, "1.25", "9.0", "0.0", "0.0", "0.65", 10, 0, 1024, 0, 0, "\"ATTR_NAVAL\",\"ATTR_FIRE_ARMOR\"", 255, true, true, false, false, true);
    j += "    ],\n";

    auto add_bldg = [&](int slot, const char* id, int ec, int fw, int fh,
                        int f, int w, int g, int s, int hp, int ma, int ra, int fa,
                        int los, int min_age, int gcap, int atk, const char* rng, int cd,
                        int pop_b, const char* attrs, int ir, int it, int is, int req_t, int sp_u,
                        bool last = false) {
        char buf[1024];
        std::snprintf(buf, sizeof(buf),
            "      {\"slot\":%d,\"id\":\"%s\",\"entity_class\":%d,\"footprint_w\":%d,\"footprint_h\":%d,"
            "\"cost\":[%d,%d,%d,%d],\"build_ticks\":1,\"max_hp\":%d,\"melee_armor\":%d,"
            "\"ranged_armor\":%d,\"fire_armor\":%d,\"los_radius\":%d,\"min_age\":%d,"
            "\"garrison_cap\":%d,\"attack_damage\":%d,\"attack_range\":%s,\"attack_cd_ticks\":%d,"
            "\"pop_bonus\":%d,\"attr_flags\":[%s],\"influence_radius\":%d,\"influence_type\":%d,"
            "\"influence_strength\":%d,\"req_tech_slot\":%d,\"spawns_unit_slot\":%d}%s\n",
            slot, id, ec, fw, fh, f, w, g, s, hp, ma, ra, fa, los, min_age, gcap, atk, rng, cd,
            pop_b, attrs, ir, it, is, req_t, sp_u, last ? "" : ",");
        j += buf;
    };

    j += "    \"buildings\": [\n";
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
    j += "    ],\n";

    auto add_tech = [&](int slot, const char* id, int at, int min_age, int req_t,
                        int f, int w, int g, int s, const char* fx, int val, int lm, bool last = false) {
        char buf[512];
        std::snprintf(buf, sizeof(buf),
            "      {\"slot\":%d,\"id\":\"%s\",\"researched_at_build_slot\":%d,\"min_age\":%d,"
            "\"req_tech_slot\":%d,\"cost\":[%d,%d,%d,%d],\"research_ticks\":1,"
            "\"effect_type\":\"%s\",\"effect_value\":%d,\"target_landmark_build_slot\":%d}%s\n",
            slot, id, at, min_age, req_t, f, w, g, s, fx, val, lm, last ? "" : ",");
        j += buf;
    };

    j += "    \"techs\": [\n";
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
    j += "    ]\n  }\n}\n";
    return j;
}

std::string make_fast_ruleset_json(const char* map_name) {
    return make_fast_ruleset_json_with_cap(map_name, 200u);
}

bool sample_and_submit_legal_action(AoaWorld* w,
                                    uint8_t p,
                                    Rng& rng,
                                    uint32_t& seen_verbs,
                                    uint32_t& seen_modes,
                                    int forced_verb = -1,
                                    bool force_spatial_dual = false) {
    AoaMaskStage1 m1{};
    EXPECT(aoa_mask_stage1(w, p, &m1) == AOA_OK);
    std::vector<size_t> verbs = collect_bits_u32(m1.verb_mask, AOA_NUM_VERBS);
    EXPECT(!verbs.empty());

    uint8_t verb = 0u;
    if (forced_verb >= 0 && (m1.verb_mask & (1u << static_cast<uint32_t>(forced_verb))) != 0u) {
        verb = static_cast<uint8_t>(forced_verb);
    } else {
        // Prefer verbs not seen yet so random loop covers diverse behaviors too
        std::vector<size_t> unseen;
        for (size_t v : verbs) {
            if ((seen_verbs & (1u << v)) == 0u && v != AOA_VERB_NO_OP) {
                unseen.push_back(v);
            }
        }
        verb = static_cast<uint8_t>(!unseen.empty() ? rng.pick(unseen) : rng.pick(verbs));
    }

    AoaStage1Choice s1{};
    s1.verb = verb;
    if (verb == AOA_VERB_BUILD_STRUCTURE) {
        auto bslots = collect_bits_u32(m1.build_slot_mask & ~((1u << 24) | (1u << 26)), AOA_MAX_BUILD_SLOTS);
        EXPECT(!bslots.empty());
        s1.catalog_slot = static_cast<uint8_t>(rng.pick(bslots));
    } else if (verb == AOA_VERB_BUILD_WALL) {
        auto wslots = collect_bits_u32(m1.build_slot_mask & ((1u << 24) | (1u << 26)), AOA_MAX_BUILD_SLOTS);
        EXPECT(!wslots.empty());
        s1.catalog_slot = static_cast<uint8_t>(rng.pick(wslots));
    } else if (verb == AOA_VERB_TRAIN_UNIT_X1 || verb == AOA_VERB_TRAIN_UNIT_X5) {
        auto tslots = collect_bits_u32(m1.train_slot_mask, AOA_MAX_TRAIN_SLOTS);
        EXPECT(!tslots.empty());
        s1.catalog_slot = static_cast<uint8_t>(rng.pick(tslots));
    } else if (verb == AOA_VERB_RESEARCH_TECH) {
        auto kslots = collect_bits_u64(m1.tech_slot_mask, AOA_MAX_TECH_SLOTS);
        EXPECT(!kslots.empty());
        s1.catalog_slot = static_cast<uint8_t>(rng.pick(kslots));
    } else if (verb == AOA_VERB_MARKET_EXCHANGE) {
        auto mops = collect_bits_u32(m1.market_op_mask, AOA_MARKET_OPS);
        EXPECT(!mops.empty());
        s1.catalog_slot = static_cast<uint8_t>(rng.pick(mops));
    }

    auto m2 = std::make_unique<AoaMaskStage2>();
    EXPECT(aoa_mask_stage2(w, p, &s1, m2.get()) == AOA_OK);
    auto modes = collect_bits_u32(m2->select_mode_mask, 6u);
    EXPECT(!modes.empty());

    // Prefer unseen select_modes when available
    std::vector<size_t> unseen_modes;
    for (size_t md : modes) {
        if ((seen_modes & (1u << md)) == 0u) unseen_modes.push_back(md);
    }
    const uint8_t smode = static_cast<uint8_t>(!unseen_modes.empty() ? rng.pick(unseen_modes) : rng.pick(modes));

    AoaStage2Choice s2{};
    s2.select_mode = smode;
    if (smode == AOA_SEL_SINGLE_ENTITY) {
        auto eslots = collect_bits_arr(m2->entity_slot_mask, AOA_MAX_ENTITIES);
        EXPECT(!eslots.empty());
        s2.src_entity_slot = static_cast<uint16_t>(rng.pick(eslots));
    } else if (smode == AOA_SEL_TYPE_IN_AREA) {
        auto clss = collect_bits_arr(m2->entity_class_mask, AOA_NUM_ENTITY_CLASSES);
        auto rads = collect_bits_u32(m2->area_radius_mask, AOA_NUM_AREA_RADII);
        auto xys = collect_bits_arr(m2->coarse_xy_mask, AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM);
        EXPECT(!clss.empty() && !rads.empty() && !xys.empty());
        s2.entity_class = static_cast<uint8_t>(rng.pick(clss));
        s2.area_radius_idx = static_cast<uint8_t>(rng.pick(rads));
        s2.coarse_xy = static_cast<uint16_t>(rng.pick(xys));
    } else if (smode == AOA_SEL_CONTROL_GROUP) {
        auto cgs = collect_bits_u32(m2->control_group_mask, AOA_NUM_CONTROL_GROUPS);
        EXPECT(!cgs.empty());
        s2.control_group_idx = static_cast<uint8_t>(rng.pick(cgs));
    }

    if (verb == AOA_VERB_BUILD_STRUCTURE || verb == AOA_VERB_BUILD_WALL) {
        auto bxys = collect_bits_arr(m2->coarse_xy_mask, AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM);
        EXPECT(!bxys.empty());
        s2.coarse_xy = static_cast<uint16_t>(rng.pick(bxys));
    }

    auto m3 = std::make_unique<AoaMaskStage3>();
    EXPECT(aoa_mask_stage3(w, p, &s1, &s2, m3.get()) == AOA_OK);

    AoaAiAction act{};
    act.exec_tick = aoa_get_tick(w) + AOA_AI_CMD_DELAY_TICKS;
    act.player_slot = p;
    act.verb = s1.verb;
    act.catalog_slot = s1.catalog_slot;
    act.select_mode = s2.select_mode;
    act.entity_class = s2.entity_class;
    act.area_radius_idx = s2.area_radius_idx;
    act.control_group_idx = s2.control_group_idx;
    act.src_entity_slot = s2.src_entity_slot;
    act.src_coarse_xy = s2.coarse_xy;
    act.wall_len = 1u;
    act.dst_entity_slot = UINT16_MAX;

    if (m3->fine_4x4_mask != 0u) {
        auto fs = collect_bits_u32(m3->fine_4x4_mask, 16u);
        act.fine_4x4_idx = static_cast<uint8_t>(rng.pick(fs));
    }
    if (verb == AOA_VERB_BUILD_WALL) {
        auto dirs = collect_bits_u32(m3->wall_dir_mask, AOA_WALL_DIRS);
        EXPECT(!dirs.empty());
        act.wall_dir = static_cast<uint8_t>(rng.pick(dirs));
        auto lens = collect_bits_u32(m3->wall_len_mask[act.wall_dir], AOA_WALL_MAX_LEN);
        EXPECT(!lens.empty());
        act.wall_len = static_cast<uint8_t>(rng.pick(lens) + 1u);
    }
    if (verb == AOA_VERB_SET_FORMATION) {
        auto fms = collect_bits_u32(m3->formation_mask, AOA_NUM_FORMATIONS);
        EXPECT(!fms.empty());
        act.formation_idx = static_cast<uint8_t>(rng.pick(fms));
    }
    if (verb == AOA_VERB_ASSIGN_CONTROL_GROUP) {
        auto dst_cgs = collect_bits_u32(m3->control_group_dst_mask, AOA_NUM_CONTROL_GROUPS);
        EXPECT(!dst_cgs.empty());
        act.dst_entity_slot = static_cast<uint16_t>(rng.pick(dst_cgs));
    }

    auto dst_ents = collect_bits_arr(m3->target_entity_slot_mask, AOA_MAX_ENTITIES);
    auto dst_xys = collect_bits_arr(m3->target_coarse_xy_mask, AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM);
    if (!dst_ents.empty() && !dst_xys.empty()) {
        if (force_spatial_dual || (rng.next() & 1u) != 0u) {
            act.dst_coarse_xy = static_cast<uint16_t>(rng.pick(dst_xys));
            // Deliberately test dst_entity_slot=0 disambiguation when 0 is NOT in target_entity_slot_mask
            if (force_spatial_dual && !test_bit(m3->target_entity_slot_mask, 0u)) {
                act.dst_entity_slot = 0u;
            }
        } else {
            act.dst_entity_slot = static_cast<uint16_t>(rng.pick(dst_ents));
        }
    } else if (!dst_ents.empty()) {
        act.dst_entity_slot = static_cast<uint16_t>(rng.pick(dst_ents));
    } else if (!dst_xys.empty()) {
        act.dst_coarse_xy = static_cast<uint16_t>(rng.pick(dst_xys));
    }

    const AoaStatus st = aoa_submit_ai_action(w, &act);
    if (st != AOA_OK) {
        std::fprintf(stderr,
                     "Illegal action on legal mask! verb=%u cat=%u smode=%u src_slot=%u "
                     "src_xy=%u dst_slot=%u dst_xy=%u fidx=%u wdir=%u wlen=%u -> %d\n",
                     act.verb, act.catalog_slot, act.select_mode, act.src_entity_slot,
                     act.src_coarse_xy, act.dst_entity_slot, act.dst_coarse_xy,
                     act.fine_4x4_idx, act.wall_dir, act.wall_len, static_cast<int>(st));
    }
    EXPECT(st == AOA_OK);
    seen_verbs |= (1u << verb);
    seen_modes |= (1u << smode);
    return st == AOA_OK;
}

void test_24_verbs_5_modes_wall_clip_and_negative_legality() {
    const std::string cfg = make_fast_ruleset_json("dry_arabia");
    AoaWorld* w = aoa_create(424242ULL, cfg.c_str(), 2u, 104u, 104u);
    EXPECT(w != nullptr);
    if (!w) return;

    auto obs0 = std::make_unique<AoaActorObs>();
    auto obs1 = std::make_unique<AoaActorObs>();
    uint32_t seen_verbs = 0u;
    uint32_t seen_modes = 0u;
    Rng rng(1337ULL);

    // Find P0 TC, P0 Scout, P0 Vils, P1 TC
    EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
    EXPECT(aoa_get_actor_obs(w, 1u, obs1.get()) == AOA_OK);

    uint32_t p0_tc = 0u;
    uint16_t p0_tc_x = 0u, p0_tc_y = 0u;
    uint32_t p0_scout = 0u;
    std::vector<uint32_t> p0_vils;
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs0->entity_ids[s] == 0u) break;
        if (fp16_to_float(obs0->entities_fp16[s][1]) > 0.5f) {
            if (fp16_to_float(obs0->entities_fp16[s][14]) > 0.5f && p0_tc == 0u) {
                p0_tc = obs0->entity_ids[s];
                p0_tc_x = static_cast<uint16_t>(fp16_to_float(obs0->entities_fp16[s][6]) * 256.0f);
                p0_tc_y = static_cast<uint16_t>(fp16_to_float(obs0->entities_fp16[s][7]) * 256.0f);
            } else if (fp16_to_float(obs0->entities_fp16[s][21]) > 0.5f && p0_scout == 0u) {
                p0_scout = obs0->entity_ids[s];
            } else if (fp16_to_float(obs0->entities_fp16[s][15]) > 0.5f) {
                p0_vils.push_back(obs0->entity_ids[s]);
            }
        }
    }
    uint16_t p1_tc_x = 0u, p1_tc_y = 0u;
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs1->entity_ids[s] == 0u) break;
        if (fp16_to_float(obs1->entities_fp16[s][1]) > 0.5f &&
            fp16_to_float(obs1->entities_fp16[s][14]) > 0.5f) {
            p1_tc_x = static_cast<uint16_t>(fp16_to_float(obs1->entities_fp16[s][6]) * 256.0f);
            p1_tc_y = static_cast<uint16_t>(fp16_to_float(obs1->entities_fp16[s][7]) * 256.0f);
            break;
        }
    }
    EXPECT(p0_tc != 0u && p0_scout != 0u && p0_vils.size() >= 6u);

    // Phase 1: Age up to Feudal (38) and Castle (40) via TC
    EXPECT(submit_human(w, 0u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, 0u, 0u, {p0_tc}) == AOA_OK);
    step_n(w, 3u);
    EXPECT(submit_human(w, 0u, AOA_VERB_RESEARCH_TECH, 40u, 0u, 0u, 0u, 0u, 0u, {p0_tc}) == AOA_OK);
    step_n(w, 3u);

    // Assign control group 1 to vils[0..1]
    EXPECT(submit_human(w, 0u, AOA_VERB_ASSIGN_CONTROL_GROUP, 0u, 1u, 0u, 0u, 0u, 0u,
                        {p0_vils[0], p0_vils[1]}) == AOA_OK);
    step_n(w, 2u);

    // Helper to build a structure near P0 TC using Stage2/Stage3 masks + human command
    auto build_struct_near = [&](uint8_t bslot, uint16_t ref_x, uint16_t ref_y) -> uint32_t {
        AoaMaskStage1 m1{};
        AoaMaskStage2 m2{};
        AoaStage1Choice s1{AOA_VERB_BUILD_STRUCTURE, bslot, {0u, 0u}};
        EXPECT(aoa_mask_stage1(w, 0u, &m1) == AOA_OK);
        if ((m1.build_slot_mask & (1u << bslot)) == 0u) {
            std::fprintf(stderr, "build_struct_near(%u): build_slot_mask=0x%08x\n",
                         bslot, m1.build_slot_mask);
            return 0u;
        }
        EXPECT(aoa_mask_stage2(w, 0u, &s1, &m2) == AOA_OK);
        EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);

        std::vector<std::pair<int, uint16_t>> cands;
        for (uint16_t cy = 0u; cy < obs0->map_h_coarse; ++cy) {
            for (uint16_t cx = 0u; cx < obs0->map_w_coarse; ++cx) {
                const uint16_t cxy = static_cast<uint16_t>(cy * AOA_SPATIAL_GRID_DIM + cx);
                if (!test_bit(m2.coarse_xy_mask, cxy)) continue;
                const int dx = static_cast<int>(cx * 4 + 2) - static_cast<int>(ref_x);
                const int dy = static_cast<int>(cy * 4 + 2) - static_cast<int>(ref_y);
                cands.emplace_back(dx * dx + dy * dy, cxy);
            }
        }
        std::sort(cands.begin(), cands.end());
        uint16_t chosen_cxy = UINT16_MAX;
        uint8_t chosen_fidx = 0u;
        for (const auto& c : cands) {
            AoaStage2Choice s2{};
            s2.select_mode = AOA_SEL_NONE;
            s2.coarse_xy = c.second;
            AoaMaskStage3 m3{};
            if (aoa_mask_stage3(w, 0u, &s1, &s2, &m3) != AOA_OK) continue;
            // Prefer fine_4x4_idx == 0 when spacing regular buildings so 1-tile walkways remain
            if (bslot != 27u && bslot != 29u && (m3.fine_4x4_mask & 1u) != 0u) {
                chosen_cxy = c.second;
                chosen_fidx = 0u;
                break;
            }
            for (uint8_t f = 0u; f < 16u; ++f) {
                if ((m3.fine_4x4_mask & (1u << f)) != 0u) {
                    chosen_cxy = c.second;
                    chosen_fidx = f;
                    break;
                }
            }
            if (chosen_cxy != UINT16_MAX && (bslot == 27u || bslot == 29u)) break;
        }
        if (chosen_cxy == UINT16_MAX) return 0u;
        const uint16_t tx = static_cast<uint16_t>((chosen_cxy % 64u) * 4u + (chosen_fidx % 4u));
        const uint16_t ty = static_cast<uint16_t>((chosen_cxy / 64u) * 4u + (chosen_fidx / 4u));

        std::vector<uint32_t> before_ids;
        for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            if (obs0->entity_ids[s] == 0u) break;
            before_ids.push_back(obs0->entity_ids[s]);
        }

        const AoaStatus st = submit_human(w, 0u, AOA_VERB_BUILD_STRUCTURE, bslot, 0u, 0u, 0u,
                                          tx, ty, {p0_vils[2]});
        if (st != AOA_OK) {
            std::fprintf(stderr, "build_struct_near(%u) submit_human failed: %d\n", bslot, static_cast<int>(st));
            return 0u;
        }
        if (bslot == 1u || bslot == 2u) {
            step_n(w, 60u);
            return 1u;
        }
        for (int wt = 0; wt < 180; ++wt) {
            step_n(w, 2u);
            EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
            for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
                const uint32_t eid = obs0->entity_ids[s];
                if (eid == 0u) break;
                if (std::find(before_ids.begin(), before_ids.end(), eid) == before_ids.end() &&
                    fp16_to_float(obs0->entities_fp16[s][1]) > 0.5f &&
                    fp16_to_float(obs0->entities_fp16[s][14]) > 0.5f &&
                    fp16_to_float(obs0->entities_fp16[s][30]) >= 0.99f) {
                    return eid;
                }
            }
        }
        std::fprintf(stderr, "build_struct_near(%u) timed out waiting for completion at (%u,%u)\n", bslot, tx, ty);
        return 0u;
    };

    // Build Houses (pop cap), Barracks (6), Blacksmith (10), Market (11), Monastery (12), Siege Workshop (9)
    build_struct_near(1u, p0_tc_x, p0_tc_y);
    build_struct_near(1u, p0_tc_x, p0_tc_y);
    const uint32_t brk_id = build_struct_near(6u, p0_tc_x, p0_tc_y);
    const uint32_t blk_id = build_struct_near(10u, p0_tc_x, p0_tc_y);
    const uint32_t mkt_id = build_struct_near(11u, p0_tc_x, p0_tc_y);
    const uint32_t mon_id = build_struct_near(12u, p0_tc_x, p0_tc_y);
    const uint32_t sws_id = build_struct_near(9u, p0_tc_x, p0_tc_y);
    EXPECT(brk_id != 0u && blk_id != 0u && mkt_id != 0u && mon_id != 0u && sws_id != 0u);

    // Research Siege Engineering (tech 12) at Blacksmith
    EXPECT(submit_human(w, 0u, AOA_VERB_RESEARCH_TECH, 12u, 0u, 0u, 0u, 0u, 0u, {blk_id}) == AOA_OK);
    step_n(w, 3u);

    // Train 2 Spearmen (2), 1 Siege Tower (11), 1 Mangonel (12), 1 Monk (9)
    EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X1, 2u, 0u, 0u, 0u, 0u, 0u, {brk_id}) == AOA_OK);
    EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X1, 2u, 0u, 0u, 0u, 0u, 0u, {brk_id}) == AOA_OK);
    EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X1, 11u, 0u, 0u, 0u, 0u, 0u, {sws_id}) == AOA_OK);
    EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X1, 12u, 0u, 0u, 0u, 0u, 0u, {sws_id}) == AOA_OK);
    EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X1, 9u, 0u, 0u, 0u, 0u, 0u, {mon_id}) == AOA_OK);
    step_n(w, 10u);

    // Build a Stone Wall line (slot 26) + Palisade Wall line (slot 24) + Stone Gate (slot 27) + Stone Ramp (slot 29)
    // First test BUILD_WALL prefix clipping via aoa_submit_ai_action with wall_len = 16 near TC!
    {
        AoaMaskStage1 m1{};
        EXPECT(aoa_mask_stage1(w, 0u, &m1) == AOA_OK);
        EXPECT((m1.verb_mask & (1u << AOA_VERB_BUILD_WALL)) != 0u);
        for (uint8_t wslot : {uint8_t(26u), uint8_t(24u)}) {
            EXPECT((m1.build_slot_mask & (1u << wslot)) != 0u);
            AoaStage1Choice s1{AOA_VERB_BUILD_WALL, wslot, {0u, 0u}};
            auto m2 = std::make_unique<AoaMaskStage2>();
            EXPECT(aoa_mask_stage2(w, 0u, &s1, m2.get()) == AOA_OK);
            EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
            // Pick closest open coarse_xy near P0 TC with >= 6 wall length in dir 0
            uint16_t chosen_cxy = UINT16_MAX;
            int best_d2 = 1000000;
            for (uint16_t cy = 1u; cy < obs0->map_h_coarse - 1u; ++cy) {
                for (uint16_t cx = 1u; cx < obs0->map_w_coarse - 1u; ++cx) {
                    const uint16_t cxy = static_cast<uint16_t>(cy * AOA_SPATIAL_GRID_DIM + cx);
                    if (!test_bit(m2->coarse_xy_mask, cxy) || obs0->spatial[3][cy][cx] < 220u) continue;
                    const int dx = static_cast<int>(cx * 4 + 2) - static_cast<int>(p0_tc_x);
                    const int dy = static_cast<int>(cy * 4 + 2) - static_cast<int>(p0_tc_y);
                    const int d2 = dx * dx + dy * dy;
                    if (d2 < best_d2) {
                        best_d2 = d2;
                        chosen_cxy = cxy;
                    }
                }
            }
            EXPECT(chosen_cxy != UINT16_MAX);
            if (chosen_cxy == UINT16_MAX) continue;
            AoaStage2Choice s2{};
            s2.select_mode = AOA_SEL_NONE;
            s2.coarse_xy = chosen_cxy;
            auto m3 = std::make_unique<AoaMaskStage3>();
            EXPECT(aoa_mask_stage3(w, 0u, &s1, &s2, m3.get()) == AOA_OK);
            uint8_t fidx = 0u;
            for (uint8_t f = 0u; f < 16u; ++f) {
                if ((m3->fine_4x4_mask & (1u << f)) != 0u) { fidx = f; break; }
            }
            uint8_t max_len = 1u;
            for (uint8_t l = 16u; l >= 1u; --l) {
                if ((m3->wall_len_mask[0] & (1u << (l - 1u))) != 0u) {
                    max_len = l;
                    break;
                }
            }
            AoaAiAction wact{};
            wact.exec_tick = aoa_get_tick(w) + AOA_AI_CMD_DELAY_TICKS;
            wact.player_slot = 0u;
            wact.verb = AOA_VERB_BUILD_WALL;
            wact.catalog_slot = wslot;
            wact.select_mode = AOA_SEL_NONE;
            wact.src_coarse_xy = chosen_cxy;
            wact.fine_4x4_idx = fidx;
            wact.wall_dir = 0u;
            wact.wall_len = max_len;
            EXPECT(aoa_submit_ai_action(w, &wact) == AOA_OK);
            seen_verbs |= (1u << AOA_VERB_BUILD_WALL);
            step_n(w, 120u);
        }
    }

    // Place Stone Gate (27) and Stone Ramp (29) on our Stone Wall so TOGGLE_GATE and CLIMB_WALL work
    const uint32_t gate_id = build_struct_near(27u, p0_tc_x, p0_tc_y);
    const uint32_t ramp_id = build_struct_near(29u, p0_tc_x, p0_tc_y);
    EXPECT(gate_id != 0u && ramp_id != 0u);

    // Garrison a villager into TC so UNGARRISON_OR_UNLOAD becomes legal!
    EXPECT(submit_human(w, 0u, AOA_VERB_GARRISON_OR_BOARD, 0u, 0u, 0u, p0_tc, 0u, 0u, {p0_vils[3]}) == AOA_OK);
    step_n(w, 25u);

    // Send Scout to mid-map to spot enemy + Relic, and send 1 Villager to build a Palisade near P1 TC
    // so enemy TC hits the wall/villager (making ATTACK_TARGET, REPAIR, and USE_UNIT_ABILITY wounded target legal!)
    const uint16_t mid_x = static_cast<uint16_t>((p0_tc_x + p1_tc_x) / 2u);
    const uint16_t mid_y = static_cast<uint16_t>((p0_tc_y + p1_tc_y) / 2u);
    EXPECT(submit_human(w, 0u, AOA_VERB_MOVE, 0u, 0u, 0u, 0u, mid_x, mid_y, {p0_scout}) == AOA_OK);
    // Also move 1 Spearman near P1 TC to take 1 arrow hit (hp < max_hp) and find a Relic for Monk
    uint32_t p0_monk = 0u;
    uint32_t p0_spear = 0u;
    EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs0->entity_ids[s] == 0u) break;
        if (fp16_to_float(obs0->entities_fp16[s][1]) > 0.5f) {
            if (fp16_to_float(obs0->entities_fp16[s][21]) > 0.5f &&
                obs0->entity_ids[s] != p0_scout && p0_monk == 0u) {
                p0_monk = obs0->entity_ids[s];
            } else if (fp16_to_float(obs0->entities_fp16[s][16]) > 0.5f &&
                       fp16_to_float(obs0->entities_fp16[s][18]) == 0.0f && p0_spear == 0u) {
                p0_spear = obs0->entity_ids[s];
            }
        }
    }
    EXPECT(p0_monk != 0u && p0_spear != 0u);

    // Move Spearman to 5 tiles from P1 TC to reveal enemy + take 1 hit (so ATTACK_TARGET, REPAIR,
    // and USE_UNIT_ABILITY wounded target are all legal!).
    const uint16_t probe_x = (p1_tc_x > 5u) ? static_cast<uint16_t>(p1_tc_x - 5u) : static_cast<uint16_t>(p1_tc_x + 5u);
    const uint16_t probe_y = p1_tc_y;
    EXPECT(submit_human(w, 0u, AOA_VERB_MOVE, 0u, 0u, 0u, 0u, probe_x, probe_y, {p0_spear}) == AOA_OK);
    // Also place a Palisade near probe_x, probe_y using p0_vils[4] so enemy TC damages the wall!
    EXPECT(submit_human(w, 0u, AOA_VERB_BUILD_STRUCTURE, 24u, 0u, 0u, 0u, probe_x, probe_y, {p0_vils[4]}) == AOA_OK);
    for (int t = 0; t < 350; ++t) {
        step_n(w, 2u);
        AoaMaskStage1 m1{};
        EXPECT(aoa_mask_stage1(w, 0u, &m1) == AOA_OK);
        if ((m1.verb_mask & (1u << AOA_VERB_ATTACK_TARGET)) != 0u &&
            (seen_verbs & (1u << AOA_VERB_ATTACK_TARGET)) == 0u) {
            EXPECT(sample_and_submit_legal_action(w, 0u, rng, seen_verbs, seen_modes, AOA_VERB_ATTACK_TARGET));
        }
        if ((m1.verb_mask & (1u << AOA_VERB_REPAIR)) != 0u) {
            break;
        }
    }

    // Locate a Relic via PrivilegedObs objective channel (Ch 23) + Monk Stage 3 mask -> pick up Relic!
    {
        auto priv = std::make_unique<AoaPrivilegedObs>();
        EXPECT(aoa_get_privileged_obs(w, priv.get()) == AOA_OK);
        std::vector<std::pair<uint16_t, uint16_t>> obj_tiles;
        for (uint16_t cy = 0u; cy < obs0->map_h_coarse; ++cy) {
            for (uint16_t cx = 0u; cx < obs0->map_w_coarse; ++cx) {
                if (priv->spatial_unmasked[23][cy][cx] > 0u) {
                    obj_tiles.emplace_back(static_cast<uint16_t>(cx * 4u + 2u),
                                           static_cast<uint16_t>(cy * 4u + 2u));
                }
            }
        }
        bool got_relic = false;
        for (const auto& pt : obj_tiles) {
            if (got_relic) break;
            EXPECT(submit_human(w, 0u, AOA_VERB_MOVE, 0u, 0u, 0u, 0u, pt.first, pt.second, {p0_scout}) == AOA_OK);
            step_n(w, 260u);
            EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
            uint16_t monk_slot = UINT16_MAX;
            for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
                if (obs0->entity_ids[s] == p0_monk) { monk_slot = s; break; }
            }
            if (monk_slot == UINT16_MAX) continue;
            AoaMaskStage1 m1{};
            EXPECT(aoa_mask_stage1(w, 0u, &m1) == AOA_OK);
            if ((m1.verb_mask & (1u << AOA_VERB_GATHER_OR_INTERACT)) == 0u) continue;
            AoaStage1Choice s1_g{AOA_VERB_GATHER_OR_INTERACT, 0u, {0u, 0u}};
            auto m2_g = std::make_unique<AoaMaskStage2>();
            EXPECT(aoa_mask_stage2(w, 0u, &s1_g, m2_g.get()) == AOA_OK);
            if (!test_bit(m2_g->entity_slot_mask, monk_slot)) continue;
            AoaStage2Choice s2_g{};
            s2_g.select_mode = AOA_SEL_SINGLE_ENTITY;
            s2_g.src_entity_slot = monk_slot;
            auto m3_g = std::make_unique<AoaMaskStage3>();
            EXPECT(aoa_mask_stage3(w, 0u, &s1_g, &s2_g, m3_g.get()) == AOA_OK);
            auto targets = collect_bits_arr(m3_g->target_entity_slot_mask, AOA_MAX_ENTITIES);
            if (targets.empty()) continue;

            const uint32_t relic_id = obs0->entity_ids[targets[0]];
            EXPECT(submit_human(w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, 0u, 0u,
                                relic_id, 0u, 0u, {p0_monk}) == AOA_OK);
            for (int t = 0; t < 500; ++t) {
                step_n(w, 2u);
                EXPECT(aoa_mask_stage1(w, 0u, &m1) == AOA_OK);
                if ((m1.verb_mask & (1u << AOA_VERB_CONVERT_WOLOLO)) != 0u) {
                    got_relic = true;
                    break;
                }
            }
        }
        EXPECT(got_relic);
    }

    // Train an extra Spearman and send it to spot P1 TC right before the 24-verb sampling loop
    // so ATTACK_TARGET (verb 3) is guaranteed legal!
    EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X1, 2u, 0u, 0u, 0u, 0u, 0u, {brk_id}) == AOA_OK);
    step_n(w, 5u);
    {
        uint32_t fresh_spear = 0u;
        EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
        for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            if (obs0->entity_ids[s] == 0u) break;
            if (fp16_to_float(obs0->entities_fp16[s][1]) > 0.5f &&
                fp16_to_float(obs0->entities_fp16[s][16]) > 0.5f &&
                fp16_to_float(obs0->entities_fp16[s][18]) == 0.0f &&
                obs0->entity_ids[s] > fresh_spear) {
                fresh_spear = obs0->entity_ids[s];
            }
        }
        if (fresh_spear != 0u) {
            const uint16_t spot_x = (p1_tc_x > 4u) ? static_cast<uint16_t>(p1_tc_x - 4u) : static_cast<uint16_t>(p1_tc_x + 4u);
            EXPECT(submit_human(w, 0u, AOA_VERB_MOVE, 0u, 0u, 0u, 0u, spot_x, p1_tc_y, {fresh_spear}) == AOA_OK);
            for (int t = 0; t < 300; ++t) {
                step_n(w, 2u);
                AoaMaskStage1 m1{};
                EXPECT(aoa_mask_stage1(w, 0u, &m1) == AOA_OK);
                if ((m1.verb_mask & (1u << AOA_VERB_ATTACK_TARGET)) != 0u) {
                    EXPECT(sample_and_submit_legal_action(w, 0u, rng, seen_verbs, seen_modes, AOA_VERB_ATTACK_TARGET));
                    step_n(w, 2u);
                    break;
                }
            }
        }
    }

    // Explicitly sample every legal verb available and verify 0 AOA_ERR_ILLEGAL_ACTION across 2,500 iterations!
    for (int v = 0; v < static_cast<int>(AOA_NUM_VERBS); ++v) {
        AoaMaskStage1 m1{};
        EXPECT(aoa_mask_stage1(w, 0u, &m1) == AOA_OK);
        if ((m1.verb_mask & (1u << v)) != 0u) {
            EXPECT(sample_and_submit_legal_action(w, 0u, rng, seen_verbs, seen_modes, v,
                                                  (v == AOA_VERB_GATHER_OR_INTERACT || v == AOA_VERB_USE_UNIT_ABILITY)));
            step_n(w, 5u);
        }
    }

    // Run 2,500 randomized legal 3-stage sampling iterations across both players!
    for (int iter = 0; iter < 2500; ++iter) {
        const uint8_t p = static_cast<uint8_t>(iter & 1);
        uint32_t dummy_v = seen_verbs;
        uint32_t dummy_m = seen_modes;
        if (p == 0u) {
            EXPECT(sample_and_submit_legal_action(w, p, rng, seen_verbs, seen_modes));
        } else {
            EXPECT(sample_and_submit_legal_action(w, p, rng, dummy_v, dummy_m));
        }
        if ((iter % 4) == 3) {
            step_n(w, 1u);
        }
    }

    // Verify ALL 24 verbs (0..23) and ALL 6 select modes (0..5) were exercised!
    if (seen_verbs != 0xFFFFFFu) {
        std::fprintf(stderr, "Missing verbs in 24-verb test: seen_verbs=0x%06x\n", seen_verbs);
    }
    EXPECT(seen_verbs == 0xFFFFFFu);
    if (seen_modes != 0x3Fu) {
        std::fprintf(stderr, "Missing select modes: seen_modes=0x%02x\n", seen_modes);
    }
    EXPECT(seen_modes == 0x3Fu);

    // Negative legality checks
    {
        AoaMaskStage1 m1{};
        EXPECT(aoa_mask_stage1(w, 0u, &m1) == AOA_OK);

        // 1. Mismatched BUILD_WALL with non-wall slot (0 = TC) -> AOA_ERR_ILLEGAL_ACTION
        AoaAiAction bad{};
        bad.exec_tick = aoa_get_tick(w) + AOA_AI_CMD_DELAY_TICKS;
        bad.player_slot = 0u;
        bad.verb = AOA_VERB_BUILD_WALL;
        bad.catalog_slot = 0u;
        bad.select_mode = AOA_SEL_NONE;
        bad.wall_dir = 0u;
        bad.wall_len = 1u;
        EXPECT(aoa_submit_ai_action(w, &bad) == AOA_ERR_ILLEGAL_ACTION);

        // 2. Mismatched BUILD_STRUCTURE with wall slot (24 = Palisade) -> AOA_ERR_ILLEGAL_ACTION
        bad.verb = AOA_VERB_BUILD_STRUCTURE;
        bad.catalog_slot = 24u;
        EXPECT(aoa_submit_ai_action(w, &bad) == AOA_ERR_ILLEGAL_ACTION);

        // 3. TRAIN_UNIT_X1 with AOA_SEL_NONE (must be SINGLE_ENTITY) -> AOA_ERR_ILLEGAL_ACTION
        if (m1.train_slot_mask != 0u) {
            auto ts = collect_bits_u32(m1.train_slot_mask, AOA_MAX_TRAIN_SLOTS);
            bad.verb = AOA_VERB_TRAIN_UNIT_X1;
            bad.catalog_slot = static_cast<uint8_t>(ts[0]);
            bad.select_mode = AOA_SEL_NONE;
            EXPECT(aoa_submit_ai_action(w, &bad) == AOA_ERR_ILLEGAL_ACTION);

            // 4. TRAIN_UNIT_X1 with unpopulated entity slot (447 or non-matching) -> AOA_ERR_ILLEGAL_ACTION
            bad.select_mode = AOA_SEL_SINGLE_ENTITY;
            bad.src_entity_slot = 447u;
            EXPECT(aoa_submit_ai_action(w, &bad) == AOA_ERR_ILLEGAL_ACTION);
        }

        // 5. SET_FORMATION with AOA_SEL_NONE -> AOA_ERR_ILLEGAL_ACTION
        bad.verb = AOA_VERB_SET_FORMATION;
        bad.catalog_slot = 0u;
        bad.select_mode = AOA_SEL_NONE;
        bad.formation_idx = 0u;
        EXPECT(aoa_submit_ai_action(w, &bad) == AOA_ERR_ILLEGAL_ACTION);

        // 6. MOVE to out-of-bounds coarse_xy -> AOA_ERR_ILLEGAL_ACTION
        bad.verb = AOA_VERB_MOVE;
        bad.select_mode = AOA_SEL_IDLE_VILLAGER;
        bad.dst_coarse_xy = 63u * 64u + 63u; // OOB for 104x104 (26x26)
        EXPECT(aoa_submit_ai_action(w, &bad) == AOA_ERR_ILLEGAL_ACTION);

        // 7. BUILD_WALL with wall_len = 0 -> AOA_ERR_ILLEGAL_ACTION
        if ((m1.verb_mask & (1u << AOA_VERB_BUILD_WALL)) != 0u) {
            bad.verb = AOA_VERB_BUILD_WALL;
            bad.catalog_slot = 24u;
            bad.select_mode = AOA_SEL_NONE;
            bad.wall_len = 0u;
            EXPECT(aoa_submit_ai_action(w, &bad) == AOA_ERR_ILLEGAL_ACTION);
        }
    }

    aoa_destroy(w);
}

void test_water_layer_constraints_on_archipelago() {
    const std::string cfg = make_fast_ruleset_json("archipelago");
    AoaWorld* w = aoa_create(999ULL, cfg.c_str(), 2u, 104u, 104u);
    EXPECT(w != nullptr);
    if (!w) return;

    auto obs = std::make_unique<AoaActorObs>();
    EXPECT(aoa_get_actor_obs(w, 0u, obs.get()) == AOA_OK);

    // Find a Villager, Scout, and TC coords, explore island rim until Dock placement is available
    uint32_t vil_id = 0u;
    uint32_t scout_id = 0u;
    uint16_t tc_x = 52u;
    uint16_t tc_y = 52u;
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs->entity_ids[s] == 0u) break;
        if (fp16_to_float(obs->entities_fp16[s][1]) > 0.5f) {
            if (fp16_to_float(obs->entities_fp16[s][14]) > 0.5f) {
                tc_x = static_cast<uint16_t>(fp16_to_float(obs->entities_fp16[s][6]) * 256.0f);
                tc_y = static_cast<uint16_t>(fp16_to_float(obs->entities_fp16[s][7]) * 256.0f);
            } else if (fp16_to_float(obs->entities_fp16[s][15]) > 0.5f && vil_id == 0u) {
                vil_id = obs->entity_ids[s];
            } else if (fp16_to_float(obs->entities_fp16[s][21]) > 0.5f && scout_id == 0u) {
                scout_id = obs->entity_ids[s];
            }
        }
    }
    EXPECT(vil_id != 0u && scout_id != 0u);

    AoaStage1Choice s1_dock{AOA_VERB_BUILD_STRUCTURE, 14u, {0u, 0u}};
    auto m2 = std::make_unique<AoaMaskStage2>();
    std::vector<size_t> dock_cands;
    static constexpr int kShoreOffsets[][2] = {
        {12, 0}, {-12, 0}, {0, 12}, {0, -12}, {10, 10}, {-10, -10}, {10, -10}, {-10, 10}
    };
    for (const auto& off : kShoreOffsets) {
        const uint16_t wx = static_cast<uint16_t>(std::max(2, std::min(101, static_cast<int>(tc_x) + off[0])));
        const uint16_t wy = static_cast<uint16_t>(std::max(2, std::min(101, static_cast<int>(tc_y) + off[1])));
        EXPECT(submit_human(w, 0u, AOA_VERB_MOVE, 0u, 0u, 0u, 0u, wx, wy, {scout_id}) == AOA_OK);
        step_n(w, 80u);
        AoaMaskStage1 m1{};
        EXPECT(aoa_mask_stage1(w, 0u, &m1) == AOA_OK);
        if ((m1.build_slot_mask & (1u << 14)) != 0u) {
            EXPECT(aoa_mask_stage2(w, 0u, &s1_dock, m2.get()) == AOA_OK);
            dock_cands = collect_bits_arr(m2->coarse_xy_mask, AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM);
            if (!dock_cands.empty()) break;
        }
    }
    EXPECT(!dock_cands.empty());
    if (dock_cands.empty()) {
        aoa_destroy(w);
        return;
    }
    AoaStage2Choice s2_dock{};
    s2_dock.select_mode = AOA_SEL_NONE;
    s2_dock.coarse_xy = static_cast<uint16_t>(dock_cands[0]);
    auto m3 = std::make_unique<AoaMaskStage3>();
    EXPECT(aoa_mask_stage3(w, 0u, &s1_dock, &s2_dock, m3.get()) == AOA_OK);
    auto fbits = collect_bits_u32(m3->fine_4x4_mask, 16u);
    EXPECT(!fbits.empty());
    const uint16_t dtx = static_cast<uint16_t>((s2_dock.coarse_xy % 64u) * 4u + (fbits[0] % 4u));
    const uint16_t dty = static_cast<uint16_t>((s2_dock.coarse_xy / 64u) * 4u + (fbits[0] / 4u));
    EXPECT(submit_human(w, 0u, AOA_VERB_BUILD_STRUCTURE, 14u, 0u, 0u, 0u, dtx, dty, {vil_id}) == AOA_OK);
    step_n(w, 160u);

    // Find Dock, train Transport Ship (19)
    EXPECT(aoa_get_actor_obs(w, 0u, obs.get()) == AOA_OK);
    uint32_t dock_id = 0u;
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs->entity_ids[s] == 0u) break;
        if (fp16_to_float(obs->entities_fp16[s][1]) > 0.5f &&
            fp16_to_float(obs->entities_fp16[s][14]) > 0.5f &&
            obs->entity_ids[s] > dock_id) {
            dock_id = obs->entity_ids[s];
        }
    }
    EXPECT(dock_id != 0u);
    EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X1, 19u, 0u, 0u, 0u, 0u, 0u, {dock_id}) == AOA_OK);
    step_n(w, 5u);

    // Locate Transport Ship slot and check MOVE Stage 3 mask respects Water layer!
    EXPECT(aoa_get_actor_obs(w, 0u, obs.get()) == AOA_OK);
    uint16_t ship_slot = UINT16_MAX;
    uint32_t ship_id = 0u;
    for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs->entity_ids[s] == 0u) break;
        if (fp16_to_float(obs->entities_fp16[s][1]) > 0.5f &&
            fp16_to_float(obs->entities_fp16[s][20]) > 0.5f) {
            ship_slot = s;
            ship_id = obs->entity_ids[s];
            break;
        }
    }
    EXPECT(ship_slot != UINT16_MAX);
    if (ship_slot != UINT16_MAX) {
        AoaStage1Choice s1_mv{AOA_VERB_MOVE, 0u, {0u, 0u}};
        AoaStage2Choice s2_mv{};
        s2_mv.select_mode = AOA_SEL_SINGLE_ENTITY;
        s2_mv.src_entity_slot = ship_slot;
        EXPECT(aoa_mask_stage2(w, 0u, &s1_mv, m2.get()) == AOA_OK);
        EXPECT(aoa_mask_stage3(w, 0u, &s1_mv, &s2_mv, m3.get()) == AOA_OK);
        auto priv = std::make_unique<AoaPrivilegedObs>();
        EXPECT(aoa_get_privileged_obs(w, priv.get()) == AOA_OK);
        // Ship MOVE target_coarse_xy_mask must NOT allow pure-land cells (priv water_cnt Ch 3 == 0)
        for (uint16_t cy = 0u; cy < obs->map_h_coarse; ++cy) {
            for (uint16_t cx = 0u; cx < obs->map_w_coarse; ++cx) {
                const uint16_t cxy = static_cast<uint16_t>(cy * AOA_SPATIAL_GRID_DIM + cx);
                if (test_bit(m3->target_coarse_xy_mask, cxy)) {
                    EXPECT(priv->spatial_unmasked[3][cy][cx] > 0u);
                }
            }
        }

        // Board Villager onto Transport Ship & test UNGARRISON_OR_UNLOAD beach constraint
        EXPECT(submit_human(w, 0u, AOA_VERB_GARRISON_OR_BOARD, 0u, 0u, 0u, ship_id, 0u, 0u, {vil_id}) == AOA_OK);
        step_n(w, 40u);
        uint32_t sv = 0u;
        uint32_t sm = 0u;
        Rng rng(77ULL);
        AoaMaskStage1 m1{};
        EXPECT(aoa_mask_stage1(w, 0u, &m1) == AOA_OK);
        if ((m1.verb_mask & (1u << AOA_VERB_UNGARRISON_OR_UNLOAD)) != 0u) {
            EXPECT(sample_and_submit_legal_action(w, 0u, rng, sv, sm, AOA_VERB_UNGARRISON_OR_UNLOAD));
            step_n(w, 20u);
        }
    }

    aoa_destroy(w);
}

void test_aoarep_capi_roundtrip() {
    const std::string cfg = make_fast_ruleset_json("dry_arabia");
    const std::string rep_path = get_tmp_path("test_capi_masks_replay_rt.aoarep");

    AoaWorld* w_rec = aoa_create(0xCAFEBABE12345678ULL, cfg.c_str(), 2u, 104u, 104u);
    EXPECT(w_rec != nullptr);
    if (!w_rec) return;

    EXPECT(aoa_replay_start_record(w_rec) == AOA_OK);

    std::vector<uint64_t> hashes;
    constexpr uint32_t kTicks = 240u;
    hashes.reserve(kTicks + 1u);
    hashes.push_back(aoa_state_hash(w_rec));

    // Record mixed AI actions (via 3-stage masks) and human commands
    Rng rng(9001ULL);
    uint32_t sv = 0u;
    uint32_t sm = 0u;
    for (uint32_t t = 0u; t < kTicks; ++t) {
        for (uint8_t p = 0u; p < 2u; ++p) {
            if (aoa_is_ai_decision_tick(t, p)) {
                EXPECT(sample_and_submit_legal_action(w_rec, p, rng, sv, sm));
            }
        }
        if (t == 10u) {
            EXPECT(submit_human(w_rec, 0u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, 0u, 0u, {}) == AOA_OK);
        }
        EXPECT(aoa_step_tick(w_rec) == AOA_OK);
        hashes.push_back(aoa_state_hash(w_rec));
    }

    EXPECT(aoa_replay_stop_and_save(w_rec, rep_path.c_str()) == AOA_OK);
    aoa_destroy(w_rec);

    // Negative check: mismatched seed world fails aoa_replay_step_next with AOA_ERR_INVALID_ARG
    {
        AoaReplay* bad_r = aoa_replay_open(rep_path.c_str());
        AoaWorld* bad_w = aoa_create(0xDEADBEEFULL, cfg.c_str(), 2u, 104u, 104u);
        EXPECT(bad_r != nullptr && bad_w != nullptr);
        if (bad_r && bad_w) {
            uint8_t eof = 0u;
            EXPECT(aoa_replay_step_next(bad_r, bad_w, &eof) == AOA_ERR_INVALID_ARG);
        }
        aoa_replay_close(bad_r);
        aoa_destroy(bad_w);
    }

    // Play back twice on fresh worlds and verify bit-identical hash at EVERY tick!
    for (int run = 0; run < 2; ++run) {
        AoaReplay* r = aoa_replay_open(rep_path.c_str());
        AoaWorld* w_play = aoa_create(0xCAFEBABE12345678ULL, cfg.c_str(), 2u, 104u, 104u);
        EXPECT(r != nullptr && w_play != nullptr);
        if (r && w_play) {
            EXPECT(aoa_state_hash(w_play) == hashes[0]);
            for (uint32_t t = 0u; t < kTicks; ++t) {
                uint8_t eof = 0u;
                EXPECT(aoa_replay_step_next(r, w_play, &eof) == AOA_OK);
                EXPECT(aoa_get_tick(w_play) == t + 1u);
                EXPECT(aoa_state_hash(w_play) == hashes[t + 1u]);
                EXPECT(eof == ((t + 1u == kTicks) ? 1u : 0u));
            }
        }
        aoa_replay_close(r);
        aoa_destroy(w_play);
    }

    std::remove(rep_path.c_str());
}

int32_t find_entity_slot(const AoaActorObs& obs, uint32_t eid) noexcept {
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs.entity_ids[s] == 0u) break;
        if (obs.entity_ids[s] == eid) return static_cast<int32_t>(s);
    }
    return -1;
}

bool mask_has_any_bit(const uint8_t* mask, size_t num_bytes) noexcept {
    for (size_t i = 0u; i < num_bytes; ++i) {
        if (mask[i] != 0u) return true;
    }
    return false;
}

void run_market_truncation_scenario(bool mkt1_before_houses) {
    const std::string cfg = make_fast_ruleset_json_with_cap("dry_arabia", 600u);
    AoaWorld* w = aoa_create(555123ULL, cfg.c_str(), 2u, 104u, 104u);
    EXPECT(w != nullptr);
    if (!w) return;

    auto obs0 = std::make_unique<AoaActorObs>();
    EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);

    uint32_t tc_id = 0u;
    uint16_t tc_x = 0u, tc_y = 0u;
    uint32_t scout_id = 0u;
    std::vector<uint32_t> start_vils;
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs0->entity_ids[s] == 0u) break;
        if (fp16_to_float(obs0->entities_fp16[s][1]) > 0.5f) {
            if (fp16_to_float(obs0->entities_fp16[s][14]) > 0.5f && tc_id == 0u) {
                tc_id = obs0->entity_ids[s];
                tc_x = static_cast<uint16_t>(fp16_to_float(obs0->entities_fp16[s][6]) * 256.0f);
                tc_y = static_cast<uint16_t>(fp16_to_float(obs0->entities_fp16[s][7]) * 256.0f);
            } else if (fp16_to_float(obs0->entities_fp16[s][21]) > 0.5f && scout_id == 0u) {
                scout_id = obs0->entity_ids[s];
            } else if (fp16_to_float(obs0->entities_fp16[s][15]) > 0.5f) {
                start_vils.push_back(obs0->entity_ids[s]);
            }
        }
    }
    EXPECT(tc_id != 0u && scout_id != 0u && start_vils.size() >= 6u);

    // Age up to Feudal (tech 38) so Market (11) and Trader (16) unlock.
    EXPECT(submit_human(w, 0u, AOA_VERB_RESEARCH_TECH, 38u, 0u, 0u, 0u, 0u, 0u, {tc_id}) == AOA_OK);
    step_n(w, 3u);

    // Explore across P0's side of the map so plenty of open cells are available for Houses/Barracks/Mills/Markets.
    static constexpr uint16_t kExploreWaypoints[][2] = {
        {26u, 52u}, {52u, 26u}, {52u, 52u}, {26u, 26u},
        {78u, 52u}, {78u, 26u}, {26u, 78u}, {78u, 78u}
    };
    for (const auto& wp : kExploreWaypoints) {
        EXPECT(submit_human(w, 0u, AOA_VERB_MOVE, 0u, 0u, 0u, 0u, wp[0], wp[1], {scout_id}) == AOA_OK);
        step_n(w, 160u);
    }
    EXPECT(submit_human(w, 0u, AOA_VERB_MOVE, 0u, 0u, 0u, 0u, tc_x, tc_y, {scout_id}) == AOA_OK);
    step_n(w, 160u);
    EXPECT(submit_human(w, 0u, AOA_VERB_STOP_OR_HOLD, 0u, 0u, 0u, 0u, 0u, 0u, {scout_id}) == AOA_OK);
    step_n(w, 2u);

    std::vector<uint8_t> used_cxy(AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM, 0u);
    auto place_spaced_buildings = [&](uint8_t bslot, int count, const std::vector<uint32_t>& builders,
                                      bool wait_built, bool expect_in_slots) -> std::vector<uint32_t> {
        std::vector<uint32_t> before_ids;
        EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
        for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            if (obs0->entity_ids[s] == 0u) break;
            before_ids.push_back(obs0->entity_ids[s]);
        }

        AoaMaskStage1 m1{};
        AoaMaskStage2 m2{};
        AoaStage1Choice s1{AOA_VERB_BUILD_STRUCTURE, bslot, {0u, 0u}};
        EXPECT(aoa_mask_stage1(w, 0u, &m1) == AOA_OK);
        EXPECT((m1.build_slot_mask & (1u << bslot)) != 0u);
        EXPECT(aoa_mask_stage2(w, 0u, &s1, &m2) == AOA_OK);

        std::vector<std::pair<int, uint16_t>> cands;
        const int tc_cx = static_cast<int>(tc_x / 4u);
        const int tc_cy = static_cast<int>(tc_y / 4u);
        for (int cy = 1; cy < obs0->map_h_coarse - 1; ++cy) {
            for (int cx = 1; cx < obs0->map_w_coarse - 1; ++cx) {
                const uint16_t cxy = static_cast<uint16_t>(cy * AOA_SPATIAL_GRID_DIM + cx);
                if (used_cxy[cxy] || !test_bit(m2.coarse_xy_mask, cxy)) continue;
                if (obs0->spatial[3][cy][cx] < 224u) continue;
                const int dx = cx - tc_cx;
                const int dy = cy - tc_cy;
                cands.emplace_back(dx * dx + dy * dy, cxy);
            }
        }
        std::sort(cands.begin(), cands.end());

        std::vector<uint16_t> placed_cxys;
        int placed = 0;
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
            const uint32_t b_id = builders[static_cast<size_t>(placed) % builders.size()];
            if (submit_human(w, 0u, AOA_VERB_BUILD_STRUCTURE, bslot, 0u, 0u, 0u,
                             static_cast<uint16_t>(cx * 4u + static_cast<uint16_t>(fidx % 4)),
                             static_cast<uint16_t>(cy * 4u + static_cast<uint16_t>(fidx / 4)),
                             {b_id}) == AOA_OK) {
                used_cxy[cxy] = 1u;
                placed_cxys.push_back(cxy);
                ++placed;
            }
        }
        EXPECT(placed == count);

        std::vector<uint32_t> created;
        if (wait_built) {
            if (expect_in_slots) {
                for (int wt = 0; wt < 600; ++wt) {
                    step_n(w, 2u);
                    EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
                    created.clear();
                    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
                        const uint32_t eid = obs0->entity_ids[s];
                        if (eid == 0u) break;
                        if (std::find(before_ids.begin(), before_ids.end(), eid) == before_ids.end() &&
                            fp16_to_float(obs0->entities_fp16[s][1]) > 0.5f &&
                            fp16_to_float(obs0->entities_fp16[s][14]) > 0.5f &&
                            fp16_to_float(obs0->entities_fp16[s][30]) >= 0.99f) {
                            created.push_back(eid);
                        }
                    }
                    if (static_cast<int>(created.size()) >= count) break;
                }
                EXPECT(static_cast<int>(created.size()) >= count);
            } else {
                // Houses (def_idx=1) are excluded from actor_slots: wait until spatial[25] (blueprints)
                // clears and spatial[22] (house_self_tiles) populates at all placed cells.
                bool all_built = false;
                for (int wt = 0; wt < 600; ++wt) {
                    step_n(w, 2u);
                    EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
                    bool any_bp = false;
                    bool all_house = true;
                    for (uint16_t cxy : placed_cxys) {
                        const uint16_t cx = static_cast<uint16_t>(cxy % AOA_SPATIAL_GRID_DIM);
                        const uint16_t cy = static_cast<uint16_t>(cxy / AOA_SPATIAL_GRID_DIM);
                        if (obs0->spatial[25][cy][cx] > 0u) any_bp = true;
                        if (obs0->spatial[22][cy][cx] == 0u) all_house = false;
                    }
                    if (!any_bp && all_house) {
                        all_built = true;
                        break;
                    }
                }
                EXPECT(all_built);
            }
        }
        return created;
    };

    auto collect_vils = [&]() {
        EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
        std::vector<uint32_t> vils;
        for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t eid = obs0->entity_ids[s];
            if (eid == 0u) break;
            if (fp16_to_float(obs0->entities_fp16[s][1]) > 0.5f &&
                fp16_to_float(obs0->entities_fp16[s][15]) > 0.5f) {
                vils.push_back(eid);
            }
        }
        return vils;
    };

    // Wave 1: 1 House -> train 10 Villagers -> build 10 Houses -> train 45 Villagers (~60 Vils).
    place_spaced_buildings(1u, 1, {start_vils[0]}, true, false);
    for (int i = 0; i < 2; ++i) {
        EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X5, 0u, 0u, 0u, 0u, 0u, 0u, {tc_id}) == AOA_OK);
    }
    step_n(w, 15u);

    auto vils = collect_vils();
    EXPECT(vils.size() >= 14u);
    place_spaced_buildings(1u, 10, vils, true, false);
    for (int i = 0; i < 9; ++i) {
        EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X5, 0u, 0u, 0u, 0u, 0u, 0u, {tc_id}) == AOA_OK);
    }
    step_n(w, 60u);

    vils = collect_vils();
    EXPECT(vils.size() >= 50u);

    // Wave 3: 35 more Houses (total 46 Houses -> pop_cap = 470 > 448).
    place_spaced_buildings(1u, 35, vils, true, false);
    step_n(w, 10u);

    // Build 4 Barracks (slot 6) for fast Spearman training.
    const std::vector<uint32_t> barracks = place_spaced_buildings(6u, 4, vils, true, true);
    EXPECT(barracks.size() == 4u);

    // Build mkt_early (Tier 4), then 5 Mills (slot 3, Tier 4 spacer in actor_slots so there is
    // a 5-slot window between mkt_early and mkt_late), then mkt_late (Tier 4).
    const std::vector<uint32_t> early_mkt_vec = place_spaced_buildings(11u, 1, {vils[0]}, true, true);
    EXPECT(early_mkt_vec.size() == 1u);

    const std::vector<uint32_t> spacer_mills = place_spaced_buildings(3u, 5, vils, true, true);
    EXPECT(spacer_mills.size() == 5u);

    const std::vector<uint32_t> late_mkt_vec = place_spaced_buildings(11u, 1, {vils[1]}, true, true);
    EXPECT(late_mkt_vec.size() == 1u);

    if (barracks.empty() || early_mkt_vec.empty() || late_mkt_vec.empty()) {
        aoa_destroy(w);
        return;
    }

    const uint32_t mkt_early_id = early_mkt_vec[0];
    const uint32_t mkt_late_id = late_mkt_vec[0];

    const uint32_t mkt1_id = mkt1_before_houses ? mkt_early_id : mkt_late_id;
    const uint32_t mkt2_id = mkt1_before_houses ? mkt_late_id : mkt_early_id;
    const uint32_t trader_home_mkt_id = mkt1_before_houses ? mkt2_id : mkt1_id;

    // Train 1 Trader at trader_home_mkt_id.
    EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X1, 16u, 0u, 0u, 0u, 0u, 0u, {trader_home_mkt_id}) == AOA_OK);
    step_n(w, 5u);

    EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
    uint32_t trader_id = 0u;
    for (uint32_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
        if (obs0->entity_ids[s] == 0u) break;
        if (fp16_to_float(obs0->entities_fp16[s][1]) > 0.5f &&
            fp16_to_float(obs0->entities_fp16[s][15]) > 0.5f &&
            fp16_to_float(obs0->entities_fp16[s][13]) > 0.5f) {
            // Trader has f[15]=1, f[13]=1, and is not one of the villagers.
            if (std::find(vils.begin(), vils.end(), obs0->entity_ids[s]) == vils.end()) {
                trader_id = obs0->entity_ids[s];
                break;
            }
        }
    }
    EXPECT(trader_id != 0u);

    auto verify_trader_masks = [&](bool both_expected_in_slots) {
        EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
        const int32_t trader_slot_i = find_entity_slot(*obs0, trader_id);
        const int32_t mkt1_slot_i = find_entity_slot(*obs0, mkt1_id);
        const int32_t mkt2_slot_i = find_entity_slot(*obs0, mkt2_id);
        EXPECT(trader_slot_i >= 0);
        if (trader_slot_i < 0) return;
        const uint16_t trader_slot = static_cast<uint16_t>(trader_slot_i);

        AoaMaskStage1 m1{};
        EXPECT(aoa_mask_stage1(w, 0u, &m1) == AOA_OK);
        if (both_expected_in_slots) {
            EXPECT(mkt1_slot_i >= 0 && mkt2_slot_i >= 0);
            EXPECT((m1.verb_mask & (1u << AOA_VERB_GATHER_OR_INTERACT)) != 0u);
        }

        if ((m1.verb_mask & (1u << AOA_VERB_GATHER_OR_INTERACT)) != 0u) {
            AoaStage1Choice s1_g{AOA_VERB_GATHER_OR_INTERACT, 0u, {0u, 0u}};
            auto m2 = std::make_unique<AoaMaskStage2>();
            EXPECT(aoa_mask_stage2(w, 0u, &s1_g, m2.get()) == AOA_OK);

            const bool trader_enabled_s2 =
                ((m2->select_mode_mask & (1u << AOA_SEL_SINGLE_ENTITY)) != 0u) &&
                test_bit(m2->entity_slot_mask, trader_slot);
            if (both_expected_in_slots) {
                EXPECT(trader_enabled_s2);
            }

            AoaStage2Choice s2_single{};
            s2_single.select_mode = AOA_SEL_SINGLE_ENTITY;
            s2_single.src_entity_slot = trader_slot;
            auto m3 = std::make_unique<AoaMaskStage3>();
            EXPECT(aoa_mask_stage3(w, 0u, &s1_g, &s2_single, m3.get()) == AOA_OK);

            // Never fall into the TYPE_IN_AREA spatial fallback when select_mode == AOA_SEL_SINGLE_ENTITY!
            EXPECT(!mask_has_any_bit(m3->target_coarse_xy_mask, sizeof(m3->target_coarse_xy_mask)));

            if (trader_enabled_s2) {
                auto dst_slots = collect_bits_arr(m3->target_entity_slot_mask, AOA_MAX_ENTITIES);
                EXPECT(!dst_slots.empty());
                if (both_expected_in_slots) {
                    const bool has_mkt_target =
                        (mkt1_slot_i >= 0 && test_bit(m3->target_entity_slot_mask, static_cast<size_t>(mkt1_slot_i))) ||
                        (mkt2_slot_i >= 0 && test_bit(m3->target_entity_slot_mask, static_cast<size_t>(mkt2_slot_i)));
                    EXPECT(has_mkt_target);
                } else {
                    const int32_t in_slot_mkt = (mkt1_slot_i >= 0) ? mkt1_slot_i : mkt2_slot_i;
                    if (in_slot_mkt >= 0 && test_bit(m3->target_entity_slot_mask, static_cast<size_t>(in_slot_mkt))) {
                        AoaAiAction act{};
                        act.exec_tick = aoa_get_tick(w) + AOA_AI_CMD_DELAY_TICKS;
                        act.player_slot = 0u;
                        act.verb = AOA_VERB_GATHER_OR_INTERACT;
                        act.select_mode = AOA_SEL_SINGLE_ENTITY;
                        act.src_entity_slot = trader_slot;
                        act.dst_entity_slot = static_cast<uint16_t>(in_slot_mkt);
                        EXPECT(aoa_submit_ai_action(w, &act) == AOA_OK);
                    }
                }
                for (size_t dst_s : dst_slots) {
                    AoaAiAction act{};
                    act.exec_tick = aoa_get_tick(w) + AOA_AI_CMD_DELAY_TICKS;
                    act.player_slot = 0u;
                    act.verb = AOA_VERB_GATHER_OR_INTERACT;
                    act.select_mode = AOA_SEL_SINGLE_ENTITY;
                    act.src_entity_slot = trader_slot;
                    act.dst_entity_slot = static_cast<uint16_t>(dst_s);
                    EXPECT(aoa_submit_ai_action(w, &act) == AOA_OK);
                }
            } else {
                // Consistent Stage 2 / Stage 3 rejection: no entity target, no spatial fallback, illegal action if forced.
                EXPECT(!mask_has_any_bit(m3->target_entity_slot_mask, sizeof(m3->target_entity_slot_mask)));
                AoaAiAction bad{};
                bad.exec_tick = aoa_get_tick(w) + AOA_AI_CMD_DELAY_TICKS;
                bad.player_slot = 0u;
                bad.verb = AOA_VERB_GATHER_OR_INTERACT;
                bad.select_mode = AOA_SEL_SINGLE_ENTITY;
                bad.src_entity_slot = trader_slot;
                bad.dst_entity_slot = (mkt1_slot_i >= 0) ? static_cast<uint16_t>(mkt1_slot_i)
                                                         : ((mkt2_slot_i >= 0) ? static_cast<uint16_t>(mkt2_slot_i) : 0u);
                EXPECT(aoa_submit_ai_action(w, &bad) == AOA_ERR_ILLEGAL_ACTION);
            }
        }
    };

    // Phase A: Both Markets in actor_slots (<448).
    verify_trader_masks(true);

    // Send all Villagers to gather nearby Wood so they drop into Tier 4 (after mkt_early_id).
    {
        uint16_t wood_tx = tc_x;
        uint16_t wood_ty = tc_y;
        bool found_wood = false;
        AoaStage1Choice s1_noop{AOA_VERB_NO_OP, 0u, {0u, 0u}};
        for (uint16_t cy = 0u; cy < obs0->map_h_coarse && !found_wood; ++cy) {
            for (uint16_t cx = 0u; cx < obs0->map_w_coarse && !found_wood; ++cx) {
                if (obs0->spatial[1][cy][cx] == 0u || obs0->spatial[9][cy][cx] == 0u) continue;
                AoaFinePatch fp{};
                EXPECT(aoa_extract_fine_patch(w, 0u, static_cast<uint8_t>(cx), static_cast<uint8_t>(cy),
                                              &s1_noop, &fp) == AOA_OK);
                for (uint8_t py = 1u; py <= 4u && !found_wood; ++py) {
                    for (uint8_t px = 1u; px <= 4u && !found_wood; ++px) {
                        if (fp.data[4][py][px] == 64u) {
                            wood_tx = static_cast<uint16_t>(cx * 4u + px - 1u);
                            wood_ty = static_cast<uint16_t>(cy * 4u + py - 1u);
                            found_wood = true;
                        }
                    }
                }
            }
        }
        EXPECT(found_wood);
        EXPECT(submit_human(w, 0u, AOA_VERB_GATHER_OR_INTERACT, 0u, 0u, 0u, 0u, wood_tx, wood_ty, vils) == AOA_OK);
        step_n(w, 4u);
    }

    // Overflow >448 entities with Spearmen (Tier 3) until mkt_early is in actor_slots and mkt_late is truncated!
    for (int wave = 0; wave < 17; ++wave) {
        for (uint32_t bid : barracks) {
            EXPECT(submit_human(w, 0u, AOA_VERB_TRAIN_UNIT_X5, 2u, 0u, 0u, 0u, 0u, 0u, {bid}) == AOA_OK);
        }
        step_n(w, 6u);
    }
    bool reached_target_truncation = false;
    for (int step_w = 0; step_w < 90; ++step_w) {
        EXPECT(aoa_get_actor_obs(w, 0u, obs0.get()) == AOA_OK);
        const bool full = (obs0->entity_ids[AOA_MAX_ENTITIES - 1u] != 0u);
        const int32_t early_s = find_entity_slot(*obs0, mkt_early_id);
        const int32_t late_s = find_entity_slot(*obs0, mkt_late_id);
        if (full && early_s >= 0 && late_s < 0) {
            reached_target_truncation = true;
            break;
        }
        const AoaVerb train_v = (obs0->entity_ids[440u] == 0u) ? AOA_VERB_TRAIN_UNIT_X5 : AOA_VERB_TRAIN_UNIT_X1;
        EXPECT(submit_human(w, 0u, train_v, 2u, 0u, 0u, 0u, 0u, 0u, {barracks[0]}) == AOA_OK);
        step_n(w, 3u);
    }
    EXPECT(reached_target_truncation);
    if (reached_target_truncation) {
        if (mkt1_before_houses) {
            EXPECT(find_entity_slot(*obs0, mkt1_id) >= 0);
            EXPECT(find_entity_slot(*obs0, mkt2_id) < 0);
        } else {
            EXPECT(find_entity_slot(*obs0, mkt1_id) < 0);
            EXPECT(find_entity_slot(*obs0, mkt2_id) >= 0);
        }

        // Phase B: Verify Stage 1/2/3 consistency & zero TYPE_IN_AREA fallback under >448 truncation.
        verify_trader_masks(false);

        // Phase C: Sample legal GATHER_OR_INTERACT actions (including SINGLE_ENTITY and TYPE_IN_AREA)
        // and verify zero AOA_ERR_ILLEGAL_ACTION.
        Rng rng(mkt1_before_houses ? 202701ULL : 202702ULL);
        uint32_t sv = 0u;
        uint32_t sm = 0u;
        for (int i = 0; i < 40; ++i) {
            EXPECT(sample_and_submit_legal_action(w, 0u, rng, sv, sm, AOA_VERB_GATHER_OR_INTERACT, (i & 1) != 0));
            if ((i % 4) == 3) {
                step_n(w, 1u);
            }
        }
    }

    aoa_destroy(w);
}

void test_gather_interact_market_truncation_consistency() {
    run_market_truncation_scenario(true);
    run_market_truncation_scenario(false);
}

} // namespace

int main() {
    test_24_verbs_5_modes_wall_clip_and_negative_legality();
    test_water_layer_constraints_on_archipelago();
    test_aoarep_capi_roundtrip();
    test_gather_interact_market_truncation_consistency();
    return (g_failures == 0) ? 0 : 1;
}
