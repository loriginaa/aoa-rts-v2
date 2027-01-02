#include "capi/aoa_capi_v1.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>

// Exact Frozen C ABI v1.0 layout invariants (SPEC.md section 4.1)
static_assert(sizeof(AoaCivCatalog) == 16452, "AoaCivCatalog size mismatch");

static_assert(sizeof(AoaActorObs) == 238216, "AoaActorObs size mismatch");
static_assert(offsetof(AoaActorObs, spatial) == 8, "AoaActorObs::spatial offset mismatch");
static_assert(offsetof(AoaActorObs, entities_fp16) == 196616, "AoaActorObs::entities_fp16 offset mismatch");
static_assert(offsetof(AoaActorObs, entity_ids) == 236040, "AoaActorObs::entity_ids offset mismatch");
static_assert(offsetof(AoaActorObs, global_state) == 237832, "AoaActorObs::global_state offset mismatch");

static_assert(sizeof(AoaFinePatch) == 436, "AoaFinePatch size mismatch");
static_assert(offsetof(AoaFinePatch, data) == 4, "AoaFinePatch::data offset mismatch");

static_assert(sizeof(AoaPrivilegedObs) == 99476, "AoaPrivilegedObs size mismatch");
static_assert(offsetof(AoaPrivilegedObs, spatial_unmasked) == 4, "AoaPrivilegedObs::spatial_unmasked offset mismatch");
static_assert(offsetof(AoaPrivilegedObs, players_global) == 98308, "AoaPrivilegedObs::players_global offset mismatch");
static_assert(offsetof(AoaPrivilegedObs, aux_targets) == 99332, "AoaPrivilegedObs::aux_targets offset mismatch");

static_assert(sizeof(AoaMaskStage1) == 32, "AoaMaskStage1 size mismatch");
static_assert(offsetof(AoaMaskStage1, tech_slot_mask) == 16, "AoaMaskStage1::tech_slot_mask offset mismatch");
static_assert(offsetof(AoaMaskStage1, market_op_mask) == 24, "AoaMaskStage1::market_op_mask offset mismatch");

static_assert(sizeof(AoaStage1Choice) == 4, "AoaStage1Choice size mismatch");

static_assert(sizeof(AoaMaskStage2) == 576, "AoaMaskStage2 size mismatch");
static_assert(offsetof(AoaMaskStage2, entity_slot_mask) == 8, "AoaMaskStage2::entity_slot_mask offset mismatch");
static_assert(offsetof(AoaMaskStage2, coarse_xy_mask) == 64, "AoaMaskStage2::coarse_xy_mask offset mismatch");

static_assert(sizeof(AoaStage2Choice) == 8, "AoaStage2Choice size mismatch");

static_assert(sizeof(AoaMaskStage3) == 590, "AoaMaskStage3 size mismatch");
static_assert(offsetof(AoaMaskStage3, wall_len_mask) == 4, "AoaMaskStage3::wall_len_mask offset mismatch");
static_assert(offsetof(AoaMaskStage3, target_entity_slot_mask) == 22, "AoaMaskStage3::target_entity_slot_mask offset mismatch");
static_assert(offsetof(AoaMaskStage3, target_coarse_xy_mask) == 78, "AoaMaskStage3::target_coarse_xy_mask offset mismatch");

static_assert(sizeof(AoaAiAction) == 24, "AoaAiAction size mismatch");
static_assert(offsetof(AoaAiAction, src_entity_slot) == 16, "AoaAiAction::src_entity_slot offset mismatch");

static_assert(sizeof(AoaHumanCommand) == (24 + sizeof(const uint32_t*)), "AoaHumanCommand size mismatch");

// Enum value invariants
static_assert(AOA_OK == 0, "AOA_OK");
static_assert(AOA_ERR_INVALID_ARG == -1, "AOA_ERR_INVALID_ARG");
static_assert(AOA_ERR_INVALID_TICK == -2, "AOA_ERR_INVALID_TICK");
static_assert(AOA_ERR_OUT_OF_RANGE == -3, "AOA_ERR_OUT_OF_RANGE");
static_assert(AOA_ERR_ILLEGAL_ACTION == -4, "AOA_ERR_ILLEGAL_ACTION");
static_assert(AOA_ERR_BUFFER_TOO_SMALL == -5, "AOA_ERR_BUFFER_TOO_SMALL");
static_assert(AOA_ERR_IO == -6, "AOA_ERR_IO");

