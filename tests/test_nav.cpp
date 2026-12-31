#include "core/math/fixed32.hpp"
#include "core/math/isqrt64.hpp"
#include "core/nav/flow_field.hpp"
#include "core/nav/nav_grid.hpp"
#include "core/nav/nav_types.hpp"
#include "core/nav/steering.hpp"

#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

using aoa::math::Fixed32;
using aoa::math::isqrt64;
using aoa::nav::FlowDir;
using aoa::nav::FlowFieldCache;
using aoa::nav::NavAgent;
using aoa::nav::NavGrid;
using aoa::nav::NavLayer;
using aoa::nav::PortalLink;
using aoa::nav::SpatialHashGrid;
using aoa::nav::SteerOutput;

int g_failures = 0;

void check_impl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, line, expr);
        ++g_failures;
    }
}

#define EXPECT(cond) check_impl(static_cast<bool>(cond), #cond, __LINE__)

uint64_t dist2_raw(Fixed32 ax, Fixed32 ay, Fixed32 bx, Fixed32 by) {
    const int64_t dx = static_cast<int64_t>(ax.raw()) - static_cast<int64_t>(bx.raw());
    const int64_t dy = static_cast<int64_t>(ay.raw()) - static_cast<int64_t>(by.raw());
    return static_cast<uint64_t>(dx * dx) + static_cast<uint64_t>(dy * dy);
}

int64_t dist_raw(Fixed32 ax, Fixed32 ay, Fixed32 bx, Fixed32 by) {
    return static_cast<int64_t>(isqrt64(dist2_raw(ax, ay, bx, by)));
}

void fill_grid(NavGrid& grid, uint16_t w, uint16_t h, uint8_t flags) {
    grid.reset(w, h);
    for (uint16_t y = 0; y < h; ++y) {
        for (uint16_t x = 0; x < w; ++x) {
            grid.set_tile_flags(x, y, flags);
        }
    }
}

void step_agents(const NavGrid& grid,
                 FlowFieldCache& cache,
                 SpatialHashGrid& spatial,
                 std::vector<NavAgent>& agents,
                 uint32_t tick,
                 uint32_t tick_hz = aoa::nav::kDefaultTickHz) {
    std::vector<SteerOutput> outputs;
    aoa::nav::compute_all_steering(grid, cache, spatial, agents, outputs, tick, tick_hz);
    const int64_t stall_thresh = Fixed32::from_ratio(1, 32).raw();

    for (size_t i = 0; i < agents.size(); ++i) {
        NavAgent& ag = agents[i];
        const SteerOutput& out = outputs[i];
        const Fixed32 old_x = ag.x;
        const Fixed32 old_y = ag.y;

        if (out.transition_layer) {
            ag.layer = out.next_layer;
            ag.x = Fixed32::from_int(out.portal_dst_x) + Fixed32::half();
            ag.y = Fixed32::from_int(out.portal_dst_y) + Fixed32::half();
            ag.stall_ticks = 0u;
            ag.yield_ticks = 0u;
            continue;
        }

        ag.x += out.vx;
        ag.y += out.vy;
        ag.yield_ticks = out.next_yield_ticks;
        ag.yield_side = out.next_yield_side;

        const Fixed32 goal_cx = Fixed32::from_int(ag.goal_x) + Fixed32::half();
        const Fixed32 goal_cy = Fixed32::from_int(ag.goal_y) + Fixed32::half();
        const int64_t goal_dist = dist_raw(ag.x, ag.y, goal_cx, goal_cy);
        const int64_t moved = dist_raw(old_x, old_y, ag.x, ag.y);

        if (ag.layer != ag.goal_layer || goal_dist > Fixed32::half().raw()) {
            if (moved < stall_thresh) {
                if (ag.stall_ticks < UINT16_MAX) {
                    ++ag.stall_ticks;
                }
            } else {
                ag.stall_ticks = 0u;
            }
        } else {
            ag.stall_ticks = 0u;
        }
    }
}

