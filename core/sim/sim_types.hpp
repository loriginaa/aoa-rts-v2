#ifndef AOA_SIM_SIM_TYPES_HPP
#define AOA_SIM_SIM_TYPES_HPP

#include "capi/aoa_capi_v1.h"
#include "math/fixed32.hpp"
#include "math/isqrt64.hpp"
#include "math/xxh64.hpp"
#include "sim/map_gen.hpp"
#include "sim/ruleset.hpp"
#include "core/nav/nav_types.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace aoa {
namespace sim {

using EntityID = uint32_t;
using PlayerSlot = uint8_t;

static constexpr EntityID kInvalidEntityId = 0u;
static constexpr PlayerSlot kNeutralSlot = 255u;

static constexpr uint16_t kSacredCaptureTicks = 160u;
static constexpr uint16_t kChargeCooldownTicks = 160u;
static constexpr uint16_t kBraceStunTicks = 40u;
static constexpr uint16_t kWololoChannelTicks = 72u;
static constexpr uint16_t kWololoCooldownTicks = 1920u;
static constexpr uint32_t kStealthRevealDurationTicks = 32u;
static constexpr uint16_t kBoilingOilCooldownTicks = 160u;
static constexpr int32_t  kBoilingOilDamage = 40;
static constexpr int32_t  kDemoBlastDamage = 120;
static constexpr int32_t  kDemoBlastBonus = 100;
static constexpr uint16_t kTorchCooldownTicks = 32u;
static constexpr uint8_t  kBaseVillagerCarryCap = 10u;
static constexpr uint16_t kGatherScale = 1000u;

enum class EntityKind : uint8_t {
    Unit = 0,
    Building = 1,
    Relic = 2,
    Sheep = 3,
    Deer = 4,
    DeerCarcass = 5,
    Boar = 6,
    SacredSite = 7,
    TradePost = 8
};

enum class DamageType : uint8_t {
    Melee = 0,
    Ranged = 1,
    Fire = 2,
    Siege = 3
};

enum class ChargeState : uint8_t {
    None = 0,
    Ready = 1,
    Charging = 2,
    Stunned = 3
};

enum class SiegePackState : uint8_t {
    Packed = 0,
    Packing = 1,
    Unpacking = 2,
    Unpacked = 3
};

enum class OrderType : uint8_t {
    None = 0,
    Move = 1,
    AttackMove = 2,
    AttackTarget = 3,
    GatherInteract = 4,
    Build = 5,
    Repair = 6,
    Garrison = 7,
    ClimbWall = 8,
    DockTower = 9,
    Hold = 10,
    Wololo = 11,
    Ability = 12,
    Trade = 13,
    DropOff = 14
};

enum class VictoryReason : uint8_t {
    None = 0,
    Conquest = 1,
    SacredSites = 2,
    Wonder = 3
};

struct TrainOrder {
    bool is_tech = false;
    uint8_t slot = 0u;
    uint16_t remaining_ticks = 0u;
    uint16_t total_ticks = 0u;
    uint8_t pop_reserved = 0u;
    uint8_t target_landmark_slot = 255u;
    uint32_t linked_building_id = 0u;
};

struct Tile {
    TileTerrain terrain = TileTerrain::Land;
    uint8_t elevation = 0u;
    bool stealth_forest = false;
    bool coast_buildable = false;
    TileResourceType resource_type = TileResourceType::None;
    uint16_t resource_amount = 0u;
    uint32_t occupant_building_id = 0u;
    uint8_t occupant_wall_owner = 255u;
};

struct FogBuildingSnapshot {
    uint32_t entity_id = 0u;
    uint8_t owner_slot = 255u;
    uint8_t def_idx = 0u;
    uint16_t tile_x = 0u;
    uint16_t tile_y = 0u;
    uint8_t footprint_w = 1u;
    uint8_t footprint_h = 1u;
    bool gate_open = false;
    bool gate_orient_ns = false;
    uint32_t last_seen_tick = 0u;
};

struct Entity {
    EntityID id = kInvalidEntityId;
    PlayerSlot owner_slot = kNeutralSlot;
    EntityKind kind = EntityKind::Unit;
    uint8_t def_idx = 0u;
    aoa::nav::NavLayer layer = aoa::nav::NavLayer::Land;
    bool alive = true;
    bool counts_as_landmark = false;
    bool is_built = true;

