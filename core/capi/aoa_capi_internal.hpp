#ifndef AOA_CAPI_INTERNAL_HPP
#define AOA_CAPI_INTERNAL_HPP

#include "capi/aoa_capi_v1.h"
#include "replay/replay.hpp"
#include "sim/world.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace aoa {
namespace capi {

// Stack-allocated O(1) EntityID -> actor slot [0..447] lookup table
struct ActorSlotMap {
    static constexpr size_t kCap = 1024u; // power of 2 > 2 * AOA_MAX_ENTITIES
    uint32_t keys[kCap]{};
    int16_t vals[kCap]{};

    void build(const uint32_t slots[AOA_MAX_ENTITIES]) noexcept {
        std::memset(keys, 0, sizeof(keys));
        for (size_t i = 0u; i < kCap; ++i) {
            vals[i] = -1;
        }
        for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
            const uint32_t id = slots[s];
            if (id == 0u) continue;
            size_t idx = static_cast<size_t>((id * 2654435761u) & (kCap - 1u));
            while (keys[idx] != 0u) {
                idx = (idx + 1u) & (kCap - 1u);
            }
            keys[idx] = id;
            vals[idx] = static_cast<int16_t>(s);
        }
    }

    int16_t find(uint32_t entity_id) const noexcept {
        if (entity_id == 0u) return -1;
        size_t idx = static_cast<size_t>((entity_id * 2654435761u) & (kCap - 1u));
        while (keys[idx] != 0u) {
            if (keys[idx] == entity_id) {
                return vals[idx];
            }
            idx = (idx + 1u) & (kCap - 1u);
        }
        return -1;
    }
};

struct MaskContext {
    uint32_t slots[AOA_MAX_ENTITIES]{};
    ActorSlotMap slot_map{};
    uint16_t map_wc = 0u;
    uint16_t map_hc = 0u;
    uint8_t ally_mask = 0u;

    void init(const aoa::sim::World& w, uint8_t p) noexcept {
        w.compute_actor_entity_slots(p, slots);
        slot_map.build(slots);
        map_wc = static_cast<uint16_t>(w.map_w() / AOA_SUBTILE_DIM);
        map_hc = static_cast<uint16_t>(w.map_h() / AOA_SUBTILE_DIM);
        const uint32_t pc = w.player_count();
        uint8_t mask = 0u;
        if (p < pc) {
            const uint8_t my_team = w.player(p).team;
            for (uint32_t i = 0u; i < pc; ++i) {
                if (w.player(static_cast<uint8_t>(i)).team == my_team) {
                    mask = static_cast<uint8_t>(mask | (1u << i));
                }
            }
        }
        ally_mask = mask;
    }
};

struct PlayerMaskCache {
    uint64_t step_epoch = UINT64_MAX;
    uint32_t sim_tick = UINT32_MAX;
    bool has_s1 = false;
    MaskContext ctx{};
    AoaMaskStage1 m1{};

    bool has_s2 = false;
    AoaStage1Choice s1_for_m2{};
    bool s2_ok = false;
    AoaMaskStage2 m2{};

    bool has_s3 = false;
    AoaStage1Choice s1_for_m3{};
    AoaStage2Choice s2_for_m3{};
    bool s3_ok = false;
    AoaMaskStage3 m3{};
};

} // namespace capi
} // namespace aoa

struct AoaWorld {
    std::unique_ptr<aoa::sim::World> sim;
    std::string ruleset_json;
    std::unique_ptr<aoa::replay::ReplayRecorder> recorder;
    uint64_t step_epoch = 0ULL;
    mutable std::array<aoa::capi::PlayerMaskCache, AOA_MAX_PLAYERS> mask_cache{};
};

struct AoaReplay {
    std::unique_ptr<aoa::replay::ReplayPlayer> player;
};

