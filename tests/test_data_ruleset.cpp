#include "capi/aoa_capi_v1.h"
#include "math/fixed32.hpp"
#include "sim/json_lite.hpp"
#include "sim/map_gen.hpp"
#include "sim/ruleset.hpp"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <queue>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using aoa::math::Fixed32;
using aoa::sim::BuildingDef;
using aoa::sim::GeneratedMap;
using aoa::sim::GeneratedTile;
using aoa::sim::MapPreset;
using aoa::sim::MapStyle;
using aoa::sim::MapTierDef;
using aoa::sim::PlayerStart;
using aoa::sim::Ruleset;
using aoa::sim::SpawnKind;
using aoa::sim::TechDef;
using aoa::sim::TileResourceType;
using aoa::sim::TileTerrain;
using aoa::sim::UnitDef;
using aoa::sim::WorldConfig;
using aoa::sim::json::JsonParseResult;
using aoa::sim::json::JsonType;
using aoa::sim::json::JsonValue;

int g_failures = 0;

void check_impl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, line, expr);
        ++g_failures;
    }
}

#define EXPECT(cond) check_impl(static_cast<bool>(cond), #cond, __LINE__)

std::string get_data_dir() {
#ifdef AOA_SOURCE_DIR
    return std::string(AOA_SOURCE_DIR) + "/data";
#else
    return "data";
#endif
}

