# Runs the .lua files of ours that are packed into the program, see cmake/embed_lua.cmake.
add_library(osc_scripts STATIC embedded_script.cpp)
add_library(osc::scripts ALIAS osc_scripts)
target_include_directories(osc_scripts PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(osc_scripts PUBLIC osc::core lua50)
