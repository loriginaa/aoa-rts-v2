#ifndef AOA_SIM_WORLD_HPP
#define AOA_SIM_WORLD_HPP

#include "capi/aoa_capi_v1.h"
#include "core/nav/flow_field.hpp"
#include "core/nav/nav_grid.hpp"
#include "core/nav/steering.hpp"
#include "math/fixed32.hpp"
#include "sim/command_queue.hpp"
#include "sim/los.hpp"
#include "sim/ruleset.hpp"
#include "sim/sim_types.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace aoa {
namespace sim {

class World {
public:
    static std::unique_ptr<World> create(uint64_t seed,
                                         const char* ruleset_json,
                                         uint32_t player_count,
                                         uint16_t map_w,
                                         uint16_t map_h);

    void set_command_observer(ICommandObserver* observer) noexcept;

    aoa::math::Fixed32 tick_dt() const noexcept;
    uint32_t tick() const noexcept;
    uint64_t seed() const noexcept;
    uint32_t player_count() const noexcept;
    uint16_t map_w() const noexcept;
    uint16_t map_h() const noexcept;
    const Ruleset& ruleset() const noexcept;
    uint64_t ruleset_hash() const noexcept;

    AoaStatus submit_human_command(const AoaHumanCommand& cmd);
    AoaStatus submit_ai_action(const AoaAiAction& act, bool strict_stagger = false);
    AoaStatus submit_sim_command(const SimCommand& cmd);
    AoaStatus step_tick();
    uint64_t state_hash() const noexcept;

    // Victory / Match Outcome
    bool is_game_over() const noexcept;
    int8_t winning_team() const noexcept;
    VictoryReason victory_reason() const noexcept;

    // Inspection / Testing & M1b Projection Seams
    void compute_actor_entity_slots(uint8_t viewer_slot,
                                    uint32_t out_entity_ids[AOA_MAX_ENTITIES]) const noexcept;
    void query_entities_in_area(uint8_t player_slot,
                                uint8_t entity_class,
                                uint16_t src_coarse_xy,
                                uint8_t area_radius_idx,
                                std::vector<uint32_t>& out_ids) const;

    const std::vector<Entity>& entities() const noexcept;
    const Entity* find_entity(uint32_t entity_id) const noexcept;
    const PlayerState& player(uint8_t slot) const noexcept;
    const Tile& tile(uint16_t x, uint16_t y) const noexcept;
    const aoa::nav::NavGrid& nav_grid() const noexcept;
    uint8_t fog_state(uint8_t viewer_slot, uint16_t x, uint16_t y) const noexcept;
    uint8_t influence_aura(uint8_t player_slot, uint16_t x, uint16_t y) const noexcept;
    int32_t market_price_gold(uint8_t resource_idx) const noexcept;
    int32_t market_buy_price(uint8_t resource_idx) const noexcept;
    int32_t market_sell_price(uint8_t resource_idx) const noexcept;
    const CommandQueue& command_queue() const noexcept { return command_queue_; }

private:
    World() = default;

    // Helpers shared across sim translation units
    Entity* find_entity_mut(EntityID id) noexcept;
    bool in_bounds(int32_t x, int32_t y) const noexcept;
    Tile& tile_mut(uint16_t x, uint16_t y) noexcept;
    uint8_t player_ally_mask(PlayerSlot p) const noexcept;
    bool is_ally_or_self(PlayerSlot a, PlayerSlot b) const noexcept;
    bool is_enemy(PlayerSlot a, PlayerSlot b) const noexcept;
    bool is_entity_visible_to(PlayerSlot viewer, const Entity& target) const noexcept;
    uint8_t entity_class_of(const Entity& e) const noexcept;

    Entity& spawn_entity(EntityKind kind,
                         PlayerSlot owner,
                         uint8_t def_idx,
                         aoa::nav::NavLayer layer,
                         aoa::math::Fixed32 x,
                         aoa::math::Fixed32 y);