bool read_text_file(const std::string& path, std::string& out) {
    std::ifstream in(path, std::ios::in | std::ios::binary);
    if (!in.is_open()) {
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return !in.bad();
}

bool is_land_walkable(const GeneratedTile& t) {
    return t.terrain == TileTerrain::Land ||
           t.terrain == TileTerrain::Ramp ||
           t.terrain == TileTerrain::ShallowWater;
}

bool bfs_reachable(const GeneratedMap& map,
                   uint16_t sx, uint16_t sy,
                   uint16_t gx, uint16_t gy,
                   bool allow_water_crossings) {
    const uint16_t w = map.width;
    const uint16_t h = map.height;
    std::vector<uint8_t> visited(static_cast<size_t>(w) * static_cast<size_t>(h), 0u);
    std::queue<std::pair<uint16_t, uint16_t>> q;
    visited[static_cast<size_t>(sy) * w + sx] = 1u;
    q.push({sx, sy});

    static constexpr int16_t kDx[4] = {1, -1, 0, 0};
    static constexpr int16_t kDy[4] = {0, 0, 1, -1};

    while (!q.empty()) {
        const auto cur = q.front();
        q.pop();
        if (cur.first == gx && cur.second == gy) {
            return true;
        }
        for (int d = 0; d < 4; ++d) {
            const int32_t nx = static_cast<int32_t>(cur.first) + kDx[d];
            const int32_t ny = static_cast<int32_t>(cur.second) + kDy[d];
            if (!map.in_bounds(nx, ny)) {
                continue;
            }
            const size_t nidx = static_cast<size_t>(ny) * w + static_cast<size_t>(nx);
            if (visited[nidx] != 0u) {
                continue;
            }
            const GeneratedTile& nt = map.tiles[nidx];
            bool ok = (nt.terrain == TileTerrain::Land || nt.terrain == TileTerrain::Ramp);
            if (allow_water_crossings &&
                (nt.terrain == TileTerrain::ShallowWater || nt.terrain == TileTerrain::DeepWater)) {
                ok = true;
            } else if (nt.terrain == TileTerrain::ShallowWater) {
                ok = true;
            }
            if (!ok) {
                continue;
            }
            visited[nidx] = 1u;
            q.push({static_cast<uint16_t>(nx), static_cast<uint16_t>(ny)});
        }
    }
    return false;
}

bool maps_equal(const GeneratedMap& a, const GeneratedMap& b) {
    if (a.width != b.width || a.height != b.height || a.preset_id != b.preset_id ||
        a.tiles.size() != b.tiles.size() ||
        a.player_starts.size() != b.player_starts.size() ||
        a.spawns.size() != b.spawns.size()) {
        return false;
    }
    for (size_t i = 0; i < a.tiles.size(); ++i) {
        const GeneratedTile& ta = a.tiles[i];
        const GeneratedTile& tb = b.tiles[i];
        if (ta.terrain != tb.terrain || ta.elevation != tb.elevation ||
            ta.stealth_forest != tb.stealth_forest ||
            ta.coast_buildable != tb.coast_buildable ||
            ta.resource_type != tb.resource_type ||
            ta.resource_amount != tb.resource_amount) {
            return false;
        }
    }
    for (size_t i = 0; i < a.player_starts.size(); ++i) {
        const PlayerStart& pa = a.player_starts[i];
        const PlayerStart& pb = b.player_starts[i];
        if (pa.player_slot != pb.player_slot || pa.tc_x != pb.tc_x || pa.tc_y != pb.tc_y ||
            pa.rally_x != pb.rally_x || pa.rally_y != pb.rally_y) {
            return false;
        }
    }
    for (size_t i = 0; i < a.spawns.size(); ++i) {
        if (a.spawns[i].kind != b.spawns[i].kind || a.spawns[i].x != b.spawns[i].x ||
            a.spawns[i].y != b.spawns[i].y ||
            a.spawns[i].hint_player_slot != b.spawns[i].hint_player_slot) {
            return false;
        }
    }
    return true;
}

void test_json_lite() {
    // Primitives, escapes, and deterministic key ordering.
    {
        const JsonParseResult res = aoa::sim::json::parse_json(
            R"({"z": null, "a": true, "m": false, "s": "hi\n\"\\/\t\u0041"})");
        EXPECT(res.ok);
        EXPECT(res.root.is_object());
        const auto& obj = res.root.as_object();
        EXPECT(obj.size() == 4u);
        EXPECT(obj[0].first == "z" && obj[0].second.is_null());
        EXPECT(obj[1].first == "a" && obj[1].second.as_bool(false) == true);
        EXPECT(obj[2].first == "m" && obj[2].second.as_bool(true) == false);
        EXPECT(obj[3].first == "s" && obj[3].second.as_string() == "hi\n\"\\/\tA");
        EXPECT(res.root.find("missing") == nullptr);
        EXPECT(res.root.find("a") != nullptr);
    }

    // Integers & int64_t boundary / overflow rejection.
    {
        const JsonParseResult ok_i = aoa::sim::json::parse_json(
            "[0, -42, 9223372036854775807, -9223372036854775808]");
        EXPECT(ok_i.ok);
        EXPECT(ok_i.root.is_array());
        const auto& arr = ok_i.root.as_array();
        EXPECT(arr.size() == 4u);
        EXPECT(arr[0].is_int() && arr[0].as_int64() == 0);
        EXPECT(arr[1].is_int() && arr[1].as_int64() == -42);
        EXPECT(arr[2].is_int() && arr[2].as_int64() == INT64_MAX);
        EXPECT(arr[3].is_int() && arr[3].as_int64() == INT64_MIN);

        EXPECT(!aoa::sim::json::parse_json("9223372036854775808").ok);
        EXPECT(!aoa::sim::json::parse_json("-9223372036854775809").ok);
        EXPECT(!aoa::sim::json::parse_json("99999999999999999999999").ok);
    }

    // Negative / decimal fixed-point without double, <= 9 fractional digits UBSan safety.
    {
        const JsonParseResult fx = aoa::sim::json::parse_json(
            "[0.0, 1.35, -0.625, 1.125, 0.123456789, -123.456789123]");
        EXPECT(fx.ok);
        const auto& arr = fx.root.as_array();
        EXPECT(arr.size() == 6u);
        EXPECT(arr[0].is_fixed() && arr[0].as_fixed() == Fixed32::zero());
        EXPECT(arr[1].is_fixed() && arr[1].as_fixed() == Fixed32::from_ratio(135, 100));
        EXPECT(arr[2].is_fixed() && arr[2].as_fixed() == Fixed32::from_ratio(-625, 1000));
        EXPECT(arr[3].is_fixed() && arr[3].as_fixed() == Fixed32::from_ratio(1125, 1000));
        EXPECT(arr[4].is_fixed() && arr[4].as_fixed() == Fixed32::from_ratio(123456789LL, 1000000000LL));
        EXPECT(arr[5].is_fixed() && arr[5].as_fixed() == Fixed32::from_ratio(-123456789123LL, 1000000000LL));

        // > 9 fractional digits: either safely truncates or rejects cleanly without UBSan overflow.
        const JsonParseResult long_frac = aoa::sim::json::parse_json("1.123456789012345");
        if (long_frac.ok) {
            EXPECT(long_frac.root.as_fixed() == Fixed32::from_ratio(1123456789LL, 1000000000LL));
        }

        // Large integer part on fixed-point must saturate safely without int64 overflow.
        const JsonParseResult huge_fx = aoa::sim::json::parse_json("40000.5");
        if (huge_fx.ok) {
            EXPECT(huge_fx.root.as_fixed() == Fixed32::max_val());
        }
        const JsonParseResult huge_neg_fx = aoa::sim::json::parse_json("-40000.5");
        if (huge_neg_fx.ok) {
            EXPECT(huge_neg_fx.root.as_fixed() == Fixed32::min_val());
        }
    }

    // Scientific notation ('e'/'E') & malformed JSON / deep nesting rejection.
    {
        static constexpr const char* kBadInputs[] = {
            "",
            "   ",
            "1e5",
            "1.5e-2",
            "2E10",
            "01",
            "-01",
            "+1",
            "1.",
            ".5",
            "{",
            "}",
            "[1, 2,]",
            "{\"a\": 1,}",
            "{\"a\" 1}",
            "\"unterminated",
            "{} trailing",
            "nul",
            "tru"
        };
        for (const char* bad : kBadInputs) {
            const JsonParseResult r = aoa::sim::json::parse_json(bad);
            EXPECT(!r.ok);
            EXPECT(!r.error.empty());
        }

        // Deep nesting limit rejection without stack overflow.
        std::string deep(300u, '[');
        deep += "1";
        deep.append(300u, ']');
        const JsonParseResult deep_res = aoa::sim::json::parse_json(deep);
        EXPECT(!deep_res.ok);
    }
}