static_assert(AOA_SEL_NONE == 0, "AOA_SEL_NONE");
static_assert(AOA_SEL_SINGLE_ENTITY == 1, "AOA_SEL_SINGLE_ENTITY");
static_assert(AOA_SEL_TYPE_IN_AREA == 2, "AOA_SEL_TYPE_IN_AREA");
static_assert(AOA_SEL_CONTROL_GROUP == 3, "AOA_SEL_CONTROL_GROUP");
static_assert(AOA_SEL_IDLE_VILLAGER == 4, "AOA_SEL_IDLE_VILLAGER");
static_assert(AOA_SEL_ALL_IDLE_MILITARY == 5, "AOA_SEL_ALL_IDLE_MILITARY");

static_assert(AOA_FORM_LINE == 0, "AOA_FORM_LINE");
static_assert(AOA_FORM_SPREAD == 1, "AOA_FORM_SPREAD");
static_assert(AOA_FORM_BOX == 2, "AOA_FORM_BOX");
static_assert(AOA_FORM_WEDGE == 3, "AOA_FORM_WEDGE");

static_assert(AOA_VERB_NO_OP == 0, "AOA_VERB_NO_OP");
static_assert(AOA_VERB_MOVE == 1, "AOA_VERB_MOVE");
static_assert(AOA_VERB_ATTACK_MOVE == 2, "AOA_VERB_ATTACK_MOVE");
static_assert(AOA_VERB_ATTACK_TARGET == 3, "AOA_VERB_ATTACK_TARGET");
static_assert(AOA_VERB_GATHER_OR_INTERACT == 4, "AOA_VERB_GATHER_OR_INTERACT");
static_assert(AOA_VERB_BUILD_STRUCTURE == 5, "AOA_VERB_BUILD_STRUCTURE");
static_assert(AOA_VERB_BUILD_WALL == 6, "AOA_VERB_BUILD_WALL");
static_assert(AOA_VERB_TRAIN_UNIT_X1 == 7, "AOA_VERB_TRAIN_UNIT_X1");
static_assert(AOA_VERB_TRAIN_UNIT_X5 == 8, "AOA_VERB_TRAIN_UNIT_X5");
static_assert(AOA_VERB_RESEARCH_TECH == 9, "AOA_VERB_RESEARCH_TECH");
static_assert(AOA_VERB_SET_RALLY_POINT == 10, "AOA_VERB_SET_RALLY_POINT");
static_assert(AOA_VERB_GARRISON_OR_BOARD == 11, "AOA_VERB_GARRISON_OR_BOARD");
static_assert(AOA_VERB_UNGARRISON_OR_UNLOAD == 12, "AOA_VERB_UNGARRISON_OR_UNLOAD");
static_assert(AOA_VERB_CLIMB_WALL == 13, "AOA_VERB_CLIMB_WALL");
static_assert(AOA_VERB_DOCK_SIEGE_TOWER == 14, "AOA_VERB_DOCK_SIEGE_TOWER");
static_assert(AOA_VERB_TOGGLE_GATE == 15, "AOA_VERB_TOGGLE_GATE");
static_assert(AOA_VERB_REPAIR == 16, "AOA_VERB_REPAIR");
static_assert(AOA_VERB_STOP_OR_HOLD == 17, "AOA_VERB_STOP_OR_HOLD");
static_assert(AOA_VERB_ASSIGN_CONTROL_GROUP == 18, "AOA_VERB_ASSIGN_CONTROL_GROUP");
static_assert(AOA_VERB_MARKET_EXCHANGE == 19, "AOA_VERB_MARKET_EXCHANGE");
static_assert(AOA_VERB_SET_FORMATION == 20, "AOA_VERB_SET_FORMATION");
static_assert(AOA_VERB_CONVERT_WOLOLO == 21, "AOA_VERB_CONVERT_WOLOLO");
static_assert(AOA_VERB_PACK_OR_UNPACK_SIEGE == 22, "AOA_VERB_PACK_OR_UNPACK_SIEGE");
static_assert(AOA_VERB_USE_UNIT_ABILITY == 23, "AOA_VERB_USE_UNIT_ABILITY");

namespace {

int g_failures = 0;

void check_impl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, line, expr);
        ++g_failures;
    }
}

#define EXPECT(cond) check_impl(static_cast<bool>(cond), #cond, __LINE__)

