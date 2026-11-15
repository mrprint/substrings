# Test target for substrings.
# This directory is only added by the top-level CMakeLists when
# SUBSTRINGS_BUILD_TESTS is ON. The test executable is a separate target
# and is not part of the main release executable.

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

add_test(NAME substrings_tests COMMAND substrings_tests)
set_tests_properties(substrings_tests PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
)
