#ifndef AOA_SIM_COMMAND_QUEUE_HPP
#define AOA_SIM_COMMAND_QUEUE_HPP

#include "capi/aoa_capi_v1.h"

#include <cstdint>
#include <vector>

namespace aoa {
namespace sim {

class World;

struct SimCommand {
    uint32_t exec_tick = 0u;
    uint32_t seq_id = 0u;
    uint8_t player_slot = 0u;
    bool is_ai = false;
    AoaVerb verb = AOA_VERB_NO_OP;
    uint8_t catalog_slot = 0u;
    uint8_t param_u8 = 0u;
    uint8_t wall_len = 0u;
    uint32_t target_entity_id = 0u;
    uint16_t target_tile_x = 0u;
    uint16_t target_tile_y = 0u;
    AoaSelectMode select_mode = AOA_SEL_NONE;
    uint8_t entity_class = 0u;
    uint8_t area_radius_idx = 0u;
    uint8_t control_group_idx = 0u;
    uint16_t src_coarse_xy = 0u;
    std::vector<uint32_t> selected_entity_ids;
};

class ICommandObserver {
public:
    virtual ~ICommandObserver() = default;
    virtual void on_command_accepted(const SimCommand& cmd) = 0;
};

inline void decode_coarse_fine(uint16_t coarse_xy,
                               uint8_t fine_4x4_idx,
                               uint16_t& out_x,
                               uint16_t& out_y) noexcept {
    const uint16_t cx = static_cast<uint16_t>(coarse_xy % AOA_SPATIAL_GRID_DIM);
    const uint16_t cy = static_cast<uint16_t>(coarse_xy / AOA_SPATIAL_GRID_DIM);
    const uint16_t fx = static_cast<uint16_t>(fine_4x4_idx % AOA_SUBTILE_DIM);
    const uint16_t fy = static_cast<uint16_t>(fine_4x4_idx / AOA_SUBTILE_DIM);
    out_x = static_cast<uint16_t>(cx * AOA_SUBTILE_DIM + fx);
    out_y = static_cast<uint16_t>(cy * AOA_SUBTILE_DIM + fy);
}

class CommandQueue {
public:
    void reset();
    void set_observer(ICommandObserver* observer) noexcept;

    AoaStatus submit_human_command(uint32_t current_tick,
                                   uint32_t player_count,
                                   const AoaHumanCommand& cmd);

    AoaStatus submit_ai_action(const World& world,
                               const AoaAiAction& act,
                               bool strict_stagger = false);

    AoaStatus submit_normalized(const SimCommand& cmd,
                                uint32_t current_tick,
                                uint32_t player_count);

    void pop_due_commands(uint32_t exec_tick, std::vector<SimCommand>& out_cmds);

    const std::vector<SimCommand>& pending() const noexcept { return pending_; }
    uint32_t next_seq_id() const noexcept { return next_seq_id_; }

private:
    std::vector<SimCommand> pending_;
    uint32_t next_seq_id_ = 1u;
    ICommandObserver* observer_ = nullptr;
};

} // namespace sim
} // namespace aoa

#endif // AOA_SIM_COMMAND_QUEUE_HPP
