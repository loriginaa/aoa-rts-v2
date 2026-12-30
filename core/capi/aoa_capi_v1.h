#ifndef AOA_CAPI_V1_H
#define AOA_CAPI_V1_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AOA_CAPI_VERSION_MAJOR  1u
#define AOA_CAPI_VERSION_MINOR  0u
#define AOA_TICK_HZ             16u
#define AOA_AI_STEP_TICKS       8u
#define AOA_AI_CMD_DELAY_TICKS  4u
#define AOA_MAX_PLAYERS         8u
#define AOA_MAX_MAP_DIM         256u
#define AOA_SPATIAL_GRID_DIM    64u
#define AOA_SUBTILE_DIM         4u
#define AOA_FINE_PATCH_DIM      6u
#define AOA_ACTOR_SPATIAL_CH    48u
#define AOA_FINE_PATCH_CH       12u
#define AOA_MAX_ENTITIES        448u
#define AOA_ENTITY_FEAT_DIM     44u
#define AOA_GLOBAL_FEAT_DIM     96u
#define AOA_PRIV_SPATIAL_CH     24u
#define AOA_PRIV_GLOBAL_DIM     32u
#define AOA_AUX_TARGET_DIM      32u
#define AOA_CATALOG_ATTR_DIM    32u
#define AOA_MAX_BUILD_SLOTS     32u
#define AOA_MAX_TRAIN_SLOTS     32u
#define AOA_MAX_TECH_SLOTS      64u
#define AOA_NUM_VERBS           24u
#define AOA_NUM_FORMATIONS      4u
#define AOA_MARKET_OPS          6u
#define AOA_NUM_ENTITY_CLASSES  24u
#define AOA_NUM_AREA_RADII      4u
#define AOA_NUM_CONTROL_GROUPS  10u
#define AOA_WALL_DIRS           8u
#define AOA_WALL_MAX_LEN        16u

typedef struct AoaWorld  AoaWorld;
typedef struct AoaReplay AoaReplay;

typedef enum AoaStatus {
    AOA_OK = 0,
    AOA_ERR_INVALID_ARG = -1,
    AOA_ERR_INVALID_TICK = -2,
    AOA_ERR_OUT_OF_RANGE = -3,
    AOA_ERR_ILLEGAL_ACTION = -4,
    AOA_ERR_BUFFER_TOO_SMALL = -5,
    AOA_ERR_IO = -6
} AoaStatus;

typedef enum AoaSelectMode {
    AOA_SEL_NONE = 0,
    AOA_SEL_SINGLE_ENTITY = 1,
    AOA_SEL_TYPE_IN_AREA = 2,
    AOA_SEL_CONTROL_GROUP = 3,
    AOA_SEL_IDLE_VILLAGER = 4,
    AOA_SEL_ALL_IDLE_MILITARY = 5
} AoaSelectMode;

typedef enum AoaFormation {
    AOA_FORM_LINE = 0,
    AOA_FORM_SPREAD = 1,
    AOA_FORM_BOX = 2,
    AOA_FORM_WEDGE = 3
} AoaFormation;

typedef enum AoaVerb {
    AOA_VERB_NO_OP = 0,
    AOA_VERB_MOVE = 1,
    AOA_VERB_ATTACK_MOVE = 2,
    AOA_VERB_ATTACK_TARGET = 3,
    AOA_VERB_GATHER_OR_INTERACT = 4,
    AOA_VERB_BUILD_STRUCTURE = 5,
    AOA_VERB_BUILD_WALL = 6,
    AOA_VERB_TRAIN_UNIT_X1 = 7,
    AOA_VERB_TRAIN_UNIT_X5 = 8,
    AOA_VERB_RESEARCH_TECH = 9,
    AOA_VERB_SET_RALLY_POINT = 10,
    AOA_VERB_GARRISON_OR_BOARD = 11,
    AOA_VERB_UNGARRISON_OR_UNLOAD = 12,
    AOA_VERB_CLIMB_WALL = 13,
    AOA_VERB_DOCK_SIEGE_TOWER = 14,
    AOA_VERB_TOGGLE_GATE = 15,
    AOA_VERB_REPAIR = 16,
    AOA_VERB_STOP_OR_HOLD = 17,
    AOA_VERB_ASSIGN_CONTROL_GROUP = 18,
    AOA_VERB_MARKET_EXCHANGE = 19,
    AOA_VERB_SET_FORMATION = 20,
    AOA_VERB_CONVERT_WOLOLO = 21,
    AOA_VERB_PACK_OR_UNPACK_SIEGE = 22,
    AOA_VERB_USE_UNIT_ABILITY = 23
} AoaVerb;

