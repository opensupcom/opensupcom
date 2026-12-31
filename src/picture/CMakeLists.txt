add_library(osc_picture STATIC
    decal_sight.cpp
    effects_maker.cpp
    picture.cpp
    picture_difference.cpp
    picture_maker.cpp
    picture_source.cpp
    sight.cpp
    unit_details.cpp
)
add_library(osc::picture ALIAS osc_picture)

target_include_directories(osc_picture PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(osc_picture
    PUBLIC osc::core osc::map osc::sim
)
