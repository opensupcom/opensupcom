add_library(osc_ui STATIC
    build_in_hand.cpp
    command_mode.cpp
    console_command.cpp
    control_layout.cpp
    edit_control.cpp
    keyboard_focus.cpp
    console_var.cpp
    lua_call.cpp
    saved_options.cpp
    scrolling.cpp
    selection_events.cpp
    ui_control.cpp
    ui_dispatch.cpp
    font_metrics_provider.cpp
    input_handler.cpp
    typeface.cpp
    keymap.cpp
    wld_ui_provider.cpp
    world_view.cpp
)
add_library(osc::ui ALIAS osc_ui)

target_include_directories(osc_ui
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_include_directories(osc_ui SYSTEM
    PRIVATE ${CMAKE_SOURCE_DIR}/third_party
)
target_link_libraries(osc_ui
    PUBLIC osc::core
    PRIVATE osc::scripts glfw lua50 spdlog::spdlog osc::vfs osc::map osc::video
            # world_view.cpp includes renderer/renderer.hpp
            Vulkan::Vulkan GPUOpen::VulkanMemoryAllocator
)

osc_embed_lua(osc_ui interface scripts)