void test_layers_chunks_and_localized_invalidation() {
    NavGrid grid;
    grid.reset(256u, 256u);
    EXPECT(grid.width() == 256u);
    EXPECT(grid.height() == 256u);

    // Out-of-bounds is never passable.
    EXPECT(!grid.is_passable(256u, 0u, NavLayer::Land, 0xFFu));
    EXPECT(!grid.is_passable(0u, 256u, NavLayer::Water, 0xFFu));

    // Set up 3-layer test tiles.
    grid.set_tile_flags(10u, 10u, aoa::nav::TILE_PASS_LAND);
    grid.set_tile_flags(11u, 10u, aoa::nav::TILE_PASS_WATER);
    grid.set_tile_flags(12u, 10u, aoa::nav::TILE_PASS_WALL_TOP);
    grid.set_tile_flags(13u, 10u,
                        aoa::nav::TILE_PASS_LAND | aoa::nav::TILE_PASS_WATER | aoa::nav::TILE_IS_SHALLOW);

    EXPECT(grid.is_passable(10u, 10u, NavLayer::Land, 0xFFu));
    EXPECT(!grid.is_passable(10u, 10u, NavLayer::Water, 0xFFu));
    EXPECT(!grid.is_passable(10u, 10u, NavLayer::WallTop, 0xFFu));

    EXPECT(!grid.is_passable(11u, 10u, NavLayer::Land, 0xFFu));
    EXPECT(grid.is_passable(11u, 10u, NavLayer::Water, 0xFFu));
    EXPECT(!grid.is_passable(11u, 10u, NavLayer::WallTop, 0xFFu));

    EXPECT(!grid.is_passable(12u, 10u, NavLayer::Land, 0xFFu));
    EXPECT(!grid.is_passable(12u, 10u, NavLayer::Water, 0xFFu));
    EXPECT(grid.is_passable(12u, 10u, NavLayer::WallTop, 0xFFu));

    // Shallow crossing is passable by both Land and Water.
    EXPECT(grid.is_passable(13u, 10u, NavLayer::Land, 0xFFu));
    EXPECT(grid.is_passable(13u, 10u, NavLayer::Water, 0xFFu));

    // Build an isolated walkable Land arena strictly inside chunks (8,8)..(10,10):
    // tiles [128..175] x [128..175] enclosed by an unwalkable boundary (default 0 flags).
    grid.reset(256u, 256u);
    for (uint16_t y = 130u; y <= 170u; ++y) {
        for (uint16_t x = 130u; x <= 170u; ++x) {
            grid.set_tile_flags(x, y, aoa::nav::TILE_PASS_LAND);
        }
    }
    // Also make chunk (0,0) walkable separately so Dijkstra in (8..10) never touches (0,0).
    for (uint16_t y = 1u; y <= 10u; ++y) {
        for (uint16_t x = 1u; x <= 10u; ++x) {
            grid.set_tile_flags(x, y, aoa::nav::TILE_PASS_LAND);
        }
    }

    const uint32_t ver_c00_before = grid.chunk_version(0u, 0u);
    const uint32_t ver_c99_before = grid.chunk_version(9u, 9u);
    const uint32_t terr_before = grid.terrain_version();

    FlowFieldCache cache;
    const uint32_t* cost0 = cache.acquire_cost_field(
        grid, 150u, 150u, NavLayer::Land, 0x01u, false, 1u, NavLayer::Land);
    EXPECT(cost0 != nullptr);
    EXPECT(cache.cache_misses() == 1u);
    EXPECT(cache.cache_hits() == 0u);

    // Goal cost is 0; neighbor cost is 10; diagonal cost is 14; chunk (0,0) unreachable.
    EXPECT(cost0[150u * 256u + 150u] == 0u);
    EXPECT(cost0[150u * 256u + 151u] == 10u);
    EXPECT(cost0[151u * 256u + 151u] == 14u);
    EXPECT(cost0[5u * 256u + 5u] == aoa::nav::kNavUnreachable);

    // Repeated query is a cache hit.
    const uint32_t* cost1 = cache.acquire_cost_field(
        grid, 150u, 150u, NavLayer::Land, 0x01u, false, 2u, NavLayer::Land);
    EXPECT(cost1 == cost0);
    EXPECT(cache.cache_hits() == 1u);
    EXPECT(cache.cache_misses() == 1u);

    // Mutate a tile in chunk (0,0): must increment chunk (0,0) & terrain_version, NOT chunk (9,9),
    // and MUST NOT invalidate the cached flow field whose touched chunks are in (8,8)..(10,10).
    grid.set_tile_flags(4u, 4u, 0u);
    EXPECT(grid.chunk_version(0u, 0u) > ver_c00_before);
    EXPECT(grid.chunk_version(9u, 9u) == ver_c99_before);
    EXPECT(grid.terrain_version() > terr_before);

    const uint32_t* cost2 = cache.acquire_cost_field(
        grid, 150u, 150u, NavLayer::Land, 0x01u, false, 3u, NavLayer::Land);
    EXPECT(cost2 == cost0);
    EXPECT(cache.cache_hits() == 2u);
    EXPECT(cache.cache_misses() == 1u);

    // Now block a tile inside chunk (9,9) -> must invalidate the cached flow field.
    grid.set_tile_flags(151u, 150u, 0u);
    EXPECT(grid.chunk_version(9u, 9u) > ver_c99_before);

    const uint32_t* cost3 = cache.acquire_cost_field(
        grid, 150u, 150u, NavLayer::Land, 0x01u, false, 4u, NavLayer::Land);
    EXPECT(cost3 != nullptr);
    EXPECT(cache.cache_misses() == 2u);
    EXPECT(cost3[150u * 256u + 151u] == aoa::nav::kNavUnreachable);
    // Corner-clipping check: blocking (151,150) and (150,151) prevents diagonal jump to (151,151).
    grid.set_tile_flags(150u, 151u, 0u);
    const uint32_t* cost4 = cache.acquire_cost_field(
        grid, 150u, 150u, NavLayer::Land, 0x01u, false, 5u, NavLayer::Land);
    EXPECT(cost4 != nullptr);
    EXPECT(cache.cache_misses() == 3u);
    // Must go around via (149,150)->(149,151)->(149,152)->(150,152)->(151,152)->(151,151) or diagonal steps,
    // strictly greater than direct diagonal cost 14.
    EXPECT(cost4[151u * 256u + 151u] > 14u);
    EXPECT(cost4[151u * 256u + 151u] < aoa::nav::kNavUnreachable);

    // Water layer separation check on a smaller grid.
    NavGrid water_grid;
    water_grid.reset(32u, 32u);
    for (uint16_t y = 0; y < 32u; ++y) {
        for (uint16_t x = 0; x < 32u; ++x) {
            if (x < 16u) {
                water_grid.set_tile_flags(x, y, aoa::nav::TILE_PASS_LAND);
            } else if (x == 16u && y == 16u) {
                water_grid.set_tile_flags(x, y, aoa::nav::TILE_PASS_WATER);
            } else {
                water_grid.set_tile_flags(x, y, aoa::nav::TILE_PASS_WATER);
            }
        }
    }
    FlowFieldCache water_cache;
    const uint32_t* wcost = water_cache.acquire_cost_field(
        water_grid, 24u, 16u, NavLayer::Water, 0xFFu, false, 1u, NavLayer::Water);
    EXPECT(wcost != nullptr);
    EXPECT(wcost[16u * 32u + 20u] == 40u);
    EXPECT(wcost[16u * 32u + 10u] == aoa::nav::kNavUnreachable);
}

