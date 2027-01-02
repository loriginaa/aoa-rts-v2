#ifndef AOA_NAV_STEERING_HPP
#define AOA_NAV_STEERING_HPP

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/math/fixed32.hpp"
#include "core/nav/flow_field.hpp"
#include "core/nav/nav_grid.hpp"
#include "core/nav/nav_types.hpp"

namespace aoa {
namespace nav {

struct NavAgent {
    uint32_t entity_id = 0;
    NavLayer layer = NavLayer::Land;
    aoa::math::Fixed32 x;
    aoa::math::Fixed32 y;
    aoa::math::Fixed32 radius;
    aoa::math::Fixed32 speed; // tiles/sec
    uint16_t goal_x = 0;
    uint16_t goal_y = 0;
    NavLayer goal_layer = NavLayer::Land;
    aoa::math::Fixed32 form_offset_x;
    aoa::math::Fixed32 form_offset_y;
    uint8_t gate_owner_mask = 0;
    bool allow_portals = false;
    uint16_t stall_ticks = 0;
    uint8_t yield_ticks = 0;
    int8_t yield_side = 1; // -1 or +1
};

struct SteerOutput {
    aoa::math::Fixed32 vx; // delta x this tick (tiles)
    aoa::math::Fixed32 vy; // delta y this tick (tiles)
    bool transition_layer = false;
    NavLayer next_layer = NavLayer::Land;
    uint16_t portal_dst_x = 0;
    uint16_t portal_dst_y = 0;
    uint16_t next_stall_ticks = 0;
    uint8_t next_yield_ticks = 0;
    int8_t next_yield_side = 1;
};

class SpatialHashGrid {
public:
    static constexpr uint16_t kCellSize = 2u;
    static constexpr uint16_t kMaxGridDim = kNavMaxDim / kCellSize; // 128
    static constexpr uint32_t kNumCells =
        static_cast<uint32_t>(kMaxGridDim) * static_cast<uint32_t>(kMaxGridDim); // 16384

    SpatialHashGrid();

    void clear(uint16_t map_w, uint16_t map_h);
    void rebuild(uint16_t map_w, uint16_t map_h, const std::vector<NavAgent>& agents);

    void query_neighbors(aoa::math::Fixed32 cx,
                         aoa::math::Fixed32 cy,
                         aoa::math::Fixed32 search_radius,
                         const std::vector<NavAgent>& agents,
                         std::vector<uint32_t>& out_agent_indices) const;

    void query_neighbors_unsorted(aoa::math::Fixed32 cx,
                                  aoa::math::Fixed32 cy,
                                  aoa::math::Fixed32 search_radius,
                                  std::vector<uint32_t>& out_agent_indices) const;

    aoa::math::Fixed32 max_agent_radius() const noexcept;
    uint16_t grid_w() const noexcept;
    uint16_t grid_h() const noexcept;

private:
    struct PackedAgent {
        int32_t x_raw = 0;
        int32_t y_raw = 0;
        int32_t rad_raw = 0;
        uint32_t entity_id = 0u;
        uint32_t agent_idx = 0u;
        NavLayer layer = NavLayer::Land;
    };

    uint16_t map_w_ = 0;
    uint16_t map_h_ = 0;
    uint16_t grid_w_ = 0;
    uint16_t grid_h_ = 0;
    aoa::math::Fixed32 max_radius_;
    std::vector<uint32_t> cell_counts_;
    std::vector<uint32_t> cell_starts_;
    std::vector<uint32_t> cell_write_;
    std::vector<uint32_t> agent_cell_;
    std::vector<PackedAgent> cell_agents_;
    std::vector<uint32_t> steer_scratch_;
    friend struct SteeringDetail;
    friend void compute_all_steering(const NavGrid& grid,
                                     FlowFieldCache& flow_cache,
                                     SpatialHashGrid& spatial_hash,
                                     const std::vector<NavAgent>& agents,
                                     std::vector<SteerOutput>& out_outputs,
                                     uint32_t current_tick,
                                     uint32_t tick_hz);
};

static constexpr uint32_t kDefaultTickHz = 16u;

SteerOutput compute_agent_steering(const NavGrid& grid,
                                   FlowFieldCache& flow_cache,
                                   const SpatialHashGrid& spatial_hash,
                                   const std::vector<NavAgent>& agents,
                                   size_t agent_index,
                                   uint32_t current_tick,
                                   uint32_t tick_hz = kDefaultTickHz);

void compute_all_steering(const NavGrid& grid,
                          FlowFieldCache& flow_cache,
                          SpatialHashGrid& spatial_hash,
                          const std::vector<NavAgent>& agents,
                          std::vector<SteerOutput>& out_outputs,
                          uint32_t current_tick,
                          uint32_t tick_hz = kDefaultTickHz);

} // namespace nav
} // namespace aoa

#endif // AOA_NAV_STEERING_HPP
