#include "aoa_capi_v1.h"
#include "math/xxh64.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>

/* =========================================================================
 * Frozen C ABI v1.0 Layout Invariants
 * ========================================================================= */

static_assert(sizeof(AoaCivCatalog) == 16452,
              "AoaCivCatalog ABI size mismatch");

static_assert(sizeof(AoaActorObs) == 238216,
              "AoaActorObs ABI size mismatch");
static_assert(offsetof(AoaActorObs, spatial) == 8,
              "AoaActorObs::spatial offset mismatch");
static_assert(offsetof(AoaActorObs, entities_fp16) == 196616,
              "AoaActorObs::entities_fp16 offset mismatch");
static_assert(offsetof(AoaActorObs, entity_ids) == 236040,
              "AoaActorObs::entity_ids offset mismatch");
static_assert(offsetof(AoaActorObs, global_state) == 237832,
              "AoaActorObs::global_state offset mismatch");

static_assert(sizeof(AoaFinePatch) == 436,
              "AoaFinePatch ABI size mismatch");
static_assert(offsetof(AoaFinePatch, data) == 4,
              "AoaFinePatch::data offset mismatch");

static_assert(sizeof(AoaPrivilegedObs) == 99476,
              "AoaPrivilegedObs ABI size mismatch");
static_assert(offsetof(AoaPrivilegedObs, spatial_unmasked) == 4,
              "AoaPrivilegedObs::spatial_unmasked offset mismatch");
static_assert(offsetof(AoaPrivilegedObs, players_global) == 98308,
              "AoaPrivilegedObs::players_global offset mismatch");
static_assert(offsetof(AoaPrivilegedObs, aux_targets) == 99332,
              "AoaPrivilegedObs::aux_targets offset mismatch");

static_assert(sizeof(AoaMaskStage1) == 32,
              "AoaMaskStage1 ABI size mismatch");
static_assert(offsetof(AoaMaskStage1, tech_slot_mask) == 16,
              "AoaMaskStage1::tech_slot_mask offset mismatch");
static_assert(offsetof(AoaMaskStage1, market_op_mask) == 24,
              "AoaMaskStage1::market_op_mask offset mismatch");

static_assert(sizeof(AoaStage1Choice) == 4,
              "AoaStage1Choice ABI size mismatch");

static_assert(sizeof(AoaMaskStage2) == 576,
              "AoaMaskStage2 ABI size mismatch");
static_assert(offsetof(AoaMaskStage2, entity_slot_mask) == 8,
              "AoaMaskStage2::entity_slot_mask offset mismatch");
static_assert(offsetof(AoaMaskStage2, coarse_xy_mask) == 64,
              "AoaMaskStage2::coarse_xy_mask offset mismatch");

static_assert(sizeof(AoaStage2Choice) == 8,
              "AoaStage2Choice ABI size mismatch");

static_assert(sizeof(AoaMaskStage3) == 590,
              "AoaMaskStage3 ABI size mismatch");
static_assert(offsetof(AoaMaskStage3, wall_len_mask) == 4,
              "AoaMaskStage3::wall_len_mask offset mismatch");
static_assert(offsetof(AoaMaskStage3, target_entity_slot_mask) == 22,
              "AoaMaskStage3::target_entity_slot_mask offset mismatch");
static_assert(offsetof(AoaMaskStage3, target_coarse_xy_mask) == 78,
              "AoaMaskStage3::target_coarse_xy_mask offset mismatch");

static_assert(sizeof(AoaAiAction) == 24,
              "AoaAiAction ABI size mismatch");
static_assert(offsetof(AoaAiAction, src_entity_slot) == 16,
              "AoaAiAction::src_entity_slot offset mismatch");

static_assert(sizeof(AoaHumanCommand) == (24 + sizeof(const uint32_t*)),
              "AoaHumanCommand ABI size mismatch");

/* =========================================================================
 * Opaque Stub State (M0)
 * ========================================================================= */

struct AoaWorld {
    uint64_t seed;
    uint32_t tick;
    uint32_t player_count;
    uint16_t map_w;
    uint16_t map_h;
    uint8_t  recording;
};

struct AoaReplay {
    uint32_t step_count;
    uint8_t  eof;
};