void test_ruleset_parity_and_catalog() {
    const std::string data_dir = get_data_dir();
    Ruleset loaded;
    std::string err;
    const bool ok = Ruleset::load_from_files(
        data_dir + "/ruleset_v1.json", data_dir + "/maps_v1.json", loaded, err);
    if (!ok) {
        std::fprintf(stderr, "Ruleset::load_from_files failed: %s\n", err.c_str());
    }
    EXPECT(ok);

    const Ruleset def = Ruleset::make_default();
    EXPECT(loaded.xxh64() == def.xxh64());

    // Exact slot counts.
    EXPECT(loaded.units.size() == Ruleset::kUnitCount);       // 23 (0..22)
    EXPECT(loaded.buildings.size() == Ruleset::kBuildingCount); // 32 (0..31)
    EXPECT(loaded.techs.size() == Ruleset::kTechCount);       // 44 (0..43)
    EXPECT(loaded.map_tiers.size() == Ruleset::kMapTierCount); // 5 canonical tiers
    EXPECT(loaded.map_presets.size() == 4u);

    // Verify 5 canonical AoE4 square map tiers and 1v1_default flags.
    struct ExpectedTier {
        const char* id;
        uint16_t dim;
        bool is_1v1_default;
    };
    static constexpr ExpectedTier kExpectedTiers[5] = {
        {"micro",    104u, true},
        {"small",    128u, true},
        {"medium",   160u, false},
        {"large",    192u, false},
        {"gigantic", 256u, false}
    };
    for (size_t i = 0; i < 5u; ++i) {
        const MapTierDef& lt = loaded.map_tiers[i];
        const MapTierDef& dt = def.map_tiers[i];
        EXPECT(lt.id == kExpectedTiers[i].id);
        EXPECT(lt.width == kExpectedTiers[i].dim);
        EXPECT(lt.height == kExpectedTiers[i].dim);
        EXPECT(lt.width == lt.height);
        EXPECT(lt.width <= AOA_MAX_MAP_DIM);
        EXPECT((lt.width % AOA_SUBTILE_DIM) == 0u);
        EXPECT(lt.is_1v1_default == kExpectedTiers[i].is_1v1_default);
        EXPECT(dt.id == lt.id && dt.width == lt.width && dt.height == lt.height &&
               dt.is_1v1_default == lt.is_1v1_default);
        EXPECT(loaded.find_map_tier(kExpectedTiers[i].id) == &loaded.map_tiers[i]);
    }
    EXPECT(loaded.find_map_tier("unknown_tier") == nullptr);

    // xxh64() must reflect map_tiers changes.
    {
        Ruleset mutated = def;
        mutated.map_tiers[0].is_1v1_default = false;
        EXPECT(mutated.xxh64() != def.xxh64());
        mutated = def;
        mutated.map_tiers[2].width = 164u;
        EXPECT(mutated.xxh64() != def.xxh64());
    }

    for (size_t i = 0; i < loaded.units.size(); ++i) {
        EXPECT(loaded.units[i].slot == i);
        EXPECT(loaded.find_unit(static_cast<uint8_t>(i)) == &loaded.units[i]);
    }
    for (size_t i = 0; i < loaded.buildings.size(); ++i) {
        EXPECT(loaded.buildings[i].slot == i);
        EXPECT(loaded.find_building(static_cast<uint8_t>(i)) == &loaded.buildings[i]);
    }
    for (size_t i = 0; i < loaded.techs.size(); ++i) {
        EXPECT(loaded.techs[i].slot == i);
        EXPECT(loaded.find_tech(static_cast<uint8_t>(i)) == &loaded.techs[i]);
    }
    EXPECT(loaded.find_unit(23u) == nullptr);
    EXPECT(loaded.find_building(32u) == nullptr);
    EXPECT(loaded.find_tech(44u) == nullptr);

    // Semantic ATTR_* flags & influence_aura checks.
    const UnitDef* scout = loaded.find_unit(1u);
    EXPECT(scout != nullptr);
    EXPECT((scout->attr_flags & aoa::sim::ATTR_PRO_SCOUTS) != 0u);
    EXPECT((scout->attr_flags & aoa::sim::ATTR_STEALTH_CAPABLE) != 0u);

    const UnitDef* spear = loaded.find_unit(2u);
    EXPECT(spear != nullptr);
    EXPECT((spear->attr_flags & aoa::sim::ATTR_BRACING) != 0u);
    EXPECT((spear->attr_flags & aoa::sim::ATTR_FIELD_BUILD_SIEGE) != 0u);
    EXPECT((spear->attr_flags & aoa::sim::ATTR_WALL_BOARDABLE) != 0u);

    const UnitDef* knight = loaded.find_unit(8u);
    EXPECT(knight != nullptr);
    EXPECT((knight->attr_flags & aoa::sim::ATTR_CHARGE) != 0u);
    EXPECT(knight->charge_bonus_damage == 12);

    const UnitDef* monk = loaded.find_unit(9u);
    EXPECT(monk != nullptr);
    EXPECT((monk->attr_flags & aoa::sim::ATTR_CONVERT_WOLOLO) != 0u);
    EXPECT((monk->attr_flags & aoa::sim::ATTR_HEAL) != 0u);

    const UnitDef* mangonel = loaded.find_unit(12u);
    EXPECT(mangonel != nullptr);
    EXPECT((mangonel->attr_flags & aoa::sim::ATTR_PACK_UNPACK) != 0u);

    const UnitDef* transport = loaded.find_unit(19u);
    EXPECT(transport != nullptr);
    EXPECT((transport->attr_flags & aoa::sim::ATTR_NAVAL) != 0u);
    EXPECT((transport->attr_flags & aoa::sim::ATTR_MAN_THE_SAILS) != 0u);
    EXPECT((transport->attr_flags & aoa::sim::ATTR_GARRISONABLE) != 0u);

    const UnitDef* demo = loaded.find_unit(21u);
    EXPECT(demo != nullptr);
    EXPECT((demo->attr_flags & aoa::sim::ATTR_DEMOLITION_BLAST) != 0u);

    const BuildingDef* blacksmith = loaded.find_building(10u);
    EXPECT(blacksmith != nullptr);
    EXPECT((blacksmith->attr_flags & aoa::sim::ATTR_INFLUENCE_AURA) != 0u);
    EXPECT(blacksmith->influence_radius == 4u);
    EXPECT(blacksmith->influence_type == 2u);
    EXPECT(blacksmith->influence_strength == 15);

    const BuildingDef* keep = loaded.find_building(16u);
    EXPECT(keep != nullptr);
    EXPECT((keep->attr_flags & aoa::sim::ATTR_BOILING_OIL) != 0u);
    EXPECT((keep->attr_flags & aoa::sim::ATTR_INFLUENCE_AURA) != 0u);
    EXPECT(keep->influence_radius == 6u);
    EXPECT(keep->influence_type == 3u);
    EXPECT(keep->influence_strength == 20);

    const BuildingDef* stone_gate = loaded.find_building(27u);
    EXPECT(stone_gate != nullptr);
    EXPECT((stone_gate->attr_flags & aoa::sim::ATTR_WALL_BOARDABLE) != 0u);
    EXPECT((stone_gate->attr_flags & aoa::sim::ATTR_GATE) != 0u);

    const BuildingDef* stone_ramp = loaded.find_building(29u);
    EXPECT(stone_ramp != nullptr);
    EXPECT((stone_ramp->attr_flags & aoa::sim::ATTR_WALL_BOARDABLE) != 0u);
    EXPECT((stone_ramp->attr_flags & aoa::sim::ATTR_WALL_RAMP) != 0u);

    // Malformed / incomplete JSON string rejection.
    Ruleset bad_rs;
    std::string bad_err;
    EXPECT(!Ruleset::load_from_json_strings("{bad", "{}", bad_rs, bad_err));
    EXPECT(!Ruleset::load_from_json_strings("{}", "{}", bad_rs, bad_err));
}

