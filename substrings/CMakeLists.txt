set(PROJECT_NAME substrings)

set(CMAKE_CXX_STANDARD 23)

################################################################################
# Worker-count default of process_c(), written as a multiple of x1: the logical
# processors of the performance cores. Leave it empty to keep DFLT_THREADS_MULT
# from Substrings.hpp; set it once the thread_matrix sweep has picked x1 or x2.
################################################################################
set(SUBSTRINGS_THREADS_MULT "" CACHE STRING
    "Worker-count default as a multiple of x1; empty keeps the header value")
if(SUBSTRINGS_THREADS_MULT)
    add_compile_definitions(SUBSTRINGS_THREADS_MULT=${SUBSTRINGS_THREADS_MULT}u)
endif()

################################################################################
# Source groups
################################################################################
set(Header_files
    "EntropyCache.hpp"
    "FastLog2.hpp"
    "Matcher.hpp"
    "Substrings.hpp"
    "timing.hpp"
    "system.hpp"
    "cli.hpp"
)
source_group("Header files" FILES ${Header_files})

set(Source_files
    "EntropyCache.cpp"
    "main.cpp"
    "Matcher.cpp"
    "Substrings.cpp"
    "system.cpp"
    "cli.cpp"
)
source_group("Source files" FILES ${Source_files})

set(ALL_FILES
    ${Header_files}
    ${Source_files}
)

################################################################################
# Target
################################################################################
add_executable(${PROJECT_NAME} ${ALL_FILES})

use_props(${PROJECT_NAME} "${CMAKE_CONFIGURATION_TYPES}" "${DEFAULT_CXX_PROPS}")
set(ROOT_NAMESPACE substrings)

set_target_properties(${PROJECT_NAME} PROPERTIES
    VS_GLOBAL_KEYWORD "Win32Proj"
)
set_target_properties(${PROJECT_NAME} PROPERTIES
    INTERPROCEDURAL_OPTIMIZATION_RELEASE "TRUE"
)

################################################################################
# Include directories
################################################################################
target_include_directories(${PROJECT_NAME} PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/thirdpts/parallel-hashmap/parallel_hashmap;"
    "${CMAKE_CURRENT_SOURCE_DIR}/thirdpts/difflib/src;"
    "${CMAKE_CURRENT_SOURCE_DIR}/thirdpts/cxxopts/include;"
    "${CMAKE_CURRENT_SOURCE_DIR}/thirdpts/taskflow;"
)

################################################################################
# Compile definitions
################################################################################
if(MSVC)
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        "$<$<CONFIG:Debug>:"
            "_DEBUG;"
            "_MBCS"
        ">"
        "$<$<CONFIG:Release>:"
            "NDEBUG;"
            "_MBCS"
        ">"
        "_CONSOLE"
        "_SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS"
    )
else()
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        "$<$<CONFIG:Debug>:"
            "_DEBUG;"
        ">"
        "$<$<CONFIG:Release>:"
            "NDEBUG;"
        ">"
    )
endif()

################################################################################
# Compile and link options
################################################################################
if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE
        $<$<CONFIG:Release>:
            /O2;
            /Ob2;
            /Oi;
            /GF;
            /GT;
            /arch:AVX2;
            /Oy;
            /Gy;
            /Ot;
            /fp:fast;
            /GS-
        >
        /permissive-;
        /sdl;
        /W3;
        ${DEFAULT_CXX_DEBUG_INFORMATION_FORMAT};
        ${DEFAULT_CXX_EXCEPTION_HANDLING}
    )
    target_link_options(${PROJECT_NAME} PRIVATE
        $<$<CONFIG:Debug>:
            /DEBUG
        >
        $<$<CONFIG:Release>:
            /OPT:REF;
            /OPT:ICF
        >
        /SUBSYSTEM:CONSOLE
    )
else()
    target_compile_options(${PROJECT_NAME} PRIVATE
    $<$<CONFIG:Release>:
        -Ofast;
        -flto;
        -ftree-vectorize;
        -DNDEBUG
    >
    ${DEFAULT_CXX_DEBUG_INFORMATION_FORMAT};
    ${DEFAULT_CXX_EXCEPTION_HANDLING}
    )
endif()

################################################################################
# Dependencies
################################################################################
set(ADDITIONAL_LIBRARY_DEPENDENCIES
    "$<$<NOT:$<BOOL:${MSVC}>>:-latomic>"
    # GetProcessMemoryInfo() for peak_rss_size() on MinGW builds; harmless
    # in MSVC builds, where psapi.h maps the call to K32 in kernel32.
    "$<$<PLATFORM_ID:Windows>:psapi>"
)
target_link_libraries(${PROJECT_NAME} PRIVATE "${ADDITIONAL_LIBRARY_DEPENDENCIES}")

################################################################################
# Tests
# Separate target. Not part of the main release executable; enable explicitly
# with -DSUBSTRINGS_BUILD_TESTS=ON and build it in the Release configuration.
################################################################################
option(SUBSTRINGS_BUILD_TESTS "Build the substrings test executable" OFF)
if(SUBSTRINGS_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
