#ifndef AOA_REPLAY_REPLAY_HPP
#define AOA_REPLAY_REPLAY_HPP

#include "capi/aoa_capi_v1.h"
#include "replay/replay_format.hpp"
#include "sim/world.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace aoa {
namespace replay {

class ReplayRecorder : public aoa::sim::ICommandObserver {
public:
    ReplayRecorder() = default;
    ~ReplayRecorder() override;

    ReplayRecorder(const ReplayRecorder&) = delete;
    ReplayRecorder& operator=(const ReplayRecorder&) = delete;

    // Precondition: world.tick() == 0 (returns false if world.tick() != 0).
    // Registers itself via world.set_command_observer(this) automatically.
    bool start(aoa::sim::World& world, std::string ruleset_json = {});

    void on_command_accepted(const aoa::sim::SimCommand& cmd) override;
    void on_tick_stepped(const aoa::sim::World& world);

    bool save(aoa::sim::World& world, const std::string& path, std::string& out_error);

    bool is_recording() const noexcept { return recording_; }
    size_t recorded_command_count() const noexcept { return commands_.size(); }
    size_t recorded_checkpoint_count() const noexcept { return checkpoints_.size(); }

private:
    bool recording_ = false;
    aoa::sim::World* observed_world_ = nullptr;
    ReplayHeader header_{};
    std::string ruleset_json_;
    std::vector<aoa::sim::SimCommand> commands_;
    std::vector<ReplayCheckpoint> checkpoints_;
};

class ReplayPlayer {
public:
    static std::unique_ptr<ReplayPlayer> open(const std::string& path, std::string& out_error);

    const ReplayHeader& header() const noexcept { return header_; }
    const std::string& ruleset_json() const noexcept { return ruleset_json_; }
    const std::vector<aoa::sim::SimCommand>& commands() const noexcept { return commands_; }
    const std::vector<ReplayCheckpoint>& checkpoints() const noexcept { return checkpoints_; }

    std::unique_ptr<aoa::sim::World> create_world() const;

    // Applies all recorded SimCommands for world.tick(), calls world.step_tick(),
    // verifies post-step checkpoint hash (if present for new tick), and verifies
    // final_state_hash when world.tick() == header().total_ticks (setting out_eof = true).
    AoaStatus step_next(aoa::sim::World& world, bool& out_eof, std::string& out_error);

private:
    ReplayPlayer() = default;

    ReplayHeader header_{};
    std::string ruleset_json_;
    std::vector<aoa::sim::SimCommand> commands_;
    std::vector<ReplayCheckpoint> checkpoints_;
    size_t cmd_cursor_ = 0u;
    size_t cp_cursor_ = 0u;
};

} // namespace replay
} // namespace aoa

#endif // AOA_REPLAY_REPLAY_HPP
