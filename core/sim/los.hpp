#ifndef AOA_SIM_LOS_HPP
#define AOA_SIM_LOS_HPP

#include "sim/sim_types.hpp"

#include <cstdint>
#include <vector>

namespace aoa {
namespace sim {

struct VisionSource {
    uint16_t x = 0u;
    uint16_t y = 0u;
    uint8_t radius = 6u;
    uint8_t elevation = 0u;
    bool is_scout_or_tower = false;
    bool in_stealth_forest = false;

    bool operator==(const VisionSource& o) const noexcept {
        return x == o.x && y == o.y && radius == o.radius &&
               elevation == o.elevation &&
               is_scout_or_tower == o.is_scout_or_tower &&
               in_stealth_forest == o.in_stealth_forest;
    }
};

struct VisionStampEntry {
    uint64_t key = 0ULL; // 0 = empty (keys set bit 63)
    std::vector<uint32_t> tile_indices;
};

struct VisionStampCache {
    static constexpr size_t kSlots = 4096u;
    std::vector<VisionStampEntry> slots;
};

// Computes 8-octant integer shadowcasted visibility for a single team/viewer.
// out_visible is resized to map_w * map_h (1 = visible, 0 = not visible).
void compute_team_los(uint16_t map_w,
                      uint16_t map_h,
                      const std::vector<Tile>& tiles,
                      const std::vector<VisionSource>& sources,
                      std::vector<uint8_t>& out_visible);

void compute_team_los_cached(uint16_t map_w,
                             uint16_t map_h,
                             const std::vector<Tile>& tiles,
                             const std::vector<VisionSource>& sources,
                             VisionStampCache& cache,
                             std::vector<uint8_t>& out_visible);

// Checks if a specific tile is within radius of at least one VisionSource
// ignoring Stealth Forest occlusion (still blocked by higher elevation cliffs).
// Used for the 32-tick stealth attack-reveal window.
bool is_tile_in_unstealth_los(uint16_t map_w,
                               uint16_t map_h,
                               const std::vector<Tile>& tiles,
                               const std::vector<VisionSource>& sources,
                               uint16_t tx,
                               uint16_t ty) noexcept;

} // namespace sim
} // namespace aoa

#endif // AOA_SIM_LOS_HPP