void test_map_tiers_validation() {
    const std::string data_dir = get_data_dir();
    std::string ruleset_str;
    EXPECT(read_text_file(data_dir + "/ruleset_v1.json", ruleset_str));

    const std::string presets_tail = R"(
  "map_presets": [
    {
      "id": "dry_arabia",
      "style": "DryArabia",
      "water_ratio": 0.0,
      "sacred_site_count": 3,
      "trade_post_count": 2,
      "relic_count": 5,
      "stealth_grove_count": 4,
      "cliff_count": 4,
      "neutral_forest_clusters": 8,
      "neutral_gold_clusters": 6,
      "neutral_stone_clusters": 4,
      "neutral_deer_herds": 4,
      "neutral_boars": 2,
      "starting_sheep_per_player": 6,
      "starting_berries_per_player": 6,
      "base_elevation": 0,
      "center_elevation": 0
    }
  ]
})";

    // Valid 5 canonical tiers must load cleanly.
    {
        const std::string valid_maps = std::string(R"({
  "map_tiers": [
    {"id": "micro",    "width": 104, "height": 104, "1v1_default": true},
    {"id": "small",    "width": 128, "height": 128, "1v1_default": true},
    {"id": "medium",   "width": 160, "height": 160, "1v1_default": false},
    {"id": "large",    "width": 192, "height": 192, "1v1_default": false},
    {"id": "gigantic", "width": 256, "height": 256, "1v1_default": false}
  ],
)") + presets_tail;
        Ruleset out;
        std::string err;
        EXPECT(Ruleset::load_from_json_strings(ruleset_str, valid_maps, out, err));
        EXPECT(out.map_tiers.size() == 5u);
    }

    // Missing map_tiers must fail.
    {
        const std::string missing_tiers = std::string("{\n") + presets_tail;
        Ruleset out;
        std::string err;
        EXPECT(!Ruleset::load_from_json_strings(ruleset_str, missing_tiers, out, err));
        EXPECT(!err.empty());
    }

    // Invalid map_tiers cases: wrong count, non-square, non-4-aligned, >256, 0, non-canonical dim,
    // wrong 1v1_default flag, wrong id, wrong field type.
    const std::string kInvalidTiersBlocks[] = {
        // 4 tiers (missing gigantic)
        R"([
    {"id": "micro",  "width": 104, "height": 104, "1v1_default": true},
    {"id": "small",  "width": 128, "height": 128, "1v1_default": true},
    {"id": "medium", "width": 160, "height": 160, "1v1_default": false},
    {"id": "large",  "width": 192, "height": 192, "1v1_default": false}
  ])",
        // Non-square (104x128)
        R"([
    {"id": "micro",    "width": 104, "height": 128, "1v1_default": true},
    {"id": "small",    "width": 128, "height": 128, "1v1_default": true},
    {"id": "medium",   "width": 160, "height": 160, "1v1_default": false},
    {"id": "large",    "width": 192, "height": 192, "1v1_default": false},
    {"id": "gigantic", "width": 256, "height": 256, "1v1_default": false}
  ])",
        // Not divisible by AOA_SUBTILE_DIM (4): 105x105
        R"([
    {"id": "micro",    "width": 105, "height": 105, "1v1_default": true},
    {"id": "small",    "width": 128, "height": 128, "1v1_default": true},
    {"id": "medium",   "width": 160, "height": 160, "1v1_default": false},
    {"id": "large",    "width": 192, "height": 192, "1v1_default": false},
    {"id": "gigantic", "width": 256, "height": 256, "1v1_default": false}
  ])",
        // Exceeds AOA_MAX_MAP_DIM (256): 260x260
        R"([
    {"id": "micro",    "width": 104, "height": 104, "1v1_default": true},
    {"id": "small",    "width": 128, "height": 128, "1v1_default": true},
    {"id": "medium",   "width": 160, "height": 160, "1v1_default": false},
    {"id": "large",    "width": 192, "height": 192, "1v1_default": false},
    {"id": "gigantic", "width": 260, "height": 260, "1v1_default": false}
  ])",
        // Zero dimension
        R"([
    {"id": "micro",    "width": 0,   "height": 0,   "1v1_default": true},
    {"id": "small",    "width": 128, "height": 128, "1v1_default": true},
    {"id": "medium",   "width": 160, "height": 160, "1v1_default": false},
    {"id": "large",    "width": 192, "height": 192, "1v1_default": false},
    {"id": "gigantic", "width": 256, "height": 256, "1v1_default": false}
  ])",
        // 4-aligned <= 256 but non-canonical size (108x108)
        R"([
    {"id": "micro",    "width": 108, "height": 108, "1v1_default": true},
    {"id": "small",    "width": 128, "height": 128, "1v1_default": true},
    {"id": "medium",   "width": 160, "height": 160, "1v1_default": false},
    {"id": "large",    "width": 192, "height": 192, "1v1_default": false},
    {"id": "gigantic", "width": 256, "height": 256, "1v1_default": false}
  ])",
        // Wrong 1v1_default flag on micro (false instead of true)
        R"([
    {"id": "micro",    "width": 104, "height": 104, "1v1_default": false},
    {"id": "small",    "width": 128, "height": 128, "1v1_default": true},
    {"id": "medium",   "width": 160, "height": 160, "1v1_default": false},
    {"id": "large",    "width": 192, "height": 192, "1v1_default": false},
    {"id": "gigantic", "width": 256, "height": 256, "1v1_default": false}
  ])",
        // Wrong 1v1_default flag on medium (true instead of false)
        R"([
    {"id": "micro",    "width": 104, "height": 104, "1v1_default": true},
    {"id": "small",    "width": 128, "height": 128, "1v1_default": true},
    {"id": "medium",   "width": 160, "height": 160, "1v1_default": true},
    {"id": "large",    "width": 192, "height": 192, "1v1_default": false},
    {"id": "gigantic", "width": 256, "height": 256, "1v1_default": false}
  ])",
        // Wrong tier ID
        R"([
    {"id": "tiny",     "width": 104, "height": 104, "1v1_default": true},
    {"id": "small",    "width": 128, "height": 128, "1v1_default": true},
    {"id": "medium",   "width": 160, "height": 160, "1v1_default": false},
    {"id": "large",    "width": 192, "height": 192, "1v1_default": false},
    {"id": "gigantic", "width": 256, "height": 256, "1v1_default": false}
  ])",
        // Non-boolean 1v1_default
        R"([
    {"id": "micro",    "width": 104, "height": 104, "1v1_default": 1},
    {"id": "small",    "width": 128, "height": 128, "1v1_default": true},
    {"id": "medium",   "width": 160, "height": 160, "1v1_default": false},
    {"id": "large",    "width": 192, "height": 192, "1v1_default": false},
    {"id": "gigantic", "width": 256, "height": 256, "1v1_default": false}
  ])"
    };

    for (const std::string& tiers_block : kInvalidTiersBlocks) {
        const std::string bad_maps =
            std::string("{\n  \"map_tiers\": ") + tiers_block + ",\n" + presets_tail;
        Ruleset out;
        std::string err;
        EXPECT(!Ruleset::load_from_json_strings(ruleset_str, bad_maps, out, err));
        EXPECT(!err.empty());
    }
}