typedef struct AoaCivCatalog {
    float build_attrs[AOA_MAX_BUILD_SLOTS][AOA_CATALOG_ATTR_DIM];
    float train_attrs[AOA_MAX_TRAIN_SLOTS][AOA_CATALOG_ATTR_DIM];
    float tech_attrs[AOA_MAX_TECH_SLOTS][AOA_CATALOG_ATTR_DIM];
    float civ_trait_vector[16];
    uint8_t build_count;
    uint8_t train_count;
    uint8_t tech_count;
    uint8_t reserved;
} AoaCivCatalog;

typedef struct AoaActorObs {
    uint32_t tick;
    uint8_t  player_slot;
    uint8_t  map_w_coarse;   /* W / 4, <= 64 (26/32/40/48/64) */
    uint8_t  map_h_coarse;   /* H / 4, <= 64 */
    uint8_t  reserved;
    uint8_t  spatial[AOA_ACTOR_SPATIAL_CH][AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM];
    uint16_t entities_fp16[AOA_MAX_ENTITIES][AOA_ENTITY_FEAT_DIM];
    uint32_t entity_ids[AOA_MAX_ENTITIES]; /* 0 for padding */
    float    global_state[AOA_GLOBAL_FEAT_DIM];
} AoaActorObs;

typedef struct AoaFinePatch {
    uint8_t coarse_x;
    uint8_t coarse_y;
    uint8_t reserved[2];
    uint8_t data[AOA_FINE_PATCH_CH][AOA_FINE_PATCH_DIM][AOA_FINE_PATCH_DIM];
} AoaFinePatch;

typedef struct AoaPrivilegedObs {
    uint32_t tick;
    uint8_t  spatial_unmasked[AOA_PRIV_SPATIAL_CH][AOA_SPATIAL_GRID_DIM][AOA_SPATIAL_GRID_DIM];
    float    players_global[AOA_MAX_PLAYERS][AOA_PRIV_GLOBAL_DIM];
    float    aux_targets[AOA_AUX_TARGET_DIM];
    uint8_t  player_alive[AOA_MAX_PLAYERS];
    uint8_t  player_team[AOA_MAX_PLAYERS];
} AoaPrivilegedObs;

/* Three-stage conditional masks (bitsets packed LSB-first, 1 = legal) */
typedef struct AoaMaskStage1 {
    uint32_t verb_mask;         /* bits 0..23 */
    uint32_t build_slot_mask;   /* bits 0..31 (incl. wood/stone wall & Wonder) */
    uint32_t train_slot_mask;   /* bits 0..31 */
    uint64_t tech_slot_mask;    /* bits 0..63 */
    uint8_t  market_op_mask;    /* bits 0..5: buy/sell food/wood/stone */
    uint8_t  reserved[7];
} AoaMaskStage1;

typedef struct AoaStage1Choice {
    uint8_t verb;               /* AoaVerb 0..23 */
    uint8_t catalog_slot;       /* build/train/tech/market_op index, or 0 */
    uint8_t reserved[2];
} AoaStage1Choice;

typedef struct AoaMaskStage2 {
    uint8_t  select_mode_mask;     /* bits 0..5 */
    uint8_t  entity_class_mask[3]; /* 24 bits */
    uint16_t control_group_mask;   /* 10 bits */
    uint16_t area_radius_mask;     /* 4 bits */
    uint8_t  entity_slot_mask[AOA_MAX_ENTITIES / 8];      /* 56 bytes */
    uint8_t  coarse_xy_mask[(AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM) / 8]; /* 512 bytes */
} AoaMaskStage2;

typedef struct AoaStage2Choice {
    uint8_t  select_mode;
    uint8_t  entity_class;
    uint8_t  area_radius_idx;
    uint8_t  control_group_idx;
    uint16_t src_entity_slot;
    uint16_t coarse_xy;         /* cy * 64 + cx */
} AoaStage2Choice;

typedef struct AoaMaskStage3 {
    uint16_t fine_4x4_mask;     /* 16 bits: fy * 4 + fx */
    uint8_t  wall_dir_mask;     /* 8 bits */
    uint8_t  formation_mask;    /* 4 bits: AoaFormation 0..3 */
    uint16_t wall_len_mask[AOA_WALL_DIRS]; /* per dir: bits 0..15 => len 1..16 */
    uint16_t control_group_dst_mask;       /* 10 bits */
    uint8_t  target_entity_slot_mask[AOA_MAX_ENTITIES / 8]; /* 56 bytes */
    uint8_t  target_coarse_xy_mask[(AOA_SPATIAL_GRID_DIM * AOA_SPATIAL_GRID_DIM) / 8]; /* 512 bytes */
} AoaMaskStage3;

