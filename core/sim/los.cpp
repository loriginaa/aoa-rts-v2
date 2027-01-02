#include "sim/los.hpp"

#include <algorithm>
#include <cstring>

namespace aoa {
namespace sim {

namespace {

struct Slope {
    int32_t num;
    int32_t den; // > 0
};

inline bool slope_lt(Slope a, Slope b) noexcept {
    return static_cast<int64_t>(a.num) * static_cast<int64_t>(b.den) <
           static_cast<int64_t>(b.num) * static_cast<int64_t>(a.den);
}

inline bool slope_le(Slope a, Slope b) noexcept {
    return static_cast<int64_t>(a.num) * static_cast<int64_t>(b.den) <=
           static_cast<int64_t>(b.num) * static_cast<int64_t>(a.den);
}

inline bool slope_ge(Slope a, Slope b) noexcept {
    return static_cast<int64_t>(a.num) * static_cast<int64_t>(b.den) >=
           static_cast<int64_t>(b.num) * static_cast<int64_t>(a.den);
}

inline Slope slope_min(Slope a, Slope b) noexcept {
    return slope_lt(a, b) ? a : b;
}

inline Slope slope_max(Slope a, Slope b) noexcept {
    return slope_lt(a, b) ? b : a;
}

inline Slope slope_clamp(Slope s, Slope lo, Slope hi) noexcept {
    return slope_min(slope_max(s, lo), hi);
}

struct OctantTransform {
    int32_t xx;
    int32_t xy;
    int32_t yx;
    int32_t yy;
};

static constexpr OctantTransform kOctants[8] = {
    { 0,  1, -1,  0}, // N-NE
    { 1,  0,  0, -1}, // E-NE
    { 1,  0,  0,  1}, // E-SE
    { 0,  1,  1,  0}, // S-SE
    { 0, -1,  1,  0}, // S-SW
    {-1,  0,  0,  1}, // W-SW
    {-1,  0,  0, -1}, // W-NW
    { 0, -1, -1,  0}  // N-NW
};

template <typename EmitFn>
void cast_octant(uint16_t map_w,
                 uint16_t map_h,
                 const Tile* tiles,
                 const VisionSource& src,
                 int octant,
                 int32_t row,
                 Slope min_slope,
                 Slope max_slope,
                 bool ignore_stealth,
                 EmitFn& emit) {
    if (!slope_lt(min_slope, max_slope)) {
        return;
    }
    const int32_t radius = static_cast<int32_t>(src.radius);
    if (row > radius) {
        return;
    }

    const int32_t r2 = radius * radius;
    const int32_t reveal_r = src.is_scout_or_tower ? 3 : 2;
    const int32_t reveal_r2 = reveal_r * reveal_r;
    const OctantTransform& ot = kOctants[octant];

    bool prev_blocked = false;
    Slope saved_min_slope = min_slope;

    for (int32_t x = 0; x <= row; ++x) {
        const Slope c_min{2 * x - 1, 2 * row + 1};
        const Slope c_max{2 * x + 1, 2 * row - 1};

        if (slope_le(c_max, min_slope)) {
            continue;
        }
        if (slope_ge(c_min, max_slope)) {
            break;
        }

        const int32_t mx = static_cast<int32_t>(src.x) + x * ot.xx + row * ot.xy;
        const int32_t my = static_cast<int32_t>(src.y) + x * ot.yx + row * ot.yy;

        bool is_opaque = true;
        if (mx >= 0 && my >= 0 &&
            mx < static_cast<int32_t>(map_w) && my < static_cast<int32_t>(map_h)) {
            const uint32_t tidx = static_cast<uint32_t>(my) * static_cast<uint32_t>(map_w) +
                                  static_cast<uint32_t>(mx);
            const Tile& t = tiles[tidx];
            const int32_t d2 = x * x + row * row;

            const bool cliff_block = (t.terrain == TileTerrain::Cliff) ||
                                     (t.elevation > src.elevation);
            const bool stealth_block = (!ignore_stealth) &&
                                       t.stealth_forest &&
                                       (!src.in_stealth_forest) &&
                                       (d2 > reveal_r2);
            is_opaque = cliff_block || stealth_block;

            if (d2 <= r2) {
                const bool can_reveal = ignore_stealth ||
                                        (!t.stealth_forest) ||
                                        src.in_stealth_forest ||
                                        (d2 <= reveal_r2);
                if (can_reveal) {
                    emit(tidx);
                }
            }
        }

        if (prev_blocked) {
            if (is_opaque) {
                saved_min_slope = slope_clamp(c_max, min_slope, max_slope);
            } else {
                prev_blocked = false;
                min_slope = saved_min_slope;
            }
        } else {
            if (is_opaque && row < radius) {
                prev_blocked = true;
                const Slope sub_max = slope_min(max_slope, c_min);
                if (slope_lt(min_slope, sub_max)) {
                    cast_octant(map_w, map_h, tiles, src, octant, row + 1,
                                min_slope, sub_max, ignore_stealth, emit);
                }
                saved_min_slope = slope_clamp(c_max, min_slope, max_slope);
            }
        }
    }

    if (!prev_blocked && row < radius && slope_lt(min_slope, max_slope)) {
        cast_octant(map_w, map_h, tiles, src, octant, row + 1,
                    min_slope, max_slope, ignore_stealth, emit);
    }
}

bool cast_octant_check_tile(uint16_t map_w,
                            uint16_t map_h,
                            const Tile* tiles,
                            const VisionSource& src,
                            int octant,
                            int32_t row,
                            Slope min_slope,
                            Slope max_slope,
                            uint16_t target_x,
                            uint16_t target_y) noexcept {
    if (!slope_lt(min_slope, max_slope)) {
        return false;
    }
    const int32_t radius = static_cast<int32_t>(src.radius);
    if (row > radius) {
        return false;
    }

    const int32_t r2 = radius * radius;
    const OctantTransform& ot = kOctants[octant];

    bool prev_blocked = false;
    Slope saved_min_slope = min_slope;

    for (int32_t x = 0; x <= row; ++x) {
        const Slope c_min{2 * x - 1, 2 * row + 1};
        const Slope c_max{2 * x + 1, 2 * row - 1};

        if (slope_le(c_max, min_slope)) {
            continue;
        }
        if (slope_ge(c_min, max_slope)) {
            break;
        }

        const int32_t mx = static_cast<int32_t>(src.x) + x * ot.xx + row * ot.xy;
        const int32_t my = static_cast<int32_t>(src.y) + x * ot.yx + row * ot.yy;

        bool is_opaque = true;
        if (mx >= 0 && my >= 0 &&
            mx < static_cast<int32_t>(map_w) && my < static_cast<int32_t>(map_h)) {
            const Tile& t = tiles[static_cast<size_t>(my) * static_cast<size_t>(map_w) +
                                  static_cast<size_t>(mx)];
            const int32_t d2 = x * x + row * row;
            is_opaque = (t.terrain == TileTerrain::Cliff) || (t.elevation > src.elevation);

            if (d2 <= r2 &&
                mx == static_cast<int32_t>(target_x) &&
                my == static_cast<int32_t>(target_y)) {
                return true;
            }
        }

        if (prev_blocked) {
            if (is_opaque) {
                saved_min_slope = slope_clamp(c_max, min_slope, max_slope);
            } else {
                prev_blocked = false;
                min_slope = saved_min_slope;
            }
        } else {
            if (is_opaque && row < radius) {
                prev_blocked = true;
                const Slope sub_max = slope_min(max_slope, c_min);
                if (slope_lt(min_slope, sub_max)) {
                    if (cast_octant_check_tile(map_w, map_h, tiles, src, octant, row + 1,
                                               min_slope, sub_max, target_x, target_y)) {
                        return true;
                    }
                }
                saved_min_slope = slope_clamp(c_max, min_slope, max_slope);
            }
        }
    }

    if (!prev_blocked && row < radius && slope_lt(min_slope, max_slope)) {
        return cast_octant_check_tile(map_w, map_h, tiles, src, octant, row + 1,
                                      min_slope, max_slope, target_x, target_y);
    }
    return false;
}

} // namespace

void compute_team_los(uint16_t map_w,
                      uint16_t map_h,
                      const std::vector<Tile>& tiles,
                      const std::vector<VisionSource>& sources,
                      std::vector<uint8_t>& out_visible) {
    const size_t total = static_cast<size_t>(map_w) * static_cast<size_t>(map_h);
    out_visible.assign(total, 0u);
    if (map_w == 0u || map_h == 0u || tiles.size() < total) {
        return;
    }

    const Tile* tiles_ptr = tiles.data();
    uint8_t* vis_ptr = out_visible.data();
    auto emit = [vis_ptr](uint32_t tidx) noexcept {
        vis_ptr[tidx] = 1u;
    };

    for (const VisionSource& src : sources) {
        if (src.x >= map_w || src.y >= map_h) {
            continue;
        }
        vis_ptr[static_cast<size_t>(src.y) * static_cast<size_t>(map_w) +
                static_cast<size_t>(src.x)] = 1u;
        if (src.radius == 0u) {
            continue;
        }
        for (int oct = 0; oct < 8; ++oct) {
            cast_octant(map_w, map_h, tiles_ptr, src, oct, 1,
                        Slope{0, 1}, Slope{1, 1}, false, emit);
        }
    }
}

void compute_team_los_cached(uint16_t map_w,
                             uint16_t map_h,
                             const std::vector<Tile>& tiles,
                             const std::vector<VisionSource>& sources,
                             VisionStampCache& cache,
                             std::vector<uint8_t>& out_visible) {
    const size_t total = static_cast<size_t>(map_w) * static_cast<size_t>(map_h);
    out_visible.resize(total);
    if (total > 0u) {
        std::memset(out_visible.data(), 0, total);
    }
    if (map_w == 0u || map_h == 0u || tiles.size() < total) {
        return;
    }

    if (cache.slots.size() != VisionStampCache::kSlots) {
        cache.slots.resize(VisionStampCache::kSlots);
    }

    const Tile* tiles_ptr = tiles.data();
    uint8_t* vis_ptr = out_visible.data();

    for (const VisionSource& src : sources) {
        if (src.x >= map_w || src.y >= map_h) {
            continue;
        }
        const uint64_t key =
            (1ULL << 63) |
            (static_cast<uint64_t>(src.x) << 47) |
            (static_cast<uint64_t>(src.y) << 31) |
            (static_cast<uint64_t>(src.radius) << 23) |
            (static_cast<uint64_t>(src.elevation) << 15) |
            (src.is_scout_or_tower ? 2ULL : 0ULL) |
            (src.in_stealth_forest ? 1ULL : 0ULL);
        const size_t slot_idx =
            (static_cast<size_t>(src.x) * 73856093ULL ^
             static_cast<size_t>(src.y) * 19349663ULL ^
             static_cast<size_t>(src.radius) * 83492791ULL ^
             (src.is_scout_or_tower ? 0x12345ULL : 0ULL)) &
            (VisionStampCache::kSlots - 1u);

        VisionStampEntry& entry = cache.slots[slot_idx];
        if (entry.key != key) {
            entry.key = key;
            entry.tile_indices.clear();
            entry.tile_indices.push_back(
                static_cast<uint32_t>(src.y) * static_cast<uint32_t>(map_w) +
                static_cast<uint32_t>(src.x));
            if (src.radius > 0u) {
                auto emit = [&entry](uint32_t tidx) {
                    entry.tile_indices.push_back(tidx);
                };
                for (int oct = 0; oct < 8; ++oct) {
                    cast_octant(map_w, map_h, tiles_ptr, src, oct, 1,
                                Slope{0, 1}, Slope{1, 1}, false, emit);
                }
            }
        }

        const uint32_t* p = entry.tile_indices.data();
        const size_t cnt = entry.tile_indices.size();
        for (size_t k = 0u; k < cnt; ++k) {
            vis_ptr[p[k]] = 1u;
        }
    }
}

bool is_tile_in_unstealth_los(uint16_t map_w,
                               uint16_t map_h,
                               const std::vector<Tile>& tiles,
                               const std::vector<VisionSource>& sources,
                               uint16_t tx,
                               uint16_t ty) noexcept {
    const size_t total = static_cast<size_t>(map_w) * static_cast<size_t>(map_h);
    if (tx >= map_w || ty >= map_h || tiles.size() < total) {
        return false;
    }

    const Tile* tiles_ptr = tiles.data();
    for (const VisionSource& src : sources) {
        if (src.x >= map_w || src.y >= map_h) {
            continue;
        }
        const int32_t dx = static_cast<int32_t>(tx) - static_cast<int32_t>(src.x);
        const int32_t dy = static_cast<int32_t>(ty) - static_cast<int32_t>(src.y);
        const int32_t r = static_cast<int32_t>(src.radius);
        if (dx * dx + dy * dy > r * r) {
            continue;
        }
        if (dx == 0 && dy == 0) {
            return true;
        }
        for (int oct = 0; oct < 8; ++oct) {
            if (cast_octant_check_tile(map_w, map_h, tiles_ptr, src, oct, 1,
                                       Slope{0, 1}, Slope{1, 1}, tx, ty)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace sim
} // namespace aoa
