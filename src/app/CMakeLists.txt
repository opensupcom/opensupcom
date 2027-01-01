add_library(osc_app STATIC
    app_runtime.cpp
    command_line_match.cpp
    engine_stats.cpp
    host_settings.cpp
    match_start.cpp
    menu_corner.cpp
    overlay_context.cpp
    memory_census.cpp
    preferences_dir.cpp
    replay.cpp
    replay_file.cpp
    score_corner.cpp
    session_runtime.cpp
)
add_library(osc::app ALIAS osc_app)

target_include_directories(osc_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)

target_link_libraries(osc_app
    PUBLIC osc::core osc::vfs osc::lua osc::blueprints osc::sim osc::ui
           osc::renderer osc::audio osc::platform osc::config osc::content
    PRIVATE osc::bootstrap spdlog::spdlog
)

osc_embed_lua(osc_app app scripts)
