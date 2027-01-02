#include "capi/aoa_capi_v1.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef AOA_NO_PRIVILEGED
#error "test_capi_no_priv_c99 must be compiled with AOA_NO_PRIVILEGED"
#endif

/*
 * Compile-time verification that AOA_NO_PRIVILEGED hides aoa_get_privileged_obs
 * while preserving AoaPrivilegedObs struct definition.
 * If aoa_get_privileged_obs were still declared as a function, redeclaring the
 * identifier as an enum constant at file scope would fail C99 compilation.
 */
enum { aoa_get_privileged_obs = 1 };

#define AOA_C99_CHECK(name, cond) typedef char name[(cond) ? 1 : -1]

AOA_C99_CHECK(chk_no_priv_sentinel, aoa_get_privileged_obs == 1);
AOA_C99_CHECK(chk_priv_struct_still_defined, sizeof(AoaPrivilegedObs) == 99476u);
AOA_C99_CHECK(chk_actor_obs_size, sizeof(AoaActorObs) == 238216u);
AOA_C99_CHECK(chk_human_cmd_size, sizeof(AoaHumanCommand) == (24u + sizeof(const uint32_t*)));

static int check_cond(int cond, const char* expr, int line) {
    if (!cond) {
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, line, expr);
        return 0;
    }
    return 1;
}

#define CHECK(cond) do { if (!check_cond((cond) ? 1 : 0, #cond, __LINE__)) { ok = 0; } } while (0)

