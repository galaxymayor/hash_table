cmake_minimum_required(VERSION 3.24)

project(ht
    VERSION 0.2.0
    DESCRIPTION "Header-only C++23 hash table library"
    LANGUAGES CXX)

# Build tests and benchmarks only when ht is the top-level project.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(HT_IS_TOP_LEVEL ON)
else()
    set(HT_IS_TOP_LEVEL OFF)
endif()

option(HT_BUILD_TESTS "Build the unit tests" ${HT_IS_TOP_LEVEL})
option(HT_BUILD_BENCH "Build the benchmarks" OFF)
option(HT_WARNINGS_AS_ERRORS "Treat warnings as errors in tests" ${HT_IS_TOP_LEVEL})
# Semicolon-separated sanitizers for the tests, e.g. -DHT_SANITIZERS="address;undefined" (GCC/Clang) or "address" (MSVC).
set(HT_SANITIZERS "" CACHE STRING "Sanitizers to enable for the tests")

add_library(ht INTERFACE)
add_library(ht::ht ALIAS ht)
target_include_directories(ht INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_compile_features(ht INTERFACE cxx_std_23)

if(HT_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(HT_BUILD_BENCH)
    add_subdirectory(bench)
endif()
