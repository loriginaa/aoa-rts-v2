#include "capi/aoa_capi_v1.h"
#include "replay/replay.hpp"
#include "replay/replay_format.hpp"
#include "sim/sim_types.hpp"
#include "sim/world.hpp"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {

using aoa::replay::ReplayHeader;
using aoa::replay::ReplayPlayer;
using aoa::replay::ReplayRecorder;
using aoa::sim::Entity;
using aoa::sim::EntityKind;
using aoa::sim::World;

int g_failures = 0;

void check_impl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, line, expr);
        ++g_failures;
    }
}

#define EXPECT(cond) check_impl(static_cast<bool>(cond), #cond, __LINE__)

std::string get_tmp_path(const char* filename) {
#ifdef AOA_TEST_TMP_DIR
    return std::string(AOA_TEST_TMP_DIR) + "/" + filename;
#else
    return std::string(filename);
#endif
}

bool read_bytes(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) return false;
    const std::streamsize sz = in.tellg();
    if (sz < 0) return false;
    in.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(sz));
    if (sz > 0 && !in.read(reinterpret_cast<char*>(out.data()), sz)) return false;
    return true;
}

bool write_bytes(const std::string& path, const std::vector<uint8_t>& data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;
    if (!data.empty()) {
        out.write(reinterpret_cast<const char*>(data.data()),
                  static_cast<std::streamsize>(data.size()));
    }
    return out.good();
}

const Entity* find_first_building(const World& w, uint8_t player, uint8_t build_slot) {
    for (const Entity& e : w.entities()) {
        if (e.alive && e.owner_slot == player && e.kind == EntityKind::Building &&
            e.def_idx == build_slot) {
            return &e;
        }
    }
    return nullptr;
}

std::vector<uint32_t> collect_units(const World& w, uint8_t player, uint8_t unit_slot) {
    std::vector<uint32_t> ids;
    for (const Entity& e : w.entities()) {
        if (e.alive && e.owner_slot == player && e.kind == EntityKind::Unit &&
            e.def_idx == unit_slot) {
            ids.push_back(e.id);
        }
    }
    return ids;
}

void test_replay_start_precondition() {
    auto w = World::create(1001ULL, nullptr, 2u, 104u, 104u);
    EXPECT(w != nullptr);
    EXPECT(w->step_tick() == AOA_OK);
    EXPECT(w->tick() == 1u);

    ReplayRecorder rec;
    EXPECT(!rec.start(*w));
    EXPECT(!rec.is_recording());
}

