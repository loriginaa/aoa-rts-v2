#include "capi/aoa_capi_internal.hpp"
#include "sim/map_gen.hpp"

#include <algorithm>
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

namespace {

using namespace aoa::capi;
using namespace aoa::sim;

} // namespace

extern "C" {

/* =========================================================================
 * Lifecycle & Determinism
 * ========================================================================= */

AoaWorld* aoa_create(uint64_t seed, const char* ruleset_json, uint32_t player_count,
                     uint16_t map_w, uint16_t map_h) {
    if (player_count == 0u || player_count > AOA_MAX_PLAYERS) {
        return nullptr;
    }
    if (!is_valid_map_dimensions(map_w, map_h)) {
        return nullptr;
    }
    auto sim_world = World::create(seed, ruleset_json, player_count, map_w, map_h);
    if (!sim_world) {
        return nullptr;
    }
    auto* w = new (std::nothrow) AoaWorld();
    if (!w) {
        return nullptr;
    }
    w->sim = std::move(sim_world);
    if (ruleset_json != nullptr) {
        w->ruleset_json = ruleset_json;
    }
    return w;
}

void aoa_destroy(AoaWorld* w) {
    delete w;
}

AoaStatus aoa_step_tick(AoaWorld* w) {
    if (!w || !w->sim) {
        return AOA_ERR_INVALID_ARG;
    }
    const AoaStatus st = w->sim->step_tick();
    ++w->step_epoch;
    if (st == AOA_OK && w->recorder && w->recorder->is_recording()) {
        w->recorder->on_tick_stepped(*w->sim);
    }
    return st;
}

uint32_t aoa_get_tick(const AoaWorld* w) {
    return (w && w->sim) ? w->sim->tick() : 0u;
}

uint64_t aoa_state_hash(const AoaWorld* w) {
    return (w && w->sim) ? w->sim->state_hash() : 0ULL;
}

/* =========================================================================
 * Option B Bilinear Semantic Catalog
 * ========================================================================= */

AoaStatus aoa_get_civ_catalog(const AoaWorld* w, uint8_t player_slot, AoaCivCatalog* out) {
    if (!w || !w->sim || !out) {
        return AOA_ERR_INVALID_ARG;
    }
    if (static_cast<uint32_t>(player_slot) >= w->sim->player_count()) {
        return AOA_ERR_OUT_OF_RANGE;
    }

    std::memset(out, 0, sizeof(*out));
    const Ruleset& rs = w->sim->ruleset();

    out->build_count = static_cast<uint8_t>(std::min<size_t>(rs.buildings.size(), AOA_MAX_BUILD_SLOTS));
    out->train_count = static_cast<uint8_t>(std::min<size_t>(rs.units.size(), AOA_MAX_TRAIN_SLOTS));
    out->tech_count = static_cast<uint8_t>(std::min<size_t>(rs.techs.size(), AOA_MAX_TECH_SLOTS));

    for (size_t i = 0u; i < 16u; ++i) {
        out->civ_trait_vector[i] = static_cast<float>(rs.civ_trait_fx[i]) / 65536.0f;
    }

    // Buildings [0..build_count-1]
    for (size_t i = 0u; i < out->build_count; ++i) {
        const BuildingDef& b = rs.buildings[i];
        float* a = out->build_attrs[i];

        for (size_t r = 0u; r < RES_COUNT; ++r) {
            a[r] = clamp01(static_cast<float>(b.cost[r]) / 3000.0f);
        }
        a[4] = clamp01(static_cast<float>(b.pop_bonus) / 20.0f);
        a[5] = clamp01(static_cast<float>(b.build_ticks) / 3200.0f);
        if (b.min_age < 4u) {
            a[6u + b.min_age] = 1.0f;
        }

        // Role category one-hot [10..13]: [eco/dropoff, military_prod, defense/wall, landmark/wonder]
        if ((b.attr_flags & (ATTR_LANDMARK | ATTR_WONDER)) != 0u) {
            a[13] = 1.0f;
        } else if (b.entity_class == 21u || b.entity_class == 22u || b.slot == 15u || b.slot == 16u) {
            a[12] = 1.0f;
        } else if (b.entity_class == 18u || b.entity_class == 20u || b.spawns_unit_slot != 255u) {
            a[11] = 1.0f;
        } else {
            a[10] = 1.0f;
        }

        a[14] = clamp01(static_cast<float>(b.max_hp) / 6000.0f);
        a[15] = clamp01(static_cast<float>(b.melee_armor) / 15.0f);
        a[16] = clamp01(static_cast<float>(b.ranged_armor) / 15.0f);
        a[17] = clamp01(static_cast<float>(b.fire_armor) / 10.0f);
        a[18] = clamp01(static_cast<float>(b.attack_damage) / 20.0f);
        a[19] = clamp01(fx_to_float(b.attack_range) / 16.0f);
        a[20] = clamp01(static_cast<float>(b.garrison_cap) / 16.0f);
        a[21] = clamp01(static_cast<float>(b.influence_strength) / 25.0f);

        a[22] = ((b.attr_flags & ATTR_DROP_OFF_FOOD) != 0u) ? 1.0f : 0.0f;
        a[23] = ((b.attr_flags & ATTR_DROP_OFF_WOOD) != 0u) ? 1.0f : 0.0f;
        a[24] = ((b.attr_flags & ATTR_DROP_OFF_GOLD_STONE) != 0u) ? 1.0f : 0.0f;
        a[25] = ((b.attr_flags & ATTR_INFLUENCE_AURA) != 0u) ? 1.0f : 0.0f;

        a[26] = (b.slot == 14u) ? 1.0f : 0.0f;
        a[27] = (b.slot == 25u || b.slot == 27u || b.slot == 29u) ? 1.0f : 0.0f;
        a[28] = (b.slot == 24u || b.slot == 26u || b.slot == 28u) ? 1.0f : 0.0f;
        a[29] = (((b.attr_flags & (ATTR_LANDMARK | ATTR_WONDER)) != 0u) || b.spawns_unit_slot != 255u) ? 1.0f : 0.0f;
        a[30] = 1.0f;
        a[31] = 0.0f;
    }

    // Units [0..train_count-1]
    for (size_t i = 0u; i < out->train_count; ++i) {
        const UnitDef& u = rs.units[i];
        float* a = out->train_attrs[i];

        for (size_t r = 0u; r < RES_COUNT; ++r) {
            a[r] = clamp01(static_cast<float>(u.cost[r]) / 3000.0f);
        }
        a[4] = clamp01(static_cast<float>(u.pop_cost) / 5.0f);
        a[5] = clamp01(static_cast<float>(u.train_ticks) / 800.0f);
        if (u.min_age < 4u) {
            a[6u + u.min_age] = 1.0f;
        }

        // Role category one-hot [10..13]: [eco/trader, infantry/ranged, cavalry/siege, naval/monk]
        if (u.slot == 9u || (((u.attr_flags & ATTR_NAVAL) != 0u) && u.slot != 17u && u.slot != 18u)) {
            a[13] = 1.0f;
        } else if (u.slot == 0u || u.slot == 16u || u.slot == 17u || u.slot == 18u) {
            a[10] = 1.0f;
        } else if (u.is_cavalry || u.is_siege) {
            a[12] = 1.0f;
        } else {
            a[11] = 1.0f;
        }

        a[14] = clamp01(static_cast<float>(u.max_hp) / 500.0f);
        a[15] = clamp01(static_cast<float>(u.attack_damage) / 120.0f);
        a[16] = clamp01(static_cast<float>(u.bonus_damage) / 150.0f);
        a[17] = clamp01(static_cast<float>(u.melee_armor) / 15.0f);
        a[18] = clamp01(static_cast<float>(u.ranged_armor) / 15.0f);
        a[19] = clamp01(static_cast<float>(u.fire_armor) / 10.0f);
        a[20] = clamp01(fx_to_float(u.move_speed) / 3.0f);
        a[21] = clamp01(fx_to_float(u.attack_range) / 16.0f);

        a[22] = ((u.counter_mask & COUNTER_ANTI_CAV) != 0u) ? 1.0f : 0.0f;
        a[23] = ((u.counter_mask & COUNTER_ANTI_ARMOR) != 0u) ? 1.0f : 0.0f;
        a[24] = ((u.counter_mask & COUNTER_ANTI_BUILDING) != 0u) ? 1.0f : 0.0f;
        a[25] = ((u.counter_mask & COUNTER_ANTI_SHIP) != 0u) ? 1.0f : 0.0f;

        a[26] = ((u.attr_flags & ATTR_NAVAL) != 0u) ? 1.0f : 0.0f;
        a[27] = (u.is_siege || (u.attr_flags & ATTR_PACK_UNPACK) != 0u) ? 1.0f : 0.0f;
        a[28] = ((u.attr_flags & (ATTR_CHARGE | ATTR_BRACING)) != 0u) ? 1.0f : 0.0f;
        a[29] = (u.slot == 1u || u.slot == 9u || u.slot == 19u) ? 1.0f : 0.0f;
        a[30] = 1.0f;
        a[31] = 0.0f;
    }

    // Techs [0..tech_count-1]
    for (size_t i = 0u; i < out->tech_count; ++i) {
        const TechDef& t = rs.techs[i];
        float* a = out->tech_attrs[i];

        for (size_t r = 0u; r < RES_COUNT; ++r) {
            a[r] = clamp01(static_cast<float>(t.cost[r]) / 3000.0f);
        }
        a[4] = 0.0f;
        a[5] = clamp01(static_cast<float>(t.research_ticks) / 2000.0f);
        if (t.min_age < 4u) {
            a[6u + t.min_age] = 1.0f;
        }

        // Role category one-hot [10..13]: [combat_atk_arm, eco_gather, special_ability, age_up_landmark]
        switch (t.effect_type) {
        case TechEffectType::AgeUpLandmark:
            a[13] = 1.0f;
            break;
        case TechEffectType::MeleeAtk:
        case TechEffectType::MeleeArm:
        case TechEffectType::RangedAtk:
        case TechEffectType::RangedArm:
        case TechEffectType::Chemistry:
        case TechEffectType::Biology:
        case TechEffectType::Ballistics:
        case TechEffectType::ShipArmor:
        case TechEffectType::ShipGunpowder:
        case TechEffectType::ShipDemoDamage:
            a[10] = 1.0f;
            break;
        case TechEffectType::FoodGather:
        case TechEffectType::WoodGather:
        case TechEffectType::MiningGather:
        case TechEffectType::VillagerHp:
        case TechEffectType::CarryCap:
        case TechEffectType::FishGather:
        case TechEffectType::RelicGold:
            a[11] = 1.0f;
            break;
        default:
            a[12] = 1.0f;
            break;
        }

        a[14] = clamp01(static_cast<float>(t.effect_value) / 100.0f);
        a[15] = (t.researched_at_build_slot == 10u) ? 1.0f : 0.0f;
        a[16] = (t.researched_at_build_slot == 3u || t.researched_at_build_slot == 4u ||
                 t.researched_at_build_slot == 5u) ? 1.0f : 0.0f;
        a[17] = (t.researched_at_build_slot == 12u) ? 1.0f : 0.0f;
        a[18] = (t.researched_at_build_slot == 13u) ? 1.0f : 0.0f;
        a[19] = (t.researched_at_build_slot == 14u) ? 1.0f : 0.0f;
        a[20] = (t.researched_at_build_slot == 0u) ? 1.0f : 0.0f;
        a[21] = (t.req_tech_slot != 255u) ? 1.0f : 0.0f;

        const bool aff_melee = (t.effect_type == TechEffectType::MeleeAtk ||
                                t.effect_type == TechEffectType::MeleeArm ||
                                t.effect_type == TechEffectType::SiegeEngineering);
        const bool aff_ranged = (t.effect_type == TechEffectType::RangedAtk ||
                                 t.effect_type == TechEffectType::RangedArm ||
                                 t.effect_type == TechEffectType::Chemistry ||
                                 t.effect_type == TechEffectType::Ballistics);
        const bool aff_cav_siege = (t.effect_type == TechEffectType::Biology ||
                                    t.effect_type == TechEffectType::SiegeHp ||
                                    t.effect_type == TechEffectType::SiegeEngineering ||
                                    t.effect_type == TechEffectType::Chemistry);
        const bool aff_naval = (t.effect_type == TechEffectType::ShipArmor ||
                                t.effect_type == TechEffectType::ShipGunpowder ||
                                t.effect_type == TechEffectType::FishGather ||
                                t.effect_type == TechEffectType::ShipDemoDamage);

        a[22] = aff_melee ? 1.0f : 0.0f;
        a[23] = aff_ranged ? 1.0f : 0.0f;
        a[24] = aff_cav_siege ? 1.0f : 0.0f;
        a[25] = aff_naval ? 1.0f : 0.0f;

        a[26] = (t.effect_type == TechEffectType::AgeUpLandmark && t.effect_value == 1) ? 1.0f : 0.0f;
        a[27] = (t.effect_type == TechEffectType::AgeUpLandmark && t.effect_value == 2) ? 1.0f : 0.0f;
        a[28] = (t.effect_type == TechEffectType::AgeUpLandmark && t.effect_value == 3) ? 1.0f : 0.0f;
        a[29] = (t.effect_type == TechEffectType::SiegeEngineering ||
                 t.effect_type == TechEffectType::AgeUpLandmark) ? 1.0f : 0.0f;
        a[30] = 1.0f;
        a[31] = 0.0f;
    }

    return AOA_OK;
}

/* =========================================================================
 * Action Submission
 * ========================================================================= */

AoaStatus aoa_submit_ai_action(AoaWorld* w, const AoaAiAction* act) {
    if (!w || !w->sim || !act) {
        return AOA_ERR_INVALID_ARG;
    }
    if (static_cast<uint32_t>(act->player_slot) >= w->sim->player_count() ||
        act->verb >= AOA_NUM_VERBS) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    if (act->select_mode > AOA_SEL_ALL_IDLE_MILITARY) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    if (act->exec_tick < w->sim->tick()) {
        return AOA_ERR_INVALID_TICK;
    }

    AoaAiAction fixed = *act;
    const AoaStatus val_st = validate_and_fix_ai_action_cached(*w, *act, fixed);
    if (val_st != AOA_OK) {
        return val_st;
    }

    return w->sim->submit_ai_action(fixed, false);
}

AoaStatus aoa_submit_human_command(AoaWorld* w, const AoaHumanCommand* cmd) {
    if (!w || !w->sim || !cmd) {
        return AOA_ERR_INVALID_ARG;
    }
    return w->sim->submit_human_command(*cmd);
}

/* =========================================================================
 * .aoarep Deterministic Replay Recording & Streaming Playback
 * ========================================================================= */

AoaStatus aoa_replay_start_record(AoaWorld* w) {
    if (!w || !w->sim) {
        return AOA_ERR_INVALID_ARG;
    }
    if (w->sim->tick() != 0u) {
        return AOA_ERR_INVALID_TICK;
    }
    if (!w->recorder) {
        w->recorder = std::make_unique<aoa::replay::ReplayRecorder>();
    }
    if (!w->recorder->start(*w->sim, w->ruleset_json)) {
        return AOA_ERR_INVALID_TICK;
    }
    return AOA_OK;
}

AoaStatus aoa_replay_stop_and_save(AoaWorld* w, const char* path) {
    if (!w || !w->sim || !path || path[0] == '\0') {
        return AOA_ERR_INVALID_ARG;
    }
    if (!w->recorder || !w->recorder->is_recording()) {
        return AOA_ERR_INVALID_ARG;
    }
    std::string err;
    if (!w->recorder->save(*w->sim, path, err)) {
        return AOA_ERR_IO;
    }
    return AOA_OK;
}

AoaReplay* aoa_replay_open(const char* path) {
    if (!path || path[0] == '\0') {
        return nullptr;
    }
    std::string err;
    auto player = aoa::replay::ReplayPlayer::open(path, err);
    if (!player) {
        return nullptr;
    }
    auto* r = new (std::nothrow) AoaReplay();
    if (!r) {
        return nullptr;
    }
    r->player = std::move(player);
    return r;
}

AoaStatus aoa_replay_step_next(AoaReplay* r, AoaWorld* w, uint8_t* out_eof) {
    if (!r || !r->player || !w || !w->sim || !out_eof) {
        return AOA_ERR_INVALID_ARG;
    }
    const auto& hdr = r->player->header();
    if (w->sim->tick() == 0u) {
        if (w->sim->seed() != hdr.seed ||
            w->sim->player_count() != hdr.player_count ||
            w->sim->map_w() != hdr.map_w ||
            w->sim->map_h() != hdr.map_h ||
            w->sim->ruleset_hash() != hdr.ruleset_hash) {
            return AOA_ERR_INVALID_ARG;
        }
    }
    bool eof = false;
    std::string err;
    const AoaStatus st = r->player->step_next(*w->sim, eof, err);
    ++w->step_epoch;
    *out_eof = eof ? 1u : 0u;
    return st;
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