void test_gate_owner_mask_and_toggle_invalidation() {
    NavGrid grid;
    fill_grid(grid, 64u, 64u, aoa::nav::TILE_PASS_LAND);

    // Vertical wall at x = 20 from y = 0..24, with a gate owned by player 0 at (20, 10)
    // and an open detour around y = 25..63.
    for (uint16_t y = 0; y <= 24u; ++y) {
        grid.set_tile_flags(20u, y, 0u);
    }
    grid.set_tile_flags(20u, 10u, aoa::nav::TILE_PASS_LAND);
    grid.set_gate(20u, 10u, true, true, 0u);

    // Player 0 (mask 0x01) and Ally (mask 0x05) can pass open player-0 gate; enemy (mask 0x02) cannot.
    EXPECT(grid.is_passable(20u, 10u, NavLayer::Land, 0x01u));
    EXPECT(grid.is_passable(20u, 10u, NavLayer::Land, 0x05u));
    EXPECT(!grid.is_passable(20u, 10u, NavLayer::Land, 0x02u));
    EXPECT(grid.gate_owner(20u, 10u) == 0u);

    FlowFieldCache cache;
    const uint16_t goal_x = 22u;
    const uint16_t goal_y = 10u;

    // Allied flow field routes directly through (20,10): distance from (18,10) to (22,10) is 40.
    const uint32_t* ally_cost = cache.acquire_cost_field(
        grid, goal_x, goal_y, NavLayer::Land, 0x05u, false, 1u, NavLayer::Land);
    EXPECT(ally_cost != nullptr);
    EXPECT(ally_cost[10u * 64u + 20u] == 20u);
    EXPECT(ally_cost[10u * 64u + 18u] == 40u);

    FlowDir ally_dir = cache.sample_dir(
        grid, 19u, 10u, NavLayer::Land, goal_x, goal_y, NavLayer::Land, 0x05u, false, 2u);
    EXPECT(ally_dir.dx == 1 && ally_dir.dy == 0);

    // Enemy flow field uses a separate cache key (gate_owner_mask = 0x02) and routes around y=25.
    const uint32_t misses_before_enemy = static_cast<uint32_t>(cache.cache_misses());
    const uint32_t* enemy_cost = cache.acquire_cost_field(
        grid, goal_x, goal_y, NavLayer::Land, 0x02u, false, 3u, NavLayer::Land);
    EXPECT(enemy_cost != nullptr);
    EXPECT(cache.cache_misses() == misses_before_enemy + 1u);
    EXPECT(enemy_cost[10u * 64u + 20u] == aoa::nav::kNavUnreachable);
    EXPECT(enemy_cost[10u * 64u + 18u] > 200u);
    EXPECT(enemy_cost[10u * 64u + 18u] < aoa::nav::kNavUnreachable);

    FlowDir enemy_dir = cache.sample_dir(
        grid, 19u, 10u, NavLayer::Land, goal_x, goal_y, NavLayer::Land, 0x02u, false, 4u);
    EXPECT(enemy_dir.dy > 0); // steers south toward detour at y=25, never into (20,10)

    // Toggling the gate closed immediately increments gate_version & invalidates allied field.
    const uint32_t gv_before = grid.gate_version();
    const uint32_t misses_before_toggle = static_cast<uint32_t>(cache.cache_misses());
    grid.set_gate(20u, 10u, true, false, 0u);
    EXPECT(grid.gate_version() > gv_before);
    EXPECT(!grid.is_passable(20u, 10u, NavLayer::Land, 0x05u));

    const uint32_t* ally_closed_cost = cache.acquire_cost_field(
        grid, goal_x, goal_y, NavLayer::Land, 0x05u, false, 5u, NavLayer::Land);
    EXPECT(ally_closed_cost != nullptr);
    EXPECT(cache.cache_misses() == misses_before_toggle + 1u);
    EXPECT(ally_closed_cost[10u * 64u + 20u] == aoa::nav::kNavUnreachable);
    EXPECT(ally_closed_cost[10u * 64u + 18u] > 200u);

    // Re-opening gate immediately invalidates again and restores direct passage.
    const uint32_t misses_before_reopen = static_cast<uint32_t>(cache.cache_misses());
    grid.set_gate(20u, 10u, true, true, 0u);
    const uint32_t* ally_reopen_cost = cache.acquire_cost_field(
        grid, goal_x, goal_y, NavLayer::Land, 0x05u, false, 6u, NavLayer::Land);
    EXPECT(ally_reopen_cost != nullptr);
    EXPECT(cache.cache_misses() == misses_before_reopen + 1u);
    EXPECT(ally_reopen_cost[10u * 64u + 18u] == 40u);
}

