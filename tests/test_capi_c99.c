#include "capi/aoa_capi_v1.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/* Portable C99 compile-time checks at file scope (avoids -Wunused-local-typedefs). */
#define AOA_C99_CHECK(name, cond) typedef char name[(cond) ? 1 : -1]

AOA_C99_CHECK(chk_ver_major, AOA_CAPI_VERSION_MAJOR == 1u);
AOA_C99_CHECK(chk_ver_minor, AOA_CAPI_VERSION_MINOR == 0u);
AOA_C99_CHECK(chk_tick_hz, AOA_TICK_HZ == 16u);
AOA_C99_CHECK(chk_ai_step_ticks, AOA_AI_STEP_TICKS == 8u);
AOA_C99_CHECK(chk_ai_cmd_delay, AOA_AI_CMD_DELAY_TICKS == 4u);
AOA_C99_CHECK(chk_max_players, AOA_MAX_PLAYERS == 8u);
AOA_C99_CHECK(chk_max_map_dim, AOA_MAX_MAP_DIM == 256u);
AOA_C99_CHECK(chk_spatial_dim, AOA_SPATIAL_GRID_DIM == 64u);
AOA_C99_CHECK(chk_subtile_dim, AOA_SUBTILE_DIM == 4u);
AOA_C99_CHECK(chk_fine_patch_dim, AOA_FINE_PATCH_DIM == 6u);
AOA_C99_CHECK(chk_actor_ch, AOA_ACTOR_SPATIAL_CH == 48u);
AOA_C99_CHECK(chk_fine_ch, AOA_FINE_PATCH_CH == 12u);
AOA_C99_CHECK(chk_max_entities, AOA_MAX_ENTITIES == 448u);
AOA_C99_CHECK(chk_entity_feat, AOA_ENTITY_FEAT_DIM == 44u);
AOA_C99_CHECK(chk_global_feat, AOA_GLOBAL_FEAT_DIM == 96u);
AOA_C99_CHECK(chk_priv_ch, AOA_PRIV_SPATIAL_CH == 24u);
AOA_C99_CHECK(chk_priv_global, AOA_PRIV_GLOBAL_DIM == 32u);
AOA_C99_CHECK(chk_aux_dim, AOA_AUX_TARGET_DIM == 32u);
AOA_C99_CHECK(chk_cat_attr, AOA_CATALOG_ATTR_DIM == 32u);
AOA_C99_CHECK(chk_build_slots, AOA_MAX_BUILD_SLOTS == 32u);
AOA_C99_CHECK(chk_train_slots, AOA_MAX_TRAIN_SLOTS == 32u);
AOA_C99_CHECK(chk_tech_slots, AOA_MAX_TECH_SLOTS == 64u);
AOA_C99_CHECK(chk_num_verbs, AOA_NUM_VERBS == 24u);
AOA_C99_CHECK(chk_num_formations, AOA_NUM_FORMATIONS == 4u);
AOA_C99_CHECK(chk_market_ops, AOA_MARKET_OPS == 6u);
AOA_C99_CHECK(chk_entity_classes, AOA_NUM_ENTITY_CLASSES == 24u);
AOA_C99_CHECK(chk_area_radii, AOA_NUM_AREA_RADII == 4u);
AOA_C99_CHECK(chk_ctrl_groups, AOA_NUM_CONTROL_GROUPS == 10u);
AOA_C99_CHECK(chk_wall_dirs, AOA_WALL_DIRS == 8u);
AOA_C99_CHECK(chk_wall_max_len, AOA_WALL_MAX_LEN == 16u);

