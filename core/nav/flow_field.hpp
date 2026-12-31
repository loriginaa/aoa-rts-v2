#ifndef AOA_NAV_FLOW_FIELD_HPP
#define AOA_NAV_FLOW_FIELD_HPP

#include <array>
#include <cstdint>
#include <vector>

#include "core/nav/nav_grid.hpp"
#include "core/nav/nav_types.hpp"

namespace aoa {
namespace nav {

struct FlowDir {
    int8_t dx = 0; // -1, 0, +1
    int8_t dy = 0; // -1, 0, +1
    bool use_portal = false;
    NavLayer portal_target_layer = NavLayer::Land;
    uint16_t portal_dst_x = 0;
    uint16_t portal_dst_y = 0;
};

class FlowFieldCache {
public:
    static constexpr uint32_t kMaxCachedFields = 64u;

    FlowFieldCache();

    void reset();

    const uint32_t* acquire_cost_field(const NavGrid& grid,
                                       uint16_t goal_x, uint16_t goal_y,
                                       NavLayer goal_layer,
                                       uint8_t gate_owner_mask,
                                       bool allow_portals,
                                       uint32_t current_tick,
                                       NavLayer query_layer = NavLayer::Land);

    FlowDir sample_dir(const NavGrid& grid,
                       uint16_t x, uint16_t y,
                       NavLayer current_layer,
                       uint16_t goal_x, uint16_t goal_y,
                       NavLayer goal_layer,
                       uint8_t gate_owner_mask,
                       bool allow_portals,
                       uint32_t current_tick);

    uint64_t cache_hits() const noexcept;
    uint64_t cache_misses() const noexcept;

private:
    struct CacheEntry {
        bool valid = false;
        uint16_t goal_x = 0;
        uint16_t goal_y = 0;
        NavLayer goal_layer = NavLayer::Land;
        uint8_t gate_owner_mask = 0;
        bool allow_portals = false;
        uint16_t grid_w = 0;
        uint16_t grid_h = 0;
        uint32_t last_used_tick = 0;
        uint64_t touched_chunks_mask[4] = {0ULL, 0ULL, 0ULL, 0ULL};
        uint32_t chunk_ver_snapshot[kNavMaxChunkCount] = {};
        uint32_t cached_portal_version = 0;
        std::vector<uint32_t> primary_cost;
        std::vector<uint32_t> wall_cost;
    };

    const CacheEntry* acquire_entry(const NavGrid& grid,
                                    uint16_t goal_x, uint16_t goal_y,
                                    NavLayer goal_layer,
                                    uint8_t gate_owner_mask,
                                    bool allow_portals,
                                    uint32_t current_tick);

    static bool is_entry_valid(const CacheEntry& entry, const NavGrid& grid) noexcept;
    static void build_entry(CacheEntry& entry,
                            const NavGrid& grid,
                            uint16_t goal_x, uint16_t goal_y,
                            NavLayer goal_layer,
                            uint8_t gate_owner_mask,
                            bool allow_portals,
                            uint32_t current_tick);

    std::vector<CacheEntry> entries_;
    uint64_t cache_hits_ = 0;
    uint64_t cache_misses_ = 0;
};

} // namespace nav
} // namespace aoa

#endif // AOA_NAV_FLOW_FIELD_HPP
