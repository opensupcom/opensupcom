add_library(osc_renderer STATIC
    renderer.cpp
    renderer_cartographic.cpp
    renderer_ground.cpp
    renderer_ranges.cpp
    shadow_projection.cpp
    presentation_switches.cpp
    bloom.cpp
    decal_sight.cpp
    world_border.cpp
    buffer_patch.cpp
    ground_detail.cpp
    terrain_mesh.cpp
    terrain_technique.cpp
    render_transform.cpp
    unit_renderer.cpp
    water_renderer.cpp
    mesh_cache.cpp
    mesh_extent_probe.cpp
    multisample.cpp
    texture_cache.cpp
    dds_parser.cpp
    dds_decode.cpp
    camera.cpp
    cartographic_map.cpp
    cartographic_renderer.cpp
    frustum.cpp
    shader_utils.cpp
    pipeline_builder.cpp
    pipeline_validation.cpp
    vk_utils.cpp
    growing_buffer.cpp
    ui_renderer.cpp
    font_cache.cpp
    input_handler.cpp
    overlay_renderer.cpp
    command_graph.cpp
    command_renderer.cpp
    terrain_preview.cpp
    strategic_icon_renderer.cpp
    vision_renderer.cpp
    boundary_renderer.cpp
    sky_dome.cpp
    sky_renderer.cpp
    build_squares.cpp
    square_renderer.cpp
    range_overlays.cpp
    team_colors.cpp
    range_renderer.cpp
    emitter_blueprint.cpp
    particle_system.cpp
    particle_renderer.cpp
    beam_renderer.cpp
    selection_renderer.cpp
    profile_overlay.cpp
    performance_overlay.cpp
    draw_counter.cpp
    gpu_timer.cpp
    full_screen.cpp
    frame_capture.cpp  # pictures for tests
)
add_library(osc::renderer ALIAS osc_renderer)

target_include_directories(osc_renderer
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_include_directories(osc_renderer SYSTEM
    PRIVATE ${CMAKE_SOURCE_DIR}/third_party
)

target_link_libraries(osc_renderer
    PUBLIC osc::core osc::map osc::sim osc::picture osc::ui
           Vulkan::Vulkan GPUOpen::VulkanMemoryAllocator
    PRIVATE glfw vk-bootstrap::vk-bootstrap unofficial::shaderc::shaderc
            spdlog::spdlog osc::vfs osc::blueprints ZLIB::ZLIB
)