typedef struct AoaAiAction {
    uint32_t exec_tick;         /* must be sample_tick + AOA_AI_CMD_DELAY_TICKS */
    uint8_t  player_slot;
    uint8_t  verb;
    uint8_t  catalog_slot;
    uint8_t  select_mode;
    uint8_t  entity_class;
    uint8_t  area_radius_idx;
    uint8_t  control_group_idx;
    uint8_t  fine_4x4_idx;
    uint8_t  wall_dir;
    uint8_t  wall_len;          /* 1..16 */
    uint8_t  formation_idx;     /* AoaFormation 0..3 */
    uint8_t  reserved;
    uint16_t src_entity_slot;
    uint16_t dst_entity_slot;
    uint16_t src_coarse_xy;
    uint16_t dst_coarse_xy;
} AoaAiAction;

/* Unified Human / Future Lockstep Command */
typedef struct AoaHumanCommand {
    uint32_t exec_tick;
    uint8_t  player_slot;
    uint8_t  verb;              /* AoaVerb 0..23 */
    uint8_t  catalog_slot;
    uint8_t  param_u8;          /* formation_idx / wall_dir / control_group_idx */
    uint8_t  wall_len;
    uint8_t  reserved[3];
    uint32_t target_entity_id;  /* 0 if spatial */
    uint16_t target_tile_x;     /* 0..255 */
    uint16_t target_tile_y;     /* 0..255 */
    uint32_t selected_count;
    const uint32_t* selected_entity_ids;
} AoaHumanCommand;

/* Lifecycle & Determinism */
AoaWorld* aoa_create(uint64_t seed, const char* ruleset_json, uint32_t player_count,
                     uint16_t map_w, uint16_t map_h);
void      aoa_destroy(AoaWorld* w);
AoaStatus aoa_step_tick(AoaWorld* w);
uint32_t  aoa_get_tick(const AoaWorld* w);
uint64_t  aoa_state_hash(const AoaWorld* w); /* XXH64 over deterministic state */

/* Catalog & Observations */
AoaStatus aoa_get_civ_catalog(const AoaWorld* w, uint8_t player_slot, AoaCivCatalog* out);
AoaStatus aoa_get_actor_obs(const AoaWorld* w, uint8_t player_slot, AoaActorObs* out);
AoaStatus aoa_extract_fine_patch(const AoaWorld* w, uint8_t player_slot,
                                 uint8_t coarse_x, uint8_t coarse_y,
                                 const AoaStage1Choice* s1, AoaFinePatch* out);
#ifndef AOA_NO_PRIVILEGED
AoaStatus aoa_get_privileged_obs(const AoaWorld* w, AoaPrivilegedObs* out);
#endif

/* Three-Stage Conditional Masks & Action Submission */
AoaStatus aoa_mask_stage1(const AoaWorld* w, uint8_t player_slot, AoaMaskStage1* out);
AoaStatus aoa_mask_stage2(const AoaWorld* w, uint8_t player_slot,
                          const AoaStage1Choice* s1, AoaMaskStage2* out);
AoaStatus aoa_mask_stage3(const AoaWorld* w, uint8_t player_slot,
                          const AoaStage1Choice* s1, const AoaStage2Choice* s2,
                          AoaMaskStage3* out);
AoaStatus aoa_submit_ai_action(AoaWorld* w, const AoaAiAction* act);
AoaStatus aoa_submit_human_command(AoaWorld* w, const AoaHumanCommand* cmd);

/* .aoarep Deterministic Replay Recording & Streaming Playback */
AoaStatus  aoa_replay_start_record(AoaWorld* w);
AoaStatus  aoa_replay_stop_and_save(AoaWorld* w, const char* path);
AoaReplay* aoa_replay_open(const char* path);
AoaStatus  aoa_replay_step_next(AoaReplay* r, AoaWorld* w, uint8_t* out_eof);
void       aoa_replay_close(AoaReplay* r);

/* Unified Lockstep check: player_slot AI decision permitted iff (tick % 8 == player_slot) */
int aoa_is_ai_decision_tick(uint32_t tick, uint8_t player_slot);

#ifdef __cplusplus
}
#endif
#endif /* AOA_CAPI_V1_H */
