#include "capi/aoa_capi_v1.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>

#ifndef AOA_NO_PRIVILEGED
#error "test_capi_no_priv_cpp must be compiled with AOA_NO_PRIVILEGED"
#endif

// Compile-time check in C++17 that aoa_get_privileged_obs is NOT declared
// while AoaPrivilegedObs struct layout remains intact.
// If aoa_get_privileged_obs were declared at global scope, declaring an enum
// constant with the same name at global scope would fail compilation.
enum { aoa_get_privileged_obs = 1 };
static_assert(aoa_get_privileged_obs == 1, "aoa_get_privileged_obs must be hidden");

static_assert(sizeof(AoaPrivilegedObs) == 99476u, "AoaPrivilegedObs size mismatch");
static_assert(offsetof(AoaPrivilegedObs, spatial_unmasked) == 4u, "AoaPrivilegedObs::spatial_unmasked");
static_assert(offsetof(AoaPrivilegedObs, players_global) == 98308u, "AoaPrivilegedObs::players_global");
static_assert(offsetof(AoaPrivilegedObs, aux_targets) == 99332u, "AoaPrivilegedObs::aux_targets");
static_assert(sizeof(AoaActorObs) == 238216u, "AoaActorObs size mismatch");
static_assert(sizeof(AoaCivCatalog) == 16452u, "AoaCivCatalog size mismatch");
static_assert(sizeof(AoaFinePatch) == 436u, "AoaFinePatch size mismatch");
static_assert(sizeof(AoaMaskStage1) == 32u, "AoaMaskStage1 size mismatch");
static_assert(sizeof(AoaMaskStage2) == 576u, "AoaMaskStage2 size mismatch");
static_assert(sizeof(AoaMaskStage3) == 590u, "AoaMaskStage3 size mismatch");
static_assert(sizeof(AoaAiAction) == 24u, "AoaAiAction size mismatch");

namespace {

int g_failures = 0;

void check_impl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, line, expr);
        ++g_failures;
    }
}

#define EXPECT(cond) check_impl(static_cast<bool>(cond), #cond, __LINE__)

} // namespace

int main() {
    AoaWorld* rec_w = aoa_create(42ULL, nullptr, 2u, 104u, 104u);
    AoaWorld* play_w = aoa_create(42ULL, nullptr, 2u, 104u, 104u);
    EXPECT(rec_w != nullptr && play_w != nullptr);
    if (!rec_w || !play_w) {
        aoa_destroy(rec_w);
        aoa_destroy(play_w);
        return 1;
    }

    EXPECT(aoa_replay_start_record(rec_w) == AOA_OK);
    EXPECT(aoa_get_tick(rec_w) == 0u);
    EXPECT(aoa_state_hash(rec_w) == aoa_state_hash(play_w));

    EXPECT(aoa_step_tick(rec_w) == AOA_OK);
    EXPECT(aoa_get_tick(rec_w) == 1u);

    auto cat = std::make_unique<AoaCivCatalog>();
    auto obs = std::make_unique<AoaActorObs>();
    auto m2 = std::make_unique<AoaMaskStage2>();
    auto m3 = std::make_unique<AoaMaskStage3>();
    AoaFinePatch fp{};
    AoaMaskStage1 m1{};
    AoaStage1Choice s1{AOA_VERB_NO_OP, 0u, {0u, 0u}};
    AoaStage2Choice s2{AOA_SEL_NONE, 0u, 0u, 0u, 0u, 0u};

    EXPECT(aoa_get_civ_catalog(rec_w, 0u, cat.get()) == AOA_OK);
    EXPECT(cat->build_count == 32u);
    EXPECT(cat->train_count == 23u);
    EXPECT(cat->tech_count == 44u);

    EXPECT(aoa_get_actor_obs(rec_w, 1u, obs.get()) == AOA_OK);
    EXPECT(obs->map_w_coarse == 26u);
    EXPECT(obs->map_h_coarse == 26u);

    EXPECT(aoa_extract_fine_patch(rec_w, 1u, 0u, 0u, &s1, &fp) == AOA_OK);
    EXPECT(aoa_mask_stage1(rec_w, 0u, &m1) == AOA_OK);
    EXPECT((m1.verb_mask & (1u << AOA_VERB_NO_OP)) != 0u);
    EXPECT(aoa_mask_stage2(rec_w, 0u, &s1, m2.get()) == AOA_OK);
    EXPECT(aoa_mask_stage3(rec_w, 0u, &s1, &s2, m3.get()) == AOA_OK);

    AoaAiAction act{};
    act.exec_tick = 1u + AOA_AI_CMD_DELAY_TICKS;
    act.player_slot = 0u;
    act.verb = AOA_VERB_NO_OP;
    act.select_mode = AOA_SEL_NONE;
    EXPECT(aoa_submit_ai_action(rec_w, &act) == AOA_OK);

    act.verb = AOA_VERB_MOVE;
    EXPECT(aoa_submit_ai_action(rec_w, &act) == AOA_ERR_ILLEGAL_ACTION);

    AoaHumanCommand hcmd{};
    hcmd.exec_tick = 1u;
    hcmd.player_slot = 1u;
    hcmd.verb = AOA_VERB_STOP_OR_HOLD;
    EXPECT(aoa_submit_human_command(rec_w, &hcmd) == AOA_OK);

    EXPECT(aoa_step_tick(rec_w) == AOA_OK);
    const uint64_t final_hash = aoa_state_hash(rec_w);
    EXPECT(aoa_replay_stop_and_save(rec_w, "no_priv_cpp.aoarep") == AOA_OK);

    AoaReplay* rep = aoa_replay_open("no_priv_cpp.aoarep");
    EXPECT(rep != nullptr);
    if (rep) {
        uint8_t eof = 0u;
        EXPECT(aoa_replay_step_next(rep, play_w, &eof) == AOA_OK);
        EXPECT(eof == 0u);
        EXPECT(aoa_replay_step_next(rep, play_w, &eof) == AOA_OK);
        EXPECT(eof == 1u);
        EXPECT(aoa_state_hash(play_w) == final_hash);
        aoa_replay_close(rep);
    }
    std::remove("no_priv_cpp.aoarep");

    aoa_destroy(rec_w);
    aoa_destroy(play_w);
    return (g_failures == 0) ? 0 : 1;
}
