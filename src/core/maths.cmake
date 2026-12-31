# sin, atan2 and their like, for the simulation and for Lua. A file of its own, because the
# small project in tests/same_maths builds them as well.
add_library(osc_maths STATIC ${CMAKE_CURRENT_LIST_DIR}/maths.cpp)
target_include_directories(osc_maths PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
target_link_libraries(osc_maths PUBLIC core_math)
# Whatever flags the rest of the build has.
if(MSVC)
    target_compile_options(osc_maths PRIVATE /fp:precise)
else()
    target_compile_options(osc_maths PRIVATE -fno-fast-math -ffp-contract=off)
endif()
