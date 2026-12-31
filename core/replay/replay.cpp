#include "replay/replay.hpp"

#include "sim/map_gen.hpp"

#include <algorithm>
#include <fstream>
#include <limits>
#include <sstream>

namespace aoa {
namespace replay {

namespace {

void format_hex_u64(uint64_t val, char out[17]) noexcept {
    static constexpr char kHex[] = "0123456789abcdef";
    for (int i = 0; i < 16; ++i) {
        const unsigned shift = static_cast<unsigned>((15 - i) * 4);
        out[i] = kHex[(val >> shift) & 0xFULL];
    }
    out[16] = '\0';
}

std::string hex_str(uint64_t val) {
    char buf[17];
    format_hex_u64(val, buf);
    return std::string(buf);
}

} // namespace

ReplayRecorder::~ReplayRecorder() {
    if (recording_ && observed_world_ != nullptr) {
        observed_world_->set_command_observer(nullptr);
        observed_world_ = nullptr;
        recording_ = false;
    }
}

bool ReplayRecorder::start(aoa::sim::World& world, std::string ruleset_json) {
    if (world.tick() != 0u) {
        return false;
    }
    if (recording_ && observed_world_ != nullptr && observed_world_ != &world) {
        observed_world_->set_command_observer(nullptr);
    }

    header_ = ReplayHeader{};
    for (size_t i = 0u; i < 8u; ++i) {
        header_.magic[i] = static_cast<uint8_t>(kReplayMagic[i]);
    }
    header_.version_major = kReplayVersionMajor;
    header_.version_minor = kReplayVersionMinor;
    header_.flags = kReplayFlagHasCheckpoints;
    header_.seed = world.seed();
    header_.player_count = world.player_count();
    header_.map_w = world.map_w();
    header_.map_h = world.map_h();
    header_.tick_hz = AOA_TICK_HZ;
    header_.reserved = 0u;
    header_.total_ticks = 0u;
    header_.command_count = 0u;
    header_.checkpoint_count = 0u;
    header_.ruleset_hash = world.ruleset_hash();
    header_.final_state_hash = 0ULL;
    header_.header_xxh64 = 0ULL;

    ruleset_json_ = std::move(ruleset_json);
    commands_.clear();
    checkpoints_.clear();

    observed_world_ = &world;
    recording_ = true;
    world.set_command_observer(this);
    return true;
}

void ReplayRecorder::on_command_accepted(const aoa::sim::SimCommand& cmd) {
    if (!recording_) {
        return;
    }
    commands_.push_back(cmd);
}

void ReplayRecorder::on_tick_stepped(const aoa::sim::World& world) {
    if (!recording_) {
        return;
    }
    const uint32_t t = world.tick();
    if (t > 0u && (t % kReplayCheckpointInterval) == 0u) {
        if (checkpoints_.empty() || checkpoints_.back().tick != t) {
            checkpoints_.push_back(ReplayCheckpoint{t, world.state_hash()});
        }
    }
}

bool ReplayRecorder::save(aoa::sim::World& world, const std::string& path, std::string& out_error) {
    out_error.clear();
    if (!recording_) {
        out_error = "ReplayRecorder is not active";
        return false;
    }

    if (observed_world_ == &world) {
        world.set_command_observer(nullptr);
    } else if (observed_world_ != nullptr) {
        observed_world_->set_command_observer(nullptr);
    }
    observed_world_ = nullptr;
    recording_ = false;

    const uint32_t final_tick = world.tick();
    const uint64_t final_hash = world.state_hash();
    if (final_tick > 0u && (checkpoints_.empty() || checkpoints_.back().tick != final_tick)) {
        checkpoints_.push_back(ReplayCheckpoint{final_tick, final_hash});
    }

    std::sort(commands_.begin(), commands_.end(),
              [](const aoa::sim::SimCommand& a, const aoa::sim::SimCommand& b) {
                  if (a.exec_tick != b.exec_tick) {
                      return a.exec_tick < b.exec_tick;
                  }
                  if (a.player_slot != b.player_slot) {
                      return a.player_slot < b.player_slot;
                  }
                  return a.seq_id < b.seq_id;
              });

    if (ruleset_json_.size() > static_cast<size_t>(std::numeric_limits<uint32_t>::max()) ||
        commands_.size() > static_cast<size_t>(std::numeric_limits<uint32_t>::max()) ||
        checkpoints_.size() > static_cast<size_t>(std::numeric_limits<uint32_t>::max())) {
        out_error = "Replay payload exceeds uint32 bounds";
        return false;
    }

    header_.total_ticks = final_tick;
    header_.command_count = static_cast<uint32_t>(commands_.size());
    header_.checkpoint_count = static_cast<uint32_t>(checkpoints_.size());
    header_.final_state_hash = final_hash;

    std::vector<uint8_t> buf;
    buf.reserve(kReplayHeaderBytes + 4u + ruleset_json_.size() +
                commands_.size() * 32u + checkpoints_.size() * 12u);

    uint8_t hdr_bytes[kReplayHeaderBytes]{};
    encode_header(header_, hdr_bytes);
    buf.insert(buf.end(), hdr_bytes, hdr_bytes + kReplayHeaderBytes);

    detail::write_u32_le(buf, static_cast<uint32_t>(ruleset_json_.size()));
    if (!ruleset_json_.empty()) {
        buf.insert(buf.end(),
                   reinterpret_cast<const uint8_t*>(ruleset_json_.data()),
                   reinterpret_cast<const uint8_t*>(ruleset_json_.data()) + ruleset_json_.size());
    }

    for (const aoa::sim::SimCommand& cmd : commands_) {
        encode_command(buf, cmd);
    }

    for (const ReplayCheckpoint& cp : checkpoints_) {
        detail::write_u32_le(buf, cp.tick);
        detail::write_u64_le(buf, cp.state_hash);
    }

    std::ofstream ofs(path, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        out_error = "Failed to open replay file for writing: " + path;
        return false;
    }
    if (!buf.empty()) {
        ofs.write(reinterpret_cast<const char*>(buf.data()),
                  static_cast<std::streamsize>(buf.size()));
    }
    ofs.flush();
    if (!ofs.good()) {
        out_error = "Failed to write replay file: " + path;
        return false;
    }
    return true;
}

std::unique_ptr<ReplayPlayer> ReplayPlayer::open(const std::string& path, std::string& out_error) {
    out_error.clear();

    std::ifstream ifs(path, std::ios::in | std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) {
        out_error = "Failed to open replay file: " + path;
        return nullptr;
    }

    const std::streamoff end_pos = ifs.tellg();
    if (end_pos < static_cast<std::streamoff>(kReplayHeaderBytes)) {
        out_error = "Replay file is truncated or too small for header";
        return nullptr;
    }
    const size_t file_size = static_cast<size_t>(end_pos);
    ifs.seekg(0, std::ios::beg);
    if (!ifs.good()) {
        out_error = "Failed to seek replay file";
        return nullptr;
    }

    std::vector<uint8_t> buf(file_size);
    if (!ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(file_size))) {
        out_error = "Failed to read replay file";
        return nullptr;
    }

