# The settings of the program and where each comes from. Without osc::core, which would bring
# Lua along; tools/include_boundary.py checks that.
add_library(osc_config STATIC
    value_source.cpp
    host_config.cpp
    validation.cpp
    resolver.cpp
    command_line.cpp
    config_file.cpp
)
add_library(osc::config ALIAS osc_config)

target_include_directories(osc_config PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(osc_config
    PUBLIC spdlog::spdlog fmt::fmt
    # Only config_file.cpp knows JSON.
    PRIVATE nlohmann_json::nlohmann_json
)
