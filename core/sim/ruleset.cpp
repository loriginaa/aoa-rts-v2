#include "sim/ruleset.hpp"

#include "math/xxh64.hpp"
#include "sim/json_lite.hpp"

#include <fstream>
#include <sstream>

namespace aoa {
namespace sim {

namespace {

using aoa::math::Fixed32;
using aoa::sim::json::JsonValue;

Fixed32 fx_ratio(int64_t n, int64_t d) noexcept {
    return Fixed32::from_ratio(n, d);
}

void write_u8(aoa::math::XXH64State& h, uint8_t v) noexcept {
    h.update(&v, 1u);
}

void write_u16_le(aoa::math::XXH64State& h, uint16_t v) noexcept {
    const uint8_t buf[2] = {
        static_cast<uint8_t>(v & 0xFFu),
        static_cast<uint8_t>((v >> 8) & 0xFFu)
    };
    h.update(buf, sizeof(buf));
}

void write_u32_le(aoa::math::XXH64State& h, uint32_t v) noexcept {
    const uint8_t buf[4] = {
        static_cast<uint8_t>(v & 0xFFu),
        static_cast<uint8_t>((v >> 8) & 0xFFu),
        static_cast<uint8_t>((v >> 16) & 0xFFu),
        static_cast<uint8_t>((v >> 24) & 0xFFu)
    };
    h.update(buf, sizeof(buf));
}

void write_i32_le(aoa::math::XXH64State& h, int32_t v) noexcept {
    write_u32_le(h, static_cast<uint32_t>(v));
}

void write_str(aoa::math::XXH64State& h, const std::string& s) noexcept {
    write_u32_le(h, static_cast<uint32_t>(s.size()));
    if (!s.empty()) {
        h.update(s.data(), s.size());
    }
}

bool read_file_binary(const std::string& path, std::string& out, std::string& err) {
    std::ifstream f(path, std::ios::in | std::ios::binary);
    if (!f.is_open()) {
        err = "Failed to open file: " + path;
        return false;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    if (f.bad()) {
        err = "Failed to read file: " + path;
        return false;
    }
    out = ss.str();
    return true;
}

bool get_req_u8(const JsonValue& obj, std::string_view key, uint8_t& out, std::string& err) {
    const JsonValue* v = obj.find(key);
    int64_t x = 0;
    if (!v || !v->try_get_int64(x) || x < 0 || x > 255) {
        err = std::string("Missing or invalid uint8 field: ") + std::string(key);
        return false;
    }
    out = static_cast<uint8_t>(x);
    return true;
}

bool get_req_u16(const JsonValue& obj, std::string_view key, uint16_t& out, std::string& err) {
    const JsonValue* v = obj.find(key);
    int64_t x = 0;
    if (!v || !v->try_get_int64(x) || x < 0 || x > 65535) {
        err = std::string("Missing or invalid uint16 field: ") + std::string(key);
        return false;
    }
    out = static_cast<uint16_t>(x);
    return true;
}

bool get_req_u32(const JsonValue& obj, std::string_view key, uint32_t& out, std::string& err) {
    const JsonValue* v = obj.find(key);
    int64_t x = 0;
    if (!v || !v->try_get_int64(x) || x < 0 || x > 4294967295LL) {
        err = std::string("Missing or invalid uint32 field: ") + std::string(key);
        return false;
    }
    out = static_cast<uint32_t>(x);
    return true;
}

bool get_req_i32(const JsonValue& obj, std::string_view key, int32_t& out, std::string& err) {
    const JsonValue* v = obj.find(key);
    int64_t x = 0;
    if (!v || !v->try_get_int64(x) || x < -2147483648LL || x > 2147483647LL) {
        err = std::string("Missing or invalid int32 field: ") + std::string(key);
        return false;
    }
    out = static_cast<int32_t>(x);
    return true;
}

bool get_req_bool(const JsonValue& obj, std::string_view key, bool& out, std::string& err) {
    const JsonValue* v = obj.find(key);
    if (!v || !v->try_get_bool(out)) {
        err = std::string("Missing or invalid bool field: ") + std::string(key);
        return false;
    }
    return true;
}

bool get_req_fixed(const JsonValue& obj, std::string_view key, Fixed32& out, std::string& err) {
    const JsonValue* v = obj.find(key);
    if (!v || !v->try_get_fixed(out)) {
        err = std::string("Missing or invalid Fixed32 field: ") + std::string(key);
        return false;
    }
    return true;
}

bool get_req_str(const JsonValue& obj, std::string_view key, std::string& out, std::string& err) {
    const JsonValue* v = obj.find(key);
    if (!v || !v->try_get_string(out)) {
        err = std::string("Missing or invalid string field: ") + std::string(key);
        return false;
    }
    return true;
}

bool get_req_cost(const JsonValue& obj, int32_t (&out)[RES_COUNT], std::string& err) {
    const JsonValue* v = obj.find("cost");
    if (!v || !v->is_array() || v->as_array().size() != RES_COUNT) {
        err = "Missing or invalid cost[4] array";
        return false;
    }
    const auto& arr = v->as_array();
    for (size_t i = 0u; i < RES_COUNT; ++i) {
        int64_t x = 0;
        if (!arr[i].try_get_int64(x) || x < 0 || x > 2147483647LL) {
            err = "Invalid cost entry";
            return false;
        }
        out[i] = static_cast<int32_t>(x);
    }
    return true;
}

bool parse_attr_flag_name(std::string_view s, uint32_t& flag) noexcept {
    if (s == "ATTR_NONE" || s == "NONE") { flag = ATTR_NONE; return true; }
    if (s == "ATTR_INFLUENCE_AURA" || s == "INFLUENCE_AURA") { flag = ATTR_INFLUENCE_AURA; return true; }
    if (s == "ATTR_FIRE_ARMOR" || s == "FIRE_ARMOR") { flag = ATTR_FIRE_ARMOR; return true; }
    if (s == "ATTR_BRACING" || s == "BRACING") { flag = ATTR_BRACING; return true; }
    if (s == "ATTR_CHARGE" || s == "CHARGE") { flag = ATTR_CHARGE; return true; }
    if (s == "ATTR_STEALTH_CAPABLE" || s == "STEALTH_CAPABLE") { flag = ATTR_STEALTH_CAPABLE; return true; }
    if (s == "ATTR_PACK_UNPACK" || s == "PACK_UNPACK") { flag = ATTR_PACK_UNPACK; return true; }
    if (s == "ATTR_FIELD_BUILD_SIEGE" || s == "FIELD_BUILD_SIEGE") { flag = ATTR_FIELD_BUILD_SIEGE; return true; }
    if (s == "ATTR_MAN_THE_SAILS" || s == "MAN_THE_SAILS") { flag = ATTR_MAN_THE_SAILS; return true; }
    if (s == "ATTR_BOILING_OIL" || s == "BOILING_OIL") { flag = ATTR_BOILING_OIL; return true; }
    if (s == "ATTR_CONVERT_WOLOLO" || s == "CONVERT_WOLOLO") { flag = ATTR_CONVERT_WOLOLO; return true; }
    if (s == "ATTR_HEAL" || s == "HEAL") { flag = ATTR_HEAL; return true; }
    if (s == "ATTR_PRO_SCOUTS" || s == "PRO_SCOUTS") { flag = ATTR_PRO_SCOUTS; return true; }
    if (s == "ATTR_WALL_BOARDABLE" || s == "WALL_BOARDABLE") { flag = ATTR_WALL_BOARDABLE; return true; }
    if (s == "ATTR_LANDMARK" || s == "LANDMARK") { flag = ATTR_LANDMARK; return true; }
    if (s == "ATTR_WONDER" || s == "WONDER") { flag = ATTR_WONDER; return true; }
    if (s == "ATTR_DROP_OFF_FOOD" || s == "DROP_OFF_FOOD") { flag = ATTR_DROP_OFF_FOOD; return true; }
    if (s == "ATTR_DROP_OFF_WOOD" || s == "DROP_OFF_WOOD") { flag = ATTR_DROP_OFF_WOOD; return true; }
    if (s == "ATTR_DROP_OFF_GOLD_STONE" || s == "DROP_OFF_GOLD_STONE") { flag = ATTR_DROP_OFF_GOLD_STONE; return true; }
    if (s == "ATTR_NAVAL" || s == "NAVAL") { flag = ATTR_NAVAL; return true; }
    if (s == "ATTR_GARRISONABLE" || s == "GARRISONABLE") { flag = ATTR_GARRISONABLE; return true; }
    if (s == "ATTR_GATE" || s == "GATE") { flag = ATTR_GATE; return true; }
    if (s == "ATTR_WALL_RAMP" || s == "WALL_RAMP") { flag = ATTR_WALL_RAMP; return true; }
    if (s == "ATTR_SIEGE_TOWER" || s == "SIEGE_TOWER") { flag = ATTR_SIEGE_TOWER; return true; }
    if (s == "ATTR_DEMOLITION_BLAST" || s == "DEMOLITION_BLAST") { flag = ATTR_DEMOLITION_BLAST; return true; }
    return false;
}

bool get_req_attr_flags(const JsonValue& obj, uint32_t& out, std::string& err) {
    const JsonValue* v = obj.find("attr_flags");
    if (!v) {
        err = "Missing attr_flags field";
        return false;
    }
    if (v->is_int()) {
        int64_t x = 0;
        if (!v->try_get_int64(x) || x < 0 || x > 4294967295LL) {
            err = "Invalid integer attr_flags";
            return false;
        }
        out = static_cast<uint32_t>(x);
        return true;
    }
    if (v->is_array()) {
        uint32_t mask = 0u;
        for (const auto& elem : v->as_array()) {
            if (!elem.is_string()) {
                err = "attr_flags array element must be string";
                return false;
            }
            uint32_t flag = 0u;
            if (!parse_attr_flag_name(elem.as_string(), flag)) {
                err = "Unknown attr_flags entry: " + elem.as_string();
                return false;
            }
            mask |= flag;
        }
        out = mask;
        return true;
    }
    err = "attr_flags must be integer or string array";
    return false;
}

bool parse_counter_name(std::string_view s, uint8_t& flag) noexcept {
    if (s == "COUNTER_NONE" || s == "NONE") { flag = COUNTER_NONE; return true; }
    if (s == "COUNTER_ANTI_CAV" || s == "ANTI_CAV") { flag = COUNTER_ANTI_CAV; return true; }
    if (s == "COUNTER_ANTI_ARMOR" || s == "ANTI_ARMOR") { flag = COUNTER_ANTI_ARMOR; return true; }
    if (s == "COUNTER_ANTI_BUILDING" || s == "ANTI_BUILDING") { flag = COUNTER_ANTI_BUILDING; return true; }
    if (s == "COUNTER_ANTI_SHIP" || s == "ANTI_SHIP") { flag = COUNTER_ANTI_SHIP; return true; }
    return false;
}

bool get_req_counter_mask(const JsonValue& obj, uint8_t& out, std::string& err) {
    const JsonValue* v = obj.find("counter_mask");
    if (!v) {
        err = "Missing counter_mask field";
        return false;
    }
    if (v->is_int()) {
        int64_t x = 0;
        if (!v->try_get_int64(x) || x < 0 || x > 255) {
            err = "Invalid integer counter_mask";
            return false;
        }
        out = static_cast<uint8_t>(x);
        return true;
    }
    if (v->is_array()) {
        uint8_t mask = 0u;
        for (const auto& elem : v->as_array()) {
            if (!elem.is_string()) {
                err = "counter_mask array element must be string";
                return false;
            }
            uint8_t flag = 0u;
            if (!parse_counter_name(elem.as_string(), flag)) {
                err = "Unknown counter_mask entry: " + elem.as_string();
                return false;
            }
            mask |= flag;
        }
        out = mask;
        return true;
    }
    err = "counter_mask must be integer or string array";
    return false;
}

bool parse_tech_effect_type(const JsonValue& obj, TechEffectType& out, std::string& err) {
    const JsonValue* v = obj.find("effect_type");
    if (!v) {
        err = "Missing effect_type";
        return false;
    }
    if (v->is_int()) {
        int64_t x = 0;
        if (!v->try_get_int64(x) || x < 0 || x > static_cast<int64_t>(TechEffectType::AgeUpLandmark)) {
            err = "Invalid integer effect_type";
            return false;
        }
        out = static_cast<TechEffectType>(x);
        return true;
    }
    if (!v->is_string()) {
        err = "effect_type must be string or integer";
        return false;
    }
    const std::string& s = v->as_string();
    if (s == "None") { out = TechEffectType::None; return true; }
    if (s == "MeleeAtk") { out = TechEffectType::MeleeAtk; return true; }
    if (s == "MeleeArm") { out = TechEffectType::MeleeArm; return true; }
    if (s == "RangedAtk") { out = TechEffectType::RangedAtk; return true; }
    if (s == "RangedArm") { out = TechEffectType::RangedArm; return true; }
    if (s == "SiegeEngineering") { out = TechEffectType::SiegeEngineering; return true; }
    if (s == "FoodGather") { out = TechEffectType::FoodGather; return true; }
    if (s == "ProScouts") { out = TechEffectType::ProScouts; return true; }
    if (s == "WoodGather") { out = TechEffectType::WoodGather; return true; }
    if (s == "MiningGather") { out = TechEffectType::MiningGather; return true; }
    if (s == "VillagerHp") { out = TechEffectType::VillagerHp; return true; }
    if (s == "CarryCap") { out = TechEffectType::CarryCap; return true; }
    if (s == "HealRate") { out = TechEffectType::HealRate; return true; }
    if (s == "MonkHp") { out = TechEffectType::MonkHp; return true; }
    if (s == "RelicGold") { out = TechEffectType::RelicGold; return true; }
    if (s == "Chemistry") { out = TechEffectType::Chemistry; return true; }
    if (s == "Biology") { out = TechEffectType::Biology; return true; }
    if (s == "BuildingHp") { out = TechEffectType::BuildingHp; return true; }
    if (s == "Ballistics") { out = TechEffectType::Ballistics; return true; }
    if (s == "BoilingOil") { out = TechEffectType::BoilingOil; return true; }
    if (s == "SiegeHp") { out = TechEffectType::SiegeHp; return true; }
    if (s == "ShipArmor") { out = TechEffectType::ShipArmor; return true; }
    if (s == "ShipGunpowder") { out = TechEffectType::ShipGunpowder; return true; }
    if (s == "FishGather") { out = TechEffectType::FishGather; return true; }
    if (s == "ShipDemoDamage") { out = TechEffectType::ShipDemoDamage; return true; }
    if (s == "AgeUpLandmark") { out = TechEffectType::AgeUpLandmark; return true; }
    err = "Unknown effect_type: " + s;
    return false;
}

bool parse_map_style(const JsonValue& obj, MapStyle& out, std::string& err) {
    const JsonValue* v = obj.find("style");
    if (!v) {
        err = "Missing map style";
        return false;
    }
    if (v->is_int()) {
        int64_t x = 0;
        if (!v->try_get_int64(x) || x < 0 || x > static_cast<int64_t>(MapStyle::KingOfTheHill)) {
            err = "Invalid integer map style";
            return false;
        }
        out = static_cast<MapStyle>(x);
        return true;
    }
    if (!v->is_string()) {
        err = "Map style must be string or integer";
        return false;
    }
    const std::string& s = v->as_string();
    if (s == "DryArabia" || s == "dry_arabia") { out = MapStyle::DryArabia; return true; }
    if (s == "Archipelago" || s == "archipelago") { out = MapStyle::Archipelago; return true; }
    if (s == "HillAndDale" || s == "hill_and_dale") { out = MapStyle::HillAndDale; return true; }
    if (s == "KingOfTheHill" || s == "king_of_the_hill") { out = MapStyle::KingOfTheHill; return true; }
    err = "Unknown map style: " + s;
    return false;
}

bool parse_unit_def(const JsonValue& obj, UnitDef& u, std::string& err) {
    if (!obj.is_object()) {
        err = "Unit entry must be an object";
        return false;
    }
    return get_req_u8(obj, "slot", u.slot, err) &&
           get_req_str(obj, "id", u.id, err) &&
           get_req_u8(obj, "entity_class", u.entity_class, err) &&
           get_req_u8(obj, "min_age", u.min_age, err) &&
           get_req_u8(obj, "trained_at_build_slot", u.trained_at_build_slot, err) &&
           get_req_u8(obj, "pop_cost", u.pop_cost, err) &&
           get_req_cost(obj, u.cost, err) &&
           get_req_u16(obj, "train_ticks", u.train_ticks, err) &&
           get_req_i32(obj, "max_hp", u.max_hp, err) &&
           get_req_i32(obj, "attack_damage", u.attack_damage, err) &&
           get_req_i32(obj, "bonus_damage", u.bonus_damage, err) &&
           get_req_counter_mask(obj, u.counter_mask, err) &&
           get_req_i32(obj, "melee_armor", u.melee_armor, err) &&
           get_req_i32(obj, "ranged_armor", u.ranged_armor, err) &&
           get_req_i32(obj, "fire_armor", u.fire_armor, err) &&
           get_req_u16(obj, "attack_cd_ticks", u.attack_cd_ticks, err) &&
           get_req_fixed(obj, "move_speed", u.move_speed, err) &&
           get_req_fixed(obj, "attack_range", u.attack_range, err) &&
           get_req_fixed(obj, "min_range", u.min_range, err) &&
           get_req_fixed(obj, "splash_radius", u.splash_radius, err) &&
           get_req_fixed(obj, "collision_radius", u.collision_radius, err) &&
           get_req_u8(obj, "los_radius", u.los_radius, err) &&
           get_req_u8(obj, "garrison_cap", u.garrison_cap, err) &&
           get_req_u16(obj, "turn_rate_brad", u.turn_rate_brad, err) &&
           get_req_u16(obj, "pack_ticks", u.pack_ticks, err) &&
           get_req_i32(obj, "charge_bonus_damage", u.charge_bonus_damage, err) &&
           get_req_attr_flags(obj, u.attr_flags, err) &&
           get_req_u8(obj, "req_tech_slot", u.req_tech_slot, err) &&
           get_req_bool(obj, "is_heavy", u.is_heavy, err) &&
           get_req_bool(obj, "is_ranged", u.is_ranged, err) &&
           get_req_bool(obj, "is_cavalry", u.is_cavalry, err) &&
           get_req_bool(obj, "is_siege", u.is_siege, err);
}

bool parse_building_def(const JsonValue& obj, BuildingDef& b, std::string& err) {
    if (!obj.is_object()) {
        err = "Building entry must be an object";
        return false;
    }
    return get_req_u8(obj, "slot", b.slot, err) &&
           get_req_str(obj, "id", b.id, err) &&
           get_req_u8(obj, "entity_class", b.entity_class, err) &&
           get_req_u8(obj, "footprint_w", b.footprint_w, err) &&
           get_req_u8(obj, "footprint_h", b.footprint_h, err) &&
           get_req_cost(obj, b.cost, err) &&
           get_req_u16(obj, "build_ticks", b.build_ticks, err) &&
           get_req_i32(obj, "max_hp", b.max_hp, err) &&
           get_req_i32(obj, "melee_armor", b.melee_armor, err) &&
           get_req_i32(obj, "ranged_armor", b.ranged_armor, err) &&
           get_req_i32(obj, "fire_armor", b.fire_armor, err) &&
           get_req_u8(obj, "los_radius", b.los_radius, err) &&
           get_req_u8(obj, "min_age", b.min_age, err) &&
           get_req_u8(obj, "garrison_cap", b.garrison_cap, err) &&
           get_req_i32(obj, "attack_damage", b.attack_damage, err) &&
           get_req_fixed(obj, "attack_range", b.attack_range, err) &&
           get_req_u16(obj, "attack_cd_ticks", b.attack_cd_ticks, err) &&
           get_req_u8(obj, "pop_bonus", b.pop_bonus, err) &&
           get_req_attr_flags(obj, b.attr_flags, err) &&
           get_req_u8(obj, "influence_radius", b.influence_radius, err) &&
           get_req_u8(obj, "influence_type", b.influence_type, err) &&
           get_req_i32(obj, "influence_strength", b.influence_strength, err) &&
           get_req_u8(obj, "req_tech_slot", b.req_tech_slot, err) &&
           get_req_u8(obj, "spawns_unit_slot", b.spawns_unit_slot, err);
}

bool parse_tech_def(const JsonValue& obj, TechDef& t, std::string& err) {
    if (!obj.is_object()) {
        err = "Tech entry must be an object";
        return false;
    }
    return get_req_u8(obj, "slot", t.slot, err) &&
           get_req_str(obj, "id", t.id, err) &&
           get_req_u8(obj, "researched_at_build_slot", t.researched_at_build_slot, err) &&
           get_req_u8(obj, "min_age", t.min_age, err) &&
           get_req_u8(obj, "req_tech_slot", t.req_tech_slot, err) &&
           get_req_cost(obj, t.cost, err) &&
           get_req_u16(obj, "research_ticks", t.research_ticks, err) &&
           parse_tech_effect_type(obj, t.effect_type, err) &&
           get_req_i32(obj, "effect_value", t.effect_value, err) &&
           get_req_u8(obj, "target_landmark_build_slot", t.target_landmark_build_slot, err);
}

bool parse_map_tier(const JsonValue& obj, MapTierDef& t, std::string& err) {
    if (!obj.is_object()) {
        err = "MapTier entry must be an object";
        return false;
    }
    if (!get_req_str(obj, "id", t.id, err) ||
        !get_req_u16(obj, "width", t.width, err) ||
        !get_req_u16(obj, "height", t.height, err) ||
        !get_req_bool(obj, "1v1_default", t.is_1v1_default, err)) {
        return false;
    }
    if (t.id.empty()) {
        err = "MapTier id must be non-empty";
        return false;
    }
    if (t.width != t.height) {
        err = "MapTier dimensions must be square (width == height)";
        return false;
    }
    if (t.width == 0u || t.width > AOA_MAX_MAP_DIM) {
        err = "MapTier dimension out of range (must be in [1..AOA_MAX_MAP_DIM])";
        return false;
    }
    if ((t.width % AOA_SUBTILE_DIM) != 0u) {
        err = "MapTier dimension must be divisible by AOA_SUBTILE_DIM";
        return false;
    }
    return true;
}

bool parse_map_preset(const JsonValue& obj, MapPreset& m, std::string& err) {
    if (!obj.is_object()) {
        err = "MapPreset entry must be an object";
        return false;
    }
    return get_req_str(obj, "id", m.id, err) &&
           parse_map_style(obj, m.style, err) &&
           get_req_fixed(obj, "water_ratio", m.water_ratio, err) &&
           get_req_u8(obj, "sacred_site_count", m.sacred_site_count, err) &&
           get_req_u8(obj, "trade_post_count", m.trade_post_count, err) &&
           get_req_u8(obj, "relic_count", m.relic_count, err) &&
           get_req_u8(obj, "stealth_grove_count", m.stealth_grove_count, err) &&
           get_req_u8(obj, "cliff_count", m.cliff_count, err) &&
           get_req_u8(obj, "neutral_forest_clusters", m.neutral_forest_clusters, err) &&
           get_req_u8(obj, "neutral_gold_clusters", m.neutral_gold_clusters, err) &&
           get_req_u8(obj, "neutral_stone_clusters", m.neutral_stone_clusters, err) &&
           get_req_u8(obj, "neutral_deer_herds", m.neutral_deer_herds, err) &&
           get_req_u8(obj, "neutral_boars", m.neutral_boars, err) &&
           get_req_u8(obj, "starting_sheep_per_player", m.starting_sheep_per_player, err) &&
           get_req_u8(obj, "starting_berries_per_player", m.starting_berries_per_player, err) &&
           get_req_u8(obj, "base_elevation", m.base_elevation, err) &&
           get_req_u8(obj, "center_elevation", m.center_elevation, err);
}

bool parse_ruleset_object(const JsonValue& root, Ruleset& out, std::string& err) {
    if (!root.is_object()) {
        err = "Ruleset root must be a JSON object";
        return false;
    }
    if (!get_req_str(root, "civ_id", out.civ_id, err) ||
        !get_req_i32(root, "start_food", out.start_food, err) ||
        !get_req_i32(root, "start_wood", out.start_wood, err) ||
        !get_req_i32(root, "start_gold", out.start_gold, err) ||
        !get_req_i32(root, "start_stone", out.start_stone, err) ||
        !get_req_u32(root, "sacred_victory_ticks", out.sacred_victory_ticks, err) ||
        !get_req_u32(root, "wonder_victory_ticks", out.wonder_victory_ticks, err) ||
        !get_req_u32(root, "pop_hard_cap", out.pop_hard_cap, err)) {
        return false;
    }

    const JsonValue* traits_v = root.find("civ_trait_fx");
    if (!traits_v || !traits_v->is_array() || traits_v->as_array().size() != 16u) {
        err = "Missing or invalid civ_trait_fx[16]";
        return false;
    }
    for (size_t i = 0u; i < 16u; ++i) {
        Fixed32 fx = Fixed32::zero();
        if (!traits_v->as_array()[i].try_get_fixed(fx)) {
            err = "Invalid civ_trait_fx entry";
            return false;
        }
        out.civ_trait_fx[i] = fx.raw();
    }

    const JsonValue* units_v = root.find("units");
    if (!units_v || !units_v->is_array() || units_v->as_array().size() != Ruleset::kUnitCount) {
        err = "Ruleset must contain exactly 23 units";
        return false;
    }
    out.units.clear();
    out.units.reserve(Ruleset::kUnitCount);
    for (size_t i = 0u; i < Ruleset::kUnitCount; ++i) {
        UnitDef u;
        if (!parse_unit_def(units_v->as_array()[i], u, err)) {
            return false;
        }
        if (u.slot != i) {
            err = "Unit slot index mismatch";
            return false;
        }
        out.units.push_back(std::move(u));
    }

    const JsonValue* bldgs_v = root.find("buildings");
    if (!bldgs_v || !bldgs_v->is_array() || bldgs_v->as_array().size() != Ruleset::kBuildingCount) {
        err = "Ruleset must contain exactly 32 buildings";
        return false;
    }
    out.buildings.clear();
    out.buildings.reserve(Ruleset::kBuildingCount);
    for (size_t i = 0u; i < Ruleset::kBuildingCount; ++i) {
        BuildingDef b;
        if (!parse_building_def(bldgs_v->as_array()[i], b, err)) {
            return false;
        }
        if (b.slot != i) {
            err = "Building slot index mismatch";
            return false;
        }
        out.buildings.push_back(std::move(b));
    }

    const JsonValue* techs_v = root.find("techs");
    if (!techs_v || !techs_v->is_array() || techs_v->as_array().size() != Ruleset::kTechCount) {
        err = "Ruleset must contain exactly 44 techs";
        return false;
    }
    out.techs.clear();
    out.techs.reserve(Ruleset::kTechCount);
    for (size_t i = 0u; i < Ruleset::kTechCount; ++i) {
        TechDef t;
        if (!parse_tech_def(techs_v->as_array()[i], t, err)) {
            return false;
        }
        if (t.slot != i) {
            err = "Tech slot index mismatch";
            return false;
        }
        out.techs.push_back(std::move(t));
    }

    return true;
}

bool parse_maps_object(const JsonValue& root,
                       std::vector<MapTierDef>& out_tiers,
                       std::vector<MapPreset>& out_presets,
                       std::string& err) {
    if (!root.is_object()) {
        err = "Maps root must be a JSON object";
        return false;
    }

    const JsonValue* tiers_v = root.find("map_tiers");
    if (!tiers_v || !tiers_v->is_array() || tiers_v->as_array().size() != Ruleset::kMapTierCount) {
        err = "Maps JSON must contain map_tiers array with exactly 5 canonical tiers";
        return false;
    }

    struct CanonicalTierSpec {
        const char* id;
        uint16_t dim;
        bool is_1v1_default;
    };
    static constexpr CanonicalTierSpec kCanonicalTiers[Ruleset::kMapTierCount] = {
        {"micro",    104u, true},
        {"small",    128u, true},
        {"medium",   160u, false},
        {"large",    192u, false},
        {"gigantic", 256u, false}
    };

    out_tiers.clear();
    out_tiers.reserve(Ruleset::kMapTierCount);
    for (size_t i = 0u; i < Ruleset::kMapTierCount; ++i) {
        MapTierDef t;
        if (!parse_map_tier(tiers_v->as_array()[i], t, err)) {
            return false;
        }
        const CanonicalTierSpec& exp = kCanonicalTiers[i];
        if (t.id != exp.id || t.width != exp.dim || t.height != exp.dim) {
            err = std::string("MapTier mismatch at index ") + std::to_string(i) +
                  ": expected " + exp.id + " (" + std::to_string(exp.dim) + "x" +
                  std::to_string(exp.dim) + ")";
            return false;
        }
        if (t.is_1v1_default != exp.is_1v1_default) {
            err = std::string("MapTier 1v1_default flag mismatch for tier ") + t.id;
            return false;
        }
        out_tiers.push_back(std::move(t));
    }

    const JsonValue* presets_v = root.find("map_presets");
    if (!presets_v || !presets_v->is_array() || presets_v->as_array().empty()) {
        err = "Maps JSON must contain non-empty map_presets array";
        return false;
    }
    out_presets.clear();
    out_presets.reserve(presets_v->as_array().size());
    for (const auto& elem : presets_v->as_array()) {
        MapPreset m;
        if (!parse_map_preset(elem, m, err)) {
            return false;
        }
        out_presets.push_back(std::move(m));
    }
    return true;
}

bool apply_partial_ruleset_overrides(const JsonValue& obj, Ruleset& out, std::string& err) {
    if (obj.find("units") != nullptr || obj.find("buildings") != nullptr || obj.find("techs") != nullptr) {
        return parse_ruleset_object(obj, out, err);
    }
    if (const auto* v = obj.find("civ_id")) {
        if (!v->try_get_string(out.civ_id)) { err = "Invalid civ_id"; return false; }
    }
    if (const auto* v = obj.find("start_food")) {
        int64_t x = 0; if (!v->try_get_int64(x) || x < 0 || x > 2147483647LL) { err = "Invalid start_food"; return false; }
        out.start_food = static_cast<int32_t>(x);
    }
    if (const auto* v = obj.find("start_wood")) {
        int64_t x = 0; if (!v->try_get_int64(x) || x < 0 || x > 2147483647LL) { err = "Invalid start_wood"; return false; }
        out.start_wood = static_cast<int32_t>(x);
    }
    if (const auto* v = obj.find("start_gold")) {
        int64_t x = 0; if (!v->try_get_int64(x) || x < 0 || x > 2147483647LL) { err = "Invalid start_gold"; return false; }
        out.start_gold = static_cast<int32_t>(x);
    }
    if (const auto* v = obj.find("start_stone")) {
        int64_t x = 0; if (!v->try_get_int64(x) || x < 0 || x > 2147483647LL) { err = "Invalid start_stone"; return false; }
        out.start_stone = static_cast<int32_t>(x);
    }
    if (const auto* v = obj.find("sacred_victory_ticks")) {
        int64_t x = 0; if (!v->try_get_int64(x) || x <= 0 || x > 4294967295LL) { err = "Invalid sacred_victory_ticks"; return false; }
        out.sacred_victory_ticks = static_cast<uint32_t>(x);
    }
    if (const auto* v = obj.find("wonder_victory_ticks")) {
        int64_t x = 0; if (!v->try_get_int64(x) || x <= 0 || x > 4294967295LL) { err = "Invalid wonder_victory_ticks"; return false; }
        out.wonder_victory_ticks = static_cast<uint32_t>(x);
    }
    if (const auto* v = obj.find("pop_hard_cap")) {
        int64_t x = 0; if (!v->try_get_int64(x) || x <= 0 || x > 4294967295LL) { err = "Invalid pop_hard_cap"; return false; }
        out.pop_hard_cap = static_cast<uint32_t>(x);
    }
    return true;
}

UnitDef make_unit(uint8_t slot,
                  const char* id,
                  uint8_t entity_class,
                  uint8_t min_age,
                  uint8_t trained_at,
                  uint8_t pop_cost,
                  int32_t f, int32_t w, int32_t g, int32_t s,
                  uint16_t train_ticks,
                  int32_t max_hp,
                  int32_t atk,
                  int32_t bonus_dmg,
                  uint8_t counter_mask,
                  int32_t marm, int32_t rarm, int32_t farm,
                  uint16_t cd,
                  Fixed32 speed,
                  Fixed32 range,
                  Fixed32 min_range,
                  Fixed32 splash,
                  Fixed32 col_rad,
                  uint8_t los,
                  uint8_t garr_cap,
                  uint16_t turn_rate,
                  uint16_t pack_ticks,
                  int32_t charge_bonus,
                  uint32_t attrs,
                  uint8_t req_tech,
                  bool is_heavy,
                  bool is_ranged,
                  bool is_cav,
                  bool is_siege) {
    UnitDef u;
    u.slot = slot;
    u.id = id;
    u.entity_class = entity_class;
    u.min_age = min_age;
    u.trained_at_build_slot = trained_at;
    u.pop_cost = pop_cost;
    u.cost[RES_FOOD] = f;
    u.cost[RES_WOOD] = w;
    u.cost[RES_GOLD] = g;
    u.cost[RES_STONE] = s;
    u.train_ticks = train_ticks;
    u.max_hp = max_hp;
    u.attack_damage = atk;
    u.bonus_damage = bonus_dmg;
    u.counter_mask = counter_mask;
    u.melee_armor = marm;
    u.ranged_armor = rarm;
    u.fire_armor = farm;
    u.attack_cd_ticks = cd;
    u.move_speed = speed;
    u.attack_range = range;
    u.min_range = min_range;
    u.splash_radius = splash;
    u.collision_radius = col_rad;
    u.los_radius = los;
    u.garrison_cap = garr_cap;
    u.turn_rate_brad = turn_rate;
    u.pack_ticks = pack_ticks;
    u.charge_bonus_damage = charge_bonus;
    u.attr_flags = attrs;
    u.req_tech_slot = req_tech;
    u.is_heavy = is_heavy;
    u.is_ranged = is_ranged;
    u.is_cavalry = is_cav;
    u.is_siege = is_siege;
    return u;
}

BuildingDef make_bldg(uint8_t slot,
                      const char* id,
                      uint8_t entity_class,
                      uint8_t fw, uint8_t fh,
                      int32_t f, int32_t w, int32_t g, int32_t s,
                      uint16_t build_ticks,
                      int32_t max_hp,
                      int32_t marm, int32_t rarm, int32_t farm,
                      uint8_t los,
                      uint8_t min_age,
                      uint8_t garr_cap,
                      int32_t atk,
                      Fixed32 rng,
                      uint16_t cd,
                      uint8_t pop_bonus,
                      uint32_t attrs,
                      uint8_t inf_r, uint8_t inf_t, int32_t inf_s,
                      uint8_t req_tech,
                      uint8_t spawns_unit) {
    BuildingDef b;
    b.slot = slot;
    b.id = id;
    b.entity_class = entity_class;
    b.footprint_w = fw;
    b.footprint_h = fh;
    b.cost[RES_FOOD] = f;
    b.cost[RES_WOOD] = w;
    b.cost[RES_GOLD] = g;
    b.cost[RES_STONE] = s;
    b.build_ticks = build_ticks;
    b.max_hp = max_hp;
    b.melee_armor = marm;
    b.ranged_armor = rarm;
    b.fire_armor = farm;
    b.los_radius = los;
    b.min_age = min_age;
    b.garrison_cap = garr_cap;
    b.attack_damage = atk;
    b.attack_range = rng;
    b.attack_cd_ticks = cd;
    b.pop_bonus = pop_bonus;
    b.attr_flags = attrs;
    b.influence_radius = inf_r;
    b.influence_type = inf_t;
    b.influence_strength = inf_s;
    b.req_tech_slot = req_tech;
    b.spawns_unit_slot = spawns_unit;
    return b;
}

TechDef make_tech(uint8_t slot,
                  const char* id,
                  uint8_t researched_at,
                  uint8_t min_age,
                  uint8_t req_tech,
                  int32_t f, int32_t w, int32_t g, int32_t s,
                  uint16_t ticks,
                  TechEffectType fx_type,
                  int32_t fx_val,
                  uint8_t target_landmark) {
    TechDef t;
    t.slot = slot;
    t.id = id;
    t.researched_at_build_slot = researched_at;
    t.min_age = min_age;
    t.req_tech_slot = req_tech;
    t.cost[RES_FOOD] = f;
    t.cost[RES_WOOD] = w;
    t.cost[RES_GOLD] = g;
    t.cost[RES_STONE] = s;
    t.research_ticks = ticks;
    t.effect_type = fx_type;
    t.effect_value = fx_val;
    t.target_landmark_build_slot = target_landmark;
    return t;
}

} // namespace

Ruleset Ruleset::make_default() {
    Ruleset r;
    r.civ_id = "standard_universal_v1";
    r.start_food = 200;
    r.start_wood = 150;
    r.start_gold = 100;
    r.start_stone = 0;
    r.sacred_victory_ticks = 9600u;
    r.wonder_victory_ticks = 14400u;
    r.pop_hard_cap = 200u;

    for (size_t i = 0u; i < 16u; ++i) {
        r.civ_trait_fx[i] = (i == 13u || i == 15u) ? 0 : Fixed32::one().raw();
    }

    const Fixed32 r035 = fx_ratio(35, 100);
    const Fixed32 r045 = fx_ratio(45, 100);
    const Fixed32 r065 = fx_ratio(65, 100);
    const Fixed32 r075 = fx_ratio(75, 100);
    const Fixed32 r085 = fx_ratio(85, 100);
    const Fixed32 r090 = fx_ratio(90, 100);

    r.units = {
        make_unit(0, "unit.villager", 0, 0, 0, 1, 50, 0, 0, 0, 320, 50, 6, 0, COUNTER_NONE, 0, 0, 0, 24,
                  fx_ratio(1125, 1000), r085, Fixed32::zero(), Fixed32::zero(), r035, 6, 0, 0, 0, 0,
                  ATTR_NONE, 255, false, false, false, false),
        make_unit(1, "unit.scout", 1, 0, 0, 1, 60, 0, 0, 0, 360, 85, 4, 0, COUNTER_NONE, 0, 0, 0, 24,
                  fx_ratio(1625, 1000), r085, Fixed32::zero(), Fixed32::zero(), r045, 9, 0, 0, 0, 0,
                  ATTR_PRO_SCOUTS | ATTR_STEALTH_CAPABLE, 255, false, false, true, false),
        make_unit(2, "unit.spearman", 2, 0, 6, 1, 60, 20, 0, 0, 240, 90, 7, 15, COUNTER_ANTI_CAV, 0, 0, 0, 24,
                  fx_ratio(125, 100), Fixed32::one(), Fixed32::zero(), Fixed32::zero(), r035, 6, 0, 0, 0, 0,
                  ATTR_BRACING | ATTR_FIELD_BUILD_SIEGE | ATTR_WALL_BOARDABLE, 255, false, false, false, false),
        make_unit(3, "unit.man_at_arms", 3, 2, 6, 1, 100, 0, 20, 0, 360, 155, 12, 0, COUNTER_NONE, 4, 4, 0, 22,
                  fx_ratio(1125, 1000), r085, Fixed32::zero(), Fixed32::zero(), r035, 6, 0, 0, 0, 0,
                  ATTR_FIELD_BUILD_SIEGE | ATTR_WALL_BOARDABLE, 255, true, false, false, false),
        make_unit(4, "unit.archer", 4, 1, 7, 1, 30, 50, 0, 0, 240, 70, 5, 5, COUNTER_NONE, 0, 0, 0, 24,
                  fx_ratio(125, 100), fx_ratio(5, 1), Fixed32::zero(), Fixed32::zero(), r035, 7, 0, 0, 0, 0,
                  ATTR_WALL_BOARDABLE, 255, false, true, false, false),
        make_unit(5, "unit.crossbowman", 5, 2, 7, 1, 80, 0, 40, 0, 360, 80, 12, 9, COUNTER_ANTI_ARMOR, 0, 0, 0, 30,
                  fx_ratio(1125, 1000), fx_ratio(5, 1), Fixed32::zero(), Fixed32::zero(), r035, 7, 0, 0, 0, 0,
                  ATTR_WALL_BOARDABLE, 255, false, true, false, false),
        make_unit(6, "unit.handcannoneer", 6, 3, 7, 1, 120, 0, 120, 0, 560, 130, 35, 0, COUNTER_NONE, 0, 0, 0, 32,
                  fx_ratio(1125, 1000), fx_ratio(4, 1), Fixed32::zero(), Fixed32::zero(), r035, 7, 0, 0, 0, 0,
                  ATTR_WALL_BOARDABLE, 255, false, true, false, false),
        make_unit(7, "unit.horseman", 7, 1, 8, 1, 100, 20, 0, 0, 360, 125, 9, 9, COUNTER_NONE, 0, 2, 0, 24,
                  fx_ratio(1875, 1000), r090, Fixed32::zero(), Fixed32::zero(), r045, 7, 0, 0, 0, 6,
                  ATTR_CHARGE, 255, false, false, true, false),
        make_unit(8, "unit.knight", 8, 2, 8, 1, 140, 0, 100, 0, 560, 230, 20, 0, COUNTER_NONE, 4, 4, 0, 24,
                  fx_ratio(1625, 1000), r090, Fixed32::zero(), Fixed32::zero(), r045, 7, 0, 0, 0, 12,
                  ATTR_CHARGE, 255, true, false, true, false),
        make_unit(9, "unit.monk", 9, 2, 12, 1, 0, 0, 150, 0, 480, 90, 0, 0, COUNTER_NONE, 0, 0, 0, 24,
                  fx_ratio(1125, 1000), fx_ratio(5, 1), Fixed32::zero(), Fixed32::zero(), r035, 7, 0, 0, 0, 0,
                  ATTR_CONVERT_WOLOLO | ATTR_HEAL, 255, false, false, false, false),
        make_unit(10, "unit.battering_ram", 10, 1, 9, 3, 0, 250, 0, 0, 640, 420, 200, 150, COUNTER_ANTI_BUILDING, 0, 45, 0, 80,
                  fx_ratio(75, 100), fx_ratio(125, 100), Fixed32::zero(), Fixed32::zero(), r065, 5, 16, 0, 0, 0,
                  ATTR_GARRISONABLE | ATTR_FIRE_ARMOR, 12, false, false, false, true),
        make_unit(11, "unit.siege_tower", 10, 1, 9, 1, 0, 100, 0, 0, 320, 320, 0, 0, COUNTER_NONE, 0, 45, 0, 32,
                  fx_ratio(875, 1000), fx_ratio(125, 100), Fixed32::zero(), Fixed32::zero(), r065, 6, 8, 0, 0, 0,
                  ATTR_SIEGE_TOWER | ATTR_GARRISONABLE | ATTR_FIRE_ARMOR, 12, false, false, false, true),
        make_unit(12, "unit.mangonel", 11, 2, 9, 3, 0, 400, 200, 0, 640, 240, 36, 0, COUNTER_NONE, 0, 10, 0, 80,
                  fx_ratio(75, 100), fx_ratio(8, 1), fx_ratio(2, 1), fx_ratio(15, 10), r065, 9, 0, 0, 32, 0,
                  ATTR_PACK_UNPACK | ATTR_FIRE_ARMOR, 255, false, true, false, true),
        make_unit(13, "unit.springald", 11, 2, 9, 3, 0, 250, 250, 0, 560, 200, 30, 40, COUNTER_ANTI_ARMOR, 0, 10, 0, 48,
                  fx_ratio(875, 1000), fx_ratio(12, 1), Fixed32::zero(), Fixed32::zero(), r065, 12, 0, 0, 24, 0,
                  ATTR_PACK_UNPACK | ATTR_FIRE_ARMOR, 255, false, true, false, true),
        make_unit(14, "unit.trebuchet", 11, 2, 9, 3, 0, 400, 350, 0, 640, 210, 50, 150, COUNTER_ANTI_BUILDING, 0, 10, 0, 128,
                  fx_ratio(625, 1000), fx_ratio(16, 1), fx_ratio(4, 1), r075, r065, 14, 0, 0, 48, 0,
                  ATTR_PACK_UNPACK | ATTR_FIRE_ARMOR, 255, false, true, false, true),
        make_unit(15, "unit.bombard", 11, 3, 9, 3, 0, 400, 600, 0, 720, 360, 85, 120, COUNTER_ANTI_BUILDING, 0, 12, 0, 96,
                  fx_ratio(625, 1000), fx_ratio(10, 1), Fixed32::zero(), Fixed32::zero(), r065, 11, 0, 0, 32, 0,
                  ATTR_PACK_UNPACK | ATTR_FIRE_ARMOR, 255, false, true, false, true),
        make_unit(16, "unit.trader", 12, 1, 11, 1, 0, 60, 60, 0, 400, 90, 0, 0, COUNTER_NONE, 0, 0, 0, 24,
                  fx_ratio(15, 10), Fixed32::zero(), Fixed32::zero(), Fixed32::zero(), r045, 6, 0, 0, 0, 0,
                  ATTR_NONE, 255, false, false, false, false),
        make_unit(17, "naval.fishing_boat", 13, 0, 14, 1, 0, 75, 0, 0, 400, 120, 0, 0, COUNTER_NONE, 0, 2, 0, 24,
                  fx_ratio(1375, 1000), Fixed32::zero(), Fixed32::zero(), Fixed32::zero(), r065, 7, 0, 2048, 0, 0,
                  ATTR_NAVAL | ATTR_FIRE_ARMOR, 255, false, false, false, false),
        make_unit(18, "naval.trade_ship", 13, 1, 14, 2, 0, 100, 100, 0, 480, 180, 0, 0, COUNTER_NONE, 0, 4, 0, 24,
                  fx_ratio(15, 10), Fixed32::zero(), Fixed32::zero(), Fixed32::zero(), r065, 7, 0, 1024, 0, 0,
                  ATTR_NAVAL | ATTR_FIRE_ARMOR, 255, false, false, false, false),
        make_unit(19, "naval.transport_ship", 14, 0, 14, 1, 0, 100, 0, 0, 320, 250, 0, 0, COUNTER_NONE, 0, 4, 0, 24,
                  fx_ratio(15, 10), fx_ratio(5, 1), Fixed32::zero(), Fixed32::zero(), r065, 7, 16, 1024, 0, 0,
                  ATTR_NAVAL | ATTR_GARRISONABLE | ATTR_MAN_THE_SAILS | ATTR_FIRE_ARMOR, 255, false, false, false, false),
        make_unit(20, "naval.arrow_ship", 15, 1, 14, 3, 0, 120, 60, 0, 480, 280, 14, 12, COUNTER_ANTI_SHIP, 0, 5, 2, 32,
                  fx_ratio(1625, 1000), fx_ratio(6, 1), Fixed32::zero(), Fixed32::zero(), r065, 8, 0, 2048, 0, 0,
                  ATTR_NAVAL | ATTR_FIRE_ARMOR, 255, false, true, false, false),
        make_unit(21, "naval.demolition_ship", 15, 2, 14, 2, 0, 80, 80, 0, 400, 170, 120, 100, COUNTER_ANTI_SHIP | COUNTER_ANTI_BUILDING, 0, 2, 0, 16,
                  fx_ratio(1875, 1000), fx_ratio(125, 100), Fixed32::zero(), fx_ratio(25, 10), r065, 7, 0, 2048, 0, 0,
                  ATTR_NAVAL | ATTR_DEMOLITION_BLAST | ATTR_FIRE_ARMOR, 255, false, false, false, false),
        make_unit(22, "naval.war_galley", 15, 2, 14, 4, 0, 200, 200, 0, 640, 480, 30, 25, COUNTER_ANTI_SHIP, 0, 8, 3, 48,
                  fx_ratio(125, 100), fx_ratio(9, 1), Fixed32::zero(), Fixed32::zero(), r065, 10, 0, 1024, 0, 0,
                  ATTR_NAVAL | ATTR_FIRE_ARMOR, 255, true, true, false, false)
    };

    r.buildings = {
        make_bldg(0, "building.town_center", 16, 4, 4, 0, 400, 0, 300, 1200, 2400, 5, 5, 5, 10, 1, 15, 8, fx_ratio(6, 1), 24, 10,
                  ATTR_DROP_OFF_FOOD | ATTR_DROP_OFF_WOOD | ATTR_DROP_OFF_GOLD_STONE | ATTR_GARRISONABLE | ATTR_FIRE_ARMOR | ATTR_INFLUENCE_AURA,
                  6, 1, 10, 255, 255),
        make_bldg(1, "building.house", 19, 2, 2, 0, 50, 0, 0, 160, 450, 0, 2, 0, 4, 0, 0, 0, Fixed32::zero(), 0, 10,
                  ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(2, "building.farm", 19, 2, 2, 0, 75, 0, 0, 96, 300, 0, 0, 0, 3, 0, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(3, "building.mill", 19, 2, 2, 0, 50, 0, 0, 160, 550, 0, 3, 0, 5, 0, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_DROP_OFF_FOOD | ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(4, "building.lumber_camp", 19, 2, 2, 0, 50, 0, 0, 160, 550, 0, 3, 0, 5, 0, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_DROP_OFF_WOOD | ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(5, "building.mining_camp", 19, 2, 2, 0, 50, 0, 0, 160, 550, 0, 3, 0, 5, 0, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_DROP_OFF_GOLD_STONE | ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(6, "building.barracks", 18, 3, 3, 0, 150, 0, 0, 320, 1200, 3, 5, 0, 6, 0, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(7, "building.archery_range", 18, 3, 3, 0, 150, 0, 0, 320, 1200, 3, 5, 0, 6, 1, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(8, "building.stable", 18, 3, 3, 0, 150, 0, 0, 320, 1200, 3, 5, 0, 6, 1, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(9, "building.siege_workshop", 18, 3, 3, 0, 250, 0, 0, 480, 1500, 3, 5, 0, 6, 2, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(10, "building.blacksmith", 19, 3, 3, 0, 150, 0, 0, 320, 1200, 3, 5, 0, 6, 1, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_FIRE_ARMOR | ATTR_INFLUENCE_AURA, 4, 2, 15, 255, 255),
        make_bldg(11, "building.market", 19, 3, 3, 0, 100, 0, 0, 240, 1000, 2, 4, 0, 6, 1, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(12, "building.monastery", 19, 3, 3, 0, 200, 0, 0, 400, 1200, 2, 4, 0, 6, 2, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(13, "building.university", 19, 3, 3, 0, 450, 0, 0, 640, 1800, 3, 5, 0, 6, 3, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(14, "building.dock", 20, 3, 3, 0, 150, 0, 0, 320, 1400, 3, 5, 0, 8, 0, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_NAVAL | ATTR_DROP_OFF_FOOD | ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(15, "building.outpost", 16, 2, 2, 0, 100, 0, 0, 480, 750, 2, 4, 0, 11, 0, 5, 6, fx_ratio(6, 1), 24, 0,
                  ATTR_GARRISONABLE | ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(16, "building.keep", 16, 4, 4, 0, 0, 0, 900, 1280, 5000, 6, 8, 5, 10, 2, 15, 12, fx_ratio(8, 1), 20, 0,
                  ATTR_GARRISONABLE | ATTR_BOILING_OIL | ATTR_FIRE_ARMOR | ATTR_INFLUENCE_AURA, 6, 3, 20, 255, 255),
        make_bldg(17, "building.landmark_feudal_a", 17, 4, 4, 400, 0, 200, 0, 960, 3500, 5, 6, 4, 8, 0, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_LANDMARK | ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(18, "building.landmark_feudal_b", 17, 4, 4, 400, 0, 200, 0, 960, 3500, 5, 6, 4, 8, 0, 8, 8, fx_ratio(7, 1), 24, 0,
                  ATTR_LANDMARK | ATTR_GARRISONABLE | ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(19, "building.landmark_castle_a", 17, 4, 4, 1200, 0, 600, 0, 1440, 4500, 5, 7, 5, 8, 1, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_LANDMARK | ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(20, "building.landmark_castle_b", 17, 4, 4, 1200, 0, 600, 0, 1440, 4500, 5, 7, 5, 9, 1, 12, 10, fx_ratio(8, 1), 22, 0,
                  ATTR_LANDMARK | ATTR_GARRISONABLE | ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(21, "building.landmark_imperial_a", 17, 4, 4, 2400, 0, 1200, 0, 1920, 5500, 6, 8, 6, 9, 2, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_LANDMARK | ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(22, "building.landmark_imperial_b", 17, 4, 4, 2400, 0, 1200, 0, 1920, 5500, 6, 8, 6, 10, 2, 15, 12, fx_ratio(8, 1), 20, 0,
                  ATTR_LANDMARK | ATTR_GARRISONABLE | ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(23, "building.wonder", 17, 5, 5, 3000, 3000, 3000, 3000, 3200, 6000, 6, 8, 6, 10, 3, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_WONDER | ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(24, "wall.palisade_segment", 22, 1, 1, 0, 5, 0, 0, 48, 450, 0, 3, 0, 4, 0, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(25, "wall.palisade_gate", 21, 4, 1, 0, 25, 0, 0, 128, 900, 0, 4, 0, 4, 0, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_GATE | ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(26, "wall.stone_segment", 22, 1, 1, 0, 0, 0, 15, 96, 1200, 5, 10, 4, 5, 1, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_WALL_BOARDABLE | ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(27, "wall.stone_gate", 21, 4, 1, 0, 0, 0, 75, 256, 2400, 5, 10, 4, 5, 1, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_WALL_BOARDABLE | ATTR_GATE | ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(28, "wall.stone_tower", 22, 1, 1, 0, 0, 0, 300, 480, 2000, 5, 10, 4, 9, 1, 4, 10, fx_ratio(8, 1), 24, 0,
                  ATTR_WALL_BOARDABLE | ATTR_BOILING_OIL | ATTR_GARRISONABLE | ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(29, "wall.stone_ramp", 22, 2, 2, 0, 0, 0, 50, 160, 1400, 4, 8, 4, 5, 1, 0, 0, Fixed32::zero(), 0, 0,
                  ATTR_WALL_BOARDABLE | ATTR_WALL_RAMP | ATTR_FIRE_ARMOR, 0, 0, 0, 255, 255),
        make_bldg(30, "building.field_battering_ram", 10, 1, 1, 0, 250, 0, 0, 320, 420, 0, 45, 0, 5, 1, 16, 0, Fixed32::zero(), 0, 0,
                  ATTR_FIRE_ARMOR, 0, 0, 0, 12, 10),
        make_bldg(31, "building.field_siege_tower", 10, 1, 1, 0, 100, 0, 0, 192, 320, 0, 45, 0, 6, 1, 8, 0, Fixed32::zero(), 0, 0,
                  ATTR_FIRE_ARMOR, 0, 0, 0, 12, 11)
    };

    r.techs = {
        make_tech(0,  "tech.melee_atk_1",         10, 1, 255, 25, 0, 75, 0, 480, TechEffectType::MeleeAtk, 1, 255),
        make_tech(1,  "tech.melee_atk_2",         10, 2,   0, 100, 0, 250, 0, 720, TechEffectType::MeleeAtk, 1, 255),
        make_tech(2,  "tech.melee_atk_3",         10, 3,   1, 250, 0, 500, 0, 960, TechEffectType::MeleeAtk, 1, 255),
        make_tech(3,  "tech.melee_arm_1",         10, 1, 255, 25, 0, 75, 0, 480, TechEffectType::MeleeArm, 1, 255),
        make_tech(4,  "tech.melee_arm_2",         10, 2,   3, 100, 0, 250, 0, 720, TechEffectType::MeleeArm, 1, 255),
        make_tech(5,  "tech.melee_arm_3",         10, 3,   4, 250, 0, 500, 0, 960, TechEffectType::MeleeArm, 1, 255),
        make_tech(6,  "tech.ranged_atk_1",        10, 1, 255, 25, 0, 75, 0, 480, TechEffectType::RangedAtk, 1, 255),
        make_tech(7,  "tech.ranged_atk_2",        10, 2,   6, 100, 0, 250, 0, 720, TechEffectType::RangedAtk, 1, 255),
        make_tech(8,  "tech.ranged_atk_3",        10, 3,   7, 250, 0, 500, 0, 960, TechEffectType::RangedAtk, 1, 255),
        make_tech(9,  "tech.ranged_arm_1",        10, 1, 255, 25, 0, 75, 0, 480, TechEffectType::RangedArm, 1, 255),
        make_tech(10, "tech.ranged_arm_2",        10, 2,   9, 100, 0, 250, 0, 720, TechEffectType::RangedArm, 1, 255),
        make_tech(11, "tech.ranged_arm_3",        10, 3,  10, 250, 0, 500, 0, 960, TechEffectType::RangedArm, 1, 255),
        make_tech(12, "tech.siege_engineering",    10, 1, 255, 0, 50, 125, 0, 480, TechEffectType::SiegeEngineering, 1, 255),
        make_tech(13, "tech.horticulture",         3, 1, 255, 0, 75, 175, 0, 480, TechEffectType::FoodGather, 15, 255),
        make_tech(14, "tech.fertilization",        3, 2,  13, 0, 100, 250, 0, 720, TechEffectType::FoodGather, 15, 255),
        make_tech(15, "tech.cross_breeding",       3, 3,  14, 0, 200, 500, 0, 960, TechEffectType::FoodGather, 15, 255),
        make_tech(16, "tech.pro_scouts",           3, 1, 255, 0, 75, 275, 0, 720, TechEffectType::ProScouts, 1, 255),
        make_tech(17, "tech.double_broadaxe",      4, 1, 255, 0, 75, 175, 0, 480, TechEffectType::WoodGather, 15, 255),
        make_tech(18, "tech.lumber_preservation",  4, 2,  17, 0, 100, 250, 0, 720, TechEffectType::WoodGather, 15, 255),
        make_tech(19, "tech.crosscut_saw",         4, 3,  18, 0, 200, 500, 0, 960, TechEffectType::WoodGather, 15, 255),
        make_tech(20, "tech.specialized_pick",     5, 1, 255, 0, 75, 175, 0, 480, TechEffectType::MiningGather, 15, 255),
        make_tech(21, "tech.shaft_mining",         5, 2,  20, 0, 100, 250, 0, 720, TechEffectType::MiningGather, 15, 255),
        make_tech(22, "tech.cupellation",          5, 3,  21, 0, 200, 500, 0, 960, TechEffectType::MiningGather, 15, 255),
        make_tech(23, "tech.textiles",             0, 1, 255, 50, 0, 100, 0, 320, TechEffectType::VillagerHp, 25, 255),
        make_tech(24, "tech.wheelbarrow",          3, 0, 255, 0, 50, 150, 0, 480, TechEffectType::CarryCap, 5, 255),
        make_tech(25, "tech.herbal_medicine",     12, 2, 255, 0, 0, 100, 0, 480, TechEffectType::HealRate, 50, 255),
        make_tech(26, "tech.piety",               12, 2, 255, 0, 0, 200, 0, 640, TechEffectType::MonkHp, 40, 255),
        make_tech(27, "tech.tithe_barns",         12, 3, 255, 0, 0, 350, 0, 720, TechEffectType::RelicGold, 25, 255),
        make_tech(28, "tech.chemistry",           13, 3, 255, 300, 0, 700, 0, 960, TechEffectType::Chemistry, 20, 255),
        make_tech(29, "tech.biology",             13, 3, 255, 300, 0, 700, 0, 960, TechEffectType::Biology, 20, 255),
        make_tech(30, "tech.court_architects",    13, 3, 255, 0, 300, 700, 0, 960, TechEffectType::BuildingHp, 30, 255),
        make_tech(31, "tech.ballistics",          13, 3, 255, 0, 300, 700, 0, 960, TechEffectType::Ballistics, 1, 255),
        make_tech(32, "tech.boiling_oil",         13, 2, 255, 0, 100, 250, 0, 640, TechEffectType::BoilingOil, 1, 255),
        make_tech(33, "tech.siege_works",         13, 3, 255, 0, 300, 700, 0, 960, TechEffectType::SiegeHp, 20, 255),
        make_tech(34, "tech.armored_hull",        14, 2, 255, 0, 150, 350, 0, 720, TechEffectType::ShipArmor, 2, 255),
        make_tech(35, "tech.naval_gunpowder",     14, 3, 255, 0, 250, 500, 0, 960, TechEffectType::ShipGunpowder, 20, 255),
        make_tech(36, "tech.drift_nets",          14, 1, 255, 0, 75, 175, 0, 480, TechEffectType::FishGather, 20, 255),
        make_tech(37, "tech.incendiaries",        14, 3, 255, 0, 200, 400, 0, 720, TechEffectType::ShipDemoDamage, 40, 255),
        make_tech(38, "tech.age_feudal_a",         0, 0, 255, 400, 0, 200, 0, 960, TechEffectType::AgeUpLandmark, 1, 17),
        make_tech(39, "tech.age_feudal_b",         0, 0, 255, 400, 0, 200, 0, 960, TechEffectType::AgeUpLandmark, 1, 18),
        make_tech(40, "tech.age_castle_a",         0, 1, 255, 1200, 0, 600, 0, 1440, TechEffectType::AgeUpLandmark, 2, 19),
        make_tech(41, "tech.age_castle_b",         0, 1, 255, 1200, 0, 600, 0, 1440, TechEffectType::AgeUpLandmark, 2, 20),
        make_tech(42, "tech.age_imperial_a",       0, 2, 255, 2400, 0, 1200, 0, 1920, TechEffectType::AgeUpLandmark, 3, 21),
        make_tech(43, "tech.age_imperial_b",       0, 2, 255, 2400, 0, 1200, 0, 1920, TechEffectType::AgeUpLandmark, 3, 22)
    };

    r.map_tiers = {
        MapTierDef{"micro",    104u, 104u, true},
        MapTierDef{"small",    128u, 128u, true},
        MapTierDef{"medium",   160u, 160u, false},
        MapTierDef{"large",    192u, 192u, false},
        MapTierDef{"gigantic", 256u, 256u, false}
    };

    r.map_presets = {
        MapPreset{
            "dry_arabia", MapStyle::DryArabia, Fixed32::zero(),
            3u, 2u, 5u, 4u, 4u, 8u, 6u, 4u, 4u, 2u, 6u, 6u, 0u, 0u
        },
        MapPreset{
            "archipelago", MapStyle::Archipelago, fx_ratio(45, 100),
            2u, 2u, 4u, 2u, 0u, 4u, 4u, 4u, 2u, 0u, 6u, 6u, 0u, 0u
        },
        MapPreset{
            "hill_and_dale", MapStyle::HillAndDale, fx_ratio(5, 100),
            3u, 2u, 5u, 6u, 6u, 8u, 6u, 4u, 4u, 2u, 6u, 6u, 2u, 0u
        },
        MapPreset{
            "king_of_the_hill", MapStyle::KingOfTheHill, Fixed32::zero(),
            1u, 2u, 5u, 4u, 4u, 8u, 8u, 6u, 4u, 2u, 6u, 6u, 0u, 2u
        }
    };

    return r;
}

bool Ruleset::load_from_json_strings(std::string_view ruleset_json,
                                     std::string_view maps_json,
                                     Ruleset& out,
                                     std::string& out_error) {
    out_error.clear();
    const auto r_res = aoa::sim::json::parse_json(ruleset_json);
    if (!r_res.ok) {
        out_error = "Ruleset JSON parse error: " + r_res.error;
        return false;
    }
    const auto m_res = aoa::sim::json::parse_json(maps_json);
    if (!m_res.ok) {
        out_error = "Maps JSON parse error: " + m_res.error;
        return false;
    }

    Ruleset tmp;
    if (!parse_ruleset_object(r_res.root, tmp, out_error)) {
        return false;
    }
    if (!parse_maps_object(m_res.root, tmp.map_tiers, tmp.map_presets, out_error)) {
        return false;
    }
    out = std::move(tmp);
    return true;
}

bool Ruleset::load_from_files(const std::string& ruleset_path,
                            const std::string& maps_path,
                            Ruleset& out,
                            std::string& out_error) {
    out_error.clear();
    std::string ruleset_str;
    if (!read_file_binary(ruleset_path, ruleset_str, out_error)) {
        return false;
    }
    std::string maps_str;
    if (!read_file_binary(maps_path, maps_str, out_error)) {
        return false;
    }
    return load_from_json_strings(ruleset_str, maps_str, out, out_error);
}

const UnitDef* Ruleset::find_unit(uint8_t slot) const noexcept {
    if (slot >= units.size()) {
        return nullptr;
    }
    return &units[slot];
}

const BuildingDef* Ruleset::find_building(uint8_t slot) const noexcept {
    if (slot >= buildings.size()) {
        return nullptr;
    }
    return &buildings[slot];
}

const TechDef* Ruleset::find_tech(uint8_t slot) const noexcept {
    if (slot >= techs.size()) {
        return nullptr;
    }
    return &techs[slot];
}

const MapTierDef* Ruleset::find_map_tier(std::string_view tier_id) const noexcept {
    for (const auto& t : map_tiers) {
        if (t.id == tier_id) {
            return &t;
        }
    }
    return nullptr;
}

const MapPreset* Ruleset::find_map_preset(std::string_view map_id) const noexcept {
    for (const auto& m : map_presets) {
        if (m.id == map_id) {
            return &m;
        }
    }
    return nullptr;
}

uint64_t Ruleset::xxh64() const noexcept {
    aoa::math::XXH64State h(0ULL);
    write_str(h, civ_id);
    write_i32_le(h, start_food);
    write_i32_le(h, start_wood);
    write_i32_le(h, start_gold);
    write_i32_le(h, start_stone);
    write_u32_le(h, sacred_victory_ticks);
    write_u32_le(h, wonder_victory_ticks);
    write_u32_le(h, pop_hard_cap);
    for (size_t i = 0u; i < 16u; ++i) {
        write_i32_le(h, civ_trait_fx[i]);
    }

    write_u32_le(h, static_cast<uint32_t>(units.size()));
    for (const auto& u : units) {
        write_u8(h, u.slot);
        write_str(h, u.id);
        write_u8(h, u.entity_class);
        write_u8(h, u.min_age);
        write_u8(h, u.trained_at_build_slot);
        write_u8(h, u.pop_cost);
        for (size_t c = 0u; c < RES_COUNT; ++c) {
            write_i32_le(h, u.cost[c]);
        }
        write_u16_le(h, u.train_ticks);
        write_i32_le(h, u.max_hp);
        write_i32_le(h, u.attack_damage);
        write_i32_le(h, u.bonus_damage);
        write_u8(h, u.counter_mask);
        write_i32_le(h, u.melee_armor);
        write_i32_le(h, u.ranged_armor);
        write_i32_le(h, u.fire_armor);
        write_u16_le(h, u.attack_cd_ticks);
        write_i32_le(h, u.move_speed.raw());
        write_i32_le(h, u.attack_range.raw());
        write_i32_le(h, u.min_range.raw());
        write_i32_le(h, u.splash_radius.raw());
        write_i32_le(h, u.collision_radius.raw());
        write_u8(h, u.los_radius);
        write_u8(h, u.garrison_cap);
        write_u16_le(h, u.turn_rate_brad);
        write_u16_le(h, u.pack_ticks);
        write_i32_le(h, u.charge_bonus_damage);
        write_u32_le(h, u.attr_flags);
        write_u8(h, u.req_tech_slot);
        write_u8(h, u.is_heavy ? 1u : 0u);
        write_u8(h, u.is_ranged ? 1u : 0u);
        write_u8(h, u.is_cavalry ? 1u : 0u);
        write_u8(h, u.is_siege ? 1u : 0u);
    }

    write_u32_le(h, static_cast<uint32_t>(buildings.size()));
    for (const auto& b : buildings) {
        write_u8(h, b.slot);
        write_str(h, b.id);
        write_u8(h, b.entity_class);
        write_u8(h, b.footprint_w);
        write_u8(h, b.footprint_h);
        for (size_t c = 0u; c < RES_COUNT; ++c) {
            write_i32_le(h, b.cost[c]);
        }
        write_u16_le(h, b.build_ticks);
        write_i32_le(h, b.max_hp);
        write_i32_le(h, b.melee_armor);
        write_i32_le(h, b.ranged_armor);
        write_i32_le(h, b.fire_armor);
        write_u8(h, b.los_radius);
        write_u8(h, b.min_age);
        write_u8(h, b.garrison_cap);
        write_i32_le(h, b.attack_damage);
        write_i32_le(h, b.attack_range.raw());
        write_u16_le(h, b.attack_cd_ticks);
        write_u8(h, b.pop_bonus);
        write_u32_le(h, b.attr_flags);
        write_u8(h, b.influence_radius);
        write_u8(h, b.influence_type);
        write_i32_le(h, b.influence_strength);
        write_u8(h, b.req_tech_slot);
        write_u8(h, b.spawns_unit_slot);
    }

    write_u32_le(h, static_cast<uint32_t>(techs.size()));
    for (const auto& t : techs) {
        write_u8(h, t.slot);
        write_str(h, t.id);
        write_u8(h, t.researched_at_build_slot);
        write_u8(h, t.min_age);
        write_u8(h, t.req_tech_slot);
        for (size_t c = 0u; c < RES_COUNT; ++c) {
            write_i32_le(h, t.cost[c]);
        }
        write_u16_le(h, t.research_ticks);
        write_u8(h, static_cast<uint8_t>(t.effect_type));
        write_i32_le(h, t.effect_value);
        write_u8(h, t.target_landmark_build_slot);
    }

    write_u32_le(h, static_cast<uint32_t>(map_tiers.size()));
    for (const auto& mt : map_tiers) {
        write_str(h, mt.id);
        write_u16_le(h, mt.width);
        write_u16_le(h, mt.height);
        write_u8(h, mt.is_1v1_default ? 1u : 0u);
    }

    write_u32_le(h, static_cast<uint32_t>(map_presets.size()));
    for (const auto& m : map_presets) {
        write_str(h, m.id);
        write_u8(h, static_cast<uint8_t>(m.style));
        write_i32_le(h, m.water_ratio.raw());
        write_u8(h, m.sacred_site_count);
        write_u8(h, m.trade_post_count);
        write_u8(h, m.relic_count);
        write_u8(h, m.stealth_grove_count);
        write_u8(h, m.cliff_count);
        write_u8(h, m.neutral_forest_clusters);
        write_u8(h, m.neutral_gold_clusters);
        write_u8(h, m.neutral_stone_clusters);
        write_u8(h, m.neutral_deer_herds);
        write_u8(h, m.neutral_boars);
        write_u8(h, m.starting_sheep_per_player);
        write_u8(h, m.starting_berries_per_player);
        write_u8(h, m.base_elevation);
        write_u8(h, m.center_elevation);
    }

    return h.digest();
}

bool parse_world_config(const char* config_json,
                        uint32_t player_count,
                        WorldConfig& out_config,
                        std::string& out_error) {
    out_error.clear();
    if (player_count < 1u || player_count > AOA_MAX_PLAYERS) {
        out_error = "Invalid player_count (must be 1..8)";
        return false;
    }

    out_config.map_id = "dry_arabia";
    out_config.ruleset = Ruleset::make_default();
    for (uint32_t p = 0u; p < AOA_MAX_PLAYERS; ++p) {
        if (player_count == 1u) {
            out_config.teams[p] = 0u;
        } else if (player_count == 2u) {
            out_config.teams[p] = static_cast<uint8_t>(p);
        } else {
            out_config.teams[p] = static_cast<uint8_t>(p & 1u);
        }
    }

    if (config_json == nullptr || config_json[0] == '\0') {
        return true;
    }

    const auto parsed = aoa::sim::json::parse_json(config_json);
    if (!parsed.ok) {
        out_error = "World config JSON parse error: " + parsed.error;
        return false;
    }
    if (!parsed.root.is_object()) {
        out_error = "World config root must be a JSON object";
        return false;
    }

    const auto& root = parsed.root;

    if (const auto* rp = root.find("ruleset_path")) {
        std::string rpath;
        if (!rp->try_get_string(rpath) || rpath.empty()) {
            out_error = "Invalid ruleset_path";
            return false;
        }
        std::string rstr;
        if (!read_file_binary(rpath, rstr, out_error)) {
            return false;
        }
        const auto rparsed = aoa::sim::json::parse_json(rstr);
        if (!rparsed.ok) {
            out_error = "Ruleset file JSON error: " + rparsed.error;
            return false;
        }
        if (!parse_ruleset_object(rparsed.root, out_config.ruleset, out_error)) {
            return false;
        }
        if (const auto* mp = root.find("maps_path")) {
            std::string mpath;
            if (!mp->try_get_string(mpath) || mpath.empty()) {
                out_error = "Invalid maps_path";
                return false;
            }
            std::string mstr;
            if (!read_file_binary(mpath, mstr, out_error)) {
                return false;
            }
            const auto mparsed = aoa::sim::json::parse_json(mstr);
            if (!mparsed.ok) {
                out_error = "Maps file JSON error: " + mparsed.error;
                return false;
            }
            if (!parse_maps_object(mparsed.root, out_config.ruleset.map_tiers, out_config.ruleset.map_presets, out_error)) {
                return false;
            }
        }
    } else if (const auto* r_obj = root.find("ruleset")) {
        if (!r_obj->is_object()) {
            out_error = "ruleset field must be a JSON object";
            return false;
        }
        if (!apply_partial_ruleset_overrides(*r_obj, out_config.ruleset, out_error)) {
            return false;
        }
    } else if (root.find("units") != nullptr || root.find("civ_id") != nullptr) {
        if (!apply_partial_ruleset_overrides(root, out_config.ruleset, out_error)) {
            return false;
        }
    }

    if (const auto* maps_obj = root.find("maps")) {
        if (!parse_maps_object(*maps_obj, out_config.ruleset.map_tiers, out_config.ruleset.map_presets, out_error)) {
            return false;
        }
    }

    if (const auto* map_v = root.find("map")) {
        if (!map_v->try_get_string(out_config.map_id)) {
            out_error = "map field must be a string";
            return false;
        }
    }

    if (out_config.ruleset.find_map_preset(out_config.map_id) == nullptr) {
        out_error = "Unknown map preset: " + out_config.map_id;
        return false;
    }

    if (const auto* teams_v = root.find("teams")) {
        if (!teams_v->is_array()) {
            out_error = "teams field must be an array";
            return false;
        }
        const auto& arr = teams_v->as_array();
        if (arr.size() != player_count) {
            out_error = "teams array length must match player_count";
            return false;
        }
        for (size_t i = 0u; i < arr.size(); ++i) {
            int64_t t = 0;
            if (!arr[i].try_get_int64(t) || t < 0 || t >= static_cast<int64_t>(AOA_MAX_PLAYERS)) {
                out_error = "Invalid team index in teams array";
                return false;
            }
            out_config.teams[i] = static_cast<uint8_t>(t);
        }
    }

    return true;
}

} // namespace sim
} // namespace aoa
