#ifndef AOA_SIM_RULESET_HPP
#define AOA_SIM_RULESET_HPP

#include "capi/aoa_capi_v1.h"
#include "math/fixed32.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace aoa {
namespace sim {

enum AttrFlags : uint32_t {
    ATTR_NONE                = 0u,
    ATTR_INFLUENCE_AURA      = 1u << 0,
    ATTR_FIRE_ARMOR          = 1u << 1,
    ATTR_BRACING             = 1u << 2,
    ATTR_CHARGE              = 1u << 3,
    ATTR_STEALTH_CAPABLE     = 1u << 4,
    ATTR_PACK_UNPACK         = 1u << 5,
    ATTR_FIELD_BUILD_SIEGE   = 1u << 6,
    ATTR_MAN_THE_SAILS       = 1u << 7,
    ATTR_BOILING_OIL         = 1u << 8,
    ATTR_CONVERT_WOLOLO      = 1u << 9,
    ATTR_HEAL                = 1u << 10,
    ATTR_PRO_SCOUTS          = 1u << 11,
    ATTR_WALL_BOARDABLE      = 1u << 12,
    ATTR_LANDMARK            = 1u << 13,
    ATTR_WONDER              = 1u << 14,
    ATTR_DROP_OFF_FOOD       = 1u << 15,
    ATTR_DROP_OFF_WOOD       = 1u << 16,
    ATTR_DROP_OFF_GOLD_STONE = 1u << 17,
    ATTR_NAVAL               = 1u << 18,
    ATTR_GARRISONABLE        = 1u << 19,
    ATTR_GATE                = 1u << 20,
    ATTR_WALL_RAMP           = 1u << 21,
    ATTR_SIEGE_TOWER         = 1u << 22,
    ATTR_DEMOLITION_BLAST    = 1u << 23
};

enum CounterFlags : uint8_t {
    COUNTER_NONE          = 0u,
    COUNTER_ANTI_CAV      = 1u << 0,
    COUNTER_ANTI_ARMOR    = 1u << 1,
    COUNTER_ANTI_BUILDING = 1u << 2,
    COUNTER_ANTI_SHIP     = 1u << 3
};

enum ResourceType : uint8_t {
    RES_FOOD  = 0u,
    RES_WOOD  = 1u,
    RES_GOLD  = 2u,
    RES_STONE = 3u,
    RES_COUNT = 4u
};

enum class TechEffectType : uint8_t {
    None = 0,
    MeleeAtk,
    MeleeArm,
    RangedAtk,
    RangedArm,
    SiegeEngineering,
    FoodGather,
    ProScouts,
    WoodGather,
    MiningGather,
    VillagerHp,
    CarryCap,
    HealRate,
    MonkHp,
    RelicGold,
    Chemistry,
    Biology,
    BuildingHp,
    Ballistics,
    BoilingOil,
    SiegeHp,
    ShipArmor,
    ShipGunpowder,
    FishGather,
    ShipDemoDamage,
    AgeUpLandmark
};

enum class MapStyle : uint8_t {
    DryArabia = 0,
    Archipelago = 1,
    HillAndDale = 2,
    KingOfTheHill = 3
};

struct UnitDef {
    uint8_t slot = 0u;
    std::string id;
    uint8_t entity_class = 0u;
    uint8_t min_age = 0u;
    uint8_t trained_at_build_slot = 0u;
    uint8_t pop_cost = 1u;
    int32_t cost[RES_COUNT] = {0, 0, 0, 0};
    uint16_t train_ticks = 0u;
    int32_t max_hp = 0;
    int32_t attack_damage = 0;
    int32_t bonus_damage = 0;
    uint8_t counter_mask = COUNTER_NONE;
    int32_t melee_armor = 0;
    int32_t ranged_armor = 0;
    int32_t fire_armor = 0;
    uint16_t attack_cd_ticks = 24u;
    aoa::math::Fixed32 move_speed = aoa::math::Fixed32::one();
    aoa::math::Fixed32 attack_range = aoa::math::Fixed32::one();
    aoa::math::Fixed32 min_range = aoa::math::Fixed32::zero();
    aoa::math::Fixed32 splash_radius = aoa::math::Fixed32::zero();
    aoa::math::Fixed32 collision_radius = aoa::math::Fixed32::from_ratio(35, 100);
    uint8_t los_radius = 6u;
    uint8_t garrison_cap = 0u;
    uint16_t turn_rate_brad = 0u;
    uint16_t pack_ticks = 0u;
    int32_t charge_bonus_damage = 0;
    uint32_t attr_flags = ATTR_NONE;
    uint8_t req_tech_slot = 255u;
    bool is_heavy = false;
    bool is_ranged = false;
    bool is_cavalry = false;
    bool is_siege = false;
};

struct BuildingDef {
    uint8_t slot = 0u;
    std::string id;
    uint8_t entity_class = 16u;
    uint8_t footprint_w = 1u;
    uint8_t footprint_h = 1u;
    int32_t cost[RES_COUNT] = {0, 0, 0, 0};
    uint16_t build_ticks = 0u;
    int32_t max_hp = 0;
    int32_t melee_armor = 0;
    int32_t ranged_armor = 0;
    int32_t fire_armor = 0;
    uint8_t los_radius = 6u;
    uint8_t min_age = 0u;
    uint8_t garrison_cap = 0u;
    int32_t attack_damage = 0;
    aoa::math::Fixed32 attack_range = aoa::math::Fixed32::zero();
    uint16_t attack_cd_ticks = 24u;
    uint8_t pop_bonus = 0u;
    uint32_t attr_flags = ATTR_NONE;
    uint8_t influence_radius = 0u;
    uint8_t influence_type = 0u;
    int32_t influence_strength = 0;
    uint8_t req_tech_slot = 255u;
    uint8_t spawns_unit_slot = 255u;
};

struct TechDef {
    uint8_t slot = 0u;
    std::string id;
    uint8_t researched_at_build_slot = 0u;
    uint8_t min_age = 0u;
    uint8_t req_tech_slot = 255u;
    int32_t cost[RES_COUNT] = {0, 0, 0, 0};
    uint16_t research_ticks = 0u;
    TechEffectType effect_type = TechEffectType::None;
    int32_t effect_value = 0;
    uint8_t target_landmark_build_slot = 255u;
};

struct MapTierDef {
    std::string id;
    uint16_t width = 0u;
    uint16_t height = 0u;
    bool is_1v1_default = false;
};

struct MapPreset {
    std::string id;
    MapStyle style = MapStyle::DryArabia;
    aoa::math::Fixed32 water_ratio = aoa::math::Fixed32::zero();
    uint8_t sacred_site_count = 3u;
    uint8_t trade_post_count = 2u;
    uint8_t relic_count = 5u;
    uint8_t stealth_grove_count = 4u;
    uint8_t cliff_count = 4u;
    uint8_t neutral_forest_clusters = 8u;
    uint8_t neutral_gold_clusters = 6u;
    uint8_t neutral_stone_clusters = 4u;
    uint8_t neutral_deer_herds = 4u;
    uint8_t neutral_boars = 2u;
    uint8_t starting_sheep_per_player = 6u;
    uint8_t starting_berries_per_player = 6u;
    uint8_t base_elevation = 0u;
    uint8_t center_elevation = 0u;
};

struct Ruleset {
    static constexpr size_t kUnitCount = 23u;
    static constexpr size_t kBuildingCount = 32u;
    static constexpr size_t kTechCount = 44u;
    static constexpr size_t kMapTierCount = 5u;

