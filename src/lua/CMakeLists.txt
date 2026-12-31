add_library(osc_lua STATIC
    lua_state.cpp
    lua_shape.cpp
    init_loader.cpp
    start_script_files.cpp
    engine_bindings.cpp
    blueprint_bindings.cpp
    contract_runner.cpp
    loader_trace.cpp
    deprecated_bindings.cpp
    moho_bindings.cpp
    bindings/ui_camera.cpp
    bindings/sim_manipulator.cpp
    bindings/sim_effects_decals.cpp
    bindings/sim_collision_beam.cpp
    bindings/sim_shield_blip.cpp
    bindings/sim_ai.cpp
    bindings/sim_weapon_projectile.cpp
    bindings/ui_widgets.cpp
    bindings/ui_chrome.cpp
    bindings/ui_world.cpp
    bindings/faf_extensions.cpp
    bindings/ui_lan.cpp
    bindings/ui_lobby.cpp
    bindings/ui_control.cpp
    bindings/ui_economy.cpp
    bindings/sim_unit.cpp
    bindings/ui_globals_session.cpp
    bindings/ui_globals_orders.cpp
    bindings/ui_user_unit.cpp
    bindings/ui_globals_system.cpp
    bindings/ui_special_files.cpp
    bindings/ui_engine_stats.cpp
    bindings/ui_overlay_border.cpp
    mp_net_state.cpp
    lan_lobby.cpp
    sim_bindings.cpp
    sim_loader.cpp
    sync_channel.cpp
    script_task.cpp
    sim_callbacks.cpp
    lua_value.cpp
    lua_profiler.cpp
    scenario_loader.cpp
    game_colors.cpp
    session_config.cpp
    session_manager.cpp
    lua_json.cpp
    category_utils.cpp
    quaternion_lua.cpp
    factory_queue.cpp
    session_chat.cpp
    string_bindings.cpp
    weak_tables.cpp
)
add_library(osc::lua ALIAS osc_lua)

# By itself, because core/game_state.hpp notes errors in it too. GNU's linker reads each library
# once, and in osc_lua, which stands before osc_core, it would not look for it any more.
add_library(osc_smoke STATIC smoke_test.cpp)
target_include_directories(osc_smoke PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(osc_smoke PUBLIC lua50 PRIVATE spdlog::spdlog)

target_include_directories(osc_lua PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(osc_lua
    PUBLIC osc::core osc::scripts osc::vfs osc::sim osc::map osc::audio osc::ui osc::video lua50
    PRIVATE osc::renderer
)

osc_embed_lua(osc_lua game scripts)
