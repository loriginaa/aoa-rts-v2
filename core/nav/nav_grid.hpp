#ifndef AOA_NAV_NAV_GRID_HPP
#define AOA_NAV_NAV_GRID_HPP

#include <cstdint>
#include <vector>

#include "core/nav/nav_types.hpp"

namespace aoa {
namespace nav {

class NavGrid {
public:
    void reset(uint16_t w, uint16_t h);
    uint16_t width() const noexcept { return width_; }
    uint16_t height() const noexcept { return height_; }

    void set_tile_flags(uint16_t x, uint16_t y, uint8_t flags, uint8_t gate_owner_slot = 255u);
    void set_gate(uint16_t x, uint16_t y, bool is_gate, bool open, uint8_t gate_owner_slot);
    uint8_t tile_flags(uint16_t x, uint16_t y) const noexcept {
        if (x >= width_ || y >= height_) return 0u;
        return tile_flags_[static_cast<size_t>(y) * static_cast<size_t>(width_) + static_cast<size_t>(x)];
    }
    uint8_t gate_owner(uint16_t x, uint16_t y) const noexcept {
        if (x >= width_ || y >= height_) return 255u;
        return gate_owners_[static_cast<size_t>(y) * static_cast<size_t>(width_) + static_cast<size_t>(x)];
    }

    // Returns true if tile is traversable on `layer` given `alliance_gate_mask`
    bool is_passable(uint16_t x, uint16_t y, NavLayer layer, uint8_t alliance_gate_mask) const noexcept {
        if (x >= width_ || y >= height_) {
            return false;
        }
        const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(width_) + static_cast<size_t>(x);
        const uint8_t flags = tile_flags_[idx];
        switch (layer) {
        case NavLayer::Land: {
            if ((flags & TILE_PASS_LAND) == 0u) {
                return false;
            }
            if ((flags & TILE_IS_GATE) != 0u) {
                if ((flags & TILE_GATE_OPEN) == 0u) {
                    return false;
                }
                const uint8_t owner = gate_owners_[idx];
                if (owner >= 8u || (((alliance_gate_mask >> owner) & 1u) == 0u)) {
                    return false;
                }
            }
            return true;
        }
        case NavLayer::Water:
            return (flags & TILE_PASS_WATER) != 0u;
        case NavLayer::WallTop:
            return (flags & TILE_PASS_WALL_TOP) != 0u;
        }
        return false;
    }

    // Portal links (for Land <-> WallTop transitions)
    void add_portal_link(uint16_t ax, uint16_t ay, NavLayer alayer,
                         uint16_t bx, uint16_t by, NavLayer blayer,
                         uint8_t allowed_player_mask);
    void remove_portal_link(uint16_t ax, uint16_t ay, NavLayer alayer,
                            uint16_t bx, uint16_t by, NavLayer blayer);
    void remove_portals_at(uint16_t x, uint16_t y);
    const std::vector<PortalLink>& portals() const noexcept;
    const PortalLink* find_portal(uint16_t x, uint16_t y,
                                  NavLayer from_layer,
                                  uint8_t alliance_gate_mask) const noexcept;

    uint32_t terrain_version() const noexcept;
    uint32_t gate_version() const noexcept;
    uint32_t portal_version() const noexcept;
    uint32_t chunk_version(uint16_t cx, uint16_t cy) const noexcept;

    const uint8_t* tile_flags_data() const noexcept { return tile_flags_.data(); }
    const uint8_t* gate_owners_data() const noexcept { return gate_owners_.data(); }
    const uint32_t* chunk_versions_data() const noexcept { return chunk_versions_.data(); }

private:
    void mark_chunk_dirty(uint16_t x, uint16_t y) noexcept;

    uint16_t width_ = 0;
    uint16_t height_ = 0;
    std::vector<uint8_t> tile_flags_;
    std::vector<uint8_t> gate_owners_;
    std::vector<PortalLink> portals_;
    std::vector<uint32_t> chunk_versions_;
    uint32_t terrain_version_ = 1u;
    uint32_t gate_version_ = 1u;
    uint32_t portal_version_ = 1u;
};

} // namespace nav
} // namespace aoa

#endif // AOA_NAV_NAV_GRID_HPP
