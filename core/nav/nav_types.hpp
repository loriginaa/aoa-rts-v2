#ifndef AOA_NAV_NAV_TYPES_HPP
#define AOA_NAV_NAV_TYPES_HPP

#include <cstdint>

namespace aoa {
namespace nav {

enum class NavLayer : uint8_t {
    Land = 0,
    Water = 1,
    WallTop = 2
};

static constexpr uint16_t kNavChunkSize = 16u;
static constexpr uint16_t kNavMaxDim = 256u;
static constexpr uint16_t kNavMaxChunks = kNavMaxDim / kNavChunkSize; // 16
static constexpr uint32_t kNavMaxChunkCount =
    static_cast<uint32_t>(kNavMaxChunks) * static_cast<uint32_t>(kNavMaxChunks); // 256
static constexpr uint32_t kNavUnreachable = UINT32_MAX;

enum TilePassFlags : uint8_t {
    TILE_PASS_LAND     = 1u << 0,
    TILE_PASS_WATER    = 1u << 1,
    TILE_PASS_WALL_TOP = 1u << 2,
    TILE_IS_SHALLOW    = 1u << 3,
    TILE_IS_RAMP_LINK  = 1u << 4, // bidirectional Land <-> WallTop
    TILE_IS_GATE       = 1u << 5,
    TILE_GATE_OPEN     = 1u << 6
};

struct PortalLink {
    uint16_t ax = 0;
    uint16_t ay = 0;
    NavLayer alayer = NavLayer::Land;
    uint16_t bx = 0;
    uint16_t by = 0;
    NavLayer blayer = NavLayer::WallTop;
    uint8_t allowed_player_mask = 0xFFu;
};

} // namespace nav
} // namespace aoa

#endif // AOA_NAV_NAV_TYPES_HPP