void test_cross_layer_portals_and_invalidation() {
    NavGrid grid;
    fill_grid(grid, 64u, 64u, aoa::nav::TILE_PASS_LAND);

    // Build a Stone Wall strip at y = 10, x = 8..24: walkable ONLY on WallTop, impassable on Land.
    for (uint16_t x = 8u; x <= 24u; ++x) {
        grid.set_tile_flags(x, 10u, aoa::nav::TILE_PASS_WALL_TOP);
    }

    // Add Stone Ramp / Tower portal for player 0 at (8, 11) Land <-> (8, 10) WallTop.
    const uint32_t pv0 = grid.portal_version();
    grid.add_portal_link(8u, 11u, NavLayer::Land, 8u, 10u, NavLayer::WallTop, 0x01u);
    EXPECT(grid.portal_version() > pv0);
    EXPECT(grid.portals().size() == 1u);

    EXPECT(grid.find_portal(8u, 11u, NavLayer::Land, 0x01u) != nullptr);
    EXPECT(grid.find_portal(8u, 11u, NavLayer::Land, 0x02u) == nullptr);
    EXPECT(grid.find_portal(8u, 10u, NavLayer::WallTop, 0x01u) != nullptr);

    FlowFieldCache cache;
    const uint16_t wall_goal_x = 18u;
    const uint16_t wall_goal_y = 10u;

    // allow_portals = false: Land tiles cannot reach WallTop goal (no Land cost field built;
    // sampling from Land emits no movement and no portal).
    const uint32_t* no_portal_land = cache.acquire_cost_field(
        grid, wall_goal_x, wall_goal_y, NavLayer::WallTop, 0x01u, false, 1u, NavLayer::Land);
    EXPECT(no_portal_land == nullptr);
    const FlowDir no_portal_dir = cache.sample_dir(
        grid, 8u, 11u, NavLayer::Land, wall_goal_x, wall_goal_y, NavLayer::WallTop, 0x01u, false, 1u);
    EXPECT(no_portal_dir.dx == 0 && no_portal_dir.dy == 0 && !no_portal_dir.use_portal);

    // allow_portals = true: Land unit reaches WallTop via portal (8,11)->(8,10)->(18,10).
    // Cost: 100 along WallTop (10 tiles) + 10 portal crossing = 110.
    const uint32_t* portal_land = cache.acquire_cost_field(
        grid, wall_goal_x, wall_goal_y, NavLayer::WallTop, 0x01u, true, 2u, NavLayer::Land);
    EXPECT(portal_land != nullptr);
    EXPECT(portal_land[11u * 64u + 8u] == 110u);

    const FlowDir at_ramp = cache.sample_dir(
        grid, 8u, 11u, NavLayer::Land, wall_goal_x, wall_goal_y, NavLayer::WallTop, 0x01u, true, 3u);
    EXPECT(at_ramp.use_portal);
    EXPECT(at_ramp.portal_target_layer == NavLayer::WallTop);
    EXPECT(at_ramp.portal_dst_x == 8u && at_ramp.portal_dst_y == 10u);

    // Also cache a disjoint allow_portals = false field in chunk (3,3) (tiles 48..63) surrounded by walls.
    for (uint16_t i = 48u; i <= 63u; ++i) {
        grid.set_tile_flags(48u, i, 0u);
        grid.set_tile_flags(i, 48u, 0u);
    }
    const uint32_t* disjoint_no_portal = cache.acquire_cost_field(
        grid, 56u, 56u, NavLayer::Land, 0x01u, false, 4u, NavLayer::Land);
    EXPECT(disjoint_no_portal != nullptr);

    // Dock a Siege Tower at (17, 11) Land <-> (17, 10) WallTop (accessible to attacker 0x02 and 0x01).
    const uint32_t misses_before_dock = static_cast<uint32_t>(cache.cache_misses());
    const uint32_t pv1 = grid.portal_version();
    grid.add_portal_link(17u, 11u, NavLayer::Land, 17u, 10u, NavLayer::WallTop, 0xFFu);
    EXPECT(grid.portal_version() > pv1);

    // Disjoint allow_portals = false field must still be a cache hit!
    const uint32_t* disjoint_still_cached = cache.acquire_cost_field(
        grid, 56u, 56u, NavLayer::Land, 0x01u, false, 5u, NavLayer::Land);
    EXPECT(disjoint_still_cached == disjoint_no_portal);
    EXPECT(cache.cache_misses() == misses_before_dock);

    // allow_portals = true field MUST be invalidated by portal_version() change and route via (17,11)!
    const uint32_t* portal_land_updated = cache.acquire_cost_field(
        grid, wall_goal_x, wall_goal_y, NavLayer::WallTop, 0x01u, true, 6u, NavLayer::Land);
    EXPECT(portal_land_updated != nullptr);
    EXPECT(cache.cache_misses() == misses_before_dock + 1u);
    EXPECT(portal_land_updated[11u * 64u + 17u] == 20u); // 10 portal + 10 along wall to (18,10)

    const FlowDir at_siege = cache.sample_dir(
        grid, 17u, 11u, NavLayer::Land, wall_goal_x, wall_goal_y, NavLayer::WallTop, 0x01u, true, 7u);
    EXPECT(at_siege.use_portal);
    EXPECT(at_siege.portal_target_layer == NavLayer::WallTop);
    EXPECT(at_siege.portal_dst_x == 17u && at_siege.portal_dst_y == 10u);

    // Verify steering emits transition_layer when an agent stands on a portal tile.
    SpatialHashGrid spatial;
    std::vector<NavAgent> agents(1);
    agents[0].entity_id = 1u;
    agents[0].layer = NavLayer::Land;
    agents[0].x = Fixed32::from_int(17) + Fixed32::half();
    agents[0].y = Fixed32::from_int(11) + Fixed32::half();
    agents[0].radius = Fixed32::from_ratio(1, 3);
    agents[0].speed = Fixed32::from_int(2);
    agents[0].goal_x = wall_goal_x;
    agents[0].goal_y = wall_goal_y;
    agents[0].goal_layer = NavLayer::WallTop;
    agents[0].gate_owner_mask = 0x02u;
    agents[0].allow_portals = true;

    std::vector<SteerOutput> outs;
    aoa::nav::compute_all_steering(grid, cache, spatial, agents, outs, 8u);
    EXPECT(outs.size() == 1u);
    EXPECT(outs[0].transition_layer);
    EXPECT(outs[0].next_layer == NavLayer::WallTop);
    EXPECT(outs[0].portal_dst_x == 17u && outs[0].portal_dst_y == 10u);

    // Undocking Siege Tower removes portal and increments portal_version.
    const uint32_t pv2 = grid.portal_version();
    grid.remove_portals_at(17u, 11u);
    EXPECT(grid.portal_version() > pv2);
    EXPECT(grid.find_portal(17u, 11u, NavLayer::Land, 0xFFu) == nullptr);
    EXPECT(grid.portals().size() == 1u);
}

