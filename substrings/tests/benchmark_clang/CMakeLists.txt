# Separate CMake project for the LLVM/Clang build of the benchmark target.
#
# The upstream tests/CMakeLists.txt assumes MSVC's <experimental/generator>.
# Clang defines _MSC_BUILD but cannot use that header, so this project builds
# the same sources with _MSC_BUILD undefined and the C++23 <generator> header.
cmake_minimum_required(VERSION 3.20 FATAL_ERROR)
project(substrings_benchmarks_clang CXX)

# The default source directory is the repository's own substrings/substrings
# folder. The build script passes this explicitly; the default keeps a bare
# cmake call working from this folder.
if(NOT DEFINED SUBSTRINGS_SRC)
    set(SUBSTRINGS_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../..")
endif()

set(SUBSTRINGS_LLVM_OPT "full" CACHE STRING "o2, full, or debug")
option(SUBSTRINGS_LLVM_AVX2 "Enable /arch:AVX2" ON)
option(SUBSTRINGS_LLVM_IPO "Enable LLVM LTO" OFF)
# Split CPU-worker / I/O-stream entry point used by --mode thread_matrix.
option(SUBSTRINGS_LLVM_THREADSPLIT "Enable ThreadPlan in the benchmark target" ON)
# Worker-count default as a multiple of x1; empty keeps DFLT_THREADS_MULT from
# Substrings.hpp. Same knob as SUBSTRINGS_THREADS_MULT in the MSVC project.
set(SUBSTRINGS_LLVM_THREADS_MULT "" CACHE STRING
    "Worker-count default as a multiple of x1; empty keeps the header value")

set(SRC "${SUBSTRINGS_SRC}")

add_executable(substrings_benchmarks
    "${SRC}/tests/benchmark_substrings.cpp"
    "${SRC}/Substrings.cpp"
    "${SRC}/EntropyCache.cpp"
    "${SRC}/Matcher.cpp"
    "${SRC}/system.cpp"
    "${SRC}/cli.cpp"
)

target_include_directories(substrings_benchmarks PRIVATE
    "${SRC}"
    "${SRC}/thirdpts/parallel-hashmap/parallel_hashmap"
    "${SRC}/thirdpts/difflib/src"
    "${SRC}/thirdpts/cxxopts/include"
    "${SRC}/thirdpts/taskflow"
)

target_compile_definitions(substrings_benchmarks PRIVATE
    _SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS
)

if(SUBSTRINGS_LLVM_THREADSPLIT)
    target_compile_definitions(substrings_benchmarks PRIVATE SUBSTRINGS_THREAD_SPLIT)
endif()

if(SUBSTRINGS_LLVM_THREADS_MULT)
    target_compile_definitions(substrings_benchmarks PRIVATE
        SUBSTRINGS_THREADS_MULT=${SUBSTRINGS_LLVM_THREADS_MULT}u
    )
endif()

# system.cpp chooses its OS branch from _MSC_BUILD or __MINGW32__.
# This build undefines _MSC_BUILD for the C++23 <generator> header, so mark
# system.cpp as a Windows (MinGW-style) source separately.
set_source_files_properties(
    "${SRC}/system.cpp"
    PROPERTIES COMPILE_DEFINITIONS "__MINGW32__"
)

if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    set(RELEASE_FLAGS "")
    if(SUBSTRINGS_LLVM_OPT STREQUAL "o2")
        set(RELEASE_FLAGS "/O2")
    elseif(SUBSTRINGS_LLVM_OPT STREQUAL "full")
        set(RELEASE_FLAGS "/O2" "/Ob2" "/Oi")
    elseif(SUBSTRINGS_LLVM_OPT STREQUAL "debug")
        set(RELEASE_FLAGS "")
    else()
        message(FATAL_ERROR "SUBSTRINGS_LLVM_OPT must be o2, full, or debug")
    endif()

    if(SUBSTRINGS_LLVM_AVX2)
        list(APPEND RELEASE_FLAGS "/arch:AVX2")
    endif()

    set(GEN_RELEASE_FLAGS "")
    foreach(flag IN LISTS RELEASE_FLAGS)
        list(APPEND GEN_RELEASE_FLAGS "$<$<CONFIG:Release>:${flag}>")
    endforeach()

    if(SUBSTRINGS_LLVM_IPO)
        list(APPEND GEN_RELEASE_FLAGS "$<$<CONFIG:Release>:-flto>")
    endif()

    target_compile_options(substrings_benchmarks PRIVATE
        ${GEN_RELEASE_FLAGS}
        /EHsc
        /W3
        /permissive-
        -U_MSC_BUILD
        /std:c++latest
    )
else()
    message(FATAL_ERROR "This project is intended for clang-cl only")
endif()