void test_create_and_map_tiers() {
    // 5-tier AoE4 square map sizes
    static constexpr uint16_t kMapTiers[] = {104u, 128u, 160u, 192u, 256u};
    for (uint16_t dim : kMapTiers) {
        AoaWorld* w = aoa_create(99ULL, nullptr, 8u, dim, dim);
        EXPECT(w != nullptr);
        if (w != nullptr) {
            auto obs = std::make_unique<AoaActorObs>();
            EXPECT(aoa_get_actor_obs(w, 7u, obs.get()) == AOA_OK);
            EXPECT(obs->map_w_coarse == static_cast<uint8_t>(dim / AOA_SUBTILE_DIM));
            EXPECT(obs->map_h_coarse == static_cast<uint8_t>(dim / AOA_SUBTILE_DIM));
            aoa_destroy(w);
        }
    }

    // Invalid creation arguments
    EXPECT(aoa_create(1ULL, nullptr, 0u, 128u, 128u) == nullptr);
    EXPECT(aoa_create(1ULL, nullptr, 9u, 128u, 128u) == nullptr);
    EXPECT(aoa_create(1ULL, nullptr, 2u, 0u, 128u) == nullptr);
    EXPECT(aoa_create(1ULL, nullptr, 2u, 128u, 0u) == nullptr);
    EXPECT(aoa_create(1ULL, nullptr, 2u, 260u, 128u) == nullptr);
    EXPECT(aoa_create(1ULL, nullptr, 2u, 128u, 260u) == nullptr);
    EXPECT(aoa_create(1ULL, nullptr, 2u, 130u, 128u) == nullptr);
    EXPECT(aoa_create(1ULL, nullptr, 2u, 128u, 129u) == nullptr);
}

