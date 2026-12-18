# Test and benchmark targets for substrings.
# This directory is only added by the top-level CMakeLists when
# SUBSTRINGS_BUILD_TESTS is ON. Both executables are separate targets
# and are not part of the main release executable.

# Benchmark build variants. Cache variables so separate build directories
# can be configured with different compiler-flag combinations.
option(SUBSTRINGS_BENCH_AVX2 "Use /arch:AVX2 for the benchmark target" ON)
option(SUBSTRINGS_BENCH_IPO "Enable interprocedural optimization for the benchmark target" ON)
set(SUBSTRINGS_BENCH_OPTIMIZATION "full" CACHE STRING
    "Benchmark release optimization: full (/O2;/Ob2;/Oi) or o2 (/O2)")
# Enables the split CPU-worker / I/O-stream entry point used by
# --mode thread_matrix. Bench only: the release executable keeps the
# single-count process_c() API.
option(SUBSTRINGS_BENCH_THREADSPLIT
    "Enable ThreadPlan / --mode thread_matrix in the benchmark target" ON)

add_executable(substrings_tests
    test_substrings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../Substrings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../EntropyCache.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../Matcher.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../system.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../cli.cpp
)

target_include_directories(substrings_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../thirdpts/parallel-hashmap/parallel_hashmap
    ${CMAKE_CURRENT_SOURCE_DIR}/../thirdpts/difflib/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../thirdpts/cxxopts/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../thirdpts/taskflow
)

target_compile_definitions(substrings_tests PRIVATE
    "TEST_DATA_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/data\""
    _SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS
)

if(SUBSTRINGS_BENCH_THREADSPLIT)
    target_compile_definitions(substrings_tests PRIVATE SUBSTRINGS_THREAD_SPLIT)
endif()

if(MSVC)
    target_compile_options(substrings_tests PRIVATE
        $<$<CONFIG:Release>:/O2;/Ob2;/Oi;/arch:AVX2>
        /EHsc
        /W3
        /permissive-
    )
    set_target_properties(substrings_tests PROPERTIES
        INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE
    )
else()
    target_compile_options(substrings_tests PRIVATE
        $<$<CONFIG:Release>:-O2;-DNDEBUG>
        -Wall
        -Wextra
    )
    set_target_properties(substrings_tests PROPERTIES
        INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE
    )
    target_link_libraries(substrings_tests PRIVATE -latomic)
endif()

add_executable(substrings_benchmarks
    benchmark_substrings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../Substrings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../EntropyCache.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../Matcher.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../system.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../cli.cpp
)

target_include_directories(substrings_benchmarks PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../thirdpts/parallel-hashmap/parallel_hashmap
    ${CMAKE_CURRENT_SOURCE_DIR}/../thirdpts/difflib/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../thirdpts/cxxopts/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../thirdpts/taskflow
)

target_compile_definitions(substrings_benchmarks PRIVATE
    _SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS
)

if(SUBSTRINGS_BENCH_THREADSPLIT)
    target_compile_definitions(substrings_benchmarks PRIVATE SUBSTRINGS_THREAD_SPLIT)
endif()

if(MSVC)
    if(SUBSTRINGS_BENCH_OPTIMIZATION STREQUAL "o2")
        target_compile_options(substrings_benchmarks PRIVATE
            $<$<CONFIG:Release>:/O2>
        )
    else()
        target_compile_options(substrings_benchmarks PRIVATE
            $<$<CONFIG:Release>:/O2;/Ob2;/Oi>
        )
    endif()

    if(SUBSTRINGS_BENCH_AVX2)
        target_compile_options(substrings_benchmarks PRIVATE
            $<$<CONFIG:Release>:/arch:AVX2>
        )
    endif()

    target_compile_options(substrings_benchmarks PRIVATE
        /EHsc
        /W3
        /permissive-
    )

    if(SUBSTRINGS_BENCH_IPO)
        set_target_properties(substrings_benchmarks PROPERTIES
            INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE
        )
    endif()
else()
    target_compile_options(substrings_benchmarks PRIVATE
        $<$<CONFIG:Release>:-O2;-DNDEBUG>
        -Wall
        -Wextra
    )
    set_target_properties(substrings_benchmarks PROPERTIES
        INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE
    )
    target_link_libraries(substrings_benchmarks PRIVATE -latomic)
endif()

if(WIN32)
    # peak_rss_size() uses GetProcessMemoryInfo(); MSVC maps it to kernel32,
    # MinGW needs the psapi import library.
    target_link_libraries(substrings_tests PRIVATE psapi)
    target_link_libraries(substrings_benchmarks PRIVATE psapi)
endif()

add_test(NAME substrings_tests COMMAND substrings_tests)
set_tests_properties(substrings_tests PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
)