void test_targeted_remove_portal_link() {
    NavGrid grid;
    fill_grid(grid, 64u, 64u, aoa::nav::TILE_PASS_LAND);

    // Wall tile at (15, 10) in chunk (0, 0), diagonal wall tile at (16, 9) in chunk (1, 0).
    grid.set_tile_flags(15u, 10u, aoa::nav::TILE_PASS_WALL_TOP);
    grid.set_tile_flags(16u, 9u, aoa::nav::TILE_PASS_WALL_TOP);
    grid.set_tile_flags(15u, 9u, aoa::nav::TILE_PASS_LAND | aoa::nav::TILE_IS_RAMP_LINK);

    // Co-located portals all touching (15, 10, WallTop):
    // 1. Diagonal WallTop <-> WallTop portal: (15, 10) <-> (16, 9)
    grid.add_portal_link(15u, 10u, NavLayer::WallTop, 16u, 9u, NavLayer::WallTop, 0xFFu);
    // 2. Stone Ramp Land <-> WallTop portal: (15, 9) <-> (15, 10)
    grid.add_portal_link(15u, 9u, NavLayer::Land, 15u, 10u, NavLayer::WallTop, 0x01u);
    // 3. Siege Tower A Land <-> WallTop portal across chunk boundary (1, 0) <-> (0, 0)
    grid.add_portal_link(16u, 10u, NavLayer::Land, 15u, 10u, NavLayer::WallTop, 0x02u);
    // 4. Siege Tower B Land <-> WallTop portal at (15, 11) <-> (15, 10)
    grid.add_portal_link(15u, 11u, NavLayer::Land, 15u, 10u, NavLayer::WallTop, 0x04u);
    EXPECT(grid.portals().size() == 4u);

    // Non-matching layer or coordinate pair must be a no-op.
    const uint32_t pv_noop = grid.portal_version();
    const uint32_t c00_noop = grid.chunk_version(0u, 0u);
    const uint32_t c10_noop = grid.chunk_version(1u, 0u);
    grid.remove_portal_link(16u, 10u, NavLayer::WallTop, 15u, 10u, NavLayer::WallTop);
    grid.remove_portal_link(14u, 10u, NavLayer::Land, 15u, 10u, NavLayer::WallTop);
    EXPECT(grid.portal_version() == pv_noop);
    EXPECT(grid.chunk_version(0u, 0u) == c00_noop);
    EXPECT(grid.chunk_version(1u, 0u) == c10_noop);
    EXPECT(grid.portals().size() == 4u);

    // Remove Siege Tower A using reversed endpoint order: (15, 10, WallTop) <-> (16, 10, Land).
    grid.remove_portal_link(15u, 10u, NavLayer::WallTop, 16u, 10u, NavLayer::Land);
    EXPECT(grid.portal_version() == pv_noop + 1u);
    EXPECT(grid.chunk_version(0u, 0u) > c00_noop);
    EXPECT(grid.chunk_version(1u, 0u) > c10_noop);
    EXPECT(grid.portals().size() == 3u);
    EXPECT(grid.find_portal(16u, 10u, NavLayer::Land, 0x02u) == nullptr);
    EXPECT(grid.find_portal(15u, 11u, NavLayer::Land, 0x04u) != nullptr);

    // Remove Siege Tower B using forward endpoint order: (15, 11, Land) <-> (15, 10, WallTop).
    const uint32_t pv_before_b = grid.portal_version();
    grid.remove_portal_link(15u, 11u, NavLayer::Land, 15u, 10u, NavLayer::WallTop);
    EXPECT(grid.portal_version() == pv_before_b + 1u);
    EXPECT(grid.portals().size() == 2u);
    EXPECT(grid.find_portal(15u, 11u, NavLayer::Land, 0x04u) == nullptr);

    // Co-located Stone Ramp and diagonal WallTop <-> WallTop portals must still be intact.
    const PortalLink* ramp = grid.find_portal(15u, 9u, NavLayer::Land, 0x01u);
    EXPECT(ramp != nullptr);
    const PortalLink* diag = grid.find_portal(16u, 9u, NavLayer::WallTop, 0x01u);
    EXPECT(diag != nullptr);

    FlowFieldCache cache;
    const uint32_t* cost = cache.acquire_cost_field(
        grid, 16u, 9u, NavLayer::WallTop, 0x01u, true, 1u, NavLayer::Land);
    EXPECT(cost != nullptr);
    EXPECT(cost[9u * 64u + 15u] == 20u); // (15,9 Land)->(15,10 WallTop)->(16,9 WallTop)
    EXPECT(cost[10u * 64u + 16u] > 20u); // Siege Tower A link removed; must route around via ramp
}

