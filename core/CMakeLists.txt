add_library(aoa_math STATIC
    math/trig_lut.cpp
    math/xxh64.cpp
)
target_include_directories(aoa_math PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${PROJECT_SOURCE_DIR}"
)
target_link_libraries(aoa_math PRIVATE aoa_warnings aoa_sanitizers)

add_library(aoa_capi STATIC
    capi/aoa_capi.cpp
    capi/aoa_capi_obs.cpp
    capi/aoa_capi_masks.cpp
)
target_link_libraries(aoa_capi PUBLIC aoa_replay aoa_sim aoa_nav aoa_math PRIVATE aoa_warnings aoa_sanitizers)

add_library(aoa_nav STATIC
    nav/nav_grid.cpp
    nav/flow_field.cpp
    nav/steering.cpp
)
target_link_libraries(aoa_nav PUBLIC aoa_math PRIVATE aoa_warnings aoa_sanitizers)

add_library(aoa_sim STATIC
    sim/json_lite.cpp
    sim/ruleset.cpp
    sim/map_gen.cpp
    sim/los.cpp
    sim/command_queue.cpp
    sim/sim_economy.cpp
    sim/sim_combat.cpp
    sim/sim_naval_walls.cpp
    sim/world.cpp
)
target_link_libraries(aoa_sim PUBLIC aoa_math aoa_nav PRIVATE aoa_warnings aoa_sanitizers)

add_library(aoa_replay STATIC
    replay/replay.cpp
)
target_link_libraries(aoa_replay PUBLIC aoa_sim aoa_math PRIVATE aoa_warnings aoa_sanitizers)

add_executable(aoa_determinism_check
    math/determinism_check.cpp
)
target_link_libraries(aoa_determinism_check PRIVATE aoa_math aoa_warnings aoa_sanitizers)

add_executable(aoa_sim_determinism_check
    replay/sim_determinism_check.cpp
)
target_link_libraries(aoa_sim_determinism_check PRIVATE aoa_replay aoa_sim aoa_nav aoa_math aoa_warnings aoa_sanitizers)

add_executable(aoa_skirmish_bench
    capi/aoa_skirmish_bench.cpp
)
target_link_libraries(aoa_skirmish_bench PRIVATE aoa_capi aoa_math aoa_warnings aoa_sanitizers)