void test_replay_record_and_playback_equivalence() {
    const std::string cfg_json =
        R"({"map":"dry_arabia","ruleset":{"start_food":600,"start_wood":600,"start_gold":200,"start_stone":100}})";
    auto w_rec = World::create(2026ULL, cfg_json.c_str(), 2u, 104u, 104u);
    EXPECT(w_rec != nullptr);

    ReplayRecorder rec;
    EXPECT(rec.start(*w_rec, cfg_json));
    EXPECT(rec.is_recording());

    std::vector<uint64_t> tick_hashes;
    tick_hashes.reserve(401u);
    tick_hashes.push_back(w_rec->state_hash());

    const Entity* tc0 = find_first_building(*w_rec, 0u, 0u);
    const Entity* tc1 = find_first_building(*w_rec, 1u, 0u);
    std::vector<uint32_t> vils0 = collect_units(*w_rec, 0u, 0u);
    std::vector<uint32_t> sc0 = collect_units(*w_rec, 0u, 1u);
    EXPECT(tc0 && tc1 && vils0.size() == 6u && sc0.size() == 1u);

    constexpr uint32_t kTotalTicks = 400u;
    for (uint32_t t = 0u; t < kTotalTicks; ++t) {
        if (t == 0u) {
            // Human commands: assign control group, set formation, train villager, move scout.
            AoaHumanCommand cg{};
            cg.exec_tick = 0u;
            cg.player_slot = 0u;
            cg.verb = AOA_VERB_ASSIGN_CONTROL_GROUP;
            cg.param_u8 = 1u;
            cg.selected_count = static_cast<uint32_t>(vils0.size());
            cg.selected_entity_ids = vils0.data();
            EXPECT(w_rec->submit_human_command(cg) == AOA_OK);

            AoaHumanCommand tr{};
            tr.exec_tick = 2u;
            tr.player_slot = 0u;
            tr.verb = AOA_VERB_TRAIN_UNIT_X1;
            tr.catalog_slot = 0u;
            const uint32_t tc_id = tc0->id;
            tr.selected_count = 1u;
            tr.selected_entity_ids = &tc_id;
            EXPECT(w_rec->submit_human_command(tr) == AOA_OK);

            AoaHumanCommand mv{};
            mv.exec_tick = 4u;
            mv.player_slot = 0u;
            mv.verb = AOA_VERB_ATTACK_MOVE;
            mv.target_tile_x = 52u;
            mv.target_tile_y = 52u;
            const uint32_t sc_id = sc0[0];
            mv.selected_count = 1u;
            mv.selected_entity_ids = &sc_id;
            EXPECT(w_rec->submit_human_command(mv) == AOA_OK);
        }

        // AI staggered actions for player 0 (tick % 8 == 0) and player 1 (tick % 8 == 1).
        if (t == 8u) {
            // Player 0 builds a House near TC via AoaAiAction.
            const uint16_t hx = static_cast<uint16_t>((tc0->tile_x + 6u) / 4u);
            const uint16_t hy = static_cast<uint16_t>(tc0->tile_y / 4u);
            AoaAiAction act{};
            act.exec_tick = t + AOA_AI_CMD_DELAY_TICKS;
            act.player_slot = 0u;
            act.verb = AOA_VERB_BUILD_STRUCTURE;
            act.catalog_slot = 1u; // house
            act.select_mode = AOA_SEL_IDLE_VILLAGER;
            act.src_coarse_xy = static_cast<uint16_t>(hy * 64u + hx);
            act.fine_4x4_idx = 0u;
            EXPECT(w_rec->submit_ai_action(act, true) == AOA_OK);
        }
        if (t == 9u) {
            // Player 1 trains a Villager at TC via submission-time slot resolution.
            uint32_t slots[AOA_MAX_ENTITIES]{};
            w_rec->compute_actor_entity_slots(1u, slots);
            uint16_t tc1_slot = AOA_MAX_ENTITIES;
            for (uint16_t s = 0u; s < AOA_MAX_ENTITIES; ++s) {
                if (slots[s] == tc1->id) { tc1_slot = s; break; }
            }
            EXPECT(tc1_slot < AOA_MAX_ENTITIES);

            AoaAiAction act{};
            act.exec_tick = t + AOA_AI_CMD_DELAY_TICKS;
            act.player_slot = 1u;
            act.verb = AOA_VERB_TRAIN_UNIT_X1;
            act.catalog_slot = 0u;
            act.select_mode = AOA_SEL_SINGLE_ENTITY;
            act.src_entity_slot = tc1_slot;
            EXPECT(w_rec->submit_ai_action(act, true) == AOA_OK);
        }
        if (t == 40u) {
            // Player 0 moves control group 1 via AOA_SEL_CONTROL_GROUP.
            AoaAiAction act{};
            act.exec_tick = t + AOA_AI_CMD_DELAY_TICKS;
            act.player_slot = 0u;
            act.verb = AOA_VERB_MOVE;
            act.select_mode = AOA_SEL_CONTROL_GROUP;
            act.control_group_idx = 1u;
            act.dst_coarse_xy = static_cast<uint16_t>(13u * 64u + 13u);
            act.fine_4x4_idx = 5u;
            EXPECT(w_rec->submit_ai_action(act, true) == AOA_OK);
        }
        if (t == 81u) {
            // Player 1 moves villagers in area via AOA_SEL_TYPE_IN_AREA.
            const uint16_t cx = static_cast<uint16_t>(tc1->tile_x / 4u);
            const uint16_t cy = static_cast<uint16_t>(tc1->tile_y / 4u);
            AoaAiAction act{};
            act.exec_tick = t + AOA_AI_CMD_DELAY_TICKS;
            act.player_slot = 1u;
            act.verb = AOA_VERB_MOVE;
            act.select_mode = AOA_SEL_TYPE_IN_AREA;
            act.entity_class = 0u;
            act.area_radius_idx = 2u;
            act.src_coarse_xy = static_cast<uint16_t>(cy * 64u + cx);
            act.dst_coarse_xy = static_cast<uint16_t>(12u * 64u + 12u);
            act.fine_4x4_idx = 0u;
            EXPECT(w_rec->submit_ai_action(act, true) == AOA_OK);
        }

        EXPECT(w_rec->step_tick() == AOA_OK);
        rec.on_tick_stepped(*w_rec);
        tick_hashes.push_back(w_rec->state_hash());
    }

    EXPECT(rec.recorded_command_count() == 7u);
    EXPECT(rec.recorded_checkpoint_count() == 2u); // ticks 160, 320; save() appends final tick 400

    const std::string rep_path = get_tmp_path("test_replay_equiv.aoarep");
    std::string err;
    EXPECT(rec.save(*w_rec, rep_path, err));
    EXPECT(rec.recorded_checkpoint_count() == 3u);

    // Open & replay tick-by-tick.
    std::unique_ptr<ReplayPlayer> player = ReplayPlayer::open(rep_path, err);
    EXPECT(player != nullptr);
    const ReplayHeader& hdr = player->header();
    EXPECT(hdr.version_major == aoa::replay::kReplayVersionMajor);
    EXPECT(hdr.version_minor == aoa::replay::kReplayVersionMinor);
    EXPECT(hdr.total_ticks == kTotalTicks);
    EXPECT(hdr.command_count == 7u);
    EXPECT(hdr.final_state_hash == tick_hashes.back());
    EXPECT(player->ruleset_json() == cfg_json);

    std::unique_ptr<World> w_play = player->create_world();
    EXPECT(w_play != nullptr);
    EXPECT(w_play->state_hash() == tick_hashes[0]);

    for (uint32_t t = 0u; t < kTotalTicks; ++t) {
        bool eof = false;
        const AoaStatus st = player->step_next(*w_play, eof, err);
        EXPECT(st == AOA_OK);
        EXPECT(w_play->tick() == t + 1u);
        EXPECT(w_play->state_hash() == tick_hashes[t + 1u]);
        if (t + 1u < kTotalTicks) {
            EXPECT(!eof);
        } else {
            EXPECT(eof);
        }
    }

    std::remove(rep_path.c_str());
}

