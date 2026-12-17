# Separate CMake project for benchmark helpers.
#
# These helpers are not part of the main library or the test targets. They are
# small command-line tools used by the benchmark scripts. The source tree of the
# library is the repository's own substrings\ folder; pass -DSUBSTRINGS_SRC when
# the layout differs.
cmake_minimum_required(VERSION 3.16 FATAL_ERROR)
project(substrings_bench_helpers CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
    set(CMAKE_CXX_FLAGS "")
    set(CMAKE_CXX_FLAGS_RELEASE "")
endif()

if(NOT DEFINED SUBSTRINGS_SRC)
    set(SUBSTRINGS_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../..")
endif()

add_executable(disktype
    disktype.cpp
    ${SUBSTRINGS_SRC}/system.cpp
)
target_include_directories(disktype PRIVATE ${SUBSTRINGS_SRC})

add_executable(genfile genfile.cpp)

if(MSVC)
    target_compile_options(disktype PRIVATE /O2 /EHsc)
    target_compile_options(genfile PRIVATE /O2 /EHsc)
endif()