void test_group_goal_formation_and_256_fixed32_safety() {
    NavGrid grid;
    fill_grid(grid, 256u, 256u, aoa::nav::TILE_PASS_LAND);

    FlowFieldCache cache;
    SpatialHashGrid spatial;

    // 4 agents sharing goal (40, 40) from > 10 tiles away, with distinct <=3 tile formation offsets.
    std::vector<NavAgent> agents(4);
    const Fixed32 offsets_x[4] = {
        Fixed32::from_ratio(-3, 2), Fixed32::from_ratio(3, 2), Fixed32::zero(), Fixed32::zero()
    };
    const Fixed32 offsets_y[4] = {
        Fixed32::zero(), Fixed32::zero(), Fixed32::from_ratio(-3, 2), Fixed32::from_ratio(3, 2)
    };
    for (uint32_t i = 0; i < 4u; ++i) {
        agents[i].entity_id = 100u + i;
        agents[i].layer = NavLayer::Land;
        agents[i].x = Fixed32::from_int(25) + Fixed32::from_ratio(static_cast<int64_t>(i), 2);
        agents[i].y = Fixed32::from_int(40) + Fixed32::from_ratio(static_cast<int64_t>(i) - 2, 2);
        agents[i].radius = Fixed32::from_ratio(3, 8);
        agents[i].speed = Fixed32::from_int(4); // 0.25 tiles/tick @ 16 Hz
        agents[i].goal_x = 40u;
        agents[i].goal_y = 40u;
        agents[i].goal_layer = NavLayer::Land;
        agents[i].form_offset_x = offsets_x[i];
        agents[i].form_offset_y = offsets_y[i];
        agents[i].gate_owner_mask = 0x01u;
        agents[i].allow_portals = false;
    }

    // First tick: all 4 agents share ONE flow field cache entry (only 1 cache miss).
    std::vector<SteerOutput> outs;
    aoa::nav::compute_all_steering(grid, cache, spatial, agents, outs, 1u);
    EXPECT(cache.cache_misses() == 1u);

    // Run 80 ticks so agents cross >3 tiles threshold and settle into local formation offsets.
    for (uint32_t t = 2u; t <= 80u; ++t) {
        step_agents(grid, cache, spatial, agents, t);
    }
    EXPECT(cache.cache_misses() == 1u); // Never thrashed flow field cache!

    for (size_t i = 0; i < 4u; ++i) {
        const Fixed32 tx = Fixed32::from_int(40) + Fixed32::half() + offsets_x[i];
        const Fixed32 ty = Fixed32::from_int(40) + Fixed32::half() + offsets_y[i];
        const int64_t err = dist_raw(agents[i].x, agents[i].y, tx, ty);
        EXPECT(err < Fixed32::half().raw());
    }

    // 256x256 corner zero-distance overlap & long-range delta safety (no int32_t overflow / freeze).
    std::vector<NavAgent> overlap(2);
    for (uint32_t i = 0; i < 2u; ++i) {
        overlap[i].entity_id = (i == 0u) ? 5u : 9u;
        overlap[i].layer = NavLayer::Land;
        overlap[i].x = Fixed32::from_int(250) + Fixed32::half();
        overlap[i].y = Fixed32::from_int(250) + Fixed32::half();
        overlap[i].radius = Fixed32::from_ratio(3, 8);
        overlap[i].speed = Fixed32::from_int(2);
        overlap[i].goal_x = 10u; // ~240 tiles away -> (240*65536)^2 requires int64_t!
        overlap[i].goal_y = 10u;
        overlap[i].goal_layer = NavLayer::Land;
        overlap[i].gate_owner_mask = 0x01u;
    }

    std::vector<SteerOutput> overlap_outs;
    aoa::nav::compute_all_steering(grid, cache, spatial, overlap, overlap_outs, 100u);
    EXPECT(overlap_outs[0].vx != overlap_outs[1].vx || overlap_outs[0].vy != overlap_outs[1].vy);

    for (uint32_t t = 101u; t <= 110u; ++t) {
        step_agents(grid, cache, spatial, overlap, t);
    }
    const int64_t sep = dist_raw(overlap[0].x, overlap[0].y, overlap[1].x, overlap[1].y);
    EXPECT(sep > Fixed32::from_ratio(1, 4).raw());
    for (const auto& ag : overlap) {
        EXPECT(ag.x >= Fixed32::zero() && ag.x < Fixed32::from_int(256));
        EXPECT(ag.y >= Fixed32::zero() && ag.y < Fixed32::from_int(256));
    }
}