    aoa::math::Fixed32 x = aoa::math::Fixed32::zero();
    aoa::math::Fixed32 y = aoa::math::Fixed32::zero();
    aoa::math::Fixed32 vx = aoa::math::Fixed32::zero();
    aoa::math::Fixed32 vy = aoa::math::Fixed32::zero();
    aoa::math::Fixed32 prev_x = aoa::math::Fixed32::zero();
    aoa::math::Fixed32 prev_y = aoa::math::Fixed32::zero();
    uint16_t facing_brad = 0u;
    uint16_t stall_ticks = 0u;
    uint8_t yield_ticks = 0u;
    int8_t yield_side = 1;
    aoa::math::Fixed32 form_offset_x = aoa::math::Fixed32::zero();
    aoa::math::Fixed32 form_offset_y = aoa::math::Fixed32::zero();

    uint16_t tile_x = 0u;
    uint16_t tile_y = 0u;
    uint8_t footprint_w = 1u;
    uint8_t footprint_h = 1u;

    int32_t hp = 1;
    int32_t max_hp = 1;
    int32_t melee_armor = 0;
    int32_t ranged_armor = 0;
    int32_t fire_armor = 0;
    uint16_t attack_cd_ticks = 0u;
    uint32_t last_hit_tick = 0u;
    uint16_t oil_cd_ticks = 0u;

    ChargeState charge_state = ChargeState::None;
    uint16_t charge_cd_ticks = 0u;
    uint16_t stun_ticks = 0u;
    bool brace_active = false;

    SiegePackState siege_pack_state = SiegePackState::Packed;
    uint16_t pack_timer_ticks = 0u;

    AoaFormation formation = AOA_FORM_LINE;

    bool in_stealth = false;
    uint32_t stealth_revealed_until_tick = 0u;

    uint8_t carry_type = 255u;
    int32_t carry_amount = 0;
    uint16_t gather_accum = 0u;
    uint32_t carrying_relic_id = 0u;
    bool carrying_carcass = false;
    uint16_t carcass_food_amount = 0u;
    std::vector<uint32_t> garrison_ids;
    uint32_t garrisoned_in_id = 0u;
    uint16_t docked_land_x = 0u;
    uint16_t docked_land_y = 0u;
    uint16_t docked_wall_x = 0u;
    uint16_t docked_wall_y = 0u;
    bool docked = false;
    int32_t resource_amount = 0;
    uint16_t gather_target_x = 0u;
    uint16_t gather_target_y = 0u;
    uint8_t gather_res_kind = 0u; // 0=none, 1=tile, 2=entity

    uint16_t build_progress_ticks = 0u;
    uint16_t build_total_ticks = 0u;
    std::vector<TrainOrder> train_queue;
    uint16_t rally_x = 0u;
    uint16_t rally_y = 0u;
    bool has_rally = false;
    bool gate_open = true;
    bool gate_orient_ns = false;

    uint16_t wololo_channel_ticks = 0u;
    uint16_t wololo_cooldown_ticks = 0u;
    uint32_t heal_target_id = 0u;
    uint16_t relic_gold_accum = 0u;

    uint32_t trade_home_id = 0u;
    uint32_t trade_target_id = 0u;
    bool trade_returning = false;

    int8_t sacred_owner_team = -1;
    int8_t sacred_capturing_team = -1;
    uint16_t sacred_progress_ticks = 0u;

    OrderType order_type = OrderType::None;
    uint32_t order_target_id = 0u;
    uint16_t order_x = 0u;
    uint16_t order_y = 0u;
    uint16_t nav_goal_x = 0u;
    uint16_t nav_goal_y = 0u;
    aoa::nav::NavLayer nav_goal_layer = aoa::nav::NavLayer::Land;
};

struct ActionReceipt {
    uint8_t last_verb = 0u;
    uint32_t last_cmd_tick = 0u;
    bool was_rejected = false;
};

struct PlayerState {
    bool alive = false;
    uint8_t team = 0u;
    uint8_t age = 0u;
    int32_t resources[RES_COUNT] = {0, 0, 0, 0};
    uint32_t pop = 0u;
    uint32_t queued_pop = 0u;
    uint32_t pop_cap = 0u;
    uint64_t tech_unlocked_mask = 0ULL;
    uint8_t age_up_claimed_mask = 0u;
    std::array<std::vector<uint32_t>, AOA_NUM_CONTROL_GROUPS> control_groups{};
    int32_t income_buckets[RES_COUNT][60] = {};
    ActionReceipt last_action_receipt{};
    std::vector<uint8_t> fog_state;
    std::vector<uint32_t> last_seen_enemy_tick;
    std::vector<FogBuildingSnapshot> fog_buildings;
    std::vector<uint8_t> influence_aura;
    uint32_t wonder_entity_id = 0u;
    uint32_t wonder_countdown_ticks = 0u;
};

struct MarketState {
    int32_t base_price[3] = {100, 100, 100}; // 0=Food, 1=Wood, 2=Stone

