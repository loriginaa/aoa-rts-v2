#ifndef AOA_SIM_MAP_GEN_HPP
#define AOA_SIM_MAP_GEN_HPP

#include "sim/ruleset.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace aoa {
namespace sim {

enum class TileTerrain : uint8_t {
    Land = 0,
    ShallowWater = 1,
    DeepWater = 2,
    Cliff = 3,
    Ramp = 4
};

enum class TileResourceType : uint8_t {
    None = 0,
    Tree = 1,
    BerryBush = 2,
    GoldMine = 3,
    StoneMine = 4,
    FishShore = 5,
    FishDeep = 6
};

enum class SpawnKind : uint8_t {
    Sheep = 0,
    Deer = 1,
    Boar = 2,
    Relic = 3,
    SacredSite = 4,
    TradePost = 5
};

struct GeneratedTile {
    TileTerrain terrain = TileTerrain::Land;
    uint8_t elevation = 0u;
    bool stealth_forest = false;
    bool coast_buildable = false;
    TileResourceType resource_type = TileResourceType::None;
    uint16_t resource_amount = 0u;
};

struct GeneratedSpawn {
    SpawnKind kind = SpawnKind::Sheep;
    uint16_t x = 0u;
    uint16_t y = 0u;
    uint8_t hint_player_slot = 255u;
};

struct PlayerStart {
    uint8_t player_slot = 0u;
    uint16_t tc_x = 0u; // top-left of 4x4 TC footprint
    uint16_t tc_y = 0u;
    uint16_t rally_x = 0u;
    uint16_t rally_y = 0u;
};

struct GeneratedMap {
    uint16_t width = 0u;
    uint16_t height = 0u;
    std::string preset_id;
    std::vector<GeneratedTile> tiles;
    std::vector<PlayerStart> player_starts;
    std::vector<GeneratedSpawn> spawns;

    bool in_bounds(int32_t x, int32_t y) const noexcept {
        return x >= 0 && y >= 0 &&
               x < static_cast<int32_t>(width) &&
               y < static_cast<int32_t>(height);
    }

    const GeneratedTile& at(uint16_t x, uint16_t y) const noexcept {
        return tiles[static_cast<size_t>(y) * static_cast<size_t>(width) +
                     static_cast<size_t>(x)];
    }

    GeneratedTile& at_mut(uint16_t x, uint16_t y) noexcept {
        return tiles[static_cast<size_t>(y) * static_cast<size_t>(width) +
                     static_cast<size_t>(x)];
    }
};

bool is_valid_map_dimensions(uint16_t map_w, uint16_t map_h) noexcept;

bool generate_map(uint64_t seed,
                  const MapPreset& preset,
                  uint32_t player_count,
                  uint16_t map_w,
                  uint16_t map_h,
                  GeneratedMap& out,
                  std::string& out_error);

} // namespace sim
} // namespace aoa

#endif // AOA_SIM_MAP_GEN_HPP