void test_eight_tick_stall_entity_id_yielding_in_choke() {
    NavGrid grid;
    fill_grid(grid, 32u, 32u, aoa::nav::TILE_PASS_LAND);

    // Wall across x = 15 with a single 1-tile choke at (15, 15).
    for (uint16_t y = 0; y < 32u; ++y) {
        if (y != 15u) {
            grid.set_tile_flags(15u, y, 0u);
        }
    }

    FlowFieldCache cache;
    SpatialHashGrid spatial;

    // Direct 8-tick stall check: higher EntityID (20) facing lower EntityID (1) yields laterally.
    {
        std::vector<NavAgent> pair(2);
        pair[0].entity_id = 1u;
        pair[0].x = Fixed32::from_int(14) + Fixed32::half();
        pair[0].y = Fixed32::from_int(15) + Fixed32::half();
        pair[0].radius = Fixed32::from_ratio(2, 5);
        pair[0].speed = Fixed32::from_int(2);
        pair[0].goal_x = 22u;
        pair[0].goal_y = 15u;
        pair[0].gate_owner_mask = 0x01u;
        pair[0].stall_ticks = 8u;

        pair[1].entity_id = 20u;
        pair[1].x = Fixed32::from_int(13) + Fixed32::half();
        pair[1].y = Fixed32::from_int(15) + Fixed32::half();
        pair[1].radius = Fixed32::from_ratio(2, 5);
        pair[1].speed = Fixed32::from_int(2);
        pair[1].goal_x = 22u;
        pair[1].goal_y = 15u;
        pair[1].gate_owner_mask = 0x01u;
        pair[1].stall_ticks = 8u;

        std::vector<SteerOutput> outs;
        aoa::nav::compute_all_steering(grid, cache, spatial, pair, outs, 1u);
        EXPECT(outs[0].next_yield_ticks == 0u); // Lower EntityID has right-of-way!
        EXPECT(outs[1].next_yield_ticks == 6u); // Higher EntityID yields for 6 ticks!
        EXPECT(outs[1].vy.raw() != 0);         // Steps aside laterally!
    }

    // End-to-end choke simulation:
    // Higher EntityID (20) blocks the mouth of the 1-tile choke at (14.5, 15.5) trying to hold/move left,
    // while lower EntityID (1) pushes from (13.5, 15.5) toward (20, 15) through (15, 15).
    std::vector<NavAgent> choke_agents(2);
    choke_agents[0].entity_id = 1u; // lower ID -> right-of-way
    choke_agents[0].x = Fixed32::from_int(13) + Fixed32::half();
    choke_agents[0].y = Fixed32::from_int(15) + Fixed32::half();
    choke_agents[0].radius = Fixed32::from_ratio(2, 5);
    choke_agents[0].speed = Fixed32::from_int(2);
    choke_agents[0].goal_x = 20u;
    choke_agents[0].goal_y = 15u;
    choke_agents[0].gate_owner_mask = 0x01u;

    choke_agents[1].entity_id = 20u; // higher ID -> must yield after 8 stall ticks
    choke_agents[1].x = Fixed32::from_int(14) + Fixed32::half();
    choke_agents[1].y = Fixed32::from_int(15) + Fixed32::half();
    choke_agents[1].radius = Fixed32::from_ratio(2, 5);
    choke_agents[1].speed = Fixed32::from_int(2);
    choke_agents[1].goal_x = 12u;
    choke_agents[1].goal_y = 15u;
    choke_agents[1].gate_owner_mask = 0x01u;

    bool saw_yield = false;
    for (uint32_t t = 1u; t <= 160u; ++t) {
        step_agents(grid, cache, spatial, choke_agents, t);
        if (choke_agents[1].yield_ticks > 0u) {
            saw_yield = true;
        }
    }

    EXPECT(saw_yield);
    // Lower EntityID passed through the 1-tile choke at x=15 and reached the right side.
    EXPECT(choke_agents[0].x > Fixed32::from_int(16));
    // Higher EntityID also cleared to the left side without deadlock.
    EXPECT(choke_agents[1].x < Fixed32::from_int(14));
}