    int32_t buy_price(uint8_t idx) const noexcept {
        if (idx >= 3u) return 999;
        const int32_t p = base_price[idx] + 30;
        if (p < 25) return 25;
        if (p > 999) return 999;
        return p;
    }

    int32_t sell_price(uint8_t idx) const noexcept {
        if (idx >= 3u) return 14;
        const int32_t p = base_price[idx] - 30;
        if (p < 14) return 14;
        if (p > 950) return 950;
        return p;
    }
};

namespace detail {

inline uint64_t dist2_raw_pts(aoa::math::Fixed32 ax, aoa::math::Fixed32 ay,
                              aoa::math::Fixed32 bx, aoa::math::Fixed32 by) noexcept {
    const int64_t dx = static_cast<int64_t>(ax.raw()) - static_cast<int64_t>(bx.raw());
    const int64_t dy = static_cast<int64_t>(ay.raw()) - static_cast<int64_t>(by.raw());
    return static_cast<uint64_t>(dx * dx) + static_cast<uint64_t>(dy * dy);
}

inline aoa::math::Fixed32 dist_fx(aoa::math::Fixed32 ax, aoa::math::Fixed32 ay,
                                  aoa::math::Fixed32 bx, aoa::math::Fixed32 by) noexcept {
    const uint64_t d2 = dist2_raw_pts(ax, ay, bx, by);
    return aoa::math::Fixed32::from_raw(
        aoa::math::Fixed32::saturate_i32(static_cast<int64_t>(aoa::math::isqrt64(d2))));
}

inline uint16_t abs_brad_diff(uint16_t a, uint16_t b) noexcept {
    const uint16_t diff = static_cast<uint16_t>(a - b);
    return (diff > 32768u) ? static_cast<uint16_t>(65536u - diff) : diff;
}

inline uint64_t dist2_to_entity_edge_raw(aoa::math::Fixed32 px, aoa::math::Fixed32 py,
                                         const Entity& target) noexcept {
    if (target.kind == EntityKind::Building) {
        const aoa::math::Fixed32 x0 = aoa::math::Fixed32::from_int(target.tile_x);
        const aoa::math::Fixed32 y0 = aoa::math::Fixed32::from_int(target.tile_y);
        const aoa::math::Fixed32 x1 = aoa::math::Fixed32::from_int(target.tile_x + target.footprint_w);
        const aoa::math::Fixed32 y1 = aoa::math::Fixed32::from_int(target.tile_y + target.footprint_h);
        const aoa::math::Fixed32 cx = aoa::math::clamp(px, x0, x1);
        const aoa::math::Fixed32 cy = aoa::math::clamp(py, y0, y1);
        return dist2_raw_pts(px, py, cx, cy);
    }
    return dist2_raw_pts(px, py, target.x, target.y);
}

inline aoa::math::Fixed32 dist_to_entity_edge(aoa::math::Fixed32 px, aoa::math::Fixed32 py,
                                              const Entity& target) noexcept {
    const uint64_t d2 = dist2_to_entity_edge_raw(px, py, target);
    return aoa::math::Fixed32::from_raw(
        aoa::math::Fixed32::saturate_i32(static_cast<int64_t>(aoa::math::isqrt64(d2))));
}

inline void hash_u8(aoa::math::XXH64State& h, uint8_t v) noexcept {
    h.update(&v, 1u);
}

inline void hash_u16_le(aoa::math::XXH64State& h, uint16_t v) noexcept {
    const uint8_t b[2] = {
        static_cast<uint8_t>(v & 0xFFu),
        static_cast<uint8_t>((v >> 8) & 0xFFu)
    };
    h.update(b, sizeof(b));
}

inline void hash_u32_le(aoa::math::XXH64State& h, uint32_t v) noexcept {
    const uint8_t b[4] = {
        static_cast<uint8_t>(v & 0xFFu),
        static_cast<uint8_t>((v >> 8) & 0xFFu),
        static_cast<uint8_t>((v >> 16) & 0xFFu),
        static_cast<uint8_t>((v >> 24) & 0xFFu)
    };
    h.update(b, sizeof(b));
}

inline void hash_i32_le(aoa::math::XXH64State& h, int32_t v) noexcept {
    hash_u32_le(h, static_cast<uint32_t>(v));
}

inline void hash_u64_le(aoa::math::XXH64State& h, uint64_t v) noexcept {
    uint8_t b[8]{};
    for (size_t i = 0u; i < 8u; ++i) {
        b[i] = static_cast<uint8_t>((v >> (i * 8u)) & 0xFFu);
    }
    h.update(b, sizeof(b));
}

} // namespace detail

} // namespace sim
} // namespace aoa

#endif // AOA_SIM_SIM_TYPES_HPP
