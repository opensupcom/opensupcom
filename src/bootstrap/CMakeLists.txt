# The setup screen of a first start and what it needs. It has a Lua state, controls and sound of
# its own and must not touch the simulation: tools/include_boundary.py forbids sim, blueprints
# and map here.
add_library(osc_bootstrap STATIC
    boot_state.cpp
    shell_model.cpp
    shell_input.cpp
    shell_painter.cpp
    shell_raster.cpp
    text_face.cpp
    renderer_painter.cpp
    bootstrap_resources.cpp
    bootstrap_host.cpp
    bootstrap_audio.cpp
    bootstrap_bindings.cpp
    fa_path_record.cpp
    setup_shell.cpp
)
add_library(osc::bootstrap ALIAS osc_bootstrap)

target_include_directories(osc_bootstrap PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
# For stb_truetype. text_face.cpp has a copy of its own, so nothing is linked.
target_include_directories(osc_bootstrap SYSTEM PRIVATE ${CMAKE_SOURCE_DIR}/third_party)

# osc::lua brings the simulation in for the linker, so what must not be used is checked by the
# includes instead. lua50 is named too, because the bindings use its C functions directly.
target_link_libraries(osc_bootstrap
    PUBLIC osc::config osc::platform osc::content osc::lua osc::renderer
           osc::audio
    PRIVATE lua50 spdlog::spdlog
)

# -- The files that come with the program --
# Copied into the build folder, so that a run from there and the tests find them as the finished
# program does: in a resource folder.
set(OSC_BOOTSTRAP_STAGE_DIR "${CMAKE_BINARY_DIR}/resources/bootstrap")

set(OSC_BOOTSTRAP_BUNDLE_FILES
    bootstrap.manifest
    assets/button_dis_brd_horz_um.png
    assets/button_dis_brd_ll.png
    assets/button_dis_brd_lm.png
    assets/button_dis_brd_lr.png
    assets/button_dis_brd_m.png
    assets/button_dis_brd_ul.png
    assets/button_dis_brd_ur.png
    assets/button_dis_brd_vert_l.png
    assets/button_dis_brd_vert_r.png
    assets/button_down_brd_horz_um.png
    assets/button_down_brd_ll.png
    assets/button_down_brd_lm.png
    assets/button_down_brd_lr.png
    assets/button_down_brd_m.png
    assets/button_down_brd_ul.png
    assets/button_down_brd_ur.png
    assets/button_down_brd_vert_l.png
    assets/button_down_brd_vert_r.png
    assets/button_over_brd_horz_um.png
    assets/button_over_brd_ll.png
    assets/button_over_brd_lm.png
    assets/button_over_brd_lr.png
    assets/button_over_brd_m.png
    assets/button_over_brd_ul.png
    assets/button_over_brd_ur.png
    assets/button_over_brd_vert_l.png
    assets/button_over_brd_vert_r.png
    assets/button_up_brd_horz_um.png
    assets/button_up_brd_ll.png
    assets/button_up_brd_lm.png
    assets/button_up_brd_lr.png
    assets/button_up_brd_m.png
    assets/button_up_brd_ul.png
    assets/button_up_brd_ur.png
    assets/button_up_brd_vert_l.png
    assets/button_up_brd_vert_r.png
    assets/check_off.png
    assets/check_off_dis.png
    assets/check_on.png
    assets/check_on_dis.png
    assets/divider_horz.png
    assets/field_brd_horz_um.png
    assets/field_brd_ll.png
    assets/field_brd_lm.png
    assets/field_brd_lr.png
    assets/field_brd_m.png
    assets/field_brd_ul.png
    assets/field_brd_ur.png
    assets/field_brd_vert_l.png
    assets/field_brd_vert_r.png
    assets/field_focus_brd_horz_um.png
    assets/field_focus_brd_ll.png
    assets/field_focus_brd_lm.png
    assets/field_focus_brd_lr.png
    assets/field_focus_brd_m.png
    assets/field_focus_brd_ul.png
    assets/field_focus_brd_ur.png
    assets/field_focus_brd_vert_l.png
    assets/field_focus_brd_vert_r.png
    assets/opensupcom-logo.png
    assets/ChakraPetch-Regular.ttf
    assets/OFL-ChakraPetch.txt
    assets/osc-setup-5x7.oscfont
    assets/setup-ambience.ogg
    assets/panel_brd_horz_um.png
    assets/panel_brd_ll.png
    assets/panel_brd_lm.png
    assets/panel_brd_lr.png
    assets/panel_brd_m.png
    assets/panel_brd_ul.png
    assets/panel_brd_ur.png
    assets/panel_brd_vert_l.png
    assets/panel_brd_vert_r.png
    assets/panel_corner_accent.png
    assets/status_error.png
    assets/status_ok.png
    assets/status_warning.png
    lua/init_retail.lua
    lua/layout.lua
    lua/setup.lua
    lua/strings_en.lua
    lua/widgets.lua
    assets/PROVENANCE.txt
    assets/PROVENANCE-visual-package.txt
)

set(OSC_BOOTSTRAP_STAGED_FILES)
foreach(rel IN LISTS OSC_BOOTSTRAP_BUNDLE_FILES)
    set(src "${CMAKE_CURRENT_SOURCE_DIR}/${rel}")
    set(dst "${OSC_BOOTSTRAP_STAGE_DIR}/${rel}")
    # File by file, so that a changed one is copied again with the next build.
    add_custom_command(
        OUTPUT "${dst}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${src}" "${dst}"
        DEPENDS "${src}"
        COMMENT "Staging bootstrap bundle: ${rel}"
        VERBATIM)
    list(APPEND OSC_BOOTSTRAP_STAGED_FILES "${dst}")
endforeach()

# Takes away what is no longer in the list, or it would stay in the folder and in the package.
add_custom_target(osc_bootstrap_bundle ALL
    COMMAND ${CMAKE_COMMAND}
            -DSTAGE=${OSC_BOOTSTRAP_STAGE_DIR}
            "-DKEEP=${OSC_BOOTSTRAP_BUNDLE_FILES}"
            -P "${CMAKE_SOURCE_DIR}/tools/prune_staged_bundle.cmake"
    DEPENDS ${OSC_BOOTSTRAP_STAGED_FILES}
    COMMENT "Pruning unlisted files from the bootstrap bundle"
    VERBATIM)
add_dependencies(osc_bootstrap osc_bootstrap_bundle)

# The path in the build tree, for tests. See developer_resource_dir().
target_compile_definitions(osc_bootstrap PUBLIC
    OSC_BOOTSTRAP_DEV_RESOURCE_DIR="${CMAKE_BINARY_DIR}/resources")