    ReplayHeader hdr{};
    if (!decode_header(buf.data(), buf.size(), hdr)) {
        out_error = "Invalid replay header magic or header_xxh64 mismatch";
        return nullptr;
    }

    if (hdr.version_major != kReplayVersionMajor || hdr.version_minor != kReplayVersionMinor) {
        out_error = "Unsupported replay version";
        return nullptr;
    }
    if (hdr.tick_hz != AOA_TICK_HZ) {
        out_error = "Unsupported replay tick_hz";
        return nullptr;
    }
    if (hdr.player_count < 1u || hdr.player_count > AOA_MAX_PLAYERS) {
        out_error = "Invalid replay player_count";
        return nullptr;
    }
    if (!aoa::sim::is_valid_map_dimensions(hdr.map_w, hdr.map_h)) {
        out_error = "Invalid replay map dimensions";
        return nullptr;
    }

    size_t offset = kReplayHeaderBytes;
    uint32_t ruleset_len = 0u;
    if (!detail::read_u32_le(buf.data(), buf.size(), offset, ruleset_len)) {
        out_error = "Truncated ruleset length in replay file";
        return nullptr;
    }
    if (static_cast<size_t>(ruleset_len) > buf.size() - offset) {
        out_error = "Truncated ruleset JSON payload in replay file";
        return nullptr;
    }

    std::string ruleset_str;
    if (ruleset_len > 0u) {
        ruleset_str.assign(reinterpret_cast<const char*>(buf.data() + offset), ruleset_len);
        offset += ruleset_len;
    }

    // Sanity check minimum record sizes before allocating
    static constexpr size_t kMinCommandRecordBytes = 28u;
    if (static_cast<size_t>(hdr.command_count) > (buf.size() - offset) / kMinCommandRecordBytes) {
        out_error = "Truncated command records in replay file";
        return nullptr;
    }

    std::vector<aoa::sim::SimCommand> cmds;
    cmds.reserve(hdr.command_count);
    uint32_t prev_exec_tick = 0u;
    for (uint32_t i = 0u; i < hdr.command_count; ++i) {
        aoa::sim::SimCommand sc{};
        if (!decode_command(buf.data(), buf.size(), offset, sc)) {
            out_error = "Corrupt or truncated command record in replay file";
            return nullptr;
        }
        if (sc.player_slot >= hdr.player_count) {
            out_error = "Command player_slot out of range in replay file";
            return nullptr;
        }
        if (i > 0u && sc.exec_tick < prev_exec_tick) {
            out_error = "Non-monotonic command exec_tick in replay file";
            return nullptr;
        }
        prev_exec_tick = sc.exec_tick;
        cmds.push_back(std::move(sc));
    }