namespace aoa {
namespace capi {

inline float clamp01(float x) noexcept {
    if (x < 0.0f) return 0.0f;
    if (x > 1.0f) return 1.0f;
    return x;
}

inline float fx_to_float(aoa::math::Fixed32 fx) noexcept {
    return static_cast<float>(fx.raw()) / 65536.0f;
}

// Pure integer IEEE-754 round-to-nearest-even float32 -> binary16 (fp16) converter.
// Saturates +/-Inf and overflows to +/-65504 (+/-0x7BFF); maps NaN to 0x0000.
inline uint16_t float_to_fp16(float value) noexcept {
    uint32_t bits = 0u;
    std::memcpy(&bits, &value, sizeof(bits));

    const uint16_t sign = static_cast<uint16_t>((bits >> 16) & 0x8000u);
    const uint32_t exp = (bits >> 23) & 0xFFu;
    const uint32_t mant = bits & 0x7FFFFFu;

    if (exp == 0xFFu) {
        if (mant != 0u) {
            return 0u; // NaN clamped to 0
        }
        return static_cast<uint16_t>(sign | 0x7BFFu); // +/-Inf clamped to +/-65504
    }

    if (exp == 0u) {
        return sign; // Zero or fp32 subnormal -> fp16 signed zero
    }

    const int32_t e = static_cast<int32_t>(exp) - 127 + 15;
    if (e >= 31) {
        return static_cast<uint16_t>(sign | 0x7BFFu);
    }

    if (e <= 0) {
        if (e < -10) {
            return sign;
        }
        const uint32_t m = mant | 0x800000u;
        const uint32_t shift = static_cast<uint32_t>(14 - e);
        const uint32_t half = 1u << (shift - 1u);
        const uint32_t rem = m & ((1u << shift) - 1u);
        uint32_t res = m >> shift;
        if (rem > half || (rem == half && (res & 1u) != 0u)) {
            ++res;
        }
        return static_cast<uint16_t>(sign | res);
    }

    uint32_t res = (static_cast<uint32_t>(e) << 10) | (mant >> 13);
    const uint32_t rem = mant & 0x1FFFu;
    if (rem > 0x1000u || (rem == 0x1000u && (res & 1u) != 0u)) {
        ++res;
        if (res >= 0x7C00u) {
            return static_cast<uint16_t>(sign | 0x7BFFu);
        }
    }
    return static_cast<uint16_t>(sign | res);
}

inline uint8_t quant_u8(int64_t val, int64_t max_val) noexcept {
    if (val <= 0 || max_val <= 0) return 0u;
    if (val >= max_val) return 255u;
    const int64_t q = (val * 255 + (max_val / 2)) / max_val;
    if (q < 0) return 0u;
    if (q > 255) return 255u;
    return static_cast<uint8_t>(q);
}

// Bitset helpers (LSB-first)
inline void set_bit(uint8_t* mask, size_t idx) noexcept {
    mask[idx >> 3] = static_cast<uint8_t>(mask[idx >> 3] | (1u << (idx & 7u)));
}

inline bool test_bit(const uint8_t* mask, size_t idx) noexcept {
    return (mask[idx >> 3] & (1u << (idx & 7u))) != 0u;
}

inline bool any_bit_set(const uint8_t* mask, size_t num_bytes) noexcept {
    for (size_t i = 0u; i < num_bytes; ++i) {
        if (mask[i] != 0u) return true;
    }
    return false;
}

// World query helpers mirroring core/sim/world.cpp & sim_naval_walls.cpp exactly
inline bool in_bounds(const aoa::sim::World& w, int32_t x, int32_t y) noexcept {
    return x >= 0 && y >= 0 &&
           x < static_cast<int32_t>(w.map_w()) &&
           y < static_cast<int32_t>(w.map_h());
}

inline uint8_t player_ally_mask(const aoa::sim::World& w, uint8_t p) noexcept {
    const uint32_t pc = w.player_count();
    if (p >= pc) return 0u;
    const uint8_t my_team = w.player(p).team;
    uint8_t mask = 0u;
    for (uint32_t i = 0u; i < pc; ++i) {
        if (w.player(static_cast<uint8_t>(i)).team == my_team) {
            mask = static_cast<uint8_t>(mask | (1u << i));
        }
    }
    return mask;
}

inline bool is_ally_or_self(const aoa::sim::World& w, uint8_t a, uint8_t b) noexcept {
    const uint32_t pc = w.player_count();
    if (a >= pc || b >= pc) {
        return a == b;
    }
    return w.player(a).team == w.player(b).team;
}

inline bool is_enemy(const aoa::sim::World& w, uint8_t a, uint8_t b) noexcept {
    if (a == aoa::sim::kNeutralSlot || b == aoa::sim::kNeutralSlot) {
        return false;
    }
    const uint32_t pc = w.player_count();
    if (a >= pc || b >= pc) {
        return false;
    }
    return w.player(a).team != w.player(b).team;
}

inline bool has_tech(const aoa::sim::World& w, uint8_t p, uint8_t tech_slot) noexcept {
    if (p >= w.player_count() || tech_slot >= 64u) return false;
    return (w.player(p).tech_unlocked_mask & (1ULL << tech_slot)) != 0ULL;
}

inline bool can_afford(const aoa::sim::World& w, uint8_t p,
                       const int32_t (&cost)[aoa::sim::RES_COUNT]) noexcept {
    if (p >= w.player_count()) return false;
    const auto& ps = w.player(p);
    for (size_t i = 0u; i < aoa::sim::RES_COUNT; ++i) {
        if (ps.resources[i] < cost[i]) return false;
    }
    return true;
}

inline uint8_t entity_class_of(const aoa::sim::World& w, const aoa::sim::Entity& e) noexcept {
    if (e.kind == aoa::sim::EntityKind::Unit) {
        const auto* u = w.ruleset().find_unit(e.def_idx);
        return u ? u->entity_class : 0u;
    }
    if (e.kind == aoa::sim::EntityKind::Building) {
        const auto* b = w.ruleset().find_building(e.def_idx);
        return b ? b->entity_class : 16u;
    }
    return 23u;
}

// Implemented in aoa_capi_obs.cpp
bool is_entity_visible_to(const aoa::sim::World& w, uint8_t viewer, const aoa::sim::Entity& target);

// Implemented in aoa_capi_masks.cpp
bool decide_gate_orientation(const aoa::sim::World& w, uint8_t p, uint16_t tx, uint16_t ty) noexcept;
bool can_place_building(const aoa::sim::World& w, uint8_t p, uint8_t build_slot,
                        uint16_t tx, uint16_t ty, bool gate_ns, bool allow_replace_wall) noexcept;
bool find_nearest_passable_tile(const aoa::sim::World& w, uint16_t sx, uint16_t sy,
                                aoa::nav::NavLayer layer, uint8_t gate_mask,
                                uint16_t& out_x, uint16_t& out_y, uint16_t max_radius = 16u) noexcept;

// Validates and normalizes an AI action against the 3-stage conditional masks.
// Returns AOA_OK (writing normalized action to `out_fixed`) or AOA_ERR_ILLEGAL_ACTION.
AoaStatus validate_and_fix_ai_action(const aoa::sim::World& w,
                                     const AoaAiAction& act,
                                     AoaAiAction& out_fixed);

AoaStatus validate_and_fix_ai_action_cached(const AoaWorld& w,
                                            const AoaAiAction& act,
                                            AoaAiAction& out_fixed);

} // namespace capi
} // namespace aoa

#endif // AOA_CAPI_INTERNAL_HPP