AOA_C99_CHECK(chk_sz_civ_catalog, sizeof(AoaCivCatalog) == 16452u);
AOA_C99_CHECK(chk_sz_actor_obs, sizeof(AoaActorObs) == 238216u);
AOA_C99_CHECK(chk_off_actor_spatial, offsetof(AoaActorObs, spatial) == 8u);
AOA_C99_CHECK(chk_off_actor_entities, offsetof(AoaActorObs, entities_fp16) == 196616u);
AOA_C99_CHECK(chk_off_actor_ids, offsetof(AoaActorObs, entity_ids) == 236040u);
AOA_C99_CHECK(chk_off_actor_global, offsetof(AoaActorObs, global_state) == 237832u);
AOA_C99_CHECK(chk_sz_fine_patch, sizeof(AoaFinePatch) == 436u);
AOA_C99_CHECK(chk_off_fine_data, offsetof(AoaFinePatch, data) == 4u);
AOA_C99_CHECK(chk_sz_priv_obs, sizeof(AoaPrivilegedObs) == 99476u);
AOA_C99_CHECK(chk_off_priv_spatial, offsetof(AoaPrivilegedObs, spatial_unmasked) == 4u);
AOA_C99_CHECK(chk_off_priv_players, offsetof(AoaPrivilegedObs, players_global) == 98308u);
AOA_C99_CHECK(chk_off_priv_aux, offsetof(AoaPrivilegedObs, aux_targets) == 99332u);
AOA_C99_CHECK(chk_sz_mask1, sizeof(AoaMaskStage1) == 32u);
AOA_C99_CHECK(chk_off_mask1_tech, offsetof(AoaMaskStage1, tech_slot_mask) == 16u);
AOA_C99_CHECK(chk_off_mask1_mkt, offsetof(AoaMaskStage1, market_op_mask) == 24u);
AOA_C99_CHECK(chk_sz_s1_choice, sizeof(AoaStage1Choice) == 4u);
AOA_C99_CHECK(chk_sz_mask2, sizeof(AoaMaskStage2) == 576u);
AOA_C99_CHECK(chk_off_mask2_ent, offsetof(AoaMaskStage2, entity_slot_mask) == 8u);
AOA_C99_CHECK(chk_off_mask2_xy, offsetof(AoaMaskStage2, coarse_xy_mask) == 64u);
AOA_C99_CHECK(chk_sz_s2_choice, sizeof(AoaStage2Choice) == 8u);
AOA_C99_CHECK(chk_sz_mask3, sizeof(AoaMaskStage3) == 590u);
AOA_C99_CHECK(chk_off_mask3_wlen, offsetof(AoaMaskStage3, wall_len_mask) == 4u);
AOA_C99_CHECK(chk_off_mask3_tent, offsetof(AoaMaskStage3, target_entity_slot_mask) == 22u);
AOA_C99_CHECK(chk_off_mask3_txy, offsetof(AoaMaskStage3, target_coarse_xy_mask) == 78u);
AOA_C99_CHECK(chk_sz_ai_action, sizeof(AoaAiAction) == 24u);
AOA_C99_CHECK(chk_off_ai_src, offsetof(AoaAiAction, src_entity_slot) == 16u);
AOA_C99_CHECK(chk_sz_human_cmd, sizeof(AoaHumanCommand) == (24u + sizeof(const uint32_t*)));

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
    AoaPrivilegedObs* priv_obs = NULL;
    AoaFinePatch fine_patch;
    AoaMaskStage1 mask1;
    AoaStage1Choice s1;
    AoaMaskStage2* mask2 = NULL;
    AoaStage2Choice s2;
    AoaMaskStage3* mask3 = NULL;
    AoaAiAction ai_act;
    AoaHumanCommand hcmd;
    uint32_t sel_ids[2];
    AoaReplay* replay = NULL;
    uint8_t eof = 0u;
    uint64_t h0 = 0u;
    uint64_t h1 = 0u;
    uint32_t tick = 0u;
    uint8_t p = 0u;

    /* Invalid creation rejects cleanly */
    CHECK(aoa_create(1ULL, NULL, 0u, 128u, 128u) == NULL);
    CHECK(aoa_create(1ULL, NULL, 2u, 126u, 128u) == NULL);

    world = aoa_create(0x123456789ABCDEF0ULL, "{\"map\":\"dry_arabia\"}", 4u, 128u, 128u);
    CHECK(world != NULL);
    if (world == NULL) {
        return 1;
    }

    CHECK(aoa_get_tick(world) == 0u);
    h0 = aoa_state_hash(world);
    CHECK(h0 != 0ULL);

    CHECK(aoa_step_tick(world) == AOA_OK);
    CHECK(aoa_get_tick(world) == 1u);
    h1 = aoa_state_hash(world);
    CHECK(h1 != 0ULL);
    CHECK(h1 != h0);

    catalog = (AoaCivCatalog*)calloc(1u, sizeof(AoaCivCatalog));
    actor_obs = (AoaActorObs*)calloc(1u, sizeof(AoaActorObs));
    priv_obs = (AoaPrivilegedObs*)calloc(1u, sizeof(AoaPrivilegedObs));
    mask2 = (AoaMaskStage2*)calloc(1u, sizeof(AoaMaskStage2));
    mask3 = (AoaMaskStage3*)calloc(1u, sizeof(AoaMaskStage3));
    CHECK(catalog != NULL && actor_obs != NULL && priv_obs != NULL && mask2 != NULL && mask3 != NULL);
    if (catalog == NULL || actor_obs == NULL || priv_obs == NULL || mask2 == NULL || mask3 == NULL) {
        free(catalog);
        free(actor_obs);
        free(priv_obs);
        free(mask2);
        free(mask3);
        aoa_destroy(world);
        return 1;
    }

    CHECK(aoa_get_civ_catalog(world, 0u, catalog) == AOA_OK);
    CHECK(catalog->build_count == 32u);
    CHECK(catalog->train_count == 23u);
    CHECK(catalog->tech_count == 44u);

    CHECK(aoa_get_actor_obs(world, 2u, actor_obs) == AOA_OK);
    CHECK(actor_obs->tick == 1u);
    CHECK(actor_obs->player_slot == 2u);
    CHECK(actor_obs->map_w_coarse == 32u);
    CHECK(actor_obs->map_h_coarse == 32u);

    s1.verb = AOA_VERB_NO_OP;
    s1.catalog_slot = 0u;
    s1.reserved[0] = 0u;
    s1.reserved[1] = 0u;
    CHECK(aoa_extract_fine_patch(world, 2u, 5u, 7u, &s1, &fine_patch) == AOA_OK);
    CHECK(fine_patch.coarse_x == 5u);
    CHECK(fine_patch.coarse_y == 7u);

    CHECK(aoa_get_privileged_obs(world, priv_obs) == AOA_OK);
    CHECK(priv_obs->tick == 1u);
    CHECK(priv_obs->player_alive[0] == 1u);
    CHECK(priv_obs->player_alive[3] == 1u);
    CHECK(priv_obs->player_alive[4] == 0u);

    CHECK(aoa_mask_stage1(world, 1u, &mask1) == AOA_OK);
    CHECK((mask1.verb_mask & 1u) != 0u);

    CHECK(aoa_mask_stage2(world, 1u, &s1, mask2) == AOA_OK);
    CHECK((mask2->select_mode_mask & 1u) != 0u);

    s2.select_mode = AOA_SEL_NONE;
    s2.entity_class = 0u;
    s2.area_radius_idx = 0u;
    s2.control_group_idx = 0u;
    s2.src_entity_slot = 0u;
    s2.coarse_xy = 0u;
    CHECK(aoa_mask_stage3(world, 1u, &s1, &s2, mask3) == AOA_OK);

    ai_act.exec_tick = 1u + AOA_AI_CMD_DELAY_TICKS;
    ai_act.player_slot = 1u;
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

    sel_ids[0] = 101u;
    sel_ids[1] = 102u;
    hcmd.exec_tick = 1u;
    hcmd.player_slot = 0u;
    hcmd.verb = AOA_VERB_MOVE;
    hcmd.catalog_slot = 0u;
    hcmd.param_u8 = AOA_FORM_SPREAD;
    hcmd.wall_len = 0u;
    hcmd.reserved[0] = 0u;
    hcmd.reserved[1] = 0u;
    hcmd.reserved[2] = 0u;
    hcmd.target_entity_id = 0u;
    hcmd.target_tile_x = 40u;
    hcmd.target_tile_y = 48u;
    hcmd.selected_count = 2u;
    hcmd.selected_entity_ids = sel_ids;
    CHECK(aoa_submit_human_command(world, &hcmd) == AOA_OK);

    /* Recording cannot start when tick > 0 */
    CHECK(aoa_replay_start_record(world) == AOA_ERR_INVALID_TICK);

    /* Record and play back on fresh tick == 0 worlds */
    {
        AoaWorld* rec_world = aoa_create(0x123456789ABCDEF0ULL, "{\"map\":\"dry_arabia\"}", 4u, 128u, 128u);
        AoaWorld* play_world = aoa_create(0x123456789ABCDEF0ULL, "{\"map\":\"dry_arabia\"}", 4u, 128u, 128u);
        uint64_t expected_hash = 0ULL;
        CHECK(rec_world != NULL && play_world != NULL);
        if (rec_world != NULL && play_world != NULL) {
            CHECK(aoa_replay_start_record(rec_world) == AOA_OK);
            CHECK(aoa_step_tick(rec_world) == AOA_OK);
            expected_hash = aoa_state_hash(rec_world);
            CHECK(aoa_replay_stop_and_save(rec_world, "capi_c99_replay.aoarep") == AOA_OK);

            replay = aoa_replay_open("capi_c99_replay.aoarep");
            CHECK(replay != NULL);
            if (replay != NULL) {
                CHECK(aoa_replay_step_next(replay, play_world, &eof) == AOA_OK);
                CHECK(eof == 1u);
                CHECK(aoa_state_hash(play_world) == expected_hash);
                aoa_replay_close(replay);
            }
            remove("capi_c99_replay.aoarep");
        }
        aoa_destroy(rec_world);
        aoa_destroy(play_world);
    }
    aoa_replay_close(NULL);

    /* Stagger check across ticks 0..31 and players 0..8 */
    for (tick = 0u; tick < 32u; ++tick) {
        for (p = 0u; p <= AOA_MAX_PLAYERS; ++p) {
            int expected = (p < AOA_MAX_PLAYERS && (tick % AOA_AI_STEP_TICKS) == p) ? 1 : 0;
            CHECK(aoa_is_ai_decision_tick(tick, p) == expected);
        }
    }

    free(catalog);
    free(actor_obs);
    free(priv_obs);
    free(mask2);
    free(mask3);

    aoa_destroy(world);
    aoa_destroy(NULL);

    return ok ? 0 : 1;
}