void test_parse_world_config() {
    const uint64_t def_hash = Ruleset::make_default().xxh64();

    // nullptr, "", "{}" all succeed with dry_arabia default.
    const char* kDefaultConfigs[] = {nullptr, "", "{}"};
    for (const char* cfg_str : kDefaultConfigs) {
        WorldConfig cfg;
        std::string err;
        EXPECT(aoa::sim::parse_world_config(cfg_str, 4u, cfg, err));
        EXPECT(cfg.map_id == "dry_arabia");
        EXPECT(cfg.ruleset.xxh64() == def_hash);
    }

    // Explicit map preset.
    {
        WorldConfig cfg;
        std::string err;
        EXPECT(aoa::sim::parse_world_config(R"({"map":"dry_arabia"})", 2u, cfg, err));
        EXPECT(cfg.map_id == "dry_arabia");
    }

    // Custom teams & archipelago preset.
    {
        WorldConfig cfg;
        std::string err;
        EXPECT(aoa::sim::parse_world_config(
            R"({"map":"archipelago","teams":[0,1,0,1]})", 4u, cfg, err));
        EXPECT(cfg.map_id == "archipelago");
        EXPECT(cfg.teams[0] == 0u && cfg.teams[1] == 1u &&
               cfg.teams[2] == 0u && cfg.teams[3] == 1u);
    }

    // Malformed JSON and unknown map preset must be rejected cleanly.
    {
        WorldConfig cfg;
        std::string err;
        EXPECT(!aoa::sim::parse_world_config("{bad_json", 2u, cfg, err));
        EXPECT(!err.empty());

        err.clear();
        EXPECT(!aoa::sim::parse_world_config(R"({"map":"unknown_atlantis"})", 2u, cfg, err));
        EXPECT(!err.empty());

        err.clear();
        EXPECT(!aoa::sim::parse_world_config("[1,2]", 2u, cfg, err));
        EXPECT(!err.empty());
    }
}