    bool can_afford(PlayerSlot p, const int32_t (&cost)[RES_COUNT]) const noexcept;
    void deduct_cost(PlayerSlot p, const int32_t (&cost)[RES_COUNT]) noexcept;
    void grant_resource(PlayerSlot p, uint8_t res_type, int32_t amount) noexcept;
    bool has_tech(PlayerSlot p, uint8_t tech_slot) const noexcept;
    int32_t tech_sum(PlayerSlot p, TechEffectType fx) const noexcept;
    void apply_tech_to_existing_entities(PlayerSlot p, const TechDef& tech) noexcept;
    void recompute_pop_cap(PlayerSlot p) noexcept;
    void recompute_influence_auras() noexcept;
    void update_los_all_players();

    bool find_nearest_passable_tile(uint16_t sx, uint16_t sy,
                                    aoa::nav::NavLayer layer,
                                    uint8_t gate_mask,
                                    uint16_t& out_x, uint16_t& out_y,
                                    uint16_t max_radius = 16u) const noexcept;

    // Building, Walls, Gates, Portals (sim_naval_walls.cpp)
    bool decide_gate_orientation(PlayerSlot p, uint16_t tx, uint16_t ty) const noexcept;
    bool can_place_building(PlayerSlot p,
                            uint8_t build_slot,
                            uint16_t tx,
                            uint16_t ty,
                            bool gate_ns,
                            bool allow_replace_wall) const noexcept;
    Entity* place_building_blueprint(PlayerSlot p,
                                     uint8_t build_slot,
                                     uint16_t tx,
                                     uint16_t ty,
                                     bool gate_ns,
                                     bool instant_built = false);
    void complete_building(Entity& b);
    void remove_building_footprint(const Entity& b);
    void rebuild_wall_portals_around(uint16_t x, uint16_t y, PlayerSlot owner);
    void undock_siege_tower(Entity& st) noexcept;
    void eject_wall_top_units(uint16_t x0, uint16_t y0, uint8_t fw, uint8_t fh);
    void eject_garrisoned_on_death(Entity& container, bool is_transport_ship);
    bool toggle_gate(PlayerSlot p, EntityID gate_id);
    bool build_wall_line(PlayerSlot p, uint8_t build_slot, uint16_t sx, uint16_t sy,
                         uint8_t wall_dir, uint8_t wall_len,
                         const std::vector<EntityID>& builders);
    void step_naval_and_walls();

    // Economy, Production, Market, Trade, Pro Scouts (sim_economy.cpp)
    bool execute_market_op(PlayerSlot p, uint8_t market_op) noexcept;
    bool queue_train_unit(PlayerSlot p, Entity& building, uint8_t train_slot, uint8_t count);
    bool queue_research_tech(PlayerSlot p, Entity& building, uint8_t tech_slot);
    void step_economy_and_production();

    // Combat, Charge, Bracing, Siege, Monk, Oil, Formations (sim_combat.cpp)
    void apply_damage(Entity& target, int32_t amount, DamageType dtype, Entity* attacker);
    void assign_formation_offsets(const std::vector<EntityID>& ids,
                                  uint16_t goal_x,
                                  uint16_t goal_y,
                                  AoaFormation form);
    void step_combat_and_abilities();
    void step_movement_and_steering();

    // Command execution & Victory (world.cpp)
    void resolve_selection(const SimCommand& cmd, std::vector<EntityID>& out_ids) const;
    void execute_command(const SimCommand& cmd);
    void step_gaia_and_deaths();
    void check_victory();

    uint32_t tick_ = 0u;
    uint64_t seed_ = 0ULL;
    uint64_t ruleset_hash_ = 0ULL;
    uint32_t player_count_ = 0u;
    uint16_t map_w_ = 0u;
    uint16_t map_h_ = 0u;
    uint32_t next_entity_id_ = 1u;

    Ruleset ruleset_{};
    std::vector<Tile> tiles_;
    aoa::nav::NavGrid nav_grid_{};
    aoa::nav::FlowFieldCache flow_cache_{};
    aoa::nav::SpatialHashGrid spatial_hash_{};

    std::array<PlayerState, AOA_MAX_PLAYERS> players_{};
    MarketState market_{};
    CommandQueue command_queue_{};
    std::vector<Entity> entities_;

    bool game_over_ = false;
    int8_t winning_team_ = -1;
    VictoryReason victory_reason_ = VictoryReason::None;
    int8_t sacred_hold_team_ = -1;
    uint32_t sacred_countdown_ticks_ = 0u;
};

} // namespace sim
} // namespace aoa

#endif // AOA_SIM_WORLD_HPP