void test_null_and_error_codes() {
    EXPECT(aoa_get_tick(nullptr) == 0u);
    EXPECT(aoa_state_hash(nullptr) == 0ULL);
    EXPECT(aoa_step_tick(nullptr) == AOA_ERR_INVALID_ARG);
    aoa_destroy(nullptr);

    AoaWorld* w = aoa_create(0xABCDULL, "{}", 2u, 128u, 128u);
    EXPECT(w != nullptr);
    if (w == nullptr) {
        return;
    }

    auto cat = std::make_unique<AoaCivCatalog>();
    auto obs = std::make_unique<AoaActorObs>();
    auto priv = std::make_unique<AoaPrivilegedObs>();
    auto m2 = std::make_unique<AoaMaskStage2>();
    auto m3 = std::make_unique<AoaMaskStage3>();
    AoaFinePatch fp{};
    AoaMaskStage1 m1{};
    AoaStage1Choice s1{AOA_VERB_NO_OP, 0u, {0u, 0u}};
    AoaStage2Choice s2{AOA_SEL_NONE, 0u, 0u, 0u, 0u, 0u};

    // Null arguments -> AOA_ERR_INVALID_ARG
    EXPECT(aoa_get_civ_catalog(nullptr, 0u, cat.get()) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_get_civ_catalog(w, 0u, nullptr) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_get_actor_obs(nullptr, 0u, obs.get()) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_get_actor_obs(w, 0u, nullptr) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_extract_fine_patch(nullptr, 0u, 0u, 0u, &s1, &fp) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_extract_fine_patch(w, 0u, 0u, 0u, nullptr, &fp) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_extract_fine_patch(w, 0u, 0u, 0u, &s1, nullptr) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_get_privileged_obs(nullptr, priv.get()) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_get_privileged_obs(w, nullptr) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_mask_stage1(nullptr, 0u, &m1) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_mask_stage1(w, 0u, nullptr) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_mask_stage2(nullptr, 0u, &s1, m2.get()) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_mask_stage2(w, 0u, nullptr, m2.get()) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_mask_stage2(w, 0u, &s1, nullptr) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_mask_stage3(nullptr, 0u, &s1, &s2, m3.get()) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_mask_stage3(w, 0u, nullptr, &s2, m3.get()) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_mask_stage3(w, 0u, &s1, nullptr, m3.get()) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_mask_stage3(w, 0u, &s1, &s2, nullptr) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_submit_ai_action(nullptr, nullptr) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_submit_ai_action(w, nullptr) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_submit_human_command(nullptr, nullptr) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_submit_human_command(w, nullptr) == AOA_ERR_INVALID_ARG);

    // Out-of-range player_slot / coordinates / verbs / select_mode
    EXPECT(aoa_get_civ_catalog(w, 2u, cat.get()) == AOA_ERR_OUT_OF_RANGE);
    EXPECT(aoa_get_actor_obs(w, 2u, obs.get()) == AOA_ERR_OUT_OF_RANGE);
    EXPECT(aoa_extract_fine_patch(w, 2u, 0u, 0u, &s1, &fp) == AOA_ERR_OUT_OF_RANGE);
    EXPECT(aoa_extract_fine_patch(w, 0u, 32u, 0u, &s1, &fp) == AOA_ERR_OUT_OF_RANGE);
    EXPECT(aoa_extract_fine_patch(w, 0u, 0u, 32u, &s1, &fp) == AOA_ERR_OUT_OF_RANGE);
    EXPECT(aoa_mask_stage1(w, 2u, &m1) == AOA_ERR_OUT_OF_RANGE);

    AoaStage1Choice bad_s1{AOA_NUM_VERBS, 0u, {0u, 0u}};
    EXPECT(aoa_mask_stage2(w, 2u, &s1, m2.get()) == AOA_ERR_OUT_OF_RANGE);
    EXPECT(aoa_mask_stage2(w, 0u, &bad_s1, m2.get()) == AOA_ERR_OUT_OF_RANGE);

    AoaStage2Choice bad_s2{6u, 0u, 0u, 0u, 0u, 0u};
    EXPECT(aoa_mask_stage3(w, 2u, &s1, &s2, m3.get()) == AOA_ERR_OUT_OF_RANGE);
    EXPECT(aoa_mask_stage3(w, 0u, &bad_s1, &s2, m3.get()) == AOA_ERR_OUT_OF_RANGE);
    EXPECT(aoa_mask_stage3(w, 0u, &s1, &bad_s2, m3.get()) == AOA_ERR_OUT_OF_RANGE);

    // Step world to tick 5 and test invalid tick vs valid tick
    for (int i = 0; i < 5; ++i) {
        EXPECT(aoa_step_tick(w) == AOA_OK);
    }
    EXPECT(aoa_get_tick(w) == 5u);

    AoaAiAction act{};
    act.exec_tick = 4u;
    act.player_slot = 0u;
    act.verb = AOA_VERB_NO_OP;
    EXPECT(aoa_submit_ai_action(w, &act) == AOA_ERR_INVALID_TICK);

    act.exec_tick = 5u + AOA_AI_CMD_DELAY_TICKS;
    act.player_slot = 2u;
    EXPECT(aoa_submit_ai_action(w, &act) == AOA_ERR_OUT_OF_RANGE);

    act.player_slot = 1u;
    act.verb = AOA_NUM_VERBS;
    EXPECT(aoa_submit_ai_action(w, &act) == AOA_ERR_OUT_OF_RANGE);

    act.verb = AOA_VERB_MOVE;
    act.select_mode = AOA_SEL_NONE;
    EXPECT(aoa_submit_ai_action(w, &act) == AOA_ERR_ILLEGAL_ACTION);

    act.verb = AOA_VERB_NO_OP;
    EXPECT(aoa_submit_ai_action(w, &act) == AOA_OK);

    AoaHumanCommand cmd{};
    cmd.exec_tick = 4u;
    cmd.player_slot = 0u;
    cmd.verb = AOA_VERB_MOVE;
    EXPECT(aoa_submit_human_command(w, &cmd) == AOA_ERR_INVALID_TICK);

    cmd.exec_tick = 5u;
    cmd.selected_count = 1u;
    cmd.selected_entity_ids = nullptr;
    EXPECT(aoa_submit_human_command(w, &cmd) == AOA_ERR_INVALID_ARG);

    const uint32_t ids[1] = {77u};
    cmd.selected_entity_ids = ids;
    cmd.player_slot = 2u;
    EXPECT(aoa_submit_human_command(w, &cmd) == AOA_ERR_OUT_OF_RANGE);

    cmd.player_slot = 1u;
    cmd.verb = AOA_NUM_VERBS;
    EXPECT(aoa_submit_human_command(w, &cmd) == AOA_ERR_OUT_OF_RANGE);

    cmd.verb = AOA_VERB_MOVE;
    EXPECT(aoa_submit_human_command(w, &cmd) == AOA_OK);

    aoa_destroy(w);
}

