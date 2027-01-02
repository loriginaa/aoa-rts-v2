add_executable(test_capi_c99 test_capi_c99.c)
target_link_libraries(test_capi_c99 PRIVATE aoa_capi aoa_warnings aoa_sanitizers)

add_executable(test_capi_no_priv_c99 test_capi_no_priv_c99.c)
target_compile_definitions(test_capi_no_priv_c99 PRIVATE AOA_NO_PRIVILEGED)
target_link_libraries(test_capi_no_priv_c99 PRIVATE aoa_capi aoa_warnings aoa_sanitizers)

add_executable(test_capi_cpp test_capi_cpp.cpp)
target_link_libraries(test_capi_cpp PRIVATE aoa_capi aoa_math aoa_warnings aoa_sanitizers)

add_executable(test_capi_no_priv_cpp test_capi_no_priv_cpp.cpp)
target_compile_definitions(test_capi_no_priv_cpp PRIVATE AOA_NO_PRIVILEGED)
target_link_libraries(test_capi_no_priv_cpp PRIVATE aoa_capi aoa_math aoa_warnings aoa_sanitizers)

add_executable(test_capi_obs_fow test_capi_obs_fow.cpp)
target_link_libraries(test_capi_obs_fow PRIVATE aoa_capi aoa_math aoa_warnings aoa_sanitizers)

add_executable(test_capi_masks_replay test_capi_masks_replay.cpp)
target_compile_definitions(test_capi_masks_replay PRIVATE
    AOA_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}"
)
target_link_libraries(test_capi_masks_replay PRIVATE aoa_capi aoa_math aoa_warnings aoa_sanitizers)

add_executable(test_math test_math.cpp)
target_link_libraries(test_math PRIVATE aoa_math aoa_warnings aoa_sanitizers)

add_executable(test_nav test_nav.cpp)
target_link_libraries(test_nav PRIVATE aoa_nav aoa_math aoa_warnings aoa_sanitizers)

add_executable(test_data_ruleset test_data_ruleset.cpp)
target_compile_definitions(test_data_ruleset PRIVATE AOA_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(test_data_ruleset PRIVATE aoa_sim aoa_math aoa_warnings aoa_sanitizers)

add_executable(test_sim_economy_combat test_sim_economy_combat.cpp)
target_link_libraries(test_sim_economy_combat PRIVATE aoa_sim aoa_nav aoa_math aoa_warnings aoa_sanitizers)

add_executable(test_sim_mechanics_aoe4 test_sim_mechanics_aoe4.cpp)
target_link_libraries(test_sim_mechanics_aoe4 PRIVATE aoa_sim aoa_nav aoa_math aoa_warnings aoa_sanitizers)

add_executable(test_sim_naval_walls test_sim_naval_walls.cpp)
target_link_libraries(test_sim_naval_walls PRIVATE aoa_sim aoa_nav aoa_math aoa_warnings aoa_sanitizers)

add_executable(test_replay test_replay.cpp)
target_compile_definitions(test_replay PRIVATE
    AOA_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    AOA_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}"
)
target_link_libraries(test_replay PRIVATE aoa_replay aoa_sim aoa_nav aoa_math aoa_warnings aoa_sanitizers)

add_test(NAME test_capi_c99 COMMAND test_capi_c99 WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME test_capi_no_priv_c99 COMMAND test_capi_no_priv_c99 WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME test_capi_cpp COMMAND test_capi_cpp WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME test_capi_no_priv_cpp COMMAND test_capi_no_priv_cpp WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME test_capi_obs_fow COMMAND test_capi_obs_fow)
add_test(NAME test_capi_masks_replay COMMAND test_capi_masks_replay WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
add_test(
    NAME test_skirmish_bench_smoke
    COMMAND $<TARGET_FILE:aoa_skirmish_bench> --ticks 400 --verify-determinism
)
add_test(NAME test_math COMMAND test_math)
add_test(
    NAME determinism_check
    COMMAND $<TARGET_FILE:aoa_determinism_check> --expected 84518e407245b55a
)

add_test(NAME test_nav COMMAND test_nav)
add_test(NAME test_data_ruleset COMMAND test_data_ruleset)
add_test(NAME test_sim_economy_combat COMMAND test_sim_economy_combat)
add_test(NAME test_sim_mechanics_aoe4 COMMAND test_sim_mechanics_aoe4)
add_test(NAME test_sim_naval_walls COMMAND test_sim_naval_walls)
add_test(
    NAME test_replay
    COMMAND test_replay
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)
add_test(
    NAME sim_determinism_10k
    COMMAND $<TARGET_FILE:aoa_sim_determinism_check> --ticks 10000 --verify-replay --expected 60f956078013b1cd
)
