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
    uint16_t width() const noexcept;
    uint16_t height() const noexcept;

    void set_tile_flags(uint16_t x, uint16_t y, uint8_t flags, uint8_t gate_owner_slot = 255u);
    void set_gate(uint16_t x, uint16_t y, bool is_gate, bool open, uint8_t gate_owner_slot);
    uint8_t tile_flags(uint16_t x, uint16_t y) const noexcept;
    uint8_t gate_owner(uint16_t x, uint16_t y) const noexcept;

    // Returns true if tile is traversable on `layer` given `alliance_gate_mask`
    bool is_passable(uint16_t x, uint16_t y, NavLayer layer, uint8_t alliance_gate_mask) const noexcept;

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
