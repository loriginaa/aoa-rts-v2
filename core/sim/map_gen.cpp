#include "sim/map_gen.hpp"

#include "math/isqrt64.hpp"
#include "math/rng.hpp"
#include "math/trig_lut.hpp"

#include <algorithm>

namespace aoa {
namespace sim {

namespace {

using aoa::math::Fixed32;
using aoa::math::XorShift64Star;

int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) noexcept {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

uint16_t clamp_u16(int32_t v, int32_t lo, int32_t hi) noexcept {
    return static_cast<uint16_t>(clamp_i32(v, lo, hi));
}

int32_t min_i32(int32_t a, int32_t b) noexcept {
    return (a < b) ? a : b;
}

int32_t max_i32(int32_t a, int32_t b) noexcept {
    return (a > b) ? a : b;
}

void rotate_offset(int32_t dx, int32_t dy, uint16_t ang_brad, int32_t& out_x, int32_t& out_y) noexcept {
    const int64_t c = static_cast<int64_t>(aoa::math::cos_brad(ang_brad).raw());
    const int64_t s = static_cast<int64_t>(aoa::math::sin_brad(ang_brad).raw());
    const int64_t rx = (static_cast<int64_t>(dx) * c - static_cast<int64_t>(dy) * s) / Fixed32::kScale;
    const int64_t ry = (static_cast<int64_t>(dx) * s + static_cast<int64_t>(dy) * c) / Fixed32::kScale;
    out_x = static_cast<int32_t>(rx);
    out_y = static_cast<int32_t>(ry);
}

void polar_point(int32_t cx, int32_t cy, int32_t rx, int32_t ry, uint16_t ang_brad,
                 int32_t& out_x, int32_t& out_y) noexcept {
    const int64_t c = static_cast<int64_t>(aoa::math::cos_brad(ang_brad).raw());
    const int64_t s = static_cast<int64_t>(aoa::math::sin_brad(ang_brad).raw());
    out_x = cx + static_cast<int32_t>((static_cast<int64_t>(rx) * c) / Fixed32::kScale);
    out_y = cy + static_cast<int32_t>((static_cast<int64_t>(ry) * s) / Fixed32::kScale);
}

uint32_t dist2_i32(int32_t ax, int32_t ay, int32_t bx, int32_t by) noexcept {
    const int64_t dx = static_cast<int64_t>(ax - bx);
    const int64_t dy = static_cast<int64_t>(ay - by);
    return static_cast<uint32_t>(dx * dx + dy * dy);
}

size_t idx_of(uint16_t w, int32_t x, int32_t y) noexcept {
    return static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
}

bool is_tile_free_land(const GeneratedMap& m,
                       const std::vector<uint8_t>& prot,
                       int32_t x, int32_t y) noexcept {
    if (!m.in_bounds(x, y)) {
        return false;
    }
    const size_t idx = idx_of(m.width, x, y);
    if (prot[idx] != 0u) {
        return false;
    }
    const GeneratedTile& t = m.tiles[idx];
    return t.terrain == TileTerrain::Land &&
           t.resource_type == TileResourceType::None &&
           !t.stealth_forest;
}

bool find_nearest_free_land(const GeneratedMap& m,
                            const std::vector<uint8_t>& prot,
                            int32_t sx, int32_t sy, int32_t max_r,
                            int32_t& out_x, int32_t& out_y) noexcept {
    for (int32_t r = 0; r <= max_r; ++r) {
        for (int32_t dy = -r; dy <= r; ++dy) {
            for (int32_t dx = -r; dx <= r; ++dx) {
                if (max_i32(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy) != r) {
                    continue;
                }
                const int32_t nx = sx + dx;
                const int32_t ny = sy + dy;
                if (is_tile_free_land(m, prot, nx, ny)) {
                    out_x = nx;
                    out_y = ny;
                    return true;
                }
            }
        }
    }
    return false;
}

void paint_land_disc(GeneratedMap& m, int32_t cx, int32_t cy, int32_t rad, uint8_t elev) noexcept {
    const int32_t r2 = rad * rad;
    const int32_t x0 = max_i32(0, cx - rad);
    const int32_t y0 = max_i32(0, cy - rad);
    const int32_t x1 = min_i32(static_cast<int32_t>(m.width) - 1, cx + rad);
    const int32_t y1 = min_i32(static_cast<int32_t>(m.height) - 1, cy + rad);
    for (int32_t y = y0; y <= y1; ++y) {
        for (int32_t x = x0; x <= x1; ++x) {
            if (static_cast<int32_t>(dist2_i32(x, y, cx, cy)) <= r2) {
                GeneratedTile& t = m.at_mut(static_cast<uint16_t>(x), static_cast<uint16_t>(y));
                t.terrain = TileTerrain::Land;
                t.elevation = elev;
            }
        }
    }
}

void paint_shallow_corridor(GeneratedMap& m, int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t half_w) noexcept {
    const int32_t steps = max_i32(1, static_cast<int32_t>(aoa::math::isqrt64(dist2_i32(x0, y0, x1, y1))));
    for (int32_t s = 0; s <= steps; ++s) {
        const int32_t px = x0 + ((x1 - x0) * s) / steps;
        const int32_t py = y0 + ((y1 - y0) * s) / steps;
        for (int32_t dy = -half_w; dy <= half_w; ++dy) {
            for (int32_t dx = -half_w; dx <= half_w; ++dx) {
                const int32_t nx = px + dx;
                const int32_t ny = py + dy;
                if (!m.in_bounds(nx, ny)) continue;
                GeneratedTile& t = m.at_mut(static_cast<uint16_t>(nx), static_cast<uint16_t>(ny));
                if (t.terrain == TileTerrain::DeepWater) {
                    t.terrain = TileTerrain::ShallowWater;
                    t.elevation = 0u;
                }
            }
        }
    }
}

void place_resource_cluster(GeneratedMap& m,
                            const std::vector<uint8_t>& prot,
                            int32_t cx, int32_t cy,
                            int32_t target_count,
                            int32_t max_rad,
                            TileResourceType rtype,
                            uint16_t amount_per_tile) noexcept {
    int32_t ax = cx;
    int32_t ay = cy;
    if (!find_nearest_free_land(m, prot, cx, cy, 8, ax, ay)) {
        return;
    }
    int32_t placed = 0;
    for (int32_t r = 0; r <= max_rad && placed < target_count; ++r) {
        for (int32_t dy = -r; dy <= r && placed < target_count; ++dy) {
            for (int32_t dx = -r; dx <= r && placed < target_count; ++dx) {
                if (static_cast<int32_t>(dx * dx + dy * dy) > r * r + 1) continue;
                const int32_t nx = ax + dx;
                const int32_t ny = ay + dy;
                if (!is_tile_free_land(m, prot, nx, ny)) continue;
                GeneratedTile& t = m.at_mut(static_cast<uint16_t>(nx), static_cast<uint16_t>(ny));
                t.resource_type = rtype;
                t.resource_amount = amount_per_tile;
                ++placed;
            }
        }
    }
}

void place_stealth_grove(GeneratedMap& m,
                         const std::vector<uint8_t>& prot,
                         int32_t cx, int32_t cy,
                         int32_t rad) noexcept {
    int32_t ax = cx;
    int32_t ay = cy;
    if (!find_nearest_free_land(m, prot, cx, cy, 12, ax, ay)) {
        return;
    }
    const int32_t r2 = rad * rad;
    for (int32_t dy = -rad; dy <= rad; ++dy) {
        for (int32_t dx = -rad; dx <= rad; ++dx) {
            if (dx * dx + dy * dy > r2) continue;
            const int32_t nx = ax + dx;
            const int32_t ny = ay + dy;
            if (!is_tile_free_land(m, prot, nx, ny)) continue;
            m.at_mut(static_cast<uint16_t>(nx), static_cast<uint16_t>(ny)).stealth_forest = true;
        }
    }
}

void mark_protected_rect(GeneratedMap& m, std::vector<uint8_t>& prot,
                         int32_t x0, int32_t y0, int32_t x1, int32_t y1) noexcept {
    const int32_t cx0 = max_i32(0, x0);
    const int32_t cy0 = max_i32(0, y0);
    const int32_t cx1 = min_i32(static_cast<int32_t>(m.width) - 1, x1);
    const int32_t cy1 = min_i32(static_cast<int32_t>(m.height) - 1, y1);
    for (int32_t y = cy0; y <= cy1; ++y) {
        for (int32_t x = cx0; x <= cx1; ++x) {
            prot[idx_of(m.width, x, y)] = 1u;
        }
    }
}

void clear_land_rect(GeneratedMap& m, int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint8_t elev) noexcept {
    const int32_t cx0 = max_i32(0, x0);
    const int32_t cy0 = max_i32(0, y0);
    const int32_t cx1 = min_i32(static_cast<int32_t>(m.width) - 1, x1);
    const int32_t cy1 = min_i32(static_cast<int32_t>(m.height) - 1, y1);
    for (int32_t y = cy0; y <= cy1; ++y) {
        for (int32_t x = cx0; x <= cx1; ++x) {
            GeneratedTile& t = m.at_mut(static_cast<uint16_t>(x), static_cast<uint16_t>(y));
            t.terrain = TileTerrain::Land;
            t.elevation = elev;
            t.stealth_forest = false;
            t.resource_type = TileResourceType::None;
            t.resource_amount = 0u;
        }
    }
}

bool is_angle_near_list(uint16_t ang, const std::vector<uint16_t>& dirs, uint16_t tol) noexcept {
    for (uint16_t d : dirs) {
        const uint16_t diff = static_cast<uint16_t>(ang - d);
        const uint16_t adiff = (diff > 32768u) ? static_cast<uint16_t>(65536u - diff) : diff;
        if (adiff <= tol) {
            return true;
        }
    }
    return false;
}

} // namespace

bool is_valid_map_dimensions(uint16_t map_w, uint16_t map_h) noexcept {
    return map_w >= 4u && map_h >= 4u &&
           map_w <= AOA_MAX_MAP_DIM && map_h <= AOA_MAX_MAP_DIM &&
           (map_w % 4u == 0u) && (map_h % 4u == 0u);
}

bool generate_map(uint64_t seed,
                  const MapPreset& preset,
                  uint32_t player_count,
                  uint16_t map_w,
                  uint16_t map_h,
                  GeneratedMap& out,
                  std::string& out_error) {
    out_error.clear();
    if (!is_valid_map_dimensions(map_w, map_h)) {
        out_error = "Invalid map dimensions (must be 4-aligned in [4..256])";
        return false;
    }
    if (player_count < 1u || player_count > AOA_MAX_PLAYERS) {
        out_error = "Invalid player_count (must be 1..8)";
        return false;
    }

    XorShift64Star rng(seed);
    out = GeneratedMap{};
    out.width = map_w;
    out.height = map_h;
    out.preset_id = preset.id;
    out.tiles.assign(static_cast<size_t>(map_w) * static_cast<size_t>(map_h), GeneratedTile{});

    const int32_t W = static_cast<int32_t>(map_w);
    const int32_t H = static_cast<int32_t>(map_h);
    const int32_t min_dim = min_i32(W, H);
    const int32_t cx = W / 2;
    const int32_t cy = H / 2;

    const uint16_t base_brad = static_cast<uint16_t>(rng.next_u32() & 0xFFFFu);
    std::vector<uint16_t> player_angles(player_count, 0u);

    // 1. Compute symmetrical player TC placements
    const int32_t spawn_rx = max_i32(2, (W * 33) / 100);
    const int32_t spawn_ry = max_i32(2, (H * 33) / 100);

    for (uint32_t p = 0u; p < player_count; ++p) {
        const uint16_t ang = static_cast<uint16_t>(
            base_brad + static_cast<uint16_t>((p * 65536u) / player_count));
        player_angles[p] = ang;

        int32_t px = cx;
        int32_t py = cy;
        if (W >= 16 && H >= 16) {
            polar_point(cx, cy, spawn_rx, spawn_ry, ang, px, py);
        }

        const int32_t tc_x = clamp_i32(px - 2, 0, max_i32(0, W - 4));
        const int32_t tc_y = clamp_i32(py - 2, 0, max_i32(0, H - 4));

        int32_t rdx = 0;
        int32_t rdy = 0;
        if (tc_x + 2 < cx) rdx = 5;
        else if (tc_x + 2 > cx) rdx = -2;
        else rdx = 4;
        if (tc_y + 2 < cy) rdy = 5;
        else if (tc_y + 2 > cy) rdy = -2;
        else rdy = 4;

        PlayerStart ps;
        ps.player_slot = static_cast<uint8_t>(p);
        ps.tc_x = static_cast<uint16_t>(tc_x);
        ps.tc_y = static_cast<uint16_t>(tc_y);
        ps.rally_x = clamp_u16(tc_x + rdx, 0, W - 1);
        ps.rally_y = clamp_u16(tc_y + rdy, 0, H - 1);
        out.player_starts.push_back(ps);
    }

    // Protected mask prevents cliffs/resources/stealth from covering TCs, ramps, or objective pads
    std::vector<uint8_t> prot(static_cast<size_t>(W) * static_cast<size_t>(H), 0u);
    const uint8_t tc_elev = (preset.style == MapStyle::HillAndDale) ? preset.base_elevation : 0u;

    // 2. Terrain generation per style
    if (preset.style == MapStyle::Archipelago && min_dim >= 32) {
        for (auto& t : out.tiles) {
            t.terrain = TileTerrain::DeepWater;
            t.elevation = 0u;
        }
        const int32_t center_isl_r = max_i32(5, (min_dim * 13) / 100);
        paint_land_disc(out, cx, cy, center_isl_r, 0u);

        const int32_t player_isl_r = max_i32(9, min_i32((min_dim * 17) / 100, (min_dim * 38) / (static_cast<int32_t>(player_count) + 2)));
        for (uint32_t p = 0u; p < player_count; ++p) {
            const int32_t tx = static_cast<int32_t>(out.player_starts[p].tc_x) + 2;
            const int32_t ty = static_cast<int32_t>(out.player_starts[p].tc_y) + 2;
            paint_land_disc(out, tx, ty, player_isl_r, 0u);
            paint_shallow_corridor(out, tx, ty, cx, cy, 1);
        }

        // Convert DeepWater adjacent (distance <= 2) to Land into ShallowWater coastal shelf
        std::vector<uint8_t> shallow_mark(out.tiles.size(), 0u);
        for (int32_t y = 0; y < H; ++y) {
            for (int32_t x = 0; x < W; ++x) {
                if (out.at(static_cast<uint16_t>(x), static_cast<uint16_t>(y)).terrain != TileTerrain::Land) {
                    continue;
                }
                for (int32_t dy = -2; dy <= 2; ++dy) {
                    for (int32_t dx = -2; dx <= 2; ++dx) {
                        const int32_t nx = x + dx;
                        const int32_t ny = y + dy;
                        if (out.in_bounds(nx, ny) &&
                            out.at(static_cast<uint16_t>(nx), static_cast<uint16_t>(ny)).terrain == TileTerrain::DeepWater) {
                            shallow_mark[idx_of(map_w, nx, ny)] = 1u;
                        }
                    }
                }
            }
        }
        for (size_t i = 0u; i < out.tiles.size(); ++i) {
            if (shallow_mark[i] != 0u) {
                out.tiles[i].terrain = TileTerrain::ShallowWater;
            }
        }
    } else if (preset.style == MapStyle::HillAndDale && min_dim >= 32) {
        const int32_t r_inner = (min_dim * 21) / 100;
        const int32_t r_outer = (min_dim * 25) / 100;
        const int32_t r_inner2 = r_inner * r_inner;
        const int32_t r_outer2 = r_outer * r_outer;

        std::vector<uint16_t> ramp_dirs = player_angles;
        while (ramp_dirs.size() < 4u) {
            ramp_dirs.push_back(static_cast<uint16_t>(base_brad + static_cast<uint16_t>(ramp_dirs.size() * 16384u)));
        }
        const uint16_t ramp_tol = 2600u;

        for (int32_t y = 0; y < H; ++y) {
            for (int32_t x = 0; x < W; ++x) {
                const int32_t d2 = static_cast<int32_t>(dist2_i32(x, y, cx, cy));
                GeneratedTile& t = out.at_mut(static_cast<uint16_t>(x), static_cast<uint16_t>(y));
                if (d2 <= r_inner2) {
                    t.terrain = TileTerrain::Land;
                    t.elevation = preset.center_elevation;
                } else if (d2 <= r_outer2) {
                    const uint16_t ang = aoa::math::atan2_brad(y - cy, x - cx);
                    if (is_angle_near_list(ang, ramp_dirs, ramp_tol)) {
                        t.terrain = TileTerrain::Ramp;
                        t.elevation = static_cast<uint8_t>((preset.base_elevation + preset.center_elevation) / 2u);
                        prot[idx_of(map_w, x, y)] = 1u;
                    } else {
                        t.terrain = TileTerrain::Cliff;
                        t.elevation = preset.base_elevation;
                        prot[idx_of(map_w, x, y)] = 1u;
                    }
                } else {
                    t.terrain = TileTerrain::Land;
                    t.elevation = preset.base_elevation;
                }
            }
        }
    } else if (preset.style == MapStyle::KingOfTheHill && min_dim >= 32) {
        const int32_t r_inner = (min_dim * 14) / 100;
        const int32_t r_outer = (min_dim * 18) / 100;
        const int32_t r_inner2 = r_inner * r_inner;
        const int32_t r_outer2 = r_outer * r_outer;

        std::vector<uint16_t> ramp_dirs;
        for (uint32_t k = 0u; k < 4u; ++k) {
            ramp_dirs.push_back(static_cast<uint16_t>(base_brad + static_cast<uint16_t>(k * 16384u)));
        }
        const uint16_t ramp_tol = 3000u;

        for (int32_t y = 0; y < H; ++y) {
            for (int32_t x = 0; x < W; ++x) {
                const int32_t d2 = static_cast<int32_t>(dist2_i32(x, y, cx, cy));
                GeneratedTile& t = out.at_mut(static_cast<uint16_t>(x), static_cast<uint16_t>(y));
                if (d2 <= r_inner2) {
                    t.terrain = TileTerrain::Land;
                    t.elevation = preset.center_elevation;
                } else if (d2 <= r_outer2) {
                    const uint16_t ang = aoa::math::atan2_brad(y - cy, x - cx);
                    if (is_angle_near_list(ang, ramp_dirs, ramp_tol)) {
                        t.terrain = TileTerrain::Ramp;
                        t.elevation = static_cast<uint8_t>((preset.base_elevation + preset.center_elevation) / 2u);
                        prot[idx_of(map_w, x, y)] = 1u;
                    } else {
                        t.terrain = TileTerrain::Cliff;
                        t.elevation = preset.center_elevation;
                        prot[idx_of(map_w, x, y)] = 1u;
                    }
                } else {
                    t.terrain = TileTerrain::Land;
                    t.elevation = preset.base_elevation;
                }
            }
        }
    }

    // Clear and protect every player's 4x4 TC + 2-tile safety margin
    for (uint32_t p = 0u; p < player_count; ++p) {
        const PlayerStart& ps = out.player_starts[p];
        const int32_t tx = static_cast<int32_t>(ps.tc_x);
        const int32_t ty = static_cast<int32_t>(ps.tc_y);
        const int32_t margin = (W >= 24 && H >= 24) ? 2 : 0;
        clear_land_rect(out, tx - margin, ty - margin, tx + 3 + margin, ty + 3 + margin, tc_elev);
        mark_protected_rect(out, prot, tx - margin, ty - margin, tx + 3 + margin, ty + 3 + margin);
    }

    // Protect center objective pads and place Sacred Sites / Trade Posts / Relics
    if (min_dim >= 32) {
        // Sacred Sites
        const uint8_t ss_count = preset.sacred_site_count;
        for (uint8_t i = 0u; i < ss_count; ++i) {
            int32_t sx = cx;
            int32_t sy = cy;
            if (ss_count > 1u) {
                const uint16_t ang = static_cast<uint16_t>(
                    base_brad + 8192u + static_cast<uint16_t>((static_cast<uint32_t>(i) * 65536u) / ss_count));
                const int32_t rad = (preset.style == MapStyle::Archipelago) ? max_i32(2, (min_dim * 6) / 100)
                                                                            : max_i32(4, (min_dim * 12) / 100);
                polar_point(cx, cy, rad, rad, ang, sx, sy);
            }
            sx = clamp_i32(sx, 2, W - 3);
            sy = clamp_i32(sy, 2, H - 3);
            const uint8_t elev = out.at(static_cast<uint16_t>(sx), static_cast<uint16_t>(sy)).elevation;
            clear_land_rect(out, sx - 1, sy - 1, sx + 1, sy + 1, elev);
            mark_protected_rect(out, prot, sx - 1, sy - 1, sx + 1, sy + 1);
            out.spawns.push_back(GeneratedSpawn{
                SpawnKind::SacredSite, static_cast<uint16_t>(sx), static_cast<uint16_t>(sy), 255u
            });
        }

        // Trade Posts
        const uint8_t tp_count = preset.trade_post_count;
        for (uint8_t i = 0u; i < tp_count; ++i) {
            const uint16_t ang = static_cast<uint16_t>(
                base_brad + 16384u + static_cast<uint16_t>((static_cast<uint32_t>(i) * 65536u) / max_i32(1, tp_count)));
            int32_t tx = cx;
            int32_t ty = cy;
            const int32_t rad = (preset.style == MapStyle::Archipelago) ? max_i32(3, (min_dim * 9) / 100)
                                                                        : max_i32(6, (min_dim * 41) / 100);
            polar_point(cx, cy, rad, rad, ang, tx, ty);
            tx = clamp_i32(tx, 2, W - 3);
            ty = clamp_i32(ty, 2, H - 3);
            const uint8_t elev = out.at(static_cast<uint16_t>(tx), static_cast<uint16_t>(ty)).elevation;
            clear_land_rect(out, tx - 1, ty - 1, tx + 1, ty + 1, elev);
            mark_protected_rect(out, prot, tx - 1, ty - 1, tx + 1, ty + 1);
            out.spawns.push_back(GeneratedSpawn{
                SpawnKind::TradePost, static_cast<uint16_t>(tx), static_cast<uint16_t>(ty), 255u
            });
        }

        // Relics
        const uint8_t relic_cnt = preset.relic_count;
        for (uint8_t i = 0u; i < relic_cnt; ++i) {
            const uint16_t ang = static_cast<uint16_t>(
                base_brad + 4096u + static_cast<uint16_t>((static_cast<uint32_t>(i) * 65536u) / max_i32(1, relic_cnt)));
            int32_t rx = cx;
            int32_t ry = cy;
            const int32_t rad = (preset.style == MapStyle::Archipelago) ? max_i32(2, (min_dim * 7) / 100)
                                                                        : max_i32(5, (min_dim * 22) / 100);
            polar_point(cx, cy, rad, rad, ang, rx, ry);
            rx = clamp_i32(rx, 2, W - 3);
            ry = clamp_i32(ry, 2, H - 3);
            int32_t fx = rx;
            int32_t fy = ry;
            if (!find_nearest_free_land(out, prot, rx, ry, 10, fx, fy)) {
                const uint8_t elev = out.at(static_cast<uint16_t>(rx), static_cast<uint16_t>(ry)).elevation;
                clear_land_rect(out, rx, ry, rx, ry, elev);
                fx = rx;
                fy = ry;
            }
            mark_protected_rect(out, prot, fx - 1, fy - 1, fx + 1, fy + 1);
            out.spawns.push_back(GeneratedSpawn{
                SpawnKind::Relic, static_cast<uint16_t>(fx), static_cast<uint16_t>(fy), 255u
            });
        }
    }

    // DryArabia & KingOfTheHill extra decorative cliffs (non-blocking flanks)
    if ((preset.style == MapStyle::DryArabia || preset.style == MapStyle::KingOfTheHill) &&
        preset.cliff_count > 0u && min_dim >= 48) {
        const uint8_t cc = preset.cliff_count;
        for (uint8_t i = 0u; i < cc; ++i) {
            const uint16_t ang = static_cast<uint16_t>(
                base_brad + 8192u + static_cast<uint16_t>((static_cast<uint32_t>(i) * 65536u) / cc));
            int32_t rx = cx;
            int32_t ry = cy;
            polar_point(cx, cy, (min_dim * 24) / 100, (min_dim * 24) / 100, ang, rx, ry);
            for (int32_t k = -2; k <= 2; ++k) {
                int32_t ox = 0;
                int32_t oy = 0;
                rotate_offset(0, k, ang, ox, oy);
                const int32_t tx = rx + ox;
                const int32_t ty = ry + oy;
                if (is_tile_free_land(out, prot, tx, ty)) {
                    GeneratedTile& t = out.at_mut(static_cast<uint16_t>(tx), static_cast<uint16_t>(ty));
                    t.terrain = TileTerrain::Cliff;
                    t.elevation = static_cast<uint8_t>(t.elevation + 2u);
                }
            }
        }
    }

    // 3. Stealth Forest groves
    if (preset.stealth_grove_count > 0u && min_dim >= 32) {
        const uint8_t sg = preset.stealth_grove_count;
        for (uint8_t i = 0u; i < sg; ++i) {
            const uint16_t ang = static_cast<uint16_t>(
                base_brad + 12288u + static_cast<uint16_t>((static_cast<uint32_t>(i) * 65536u) / sg));
            int32_t gx = cx;
            int32_t gy = cy;
            int32_t rad = max_i32(4, (min_dim * 19) / 100);
            if (preset.style == MapStyle::Archipelago) {
                rad = max_i32(2, (min_dim * 7) / 100);
            } else if (preset.style == MapStyle::HillAndDale) {
                rad = max_i32(3, (min_dim * 13) / 100);
            }
            polar_point(cx, cy, rad, rad, ang, gx, gy);
            place_stealth_grove(out, prot, gx, gy, (min_dim >= 104) ? 3 : 2);
        }
    }

    // 4. Per-player starting resources & sheep/deer/boar (symmetrical)
    if (min_dim >= 24) {
        for (uint32_t p = 0u; p < player_count; ++p) {
            const PlayerStart& ps = out.player_starts[p];
            const int32_t tcx = static_cast<int32_t>(ps.tc_x) + 2;
            const int32_t tcy = static_cast<int32_t>(ps.tc_y) + 2;
            const uint16_t ang = player_angles[p];

            int32_t ox = 0;
            int32_t oy = 0;

            // Berries: 6 bushes at offset (+5, +4) rotated by player angle
            rotate_offset(5, 4, ang, ox, oy);
            place_resource_cluster(out, prot, tcx + ox, tcy + oy,
                                   static_cast<int32_t>(preset.starting_berries_per_player), 2,
                                   TileResourceType::BerryBush, 250u);

            // Starting Gold: 4 tiles at offset (+4, -5)
            rotate_offset(4, -5, ang, ox, oy);
            place_resource_cluster(out, prot, tcx + ox, tcy + oy, 4, 2,
                                   TileResourceType::GoldMine, 1000u);

            // Starting Stone: 4 tiles at offset (-4, +6)
            rotate_offset(-4, 6, ang, ox, oy);
            place_resource_cluster(out, prot, tcx + ox, tcy + oy, 4, 2,
                                   TileResourceType::StoneMine, 600u);

            // Starting Woodline (behind TC): 14 trees at offset (+8, -1) and (+7, +5)
            rotate_offset(8, -1, ang, ox, oy);
            place_resource_cluster(out, prot, tcx + ox, tcy + oy, 14, 3,
                                   TileResourceType::Tree, 150u);

            // Starting Sheep: placed near TC in clear ring
            for (uint8_t s = 0u; s < preset.starting_sheep_per_player; ++s) {
                const uint16_t sang = static_cast<uint16_t>(ang + static_cast<uint16_t>(s * 8192u));
                int32_t sx = 0;
                int32_t sy = 0;
                polar_point(tcx, tcy, 4, 4, sang, sx, sy);
                int32_t fx = sx;
                int32_t fy = sy;
                if (find_nearest_free_land(out, prot, sx, sy, 4, fx, fy) ||
                    out.in_bounds(sx, sy)) {
                    if (!find_nearest_free_land(out, prot, sx, sy, 4, fx, fy)) {
                        fx = clamp_i32(tcx + 3, 0, W - 1);
                        fy = clamp_i32(tcy, 0, H - 1);
                    }
                    out.spawns.push_back(GeneratedSpawn{
                        SpawnKind::Sheep, static_cast<uint16_t>(fx), static_cast<uint16_t>(fy),
                        static_cast<uint8_t>(p)
                    });
                }
            }

            if (min_dim >= 64) {
                // Starting Deer herd (3 deer)
                rotate_offset(2, 9, ang, ox, oy);
                for (int32_t d = 0; d < 3; ++d) {
                    int32_t fx = 0;
                    int32_t fy = 0;
                    if (find_nearest_free_land(out, prot, tcx + ox + d, tcy + oy, 5, fx, fy)) {
                        out.spawns.push_back(GeneratedSpawn{
                            SpawnKind::Deer, static_cast<uint16_t>(fx), static_cast<uint16_t>(fy), 255u
                        });
                    }
                }
                // Starting Boar (1)
                if (preset.neutral_boars > 0u) {
                    rotate_offset(-2, -9, ang, ox, oy);
                    int32_t fx = 0;
                    int32_t fy = 0;
                    if (find_nearest_free_land(out, prot, tcx + ox, tcy + oy, 5, fx, fy)) {
                        out.spawns.push_back(GeneratedSpawn{
                            SpawnKind::Boar, static_cast<uint16_t>(fx), static_cast<uint16_t>(fy), 255u
                        });
                    }
                }
            }
        }
    }

    // 5. Neutral Forests, Gold, Stone, Deer, Boars
    if (min_dim >= 48) {
        const auto place_neutral_ring = [&](uint8_t count, int32_t pct_rad, uint16_t ang_off,
                                            int32_t cluster_sz, int32_t cluster_rad,
                                            TileResourceType rtype, uint16_t amt) {
            if (count == 0u) return;
            for (uint8_t i = 0u; i < count; ++i) {
                const uint16_t ang = static_cast<uint16_t>(
                    base_brad + ang_off + static_cast<uint16_t>((static_cast<uint32_t>(i) * 65536u) / count));
                int32_t nx = cx;
                int32_t ny = cy;
                polar_point(cx, cy, (W * pct_rad) / 100, (H * pct_rad) / 100, ang, nx, ny);
                place_resource_cluster(out, prot, nx, ny, cluster_sz, cluster_rad, rtype, amt);
            }
        };

        place_neutral_ring(preset.neutral_forest_clusters, 27, 4096u, 18, 3, TileResourceType::Tree, 150u);
        const int32_t gold_pct = (preset.style == MapStyle::KingOfTheHill) ? 10 : 25;
        const int32_t stone_pct = (preset.style == MapStyle::KingOfTheHill) ? 11 : 28;
        place_neutral_ring(preset.neutral_gold_clusters, gold_pct, 10240u, 6, 2, TileResourceType::GoldMine, 2000u);
        place_neutral_ring(preset.neutral_stone_clusters, stone_pct, 22528u, 5, 2, TileResourceType::StoneMine, 1200u);

        for (uint8_t i = 0u; i < preset.neutral_deer_herds; ++i) {
            const uint16_t ang = static_cast<uint16_t>(
                base_brad + 18432u + static_cast<uint16_t>((static_cast<uint32_t>(i) * 65536u) / max_i32(1, preset.neutral_deer_herds)));
            int32_t nx = cx;
            int32_t ny = cy;
            polar_point(cx, cy, (W * 20) / 100, (H * 20) / 100, ang, nx, ny);
            for (int32_t d = 0; d < 4; ++d) {
                int32_t fx = 0;
                int32_t fy = 0;
                if (find_nearest_free_land(out, prot, nx + (d % 2), ny + (d / 2), 6, fx, fy)) {
                    out.spawns.push_back(GeneratedSpawn{
                        SpawnKind::Deer, static_cast<uint16_t>(fx), static_cast<uint16_t>(fy), 255u
                    });
                }
            }
        }
    }

    // 6. Fish nodes on ShallowWater / DeepWater + coast_buildable computation
    for (int32_t y = 0; y < H; ++y) {
        for (int32_t x = 0; x < W; ++x) {
            GeneratedTile& t = out.at_mut(static_cast<uint16_t>(x), static_cast<uint16_t>(y));
            if (t.terrain == TileTerrain::Land) {
                bool adj_water = false;
                for (int32_t dy = -1; dy <= 1 && !adj_water; ++dy) {
                    for (int32_t dx = -1; dx <= 1; ++dx) {
                        if (dx == 0 && dy == 0) continue;
                        const int32_t nx = x + dx;
                        const int32_t ny = y + dy;
                        if (out.in_bounds(nx, ny)) {
                            const TileTerrain nt = out.at(static_cast<uint16_t>(nx), static_cast<uint16_t>(ny)).terrain;
                            if (nt == TileTerrain::ShallowWater || nt == TileTerrain::DeepWater) {
                                adj_water = true;
                                break;
                            }
                        }
                    }
                }
                t.coast_buildable = adj_water;
            } else if (t.terrain == TileTerrain::ShallowWater) {
                if ((x % 7 == 0) && (y % 7 == 0) && rng.range_u32(3u) == 0u) {
                    t.resource_type = TileResourceType::FishShore;
                    t.resource_amount = 1000u;
                }
            } else if (t.terrain == TileTerrain::DeepWater) {
                if ((x % 9 == 0) && (y % 9 == 0) && rng.range_u32(2u) == 0u) {
                    t.resource_type = TileResourceType::FishDeep;
                    t.resource_amount = 2000u;
                }
            }
        }
    }

    // Consume deterministic RNG jitter slightly based on seed so even small maps stay seed-sensitive
    (void)rng.next_u64();

    return true;
}

} // namespace sim
} // namespace aoa