void verify_generated_map(const MapPreset& preset,
                        uint64_t seed,
                        uint32_t player_count,
                        uint16_t dim) {
    GeneratedMap map;
    std::string err;
    const bool ok = aoa::sim::generate_map(seed, preset, player_count, dim, dim, map, err);
    if (!ok) {
        std::fprintf(stderr, "generate_map(%s, %u, %u) failed: %s\n",
                     preset.id.c_str(), player_count, dim, err.c_str());
    }
    EXPECT(ok);
    EXPECT(map.width == dim && map.height == dim);
    EXPECT(map.tiles.size() == static_cast<size_t>(dim) * static_cast<size_t>(dim));
    EXPECT(map.player_starts.size() == player_count);

    // Every player TC (4x4) and rally point must be passable Land with clear TC footprint.
    for (uint32_t p = 0; p < player_count; ++p) {
        const PlayerStart& ps = map.player_starts[p];
        EXPECT(ps.player_slot == p);
        EXPECT(ps.tc_x + 4u <= dim && ps.tc_y + 4u <= dim);
        for (uint16_t dy = 0; dy < 4u; ++dy) {
            for (uint16_t dx = 0; dx < 4u; ++dx) {
                const GeneratedTile& t = map.at(static_cast<uint16_t>(ps.tc_x + dx),
                                                static_cast<uint16_t>(ps.tc_y + dy));
                EXPECT(t.terrain == TileTerrain::Land);
                EXPECT(t.resource_type == TileResourceType::None);
            }
        }
        EXPECT(map.in_bounds(ps.rally_x, ps.rally_y));
        EXPECT(is_land_walkable(map.at(ps.rally_x, ps.rally_y)));
    }

    // Symmetry & separation check for multi-player starts.
    if (player_count >= 2u) {
        const int64_t cx = static_cast<int64_t>(dim); // scaled x2 so center is exact
        const int64_t cy = static_cast<int64_t>(dim);
        uint64_t min_r2 = UINT64_MAX;
        uint64_t max_r2 = 0u;
        for (uint32_t p = 0; p < player_count; ++p) {
            const int64_t px = static_cast<int64_t>(map.player_starts[p].tc_x) * 2 + 4;
            const int64_t py = static_cast<int64_t>(map.player_starts[p].tc_y) * 2 + 4;
            const int64_t dx = px - cx;
            const int64_t dy = py - cy;
            const uint64_t r2 = static_cast<uint64_t>(dx * dx + dy * dy);
            if (r2 < min_r2) { min_r2 = r2; }
            if (r2 > max_r2) { max_r2 = r2; }

            for (uint32_t q = p + 1u; q < player_count; ++q) {
                const int64_t qx = static_cast<int64_t>(map.player_starts[q].tc_x) * 2 + 4;
                const int64_t qy = static_cast<int64_t>(map.player_starts[q].tc_y) * 2 + 4;
                const int64_t sdx = px - qx;
                const int64_t sdy = py - qy;
                EXPECT(sdx * sdx + sdy * sdy >= 400); // well separated
            }
        }
        // Symmetric radial placement within small integer rounding tolerance.
        EXPECT(max_r2 <= min_r2 * 2u + 400u);

        // Passable route between Player 0 and Player 1.
        const bool allow_deep = (preset.style == MapStyle::Archipelago);
        EXPECT(bfs_reachable(map,
                             map.player_starts[0].rally_x, map.player_starts[0].rally_y,
                             map.player_starts[1].rally_x, map.player_starts[1].rally_y,
                             allow_deep));
    }

    // Tile resource & feature counts.
    uint32_t trees = 0u, berries = 0u, gold = 0u, stone = 0u;
    uint32_t fish = 0u, stealth = 0u, coast_buildable = 0u, ramps = 0u, elevated = 0u;
    uint32_t water_tiles = 0u;
    for (const GeneratedTile& t : map.tiles) {
        if (t.resource_type == TileResourceType::Tree) { ++trees; }
        if (t.resource_type == TileResourceType::BerryBush) { ++berries; }
        if (t.resource_type == TileResourceType::GoldMine) { ++gold; }
        if (t.resource_type == TileResourceType::StoneMine) { ++stone; }
        if (t.resource_type == TileResourceType::FishShore ||
            t.resource_type == TileResourceType::FishDeep) { ++fish; }
        if (t.stealth_forest) { ++stealth; }
        if (t.coast_buildable) { ++coast_buildable; }
        if (t.terrain == TileTerrain::Ramp) { ++ramps; }
        if (t.elevation > 0u) { ++elevated; }
        if (t.terrain == TileTerrain::ShallowWater || t.terrain == TileTerrain::DeepWater) {
            ++water_tiles;
        }
    }
    EXPECT(trees > 0u);
    EXPECT(berries > 0u);
    EXPECT(gold > 0u);
    EXPECT(stone > 0u);
    if (preset.stealth_grove_count > 0u) {
        EXPECT(stealth > 0u);
    }
    if (preset.style == MapStyle::Archipelago) {
        EXPECT(water_tiles > 0u);
        EXPECT(fish > 0u);
        EXPECT(coast_buildable > 0u);
    }
    if (preset.style == MapStyle::HillAndDale || preset.style == MapStyle::KingOfTheHill) {
        EXPECT(elevated > 0u);
        EXPECT(ramps > 0u);
    }

    uint32_t sheep = 0u, sacred = 0u, trade_posts = 0u, relics = 0u;
    for (const auto& sp : map.spawns) {
        EXPECT(map.in_bounds(sp.x, sp.y));
        if (sp.kind == SpawnKind::Sheep) { ++sheep; }
        if (sp.kind == SpawnKind::SacredSite) { ++sacred; }
        if (sp.kind == SpawnKind::TradePost) { ++trade_posts; }
        if (sp.kind == SpawnKind::Relic) { ++relics; }
    }
    EXPECT(sheep >= player_count);
    EXPECT(sacred == preset.sacred_site_count);
    EXPECT(trade_posts == preset.trade_post_count);
    EXPECT(relics == preset.relic_count);
}