int main(void) {
    int ok = 1;
    AoaWorld* world = NULL;
    AoaCivCatalog* catalog = NULL;
    AoaActorObs* actor_obs = NULL;
    AoaFinePatch fine_patch;
    AoaMaskStage1 mask1;
    AoaStage1Choice s1;
    AoaMaskStage2* mask2 = NULL;
    AoaStage2Choice s2;
    AoaMaskStage3* mask3 = NULL;
    AoaAiAction ai_act;
    AoaHumanCommand hcmd;
    AoaReplay* replay = NULL;
    uint8_t eof = 0u;
    uint32_t tick = 0u;
    uint8_t p = 0u;

    world = aoa_create(42ULL, NULL, 2u, 104u, 104u);
    CHECK(world != NULL);
    if (world == NULL) {
        return 1;
    }

    CHECK(aoa_get_tick(world) == 0u);
    CHECK(aoa_state_hash(world) != 0ULL);
    CHECK(aoa_step_tick(world) == AOA_OK);
    CHECK(aoa_get_tick(world) == 1u);

    catalog = (AoaCivCatalog*)calloc(1u, sizeof(AoaCivCatalog));
    actor_obs = (AoaActorObs*)calloc(1u, sizeof(AoaActorObs));
    mask2 = (AoaMaskStage2*)calloc(1u, sizeof(AoaMaskStage2));
    mask3 = (AoaMaskStage3*)calloc(1u, sizeof(AoaMaskStage3));
    CHECK(catalog != NULL && actor_obs != NULL && mask2 != NULL && mask3 != NULL);
    if (catalog == NULL || actor_obs == NULL || mask2 == NULL || mask3 == NULL) {
        free(catalog);
        free(actor_obs);
        free(mask2);
        free(mask3);
        aoa_destroy(world);
        return 1;
    }

    CHECK(aoa_get_civ_catalog(world, 1u, catalog) == AOA_OK);
    CHECK(catalog->build_count == 32u);
    CHECK(catalog->train_count == 23u);
    CHECK(catalog->tech_count == 44u);
    CHECK(aoa_get_actor_obs(world, 1u, actor_obs) == AOA_OK);
    CHECK(actor_obs->map_w_coarse == 26u);
    CHECK(actor_obs->map_h_coarse == 26u);

    s1.verb = AOA_VERB_NO_OP;
    s1.catalog_slot = 0u;
    s1.reserved[0] = 0u;
    s1.reserved[1] = 0u;
    CHECK(aoa_extract_fine_patch(world, 1u, 0u, 0u, &s1, &fine_patch) == AOA_OK);

    CHECK(aoa_mask_stage1(world, 0u, &mask1) == AOA_OK);
    CHECK(aoa_mask_stage2(world, 0u, &s1, mask2) == AOA_OK);

    s2.select_mode = AOA_SEL_NONE;
    s2.entity_class = 0u;
    s2.area_radius_idx = 0u;
    s2.control_group_idx = 0u;
    s2.src_entity_slot = 0u;
    s2.coarse_xy = 0u;
    CHECK(aoa_mask_stage3(world, 0u, &s1, &s2, mask3) == AOA_OK);

    ai_act.exec_tick = 1u + AOA_AI_CMD_DELAY_TICKS;
    ai_act.player_slot = 0u;
    ai_act.verb = AOA_VERB_MOVE;
    ai_act.catalog_slot = 0u;
    ai_act.select_mode = AOA_SEL_NONE;
    ai_act.entity_class = 0u;
    ai_act.area_radius_idx = 0u;
    ai_act.control_group_idx = 0u;
    ai_act.fine_4x4_idx = 0u;
    ai_act.wall_dir = 0u;
    ai_act.wall_len = 1u;
    ai_act.formation_idx = AOA_FORM_LINE;
    ai_act.reserved = 0u;
    ai_act.src_entity_slot = 0u;
    ai_act.dst_entity_slot = 0u;
    ai_act.src_coarse_xy = 0u;
    ai_act.dst_coarse_xy = 0u;
    CHECK(aoa_submit_ai_action(world, &ai_act) == AOA_ERR_ILLEGAL_ACTION);

    ai_act.verb = AOA_VERB_NO_OP;
    CHECK(aoa_submit_ai_action(world, &ai_act) == AOA_OK);

    hcmd.exec_tick = 1u;
    hcmd.player_slot = 1u;
    hcmd.verb = AOA_VERB_STOP_OR_HOLD;
    hcmd.catalog_slot = 0u;
    hcmd.param_u8 = 0u;
    hcmd.wall_len = 0u;
    hcmd.reserved[0] = 0u;
    hcmd.reserved[1] = 0u;
    hcmd.reserved[2] = 0u;
    hcmd.target_entity_id = 0u;
    hcmd.target_tile_x = 0u;
    hcmd.target_tile_y = 0u;
    hcmd.selected_count = 0u;
    hcmd.selected_entity_ids = NULL;
    CHECK(aoa_submit_human_command(world, &hcmd) == AOA_OK);

    CHECK(aoa_replay_start_record(world) == AOA_ERR_INVALID_TICK);

    {
        AoaWorld* rec_world = aoa_create(42ULL, NULL, 2u, 104u, 104u);
        AoaWorld* play_world = aoa_create(42ULL, NULL, 2u, 104u, 104u);
        uint64_t expected_hash = 0ULL;
        CHECK(rec_world != NULL && play_world != NULL);
        if (rec_world != NULL && play_world != NULL) {
            CHECK(aoa_replay_start_record(rec_world) == AOA_OK);
            CHECK(aoa_step_tick(rec_world) == AOA_OK);
            expected_hash = aoa_state_hash(rec_world);
            CHECK(aoa_replay_stop_and_save(rec_world, "no_priv.aoarep") == AOA_OK);

            replay = aoa_replay_open("no_priv.aoarep");
            CHECK(replay != NULL);
            if (replay != NULL) {
                CHECK(aoa_replay_step_next(replay, play_world, &eof) == AOA_OK);
                CHECK(eof == 1u);
                CHECK(aoa_state_hash(play_world) == expected_hash);
                aoa_replay_close(replay);
            }
            remove("no_priv.aoarep");
        }
        aoa_destroy(rec_world);
        aoa_destroy(play_world);
    }

    for (tick = 0u; tick < 32u; ++tick) {
        for (p = 0u; p <= AOA_MAX_PLAYERS; ++p) {
            int expected = (p < AOA_MAX_PLAYERS && (tick % AOA_AI_STEP_TICKS) == p) ? 1 : 0;
            CHECK(aoa_is_ai_decision_tick(tick, p) == expected);
        }
    }

    free(catalog);
    free(actor_obs);
    free(mask2);
    free(mask3);
    aoa_destroy(world);

    return ok ? 0 : 1;
}
