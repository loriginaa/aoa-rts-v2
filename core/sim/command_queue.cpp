#include "sim/command_queue.hpp"
#include "sim/world.hpp"

#include <algorithm>

namespace aoa {
namespace sim {

void CommandQueue::reset() {
    pending_.clear();
    next_seq_id_ = 1u;
}

void CommandQueue::set_observer(ICommandObserver* observer) noexcept {
    observer_ = observer;
}

AoaStatus CommandQueue::submit_human_command(uint32_t current_tick,
                                             uint32_t player_count,
                                             const AoaHumanCommand& cmd) {
    if (static_cast<uint32_t>(cmd.player_slot) >= player_count ||
        cmd.verb >= AOA_NUM_VERBS) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    if (cmd.selected_count > 0u && cmd.selected_entity_ids == nullptr) {
        return AOA_ERR_INVALID_ARG;
    }
    if (cmd.exec_tick < current_tick) {
        return AOA_ERR_INVALID_TICK;
    }

    SimCommand sc{};
    sc.exec_tick = cmd.exec_tick;
    sc.seq_id = next_seq_id_++;
    sc.player_slot = cmd.player_slot;
    sc.is_ai = false;
    sc.verb = static_cast<AoaVerb>(cmd.verb);
    sc.catalog_slot = cmd.catalog_slot;
    sc.param_u8 = cmd.param_u8;
    sc.wall_len = cmd.wall_len;
    sc.target_entity_id = cmd.target_entity_id;
    sc.target_tile_x = cmd.target_tile_x;
    sc.target_tile_y = cmd.target_tile_y;
    sc.select_mode = AOA_SEL_NONE;
    if (cmd.selected_count > 0u) {
        sc.selected_entity_ids.assign(cmd.selected_entity_ids,
                                      cmd.selected_entity_ids + cmd.selected_count);
        std::sort(sc.selected_entity_ids.begin(), sc.selected_entity_ids.end());
        sc.selected_entity_ids.erase(
            std::unique(sc.selected_entity_ids.begin(), sc.selected_entity_ids.end()),
            sc.selected_entity_ids.end());
    }

    pending_.push_back(sc);
    if (observer_ != nullptr) {
        observer_->on_command_accepted(sc);
    }
    return AOA_OK;
}

AoaStatus CommandQueue::submit_ai_action(const World& world,
                                         const AoaAiAction& act,
                                         bool strict_stagger) {
    if (static_cast<uint32_t>(act.player_slot) >= world.player_count() ||
        act.verb >= AOA_NUM_VERBS) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    if (act.select_mode > AOA_SEL_ALL_IDLE_MILITARY) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    if (act.exec_tick < world.tick()) {
        return AOA_ERR_INVALID_TICK;
    }
    if (strict_stagger) {
        if (act.exec_tick < world.tick() + AOA_AI_CMD_DELAY_TICKS) {
            return AOA_ERR_INVALID_TICK;
        }
        const uint32_t sample_tick = act.exec_tick - AOA_AI_CMD_DELAY_TICKS;
        if ((sample_tick % AOA_AI_STEP_TICKS) != static_cast<uint32_t>(act.player_slot)) {
            return AOA_ERR_INVALID_TICK;
        }
    }

    uint32_t slots[AOA_MAX_ENTITIES]{};
    world.compute_actor_entity_slots(act.player_slot, slots);

    auto resolve_slot = [&slots](uint16_t s) -> uint32_t {
        return (s < AOA_MAX_ENTITIES) ? slots[s] : 0u;
    };

    SimCommand sc{};
    sc.exec_tick = act.exec_tick;
    sc.seq_id = next_seq_id_++;
    sc.player_slot = act.player_slot;
    sc.is_ai = true;
    sc.verb = static_cast<AoaVerb>(act.verb);
    sc.catalog_slot = act.catalog_slot;
    sc.select_mode = static_cast<AoaSelectMode>(act.select_mode);
    sc.entity_class = act.entity_class;
    sc.area_radius_idx = act.area_radius_idx;
    sc.control_group_idx = act.control_group_idx;
    sc.src_coarse_xy = act.src_coarse_xy;

    auto populate_selection = [&](AoaSelectMode mode) {
        sc.select_mode = mode;
        if (mode == AOA_SEL_SINGLE_ENTITY) {
            const uint32_t id = resolve_slot(act.src_entity_slot);
            if (id != 0u) {
                sc.selected_entity_ids.push_back(id);
            }
        } else if (mode == AOA_SEL_TYPE_IN_AREA) {
            world.query_entities_in_area(act.player_slot,
                                         act.entity_class,
                                         act.src_coarse_xy,
                                         act.area_radius_idx,
                                         sc.selected_entity_ids);
        }
    };

    switch (sc.verb) {
    case AOA_VERB_NO_OP:
        sc.select_mode = AOA_SEL_NONE;
        break;
    case AOA_VERB_BUILD_STRUCTURE:
        decode_coarse_fine(act.src_coarse_xy, act.fine_4x4_idx, sc.target_tile_x, sc.target_tile_y);
        if (sc.select_mode == AOA_SEL_SINGLE_ENTITY || sc.select_mode == AOA_SEL_TYPE_IN_AREA) {
            populate_selection(sc.select_mode);
        }
        break;
    case AOA_VERB_BUILD_WALL:
        decode_coarse_fine(act.src_coarse_xy, act.fine_4x4_idx, sc.target_tile_x, sc.target_tile_y);
        sc.param_u8 = act.wall_dir;
        sc.wall_len = act.wall_len;
        if (sc.select_mode == AOA_SEL_SINGLE_ENTITY || sc.select_mode == AOA_SEL_TYPE_IN_AREA) {
            populate_selection(sc.select_mode);
        }
        break;
    case AOA_VERB_TRAIN_UNIT_X1:
    case AOA_VERB_TRAIN_UNIT_X5:
    case AOA_VERB_RESEARCH_TECH:
    case AOA_VERB_MARKET_EXCHANGE:
    case AOA_VERB_CONVERT_WOLOLO:
    case AOA_VERB_PACK_OR_UNPACK_SIEGE: {
        sc.select_mode = AOA_SEL_SINGLE_ENTITY;
        const uint32_t src_id = resolve_slot(act.src_entity_slot);
        if (src_id != 0u) {
            sc.selected_entity_ids.push_back(src_id);
        }
        break;
    }
    case AOA_VERB_SET_RALLY_POINT:
    case AOA_VERB_UNGARRISON_OR_UNLOAD:
    case AOA_VERB_DOCK_SIEGE_TOWER: {
        sc.select_mode = AOA_SEL_SINGLE_ENTITY;
        const uint32_t src_id = resolve_slot(act.src_entity_slot);
        if (src_id != 0u) {
            sc.selected_entity_ids.push_back(src_id);
        }
        decode_coarse_fine(act.dst_coarse_xy, act.fine_4x4_idx, sc.target_tile_x, sc.target_tile_y);
        break;
    }
    case AOA_VERB_TOGGLE_GATE: {
        sc.select_mode = AOA_SEL_NONE;
        uint32_t gid = resolve_slot(act.dst_entity_slot);
        if (gid == 0u) {
            gid = resolve_slot(act.src_entity_slot);
        }
        sc.target_entity_id = gid;
        break;
    }
    case AOA_VERB_ASSIGN_CONTROL_GROUP:
        populate_selection(sc.select_mode);
        if (act.select_mode == AOA_SEL_CONTROL_GROUP) {
            sc.param_u8 = (act.dst_entity_slot < AOA_NUM_CONTROL_GROUPS)
                              ? static_cast<uint8_t>(act.dst_entity_slot)
                              : static_cast<uint8_t>(act.control_group_idx % AOA_NUM_CONTROL_GROUPS);
        } else {
            sc.param_u8 = (act.dst_entity_slot >= 1u && act.dst_entity_slot < AOA_NUM_CONTROL_GROUPS)
                              ? static_cast<uint8_t>(act.dst_entity_slot)
                              : static_cast<uint8_t>(act.control_group_idx % AOA_NUM_CONTROL_GROUPS);
        }
        break;
    case AOA_VERB_SET_FORMATION:
        populate_selection(sc.select_mode);
        sc.param_u8 = act.formation_idx;
        break;
    case AOA_VERB_MOVE:
    case AOA_VERB_ATTACK_MOVE:
    case AOA_VERB_USE_UNIT_ABILITY:
        populate_selection(sc.select_mode);
        if (sc.verb == AOA_VERB_USE_UNIT_ABILITY && act.dst_entity_slot < AOA_MAX_ENTITIES) {
            sc.target_entity_id = resolve_slot(act.dst_entity_slot);
        }
        decode_coarse_fine(act.dst_coarse_xy, act.fine_4x4_idx, sc.target_tile_x, sc.target_tile_y);
        break;
    case AOA_VERB_ATTACK_TARGET:
    case AOA_VERB_GARRISON_OR_BOARD:
        populate_selection(sc.select_mode);
        sc.target_entity_id = resolve_slot(act.dst_entity_slot);
        break;
    case AOA_VERB_GATHER_OR_INTERACT:
    case AOA_VERB_CLIMB_WALL:
    case AOA_VERB_REPAIR:
        populate_selection(sc.select_mode);
        sc.target_entity_id = resolve_slot(act.dst_entity_slot);
        decode_coarse_fine(act.dst_coarse_xy, act.fine_4x4_idx, sc.target_tile_x, sc.target_tile_y);
        break;
    case AOA_VERB_STOP_OR_HOLD:
        populate_selection(sc.select_mode);
        break;
    default:
        break;
    }

    pending_.push_back(sc);
    if (observer_ != nullptr) {
        observer_->on_command_accepted(sc);
    }
    return AOA_OK;
}

AoaStatus CommandQueue::submit_normalized(const SimCommand& cmd,
                                          uint32_t current_tick,
                                          uint32_t player_count) {
    if (static_cast<uint32_t>(cmd.player_slot) >= player_count ||
        cmd.verb >= AOA_NUM_VERBS) {
        return AOA_ERR_OUT_OF_RANGE;
    }
    if (cmd.exec_tick < current_tick) {
        return AOA_ERR_INVALID_TICK;
    }
    SimCommand sc = cmd;
    sc.seq_id = next_seq_id_++;
    pending_.push_back(sc);
    if (observer_ != nullptr) {
        observer_->on_command_accepted(sc);
    }
    return AOA_OK;
}

void CommandQueue::pop_due_commands(uint32_t exec_tick, std::vector<SimCommand>& out_cmds) {
    out_cmds.clear();
    size_t write_idx = 0u;
    for (size_t i = 0u; i < pending_.size(); ++i) {
        if (pending_[i].exec_tick == exec_tick) {
            out_cmds.push_back(std::move(pending_[i]));
        } else {
            if (write_idx != i) {
                pending_[write_idx] = std::move(pending_[i]);
            }
            ++write_idx;
        }
    }
    pending_.resize(write_idx);

    std::sort(out_cmds.begin(), out_cmds.end(),
              [](const SimCommand& a, const SimCommand& b) {
                  if (a.player_slot != b.player_slot) {
                      return a.player_slot < b.player_slot;
                  }
                  return a.seq_id < b.seq_id;
              });
}

} // namespace sim
} // namespace aoa