void test_replay_error_and_corruption_handling() {
    std::string err;
    EXPECT(ReplayPlayer::open(get_tmp_path("definitely_missing_12345.aoarep"), err) == nullptr);
    EXPECT(!err.empty());

    // Record a short valid replay to use as a corruption template.
    const std::string base_path = get_tmp_path("test_replay_base.aoarep");
    const std::string bad_path = get_tmp_path("test_replay_corrupt.aoarep");
    {
        auto w = World::create(303ULL, nullptr, 2u, 104u, 104u);
        ReplayRecorder rec;
        EXPECT(rec.start(*w));
        for (uint32_t t = 0u; t < 20u; ++t) {
            EXPECT(w->step_tick() == AOA_OK);
            rec.on_tick_stepped(*w);
        }
        EXPECT(rec.save(*w, base_path, err));
    }

    std::vector<uint8_t> valid_bytes;
    EXPECT(read_bytes(base_path, valid_bytes));
    EXPECT(valid_bytes.size() > aoa::replay::kReplayHeaderBytes);

    // 1. Truncated header (< 72 bytes).
    {
        std::vector<uint8_t> trunc_hdr(valid_bytes.begin(), valid_bytes.begin() + 40);
        EXPECT(write_bytes(bad_path, trunc_hdr));
        err.clear();
        EXPECT(ReplayPlayer::open(bad_path, err) == nullptr);
        EXPECT(!err.empty());
    }

    // 2. Bad magic.
    {
        std::vector<uint8_t> bad_magic = valid_bytes;
        bad_magic[0] = 'X';
        EXPECT(write_bytes(bad_path, bad_magic));
        err.clear();
        EXPECT(ReplayPlayer::open(bad_path, err) == nullptr);
        EXPECT(!err.empty());
    }

    // 3. Header checksum mismatch (mutate seed byte without updating header_xxh64).
    {
        std::vector<uint8_t> bad_crc = valid_bytes;
        bad_crc[16] ^= 0x55u;
        EXPECT(write_bytes(bad_path, bad_crc));
        err.clear();
        EXPECT(ReplayPlayer::open(bad_path, err) == nullptr);
        EXPECT(!err.empty());
    }

    // 4. Truncated body (valid header, truncated checkpoint/payload).
    {
        std::vector<uint8_t> trunc_body(valid_bytes.begin(), valid_bytes.end() - 4);
        EXPECT(write_bytes(bad_path, trunc_body));
        err.clear();
        EXPECT(ReplayPlayer::open(bad_path, err) == nullptr);
        EXPECT(!err.empty());
    }

    // 5. Tampered final_state_hash (with recomputed header_xxh64) -> step_next catches hash mismatch at EOF!
    {
        std::vector<uint8_t> bad_final = valid_bytes;
        ReplayHeader hdr{};
        EXPECT(aoa::replay::decode_header(bad_final.data(), bad_final.size(), hdr));
        hdr.final_state_hash ^= 0x123456789ABCDEF0ULL;
        aoa::replay::encode_header(hdr, bad_final.data());
        EXPECT(write_bytes(bad_path, bad_final));

        err.clear();
        auto player = ReplayPlayer::open(bad_path, err);
        EXPECT(player != nullptr);
        auto w_play = player->create_world();
        EXPECT(w_play != nullptr);
        AoaStatus last_st = AOA_OK;
        for (uint32_t t = 0u; t < hdr.total_ticks; ++t) {
            bool eof = false;
            last_st = player->step_next(*w_play, eof, err);
            if (last_st != AOA_OK) break;
        }
        EXPECT(last_st != AOA_OK);
        EXPECT(!err.empty());
    }

    std::remove(base_path.c_str());
    std::remove(bad_path.c_str());
}