namespace {

inline void write_u16_le(uint8_t* dst, uint16_t v) {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline void write_u32_le(uint8_t* dst, uint32_t v) {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    dst[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    dst[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline void write_u64_le(uint8_t* dst, uint64_t v) {
    for (size_t i = 0; i < 8; ++i) {
        dst[i] = static_cast<uint8_t>((v >> (i * 8u)) & 0xFFu);
    }
}

}  // namespace

/* =========================================================================
 * Lifecycle & Determinism
 * ========================================================================= */

extern "C" {

AoaWorld* aoa_create(uint64_t seed, const char* ruleset_json, uint32_t player_count,
                     uint16_t map_w, uint16_t map_h) {
    (void)ruleset_json;
    if (player_count == 0u || player_count > AOA_MAX_PLAYERS) {
        return nullptr;
    }
    if (map_w == 0u || map_h == 0u ||
        map_w > AOA_MAX_MAP_DIM || map_h > AOA_MAX_MAP_DIM ||
        (map_w % AOA_SUBTILE_DIM) != 0u || (map_h % AOA_SUBTILE_DIM) != 0u) {
        return nullptr;
    }
    return new (std::nothrow) AoaWorld{seed, 0u, player_count, map_w, map_h, 0u};
}

void aoa_destroy(AoaWorld* w) {
    delete w;
}

AoaStatus aoa_step_tick(AoaWorld* w) {
    if (!w) {
        return AOA_ERR_INVALID_ARG;
    }
    ++w->tick;
    return AOA_OK;
}

uint32_t aoa_get_tick(const AoaWorld* w) {
    return w ? w->tick : 0u;
}

uint64_t aoa_state_hash(const AoaWorld* w) {
    if (!w) {
        return 0ULL;
    }
    uint8_t buf[21];
    write_u64_le(buf + 0, w->seed);
    write_u32_le(buf + 8, w->tick);
    write_u32_le(buf + 12, w->player_count);
    write_u16_le(buf + 16, w->map_w);
    write_u16_le(buf + 18, w->map_h);
    buf[20] = w->recording;
    return aoa::math::xxh64(buf, sizeof(buf), 0ULL);
}

/* =========================================================================
 * Catalog & Observations
 * ========================================================================= */

AoaStatus aoa_get_civ_catalog(const AoaWorld* w, uint8_t player_slot, AoaCivCatalog* out) {
    if (!w || !out) {
        return AOA_ERR_INVALID_ARG;
    }
    if (static_cast<uint32_t>(player_slot) >= w->player_count) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    std::memset(out, 0, sizeof(*out));
    out->build_count = 0u;
    out->train_count = 0u;
    out->tech_count = 0u;
    return AOA_OK;
}

AoaStatus aoa_get_actor_obs(const AoaWorld* w, uint8_t player_slot, AoaActorObs* out) {
    if (!w || !out) {
        return AOA_ERR_INVALID_ARG;
    }
    if (static_cast<uint32_t>(player_slot) >= w->player_count) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    std::memset(out, 0, sizeof(*out));
    out->tick = w->tick;
    out->player_slot = player_slot;
    out->map_w_coarse = static_cast<uint8_t>(w->map_w / AOA_SUBTILE_DIM);
    out->map_h_coarse = static_cast<uint8_t>(w->map_h / AOA_SUBTILE_DIM);
    return AOA_OK;
}

AoaStatus aoa_extract_fine_patch(const AoaWorld* w, uint8_t player_slot,
                                 uint8_t coarse_x, uint8_t coarse_y,
                                 const AoaStage1Choice* s1, AoaFinePatch* out) {
    if (!w || !s1 || !out) {
        return AOA_ERR_INVALID_ARG;
    }
    if (static_cast<uint32_t>(player_slot) >= w->player_count) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    const uint32_t coarse_w = static_cast<uint32_t>(w->map_w / AOA_SUBTILE_DIM);
    const uint32_t coarse_h = static_cast<uint32_t>(w->map_h / AOA_SUBTILE_DIM);
    if (static_cast<uint32_t>(coarse_x) >= coarse_w ||
        static_cast<uint32_t>(coarse_y) >= coarse_h) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    std::memset(out, 0, sizeof(*out));
    out->coarse_x = coarse_x;
    out->coarse_y = coarse_y;
    return AOA_OK;
}

#ifndef AOA_NO_PRIVILEGED
AoaStatus aoa_get_privileged_obs(const AoaWorld* w, AoaPrivilegedObs* out) {
    if (!w || !out) {
        return AOA_ERR_INVALID_ARG;
    }
    std::memset(out, 0, sizeof(*out));
    out->tick = w->tick;
    for (uint32_t i = 0u; i < w->player_count && i < AOA_MAX_PLAYERS; ++i) {
        out->player_alive[i] = 1u;
    }
    return AOA_OK;
}
#endif

/* =========================================================================
 * Three-Stage Conditional Masks & Action Submission
 * ========================================================================= */

AoaStatus aoa_mask_stage1(const AoaWorld* w, uint8_t player_slot, AoaMaskStage1* out) {
    if (!w || !out) {
        return AOA_ERR_INVALID_ARG;
    }
    if (static_cast<uint32_t>(player_slot) >= w->player_count) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    std::memset(out, 0, sizeof(*out));
    out->verb_mask = 1u; /* bit 0 = AOA_VERB_NO_OP legal */
    return AOA_OK;
}

AoaStatus aoa_mask_stage2(const AoaWorld* w, uint8_t player_slot,
                          const AoaStage1Choice* s1, AoaMaskStage2* out) {
    if (!w || !s1 || !out) {
        return AOA_ERR_INVALID_ARG;
    }
    if (static_cast<uint32_t>(player_slot) >= w->player_count) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    if (s1->verb >= AOA_NUM_VERBS) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    std::memset(out, 0, sizeof(*out));
    out->select_mode_mask = 1u; /* bit 0 = AOA_SEL_NONE */
    return AOA_OK;
}

AoaStatus aoa_mask_stage3(const AoaWorld* w, uint8_t player_slot,
                          const AoaStage1Choice* s1, const AoaStage2Choice* s2,
                          AoaMaskStage3* out) {
    if (!w || !s1 || !s2 || !out) {
        return AOA_ERR_INVALID_ARG;
    }
    if (static_cast<uint32_t>(player_slot) >= w->player_count) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    if (s1->verb >= AOA_NUM_VERBS || s2->select_mode > AOA_SEL_ALL_IDLE_MILITARY) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    std::memset(out, 0, sizeof(*out));
    return AOA_OK;
}

AoaStatus aoa_submit_ai_action(AoaWorld* w, const AoaAiAction* act) {
    if (!w || !act) {
        return AOA_ERR_INVALID_ARG;
    }
    if (static_cast<uint32_t>(act->player_slot) >= w->player_count ||
        act->verb >= AOA_NUM_VERBS) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    if (act->exec_tick < w->tick) {
        return AOA_ERR_INVALID_TICK;
    }
    return AOA_OK;
}

AoaStatus aoa_submit_human_command(AoaWorld* w, const AoaHumanCommand* cmd) {
    if (!w || !cmd) {
        return AOA_ERR_INVALID_ARG;
    }
    if (static_cast<uint32_t>(cmd->player_slot) >= w->player_count ||
        cmd->verb >= AOA_NUM_VERBS) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    if (cmd->selected_count > 0u && cmd->selected_entity_ids == nullptr) {
        return AOA_ERR_INVALID_ARG;
    }
    if (cmd->exec_tick < w->tick) {
        return AOA_ERR_INVALID_TICK;
    }
    return AOA_OK;
}

/* =========================================================================
 * .aoarep Deterministic Replay Recording & Streaming Playback
 * ========================================================================= */

AoaStatus aoa_replay_start_record(AoaWorld* w) {
    if (!w) {
        return AOA_ERR_INVALID_ARG;
    }
    w->recording = 1u;
    return AOA_OK;
}

AoaStatus aoa_replay_stop_and_save(AoaWorld* w, const char* path) {
    if (!w || !path || path[0] == '\0') {
        return AOA_ERR_INVALID_ARG;
    }
    w->recording = 0u;
    return AOA_OK;
}

AoaReplay* aoa_replay_open(const char* path) {
    if (!path || path[0] == '\0') {
        return nullptr;
    }
    return new (std::nothrow) AoaReplay{0u, 1u};
}

AoaStatus aoa_replay_step_next(AoaReplay* r, AoaWorld* w, uint8_t* out_eof) {
    if (!r || !w || !out_eof) {
        return AOA_ERR_INVALID_ARG;
    }
    *out_eof = 1u;
    return AOA_OK;
}

void aoa_replay_close(AoaReplay* r) {
    delete r;
}

/* =========================================================================
 * Unified Lockstep Scheduling Helper
 * ========================================================================= */

int aoa_is_ai_decision_tick(uint32_t tick, uint8_t player_slot) {
    return (static_cast<uint32_t>(player_slot) < AOA_MAX_PLAYERS &&
            (tick % AOA_AI_STEP_TICKS) == static_cast<uint32_t>(player_slot))
               ? 1
               : 0;
}

}  // extern "C"
