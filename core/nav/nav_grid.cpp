#include "core/nav/nav_grid.hpp"

#include <algorithm>

namespace aoa {
namespace nav {

namespace {
constexpr uint8_t kGateFlagsMask = static_cast<uint8_t>(TILE_IS_GATE | TILE_GATE_OPEN);
} // namespace

void NavGrid::reset(uint16_t w, uint16_t h) {
    width_ = (w > kNavMaxDim) ? kNavMaxDim : w;
    height_ = (h > kNavMaxDim) ? kNavMaxDim : h;
    const size_t total = static_cast<size_t>(width_) * static_cast<size_t>(height_);
    tile_flags_.assign(total, 0u);
    gate_owners_.assign(total, 255u);
    portals_.clear();
    chunk_versions_.assign(kNavMaxChunkCount, 1u);
    terrain_version_ = 1u;
    gate_version_ = 1u;
    portal_version_ = 1u;
}

uint16_t NavGrid::width() const noexcept {
    return width_;
}

uint16_t NavGrid::height() const noexcept {
    return height_;
}

void NavGrid::set_tile_flags(uint16_t x, uint16_t y, uint8_t flags, uint8_t gate_owner_slot) {
    if (x >= width_ || y >= height_) {
        return;
    }
    const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(width_) + static_cast<size_t>(x);
    const uint8_t old_flags = tile_flags_[idx];
    const uint8_t old_owner = gate_owners_[idx];
    if (old_flags == flags && old_owner == gate_owner_slot) {
        return;
    }

    tile_flags_[idx] = flags;
    gate_owners_[idx] = gate_owner_slot;

    const uint8_t old_terrain = static_cast<uint8_t>(old_flags & ~kGateFlagsMask);
    const uint8_t new_terrain = static_cast<uint8_t>(flags & ~kGateFlagsMask);
    const uint8_t old_gate = static_cast<uint8_t>(old_flags & kGateFlagsMask);
    const uint8_t new_gate = static_cast<uint8_t>(flags & kGateFlagsMask);

    if (old_terrain != new_terrain) {
        ++terrain_version_;
    }
    if (old_gate != new_gate || old_owner != gate_owner_slot) {
        ++gate_version_;
    }
    mark_chunk_dirty(x, y);
}

void NavGrid::set_gate(uint16_t x, uint16_t y, bool is_gate, bool open, uint8_t gate_owner_slot) {
    if (x >= width_ || y >= height_) {
        return;
    }
    const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(width_) + static_cast<size_t>(x);
    uint8_t flags = static_cast<uint8_t>(tile_flags_[idx] & ~kGateFlagsMask);
    uint8_t owner = 255u;
    if (is_gate) {
        flags = static_cast<uint8_t>(flags | TILE_IS_GATE);
        if (open) {
            flags = static_cast<uint8_t>(flags | TILE_GATE_OPEN);
        }
        owner = gate_owner_slot;
    }
    set_tile_flags(x, y, flags, owner);
}

uint8_t NavGrid::tile_flags(uint16_t x, uint16_t y) const noexcept {
    if (x >= width_ || y >= height_) {
        return 0u;
    }
    const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(width_) + static_cast<size_t>(x);
    return tile_flags_[idx];
}

uint8_t NavGrid::gate_owner(uint16_t x, uint16_t y) const noexcept {
    if (x >= width_ || y >= height_) {
        return 255u;
    }
    const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(width_) + static_cast<size_t>(x);
    return gate_owners_[idx];
}

bool NavGrid::is_passable(uint16_t x, uint16_t y, NavLayer layer, uint8_t alliance_gate_mask) const noexcept {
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
            if (owner >= 8u) {
                return false;
            }
            if (((alliance_gate_mask >> owner) & 1u) == 0u) {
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

void NavGrid::add_portal_link(uint16_t ax, uint16_t ay, NavLayer alayer,
                              uint16_t bx, uint16_t by, NavLayer blayer,
                              uint8_t allowed_player_mask) {
    if (ax >= width_ || ay >= height_ || bx >= width_ || by >= height_) {
        return;
    }

    for (PortalLink& p : portals_) {
        const bool same_fwd = (p.ax == ax && p.ay == ay && p.alayer == alayer &&
                               p.bx == bx && p.by == by && p.blayer == blayer);
        const bool same_rev = (p.ax == bx && p.ay == by && p.alayer == blayer &&
                               p.bx == ax && p.by == ay && p.blayer == alayer);
        if (same_fwd || same_rev) {
            if (p.allowed_player_mask != allowed_player_mask) {
                p.allowed_player_mask = allowed_player_mask;
                mark_chunk_dirty(ax, ay);
                mark_chunk_dirty(bx, by);
                ++portal_version_;
            }
            return;
        }
    }

    PortalLink link{};
    link.ax = ax;
    link.ay = ay;
    link.alayer = alayer;
    link.bx = bx;
    link.by = by;
    link.blayer = blayer;
    link.allowed_player_mask = allowed_player_mask;
    portals_.push_back(link);

    mark_chunk_dirty(ax, ay);
    mark_chunk_dirty(bx, by);
    ++portal_version_;
}

void NavGrid::remove_portal_link(uint16_t ax, uint16_t ay, NavLayer alayer,
                                 uint16_t bx, uint16_t by, NavLayer blayer) {
    bool removed = false;
    auto it = portals_.begin();
    while (it != portals_.end()) {
        const bool same_fwd = (it->ax == ax && it->ay == ay && it->alayer == alayer &&
                               it->bx == bx && it->by == by && it->blayer == blayer);
        const bool same_rev = (it->ax == bx && it->ay == by && it->alayer == blayer &&
                               it->bx == ax && it->by == ay && it->blayer == alayer);
        if (same_fwd || same_rev) {
            mark_chunk_dirty(it->ax, it->ay);
            mark_chunk_dirty(it->bx, it->by);
            it = portals_.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }
    if (removed) {
        ++portal_version_;
    }
}

void NavGrid::remove_portals_at(uint16_t x, uint16_t y) {
    bool removed = false;
    auto it = portals_.begin();
    while (it != portals_.end()) {
        if ((it->ax == x && it->ay == y) || (it->bx == x && it->by == y)) {
            mark_chunk_dirty(it->ax, it->ay);
            mark_chunk_dirty(it->bx, it->by);
            it = portals_.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }
    if (removed) {
        ++portal_version_;
    }
}

const std::vector<PortalLink>& NavGrid::portals() const noexcept {
    return portals_;
}

const PortalLink* NavGrid::find_portal(uint16_t x, uint16_t y,
                                       NavLayer from_layer,
                                       uint8_t alliance_gate_mask) const noexcept {
    for (const PortalLink& p : portals_) {
        if ((p.allowed_player_mask & alliance_gate_mask) == 0u) {
            continue;
        }
        if ((p.ax == x && p.ay == y && p.alayer == from_layer) ||
            (p.bx == x && p.by == y && p.blayer == from_layer)) {
            return &p;
        }
    }
    return nullptr;
}

uint32_t NavGrid::terrain_version() const noexcept {
    return terrain_version_;
}

uint32_t NavGrid::gate_version() const noexcept {
    return gate_version_;
}

uint32_t NavGrid::portal_version() const noexcept {
    return portal_version_;
}

uint32_t NavGrid::chunk_version(uint16_t cx, uint16_t cy) const noexcept {
    if (cx >= kNavMaxChunks || cy >= kNavMaxChunks || chunk_versions_.empty()) {
        return 0u;
    }
    const size_t idx = static_cast<size_t>(cy) * static_cast<size_t>(kNavMaxChunks) + static_cast<size_t>(cx);
    return chunk_versions_[idx];
}

void NavGrid::mark_chunk_dirty(uint16_t x, uint16_t y) noexcept {
    if (chunk_versions_.empty()) {
        return;
    }
    const uint16_t cx = x / kNavChunkSize;
    const uint16_t cy = y / kNavChunkSize;
    if (cx < kNavMaxChunks && cy < kNavMaxChunks) {
        const size_t idx = static_cast<size_t>(cy) * static_cast<size_t>(kNavMaxChunks) + static_cast<size_t>(cx);
        ++chunk_versions_[idx];
    }
}

} // namespace nav
} // namespace aoa