void test_map_generator_5_tiers_and_presets() {
    EXPECT(aoa::sim::is_valid_map_dimensions(104u, 104u));
    EXPECT(aoa::sim::is_valid_map_dimensions(128u, 128u));
    EXPECT(aoa::sim::is_valid_map_dimensions(160u, 160u));
    EXPECT(aoa::sim::is_valid_map_dimensions(192u, 192u));
    EXPECT(aoa::sim::is_valid_map_dimensions(256u, 256u));
    EXPECT(!aoa::sim::is_valid_map_dimensions(0u, 128u));
    EXPECT(!aoa::sim::is_valid_map_dimensions(105u, 105u));
    EXPECT(!aoa::sim::is_valid_map_dimensions(260u, 260u));

    const Ruleset rs = Ruleset::make_default();
    EXPECT(rs.map_tiers.size() == 5u);
    static constexpr uint16_t kPlayers[4] = {1u, 2u, 4u, 8u};

    // Sweep all 5 tiers across all 4 presets.
    for (size_t ti = 0; ti < rs.map_tiers.size(); ++ti) {
        const MapTierDef& tier = rs.map_tiers[ti];
        EXPECT(aoa::sim::is_valid_map_dimensions(tier.width, tier.height));
        const uint32_t pcount = kPlayers[ti % 4u];
        for (const MapPreset& preset : rs.map_presets) {
            verify_generated_map(preset, 0xA0A12345ULL + ti, pcount, tier.width);
        }
    }

    // Explicit 1/2/4/8 player sweep on dry_arabia and archipelago at 128x128.
    const MapPreset* dry = rs.find_map_preset("dry_arabia");
    const MapPreset* arch = rs.find_map_preset("archipelago");
    EXPECT(dry != nullptr && arch != nullptr);
    for (uint32_t pcount : kPlayers) {
        verify_generated_map(*dry, 0xBEEF0001ULL + pcount, pcount, 128u);
        verify_generated_map(*arch, 0xBEEF0011ULL + pcount, pcount, 128u);
    }

    // Determinism: identical seed -> identical map; different seed -> different map.
    GeneratedMap m1, m2, m3;
    std::string err;
    EXPECT(aoa::sim::generate_map(987654321ULL, *dry, 4u, 128u, 128u, m1, err));
    EXPECT(aoa::sim::generate_map(987654321ULL, *dry, 4u, 128u, 128u, m2, err));
    EXPECT(aoa::sim::generate_map(987654322ULL, *dry, 4u, 128u, 128u, m3, err));
    EXPECT(maps_equal(m1, m2));
    EXPECT(!maps_equal(m1, m3));
}

} // namespace

int main() {
    test_json_lite();
    test_ruleset_parity_and_catalog();
    test_map_tiers_validation();
    test_parse_world_config();
    test_map_generator_5_tiers_and_presets();
    return (g_failures == 0) ? 0 : 1;
}