    static constexpr size_t kCheckpointBytes = 12u;
    if (static_cast<size_t>(hdr.checkpoint_count) > (buf.size() - offset) / kCheckpointBytes) {
        out_error = "Truncated checkpoint records in replay file";
        return nullptr;
    }

    std::vector<ReplayCheckpoint> cps;
    cps.reserve(hdr.checkpoint_count);
    for (uint32_t i = 0u; i < hdr.checkpoint_count; ++i) {
        ReplayCheckpoint cp{};
        if (!detail::read_u32_le(buf.data(), buf.size(), offset, cp.tick) ||
            !detail::read_u64_le(buf.data(), buf.size(), offset, cp.state_hash)) {
            out_error = "Truncated checkpoint record in replay file";
            return nullptr;
        }
        cps.push_back(cp);
    }

    if (offset != buf.size()) {
        out_error = "Unexpected trailing bytes in replay file";
        return nullptr;
    }

    std::unique_ptr<ReplayPlayer> player(new ReplayPlayer());
    player->header_ = hdr;
    player->ruleset_json_ = std::move(ruleset_str);
    player->commands_ = std::move(cmds);
    player->checkpoints_ = std::move(cps);
    player->cmd_cursor_ = 0u;
    player->cp_cursor_ = 0u;
    return player;
}

std::unique_ptr<aoa::sim::World> ReplayPlayer::create_world() const {
    const char* rjson = ruleset_json_.empty() ? nullptr : ruleset_json_.c_str();
    auto w = aoa::sim::World::create(header_.seed, rjson, header_.player_count,
                                     header_.map_w, header_.map_h);
    if (!w) {
        return nullptr;
    }
    if (w->ruleset_hash() != header_.ruleset_hash) {
        return nullptr;
    }
    return w;
}

AoaStatus ReplayPlayer::step_next(aoa::sim::World& world, bool& out_eof, std::string& out_error) {
    out_eof = false;
    out_error.clear();

    const uint32_t cur_tick = world.tick();
    if (cur_tick > header_.total_ticks) {
        out_error = "World tick exceeds replay total_ticks";
        return AOA_ERR_INVALID_TICK;
    }
    if (cur_tick == header_.total_ticks) {
        const uint64_t actual = world.state_hash();
        if (actual != header_.final_state_hash) {
            std::ostringstream ss;
            ss << "Final state hash mismatch at tick " << cur_tick
               << ": expected " << hex_str(header_.final_state_hash)
               << ", got " << hex_str(actual);
            out_error = ss.str();
            return AOA_ERR_IO;
        }
        out_eof = true;
        return AOA_OK;
    }

    while (cmd_cursor_ < commands_.size() && commands_[cmd_cursor_].exec_tick < cur_tick) {
        ++cmd_cursor_;
    }
    while (cmd_cursor_ < commands_.size() && commands_[cmd_cursor_].exec_tick == cur_tick) {
        const AoaStatus st = world.submit_sim_command(commands_[cmd_cursor_]);
        if (st != AOA_OK) {
            out_error = "Failed to submit recorded SimCommand";
            return st;
        }
        ++cmd_cursor_;
    }

    const AoaStatus step_st = world.step_tick();
    if (step_st != AOA_OK) {
        out_error = "World::step_tick() failed during replay";
        return step_st;
    }

    const uint32_t new_tick = world.tick();
    while (cp_cursor_ < checkpoints_.size() && checkpoints_[cp_cursor_].tick < new_tick) {
        ++cp_cursor_;
    }
    if (cp_cursor_ < checkpoints_.size() && checkpoints_[cp_cursor_].tick == new_tick) {
        const uint64_t actual = world.state_hash();
        if (actual != checkpoints_[cp_cursor_].state_hash) {
            std::ostringstream ss;
            ss << "Checkpoint hash mismatch at tick " << new_tick
               << ": expected " << hex_str(checkpoints_[cp_cursor_].state_hash)
               << ", got " << hex_str(actual);
            out_error = ss.str();
            return AOA_ERR_IO;
        }
        ++cp_cursor_;
    }

    if (new_tick >= header_.total_ticks) {
        const uint64_t actual = world.state_hash();
        if (actual != header_.final_state_hash) {
            std::ostringstream ss;
            ss << "Final state hash mismatch at tick " << new_tick
               << ": expected " << hex_str(header_.final_state_hash)
               << ", got " << hex_str(actual);
            out_error = ss.str();
            return AOA_ERR_IO;
        }
        out_eof = true;
    }

    return AOA_OK;
}

} // namespace replay
} // namespace aoa
