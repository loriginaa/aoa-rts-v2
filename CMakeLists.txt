cmake_minimum_required(VERSION 3.20)
project(aoa_rts_v2 VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)

add_library(aoa_warnings INTERFACE)
if(MSVC)
    target_compile_options(aoa_warnings INTERFACE
        /W4
        /WX
        $<$<COMPILE_LANGUAGE:CXX>:/permissive->
    )
    target_compile_definitions(aoa_warnings INTERFACE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(aoa_warnings INTERFACE
        -Wall
        -Wextra
        -Wpedantic
        -Werror
    )
endif()

add_subdirectory(core)

if(BUILD_TESTING AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
    add_subdirectory(tests)
endif()