void test_lru_eviction_and_spatial_hash_determinism() {
    NavGrid grid;
    fill_grid(grid, 64u, 64u, aoa::nav::TILE_PASS_LAND);
    FlowFieldCache cache;

    // Fill cache beyond kMaxCachedFields (64) to exercise deterministic LRU eviction.
    for (uint16_t i = 0; i < 70u; ++i) {
        const uint16_t gx = static_cast<uint16_t>(10u + (i % 40u));
        const uint16_t gy = static_cast<uint16_t>(10u + (i / 40u));
        const uint32_t* cost = cache.acquire_cost_field(
            grid, gx, gy, NavLayer::Land, 0x01u, false, static_cast<uint32_t>(i + 1u), NavLayer::Land);
        EXPECT(cost != nullptr);
        EXPECT(cost[gy * 64u + gx] == 0u);
    }
    EXPECT(cache.cache_misses() == 70u);

    // Most recently used entry (i=69 -> gx=39, gy=11) must still be a cache hit.
    const uint64_t hits_before = cache.cache_hits();
    const uint32_t* mru = cache.acquire_cost_field(
        grid, 39u, 11u, NavLayer::Land, 0x01u, false, 71u, NavLayer::Land);
    EXPECT(mru != nullptr);
    EXPECT(cache.cache_hits() == hits_before + 1u);

    // SpatialHashGrid returns neighbor indices sorted deterministically by ascending EntityID.
    std::vector<NavAgent> agents(3);
    agents[0].entity_id = 30u;
    agents[0].x = Fixed32::from_int(10) + Fixed32::half();
    agents[0].y = Fixed32::from_int(10) + Fixed32::half();
    agents[0].radius = Fixed32::half();
    agents[1].entity_id = 5u;
    agents[1].x = Fixed32::from_int(11) + Fixed32::half();
    agents[1].y = Fixed32::from_int(10) + Fixed32::half();
    agents[1].radius = Fixed32::from_ratio(1, 4);
    agents[2].entity_id = 12u;
    agents[2].x = Fixed32::from_int(10) + Fixed32::half();
    agents[2].y = Fixed32::from_int(11) + Fixed32::half();
    agents[2].radius = Fixed32::from_ratio(1, 4);

    SpatialHashGrid spatial;
    spatial.rebuild(64u, 64u, agents);
    EXPECT(spatial.grid_w() == 32u && spatial.grid_h() == 32u);
    EXPECT(spatial.max_agent_radius() == Fixed32::half());

    std::vector<uint32_t> neighbors;
    spatial.query_neighbors(
        Fixed32::from_int(10) + Fixed32::half(),
        Fixed32::from_int(10) + Fixed32::half(),
        Fixed32::from_int(2),
        agents,
        neighbors);
    EXPECT(neighbors.size() == 3u);
    EXPECT(agents[neighbors[0]].entity_id == 5u);
    EXPECT(agents[neighbors[1]].entity_id == 12u);
    EXPECT(agents[neighbors[2]].entity_id == 30u);
}

} // namespace

int main() {
    test_layers_chunks_and_localized_invalidation();
    test_gate_owner_mask_and_toggle_invalidation();
    test_cross_layer_portals_and_invalidation();
    test_targeted_remove_portal_link();
    test_group_goal_formation_and_256_fixed32_safety();
    test_eight_tick_stall_entity_id_yielding_in_choke();
    test_lru_eviction_and_spatial_hash_determinism();
    return (g_failures == 0) ? 0 : 1;
}
