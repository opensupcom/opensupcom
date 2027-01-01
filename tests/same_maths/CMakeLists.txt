# same_maths: what a match calculates with gives the same bits here as everywhere else. It is a
# part of the build, and a project of its own as well, which needs neither the other libraries nor
# a graphics card, so that it can run on each system for every pull request:
#
#   cmake -S tests/same_maths -B build-maths && cmake --build build-maths --config Release
#   ctest --test-dir build-maths -C Release --output-on-failure
cmake_minimum_required(VERSION 3.26)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(OpenSupcomSameMaths LANGUAGES C CXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    if(NOT CMAKE_BUILD_TYPE)
        set(CMAKE_BUILD_TYPE RelWithDebInfo)
    endif()
    set(OSC_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)
    include(${OSC_ROOT}/cmake/same_numbers.cmake)
    add_subdirectory(${OSC_ROOT}/third_party/core-math core-math)
    add_subdirectory(${OSC_ROOT}/third_party/lua-5.0 lua-5.0)
    include(${OSC_ROOT}/src/core/maths.cmake)
    enable_testing()
endif()

add_executable(osc_same_maths same_maths.cpp)
target_link_libraries(osc_same_maths PRIVATE osc_maths lua50)
add_test(NAME same_maths COMMAND osc_same_maths)
