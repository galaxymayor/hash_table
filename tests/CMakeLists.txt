include(CheckCXXSourceRuns)
include(CMakeParseArguments)

# AVX2 tests need -mavx2 and a CPU that can run it: check both at configure time.
if(MSVC)
    set(ht_avx2_flag /arch:AVX2)
else()
    set(ht_avx2_flag -mavx2)
endif()
set(CMAKE_REQUIRED_FLAGS "${ht_avx2_flag}")
check_cxx_source_runs("
#include <immintrin.h>
int main() {
    __m256i ones = _mm256_set1_epi8(1);
    return _mm256_movemask_epi8(_mm256_cmpeq_epi8(ones, _mm256_set1_epi8(1))) == -1 ? 0 : 1;
}" HT_HOST_RUNS_AVX2)
unset(CMAKE_REQUIRED_FLAGS)

# Unit tests use a tiny in-tree harness (tests/support/check.hpp) so the build needs no network access.

function(ht_add_test name)
    cmake_parse_arguments(HT_TEST "AVX2" "" "" ${ARGN})
    add_executable(${name} ${HT_TEST_UNPARSED_ARGUMENTS})
    if(HT_TEST_AVX2)
        target_compile_options(${name} PRIVATE ${ht_avx2_flag})
    endif()
    target_link_libraries(${name} PRIVATE ht::ht)
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/support)
    if(MSVC)
        target_compile_options(${name} PRIVATE /W4 /permissive- /Zc:__cplusplus)
        if(HT_WARNINGS_AS_ERRORS)
            target_compile_options(${name} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${name} PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
        if(HT_WARNINGS_AS_ERRORS)
            target_compile_options(${name} PRIVATE -Werror)
        endif()
    endif()
    if(HT_SANITIZERS)
        list(JOIN HT_SANITIZERS "," ht_sanitizer_list)
        if(MSVC)
            target_compile_options(${name} PRIVATE /fsanitize=${ht_sanitizer_list})
        else()
            target_compile_options(${name} PRIVATE -fsanitize=${ht_sanitizer_list} -fno-omit-frame-pointer
                -fno-sanitize-recover=all)
            target_link_options(${name} PRIVATE -fsanitize=${ht_sanitizer_list})
        endif()
    endif()
    target_compile_definitions(${name} PRIVATE $<$<CONFIG:Debug>:HT_DEBUG>)
    add_test(NAME ${name} COMMAND ${name})
    if(MSVC AND HT_SANITIZERS)
        # The AddressSanitizer runtime is a DLL in the compiler's own directory (clang_rt.asan_dynamic-*.dll). Without
        # the Visual Studio environment it is not on PATH and the test dies with 0xC0000135 (or hangs under ctest).
        get_filename_component(ht_compiler_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
        set_tests_properties(${name} PROPERTIES
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${ht_compiler_dir}")
    endif()
    if(MINGW)
        # MinGW binaries load libstdc++-6.dll from PATH. Another MinGW earlier on PATH (Git for Windows, Strawberry
        # Perl, MSYS2) can supply an older copy and the test then fails to start. Put the compiler's own directory first.
        get_filename_component(ht_compiler_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
        set_tests_properties(${name} PROPERTIES
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${ht_compiler_dir}")
    endif()
endfunction()

ht_add_test(siphash_test unit/hash/siphash_test.cpp)
ht_add_test(mix_test unit/hash/mix_test.cpp)
ht_add_test(hashers_test unit/hash/hashers_test.cpp)
ht_add_test(group_test unit/group_test.cpp)
ht_add_test(flat_set_test unit/flat_set_test.cpp)
ht_add_test(flat_map_test unit/flat_map_test.cpp)
ht_add_test(insert_only_map_test unit/insert_only_map_test.cpp)
ht_add_test(index_table_test unit/index_table_test.cpp)
ht_add_test(index_map_test unit/index_map_test.cpp)
ht_add_test(specialized_test unit/specialized_test.cpp)
ht_add_test(frozen_string_map_test unit/frozen_string_map_test.cpp)
ht_add_test(fuzz_containers_driver fuzz/fuzz_containers.cpp)

if(HT_SANITIZERS)
    # The AVX2 variants rebuild the same heavy sources; under a sanitizer they take minutes (MSVC Debug + ASan ran past
    # ten minutes in CI). Release builds without sanitizers cover them.
    message(STATUS "Sanitizers on: the AVX2 backend tests are not registered")
elseif(HT_HOST_RUNS_AVX2)
    # The same sources built with AVX2 enabled: they then also exercise ht::backend::Avx2 (group width 32).
    ht_add_test(group_test_avx2 unit/group_test.cpp AVX2)
    ht_add_test(flat_set_test_avx2 unit/flat_set_test.cpp AVX2)
else()
    message(STATUS "AVX2 is not available on this host: the AVX2 backend tests are not registered")
endif()

# Documentation lint: every public declaration states its complexity (docs/SPEC.md section 3), and the lint's own tests.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    set(ht_tools_dir ${PROJECT_SOURCE_DIR}/tools)
    add_test(NAME check_complexity
        COMMAND ${Python3_EXECUTABLE} ${ht_tools_dir}/check_complexity.py ${PROJECT_SOURCE_DIR}/include/ht)
    add_test(NAME check_complexity_selftest
        COMMAND ${Python3_EXECUTABLE} ${ht_tools_dir}/test_check_complexity.py)
else()
    message(STATUS "Python 3 not found: complexity lint tests are not registered")
endif()
