add_library(aoa_math STATIC
    math/trig_lut.cpp
    math/xxh64.cpp
)
target_include_directories(aoa_math PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${PROJECT_SOURCE_DIR}"
)
target_link_libraries(aoa_math PRIVATE aoa_warnings)

add_library(aoa_capi STATIC
    capi/aoa_capi_stubs.cpp
)
target_link_libraries(aoa_capi PUBLIC aoa_math PRIVATE aoa_warnings)

add_executable(aoa_determinism_check
    math/determinism_check.cpp
)
target_link_libraries(aoa_determinism_check PRIVATE aoa_math aoa_capi aoa_warnings)
