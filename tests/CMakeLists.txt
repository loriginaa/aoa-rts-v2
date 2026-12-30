add_executable(test_capi_c99 test_capi_c99.c)
target_link_libraries(test_capi_c99 PRIVATE aoa_capi aoa_warnings)

add_executable(test_capi_no_priv_c99 test_capi_no_priv_c99.c)
target_compile_definitions(test_capi_no_priv_c99 PRIVATE AOA_NO_PRIVILEGED)
target_link_libraries(test_capi_no_priv_c99 PRIVATE aoa_capi aoa_warnings)

add_executable(test_capi_cpp test_capi_cpp.cpp)
target_link_libraries(test_capi_cpp PRIVATE aoa_capi aoa_math aoa_warnings)

add_executable(test_math test_math.cpp)
target_link_libraries(test_math PRIVATE aoa_math aoa_warnings)

add_test(NAME test_capi_c99 COMMAND test_capi_c99)
add_test(NAME test_capi_no_priv_c99 COMMAND test_capi_no_priv_c99)
add_test(NAME test_capi_cpp COMMAND test_capi_cpp)
add_test(NAME test_math COMMAND test_math)
add_test(
    NAME determinism_check
    COMMAND $<TARGET_FILE:aoa_determinism_check> --expected 84518e407245b55a
)