void test_replay_custom_ruleset_mismatch_and_parity() {
    const std::string custom_json =
        R"({"map":"dry_arabia","ruleset":{"start_food":750,"start_wood":450,"start_gold":350,"start_stone":150}})";
    const std::string wrong_json =
        R"({"map":"dry_arabia","ruleset":{"start_food":999,"start_wood":450,"start_gold":350,"start_stone":150}})";

    const std::string om_path = get_tmp_path("test_replay_ruleset_omitted.aoarep");
    const std::string diff_path = get_tmp_path("test_replay_ruleset_diff.aoarep");
    const std::string match_path = get_tmp_path("test_replay_ruleset_match.aoarep");

    // 1. Mismatch detection when ReplayRecorder::start omits ruleset_json on a custom World.
    {
        auto w = World::create(404ULL, custom_json.c_str(), 2u, 104u, 104u);
        EXPECT(w != nullptr);
        ReplayRecorder rec;
        EXPECT(rec.start(*w)); // omitted ruleset_json -> empty payload, mismatched against custom ruleset_hash
        for (uint32_t t = 0u; t < 16u; ++t) {
            EXPECT(w->step_tick() == AOA_OK);
            rec.on_tick_stepped(*w);
        }
        std::string err;
        EXPECT(rec.save(*w, om_path, err));
        auto player = ReplayPlayer::open(om_path, err);
        EXPECT(player != nullptr);
        EXPECT(player->header().ruleset_hash == w->ruleset_hash());
        EXPECT(player->ruleset_json().empty());
        EXPECT(player->create_world() == nullptr); // Must detect ruleset_hash mismatch!
    }

    // 2. Mismatch detection when ReplayRecorder::start receives a different custom ruleset_json.
    {
        auto w = World::create(405ULL, custom_json.c_str(), 2u, 104u, 104u);
        EXPECT(w != nullptr);
        ReplayRecorder rec;
        EXPECT(rec.start(*w, wrong_json));
        for (uint32_t t = 0u; t < 16u; ++t) {
            EXPECT(w->step_tick() == AOA_OK);
            rec.on_tick_stepped(*w);
        }
        std::string err;
        EXPECT(rec.save(*w, diff_path, err));
        auto player = ReplayPlayer::open(diff_path, err);
        EXPECT(player != nullptr);
        EXPECT(player->ruleset_json() == wrong_json);
        EXPECT(player->create_world() == nullptr); // Must detect ruleset_hash mismatch!
    }

    // 3. Matching custom ruleset_json passed to ReplayRecorder::start achieves full replay parity.
    {
        auto w = World::create(406ULL, custom_json.c_str(), 2u, 104u, 104u);
        EXPECT(w != nullptr);
        ReplayRecorder rec;
        EXPECT(rec.start(*w, custom_json));

        std::vector<uint64_t> hashes;
        hashes.reserve(65u);
        hashes.push_back(w->state_hash());

        std::vector<uint32_t> sc0 = collect_units(*w, 0u, 1u);
        EXPECT(sc0.size() == 1u);
        AoaHumanCommand mv{};
        mv.exec_tick = 2u;
        mv.player_slot = 0u;
        mv.verb = AOA_VERB_MOVE;
        mv.target_tile_x = 52u;
        mv.target_tile_y = 52u;
        mv.selected_count = 1u;
        mv.selected_entity_ids = sc0.data();
        EXPECT(w->submit_human_command(mv) == AOA_OK);

        constexpr uint32_t kTicks = 64u;
        for (uint32_t t = 0u; t < kTicks; ++t) {
            EXPECT(w->step_tick() == AOA_OK);
            rec.on_tick_stepped(*w);
            hashes.push_back(w->state_hash());
        }

        std::string err;
        EXPECT(rec.save(*w, match_path, err));
        auto player = ReplayPlayer::open(match_path, err);
        EXPECT(player != nullptr);
        EXPECT(player->ruleset_json() == custom_json);
        EXPECT(player->header().ruleset_hash == w->ruleset_hash());

        auto w_play = player->create_world();
        EXPECT(w_play != nullptr);
        EXPECT(w_play->ruleset_hash() == w->ruleset_hash());
        EXPECT(w_play->state_hash() == hashes[0]);
        for (uint32_t t = 0u; t < kTicks; ++t) {
            bool eof = false;
            EXPECT(player->step_next(*w_play, eof, err) == AOA_OK);
            EXPECT(w_play->state_hash() == hashes[t + 1u]);
            EXPECT(eof == (t + 1u == kTicks));
        }
    }

    std::remove(om_path.c_str());
    std::remove(diff_path.c_str());
    std::remove(match_path.c_str());
}

} // namespace

int main() {
    test_replay_start_precondition();
    test_replay_record_and_playback_equivalence();
    test_replay_error_and_corruption_handling();
    test_replay_custom_ruleset_mismatch_and_parity();
    return (g_failures == 0) ? 0 : 1;
}
