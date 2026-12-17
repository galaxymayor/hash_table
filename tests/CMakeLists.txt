# Unit tests use a tiny in-tree harness (tests/support/check.hpp) so the build needs no network access.

function(ht_add_test name)
    add_executable(${name} ${ARGN})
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