    std::string civ_id;
    int32_t start_food = 200;
    int32_t start_wood = 150;
    int32_t start_gold = 100;
    int32_t start_stone = 0;
    uint32_t sacred_victory_ticks = 9600u;
    uint32_t wonder_victory_ticks = 14400u;
    uint32_t pop_hard_cap = 200u;
    std::vector<UnitDef> units;
    std::vector<BuildingDef> buildings;
    std::vector<TechDef> techs;
    std::vector<MapTierDef> map_tiers;
    std::vector<MapPreset> map_presets;
    int32_t civ_trait_fx[16] = {};

    static Ruleset make_default();
    static bool load_from_files(const std::string& ruleset_path,
                                const std::string& maps_path,
                                Ruleset& out,
                                std::string& out_error);
    static bool load_from_json_strings(std::string_view ruleset_json,
                                       std::string_view maps_json,
                                       Ruleset& out,
                                       std::string& out_error);

    const UnitDef* find_unit(uint8_t slot) const noexcept;
    const BuildingDef* find_building(uint8_t slot) const noexcept;
    const TechDef* find_tech(uint8_t slot) const noexcept;
    const MapTierDef* find_map_tier(std::string_view tier_id) const noexcept;
    const MapPreset* find_map_preset(std::string_view map_id) const noexcept;

    uint64_t xxh64() const noexcept;
};

struct WorldConfig {
    std::string map_id = "dry_arabia";
    std::array<uint8_t, AOA_MAX_PLAYERS> teams{};
    Ruleset ruleset;
};

bool parse_world_config(const char* config_json,
                        uint32_t player_count,
                        WorldConfig& out_config,
                        std::string& out_error);

} // namespace sim
} // namespace aoa

#endif // AOA_SIM_RULESET_HPP
