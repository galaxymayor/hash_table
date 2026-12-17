# Benchmarks (SPEC section 12). Configure with -DHT_BUILD_BENCH=ON -DCMAKE_BUILD_TYPE=Release.
add_executable(ht_bench bench.cpp)
target_link_libraries(ht_bench PRIVATE ht::ht)
target_include_directories(ht_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/baseline)
if(NOT MSVC)
    target_compile_options(ht_bench PRIVATE -O2)
endif()