void test_deterministic_state_hash_and_replay() {
    AoaWorld* w1 = aoa_create(0xDEADBEEFCAFEBABEULL, nullptr, 4u, 160u, 160u);
    AoaWorld* w2 = aoa_create(0xDEADBEEFCAFEBABEULL, nullptr, 4u, 160u, 160u);
    AoaWorld* w3 = aoa_create(0xDEADBEEFCAFEBABFULL, nullptr, 4u, 160u, 160u);
    EXPECT(w1 != nullptr && w2 != nullptr && w3 != nullptr);
    if (w1 == nullptr || w2 == nullptr || w3 == nullptr) {
        aoa_destroy(w1);
        aoa_destroy(w2);
        aoa_destroy(w3);
        return;
    }

    EXPECT(aoa_state_hash(w1) == aoa_state_hash(w2));
    EXPECT(aoa_state_hash(w1) != aoa_state_hash(w3));

    for (uint32_t t = 0u; t < 16u; ++t) {
        EXPECT(aoa_step_tick(w1) == AOA_OK);
        EXPECT(aoa_step_tick(w2) == AOA_OK);
        EXPECT(aoa_state_hash(w1) == aoa_state_hash(w2));
    }

    // Replay null/empty/invalid-tick/valid safety
    EXPECT(aoa_replay_start_record(nullptr) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_replay_start_record(w1) == AOA_ERR_INVALID_TICK);
    EXPECT(aoa_replay_stop_and_save(nullptr, "out.aoarep") == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_replay_stop_and_save(w1, nullptr) == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_replay_stop_and_save(w1, "") == AOA_ERR_INVALID_ARG);
    EXPECT(aoa_replay_open(nullptr) == nullptr);
    EXPECT(aoa_replay_open("") == nullptr);
    aoa_replay_close(nullptr);

    AoaWorld* w_rec = aoa_create(0xDEADBEEFCAFEBABEULL, nullptr, 4u, 160u, 160u);
    AoaWorld* w_play = aoa_create(0xDEADBEEFCAFEBABEULL, nullptr, 4u, 160u, 160u);
    EXPECT(w_rec != nullptr && w_play != nullptr);
    if (w_rec != nullptr && w_play != nullptr) {
        EXPECT(aoa_replay_start_record(w_rec) == AOA_OK);
        for (uint32_t t = 0u; t < 16u; ++t) {
            EXPECT(aoa_step_tick(w_rec) == AOA_OK);
        }
        EXPECT(aoa_state_hash(w_rec) == aoa_state_hash(w1));
        EXPECT(aoa_replay_stop_and_save(w_rec, "test_cpp.aoarep") == AOA_OK);

        AoaReplay* r = aoa_replay_open("test_cpp.aoarep");
        EXPECT(r != nullptr);
        if (r != nullptr) {
            uint8_t eof = 0u;
            EXPECT(aoa_replay_step_next(nullptr, w_play, &eof) == AOA_ERR_INVALID_ARG);
            EXPECT(aoa_replay_step_next(r, nullptr, &eof) == AOA_ERR_INVALID_ARG);
            EXPECT(aoa_replay_step_next(r, w_play, nullptr) == AOA_ERR_INVALID_ARG);
            for (uint32_t t = 0u; t < 16u; ++t) {
                EXPECT(aoa_replay_step_next(r, w_play, &eof) == AOA_OK);
                EXPECT(eof == ((t + 1u == 16u) ? 1u : 0u));
            }
            EXPECT(aoa_state_hash(w_play) == aoa_state_hash(w_rec));
            aoa_replay_close(r);
        }
        std::remove("test_cpp.aoarep");
    }
    aoa_destroy(w_rec);
    aoa_destroy(w_play);

    aoa_destroy(w1);
    aoa_destroy(w2);
    aoa_destroy(w3);
}

void test_stagger_schedule() {
    for (uint32_t tick = 0u; tick < 64u; ++tick) {
        int active_count = 0;
        for (uint8_t p = 0u; p <= AOA_MAX_PLAYERS; ++p) {
            const int expected = (p < AOA_MAX_PLAYERS && (tick % AOA_AI_STEP_TICKS) == p) ? 1 : 0;
            const int actual = aoa_is_ai_decision_tick(tick, p);
            EXPECT(actual == expected);
            active_count += actual;
        }
        EXPECT(active_count == 1);
    }
}

} // namespace

int main() {
    test_create_and_map_tiers();
    test_null_and_error_codes();
    test_deterministic_state_hash_and_replay();
    test_stagger_schedule();
    return (g_failures == 0) ? 0 : 1;
}
