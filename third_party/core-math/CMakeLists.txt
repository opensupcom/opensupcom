# CORE-MATH: sin, atan2 and their like, with the nearest float as the answer on every system.
# PROVENANCE.txt says where the files are from. They are unchanged; core_math.h and
# visual_c++.hpp are ours.

set(CORE_MATH_SOURCES
    atan2f.c
    atanf.c
    cosf.c
    exp2f.c
    log10f.c
    log2.c # for doubles, the others for floats
    logf.c
    sincosf.c
    sinf.c
    tanf.c
)
add_library(core_math STATIC ${CORE_MATH_SOURCES})
target_include_directories(core_math SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

if(MSVC)
    # visual_c++.hpp has what is missing there, and says why it has to be C++.
    set_source_files_properties(${CORE_MATH_SOURCES} PROPERTIES LANGUAGE CXX
        COMPILE_OPTIONS "/FI${CMAKE_CURRENT_SOURCE_DIR}/visual_c++.hpp"
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/visual_c++.hpp")
    target_compile_options(core_math PRIVATE /W0)
else()
    # Whatever flags the build has: with a joined multiply-add, or with sums in another order, they
    # give other answers.
    target_compile_options(core_math PRIVATE -w -fno-fast-math -ffp-contract=off)
    # Without such an instruction in the processor that is built for, fma comes from there. It is exact.
    if(NOT APPLE)
        target_link_libraries(core_math PUBLIC m)
    endif()
    if(OSC_ENABLE_ASAN)
        target_compile_options(core_math PRIVATE -fno-sanitize=undefined)
    endif()
endif()
