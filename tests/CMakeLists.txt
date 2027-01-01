# For the tests that are shell scripts. On Windows it is the one that Git brings: the folder of the
# system may have a bash too, and that one is of a Linux beside it and sees other files.
if(WIN32)
    find_package(Git REQUIRED)
    get_filename_component(osc_git_folder "${GIT_EXECUTABLE}" DIRECTORY)
    find_program(OSC_BASH bash NO_DEFAULT_PATH REQUIRED
        PATHS "${osc_git_folder}/../bin" "${osc_git_folder}/../../bin")
else()
    find_program(OSC_BASH bash REQUIRED)
endif()

add_executable(osc_tests
    test_technique.cpp
    test_vfs.cpp
    test_hostile_files.cpp  # lengths and counts that lie, for every reader
    test_hostile_mounts.cpp  # archives and folders that try to get out
    test_hostile_packets.cpp  # LAN messages that lie
    alloc_probe.cpp
    test_camera.cpp
    test_worldview_input.cpp
    test_type_selection.cpp  # double-click and Ctrl
    test_mouse_pick.cpp  # what the mouse is on
    test_lua_state.cpp
    test_binding_placement.cpp
    test_init_loader.cpp
    test_start_script_files.cpp
    test_blueprint_loading.cpp
    test_unit_script_class.cpp  # the script class of factories
    test_map.cpp
    test_path_search.cpp  # against Dijkstra
    test_anim_blend.cpp
    test_directional_anim.cpp
    test_anim_retail.cpp
    test_scm_mesh.cpp  # the second texture coordinates
    test_dds_decode.cpp
    test_ground_detail.cpp  # the ground from every height, or from fewer
    test_decal_geometry.cpp  # the flat test, and the ground under it
    test_decal_material.cpp
    test_shadow_fidelity.cpp  # depth, mask and blur
    test_shadow_projection.cpp
    test_decal_lifecycle.cpp  # how decals fade, and their groups
    test_dropped_args.cpp  # arguments that were read and not used
    test_entity_order.cpp
    test_loader_trace.cpp
    test_deprecation_evidence.cpp
    test_frustum.cpp
    test_sky.cpp  # the dome over the map, and who sees it
    test_lod.cpp
    test_death_anim.cpp
    test_preferences.cpp
    test_log_init.cpp
    test_player_log.cpp        # what a bug report starts from
    test_lua_json.cpp
    test_localization.cpp
    test_terrain_quadtree.cpp
    test_phase1.cpp
    test_smoke_test.cpp
    test_smoke_harness.cpp
    test_army_stats.cpp
    test_air_refueling.cpp  # fuel
    test_staging_reservations.cpp
    test_air_destination.cpp
    test_air_combat.cpp
    test_air_flight.cpp  # ordinary flight, in both games
    test_attack_precedence.cpp  # an ordered target against one chosen before
    test_category_expression.cpp
    test_entity_category_string.cpp  # a blueprint's name as a text
    test_victory.cpp
    test_fow.cpp
    test_blip_table.cpp
    test_sync.cpp
    test_command_scheduler.cpp
    test_no_rush.cpp
    test_replay.cpp  # a match in a file
    test_due_ticks.cpp  # how many a frame plays
    test_input_codec.cpp  # what players send, as bytes
    test_command_source.cpp
    test_stub_implementations.cpp
    test_rect_queries.cpp
    test_issue_handle_guard.cpp  # Issue* with a handle that is none
    test_script_sandbox.cpp     # what a map or mod script can reach on the host
    test_projectile_corpus_contracts.cpp  # projectiles, from the game's files
    test_session_globals.cpp  # and GetEconData
    test_scroller_overlay_bindings.cpp
    test_frame_capture.cpp  # PNG and signature
    test_camera_films.cpp  # the camera of the missions' films
    test_camera_zoom_curve.cpp  # from the zoom to pitch and field of view
    test_camera_zoom_anchor.cpp
    test_camera_clamp.cpp  # how far the point looked at may go
    test_cartographic.cpp      # the minimap's camera and map
    test_range_outline.cpp
    test_range_overlays.cpp
    test_range_places.cpp
    test_range_renderer.cpp    # and how they are drawn, on a device
    test_boundary_renderer.cpp  # black beyond the ground in play, needs a device
    test_build_squares.cpp
    test_lua_dialect.cpp
    test_handicap.cpp
    test_game_profile.cpp
    test_thread_kill.cpp
    test_thread_wait.cpp
    test_two_sides.cpp             # the match and the interface on two threads
    test_picture.cpp               # what the match hands over to be drawn
    test_starting_layer.cpp
    test_footprint_ground.cpp  # may this body stand here
    test_route.cpp  # units that follow a route
    test_collision_beam.cpp
    test_team_share_overflow.cpp
    test_lockstep.cpp
    test_tcp_transport.cpp
    test_command_routing.cpp
    test_repair_task_lifetime.cpp  # a repair that is broken off
    test_beam_trace.cpp  # the log of beams
    test_mesh_extent_probe.cpp  # by corners, not by origins
    ${CMAKE_SOURCE_DIR}/src/diagnostics/mesh_extent_probe.cpp
    test_ui_session_lifetime.cpp
    test_motion_coupling.cpp
    test_surface_collision.cpp  # how units push each other
    test_crowd.cpp  # what is asked of all that is near, against looking at everybody
    test_formation_layout.cpp  # the places in a formation
    test_formation_drag.cpp  # dragging with the right button
    test_surface_pick.cpp # what a camera ray lands on
    test_surface_spline.cpp  # the curve on which units drive
    test_motion_state_contract.cpp  # Cruise, TopSpeed, Stopping, Stopped
    test_walk_anim_at_rest.cpp  # a unit at rest does not walk
    test_render_interpolation.cpp  # between two ticks
    test_transport_cargo_graph.cpp
    test_transport_slot_class.cpp
    test_mesh_paths.cpp  # where a mesh file is
    test_carrier_storage.cpp  # places are not bones
    test_army_start_height.cpp
    test_prop_categories.cpp
    test_digest_state.cpp
    test_garbage_collection.cpp
    test_factory_rally.cpp
    test_enhance_command.cpp
    test_script_task.cpp
    test_silo_build.cpp
    test_placement_geometry.cpp
    test_damage_contract.cpp
    test_projectile_physics.cpp
    test_projectile_destroy_queue.cpp
    test_combat_census.cpp  # health lost, and hits
    test_binding_contract_projectile_weapon.cpp  # the functions of projectiles and weapons
    test_binding_contract_unit.cpp  # of units
    test_binding_contract_entity.cpp  # of entities
    test_binding_contract_aibrain.cpp  # of CAiBrain
    test_binding_contract_platoon.cpp
    test_binding_contract_personality.cpp
    test_binding_contract_global.cpp
    test_overlay_context.cpp
    test_frame_lengths.cpp
    test_frame_meter.cpp
    test_match_thread.cpp
    test_beat_clock.cpp
    test_input_beside_match.cpp
    test_missing_bindings.cpp
    test_map_painting.cpp  # UI_Draw* and OnRenderWorld
    test_command_graph.cpp  # the lines of orders
    test_right_mouse_order.cpp  # what a right click on a thing is
    test_ui_controls.cpp
    test_bad_position.cpp  # 0/0 as a place
    test_picture_file.cpp  # PNG, TGA, and no picture at all
    test_interface_limits.cpp  # full interfaces, their windows, edges of pictures
    test_profiler.cpp
    test_session_config.cpp
    test_bitmap_initial_visual.cpp
    test_text_width.cpp            # as wide as it was measured
    test_edit_control.cpp          # CMauiEdit: typing, selection, focus
    test_embedded_script.cpp       # our own Lua files inside the program
    test_string_bindings.cpp  # characters and colours
    test_key_codes.cpp  # event.KeyCode
    test_sim_rand.cpp
    test_mux_transport.cpp
    test_lan_lobby.cpp
    test_video_decoder.cpp
    test_movie_control.cpp         # a film to its end
    test_particles.cpp
    test_beams.cpp
    test_ui_extent.cpp
    test_ui_interaction_globals.cpp  # the functions that clicks in a match need
    test_special_files.cpp  # the browsers of files, and the score screen
    test_strategic_icons.cpp  # which icon a unit has
    test_life_bar.cpp  # the size of life bars
    test_audio.cpp  # banks, languages and the functions for sound
    test_audio_levels.cpp  # how loud a sound is, and whether it is heard at all
    test_audio_culling.cpp  # quieter from far up
    test_terrain_types.cpp  # the layer of ground types in a map
    test_effect_bones.cpp  # bones by name
    # Here, because it runs real Lua and so needs the whole engine; osc_first_run_tests has
    # neither.
    test_bootstrap_ui.cpp
    # The setup screen as pixels, without a GPU.
    test_shell_raster.cpp
    test_water_fidelity.cpp  # the tables for the water
    test_mesh_descriptor_contract.cpp
    test_pipeline_validation.cpp  # every pipeline, and the limits of the device
    test_terrain_normal_target.cpp  # its size, and its directions
    gpu_probe.cpp              # the real shader programs, one pixel at a time
    test_mesh_lighting.cpp  # the sun, and the reflected sky
    test_particle_blend.cpp  # on real pixels
    test_decal_sight.cpp  # which armies have found a decal
    test_bloom.cpp  # glow
    test_emitter_params.cpp  # what a script sets at an emitter
    test_texture_life.cpp  # the textures of a scene
    test_mesh_reclaim.cpp      # prop opacity and shadow under reclaim
    test_mesh_effect_file.cpp  # the table of techniques against the game's mesh.fx
    test_terrain_program.cpp  # the three techniques that mix
    test_mesh_materials.cpp  # what the materials draw
    test_scene_backdrop.cpp  # the ground's technique, fog, selection
    test_app_clock.cpp
    test_height_changes.cpp  # what follows when the ground is levelled
)

# A new shader is found by itself.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/renderer/shader_utils.hpp")
file(STRINGS "${CMAKE_SOURCE_DIR}/src/renderer/shader_utils.hpp" OSC_SHADER_DECLS
    REGEX "^extern const char\\* [a-z_]+;")
set(OSC_SHADER_CENSUS "")
foreach(decl IN LISTS OSC_SHADER_DECLS)
    string(REGEX MATCH "char\\* ([a-z_]+)" _ "${decl}")
    set(shader_name "${CMAKE_MATCH_1}")
    if(shader_name MATCHES "_vert$")
        set(vertex true)
    elseif(shader_name MATCHES "_frag$")
        set(vertex false)
    else()
        message(FATAL_ERROR "Cannot infer shader stage: ${shader_name}")
    endif()
    string(APPEND OSC_SHADER_CENSUS "OSC_SHADER(${shader_name}, ${vertex})\n")
endforeach()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/embedded_shader_census.inc"
    CONTENT "${OSC_SHADER_CENSUS}")
target_include_directories(osc_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

# A small world that writes what it is after each tick. A script runs it twice and names the
# first tick and field that differ.
add_executable(osc_determinism_probe determinism_probe.cpp)
target_link_libraries(osc_determinism_probe PRIVATE osc::sim osc::lua)

# What a match calculates with, held against the same on every other system.
add_subdirectory(same_maths)

# Every reader over every real file, or over damaged copies.
add_executable(osc_parser_sweep parser_sweep.cpp alloc_probe.cpp)
target_link_libraries(osc_parser_sweep PRIVATE
    osc::vfs osc::map osc::sim osc::lua osc::renderer osc::audio osc::video)
# The checks on hostile files must not turn away a real one.
add_test(NAME parser_real_files
         COMMAND osc_parser_sweep --installed
                 --types dds,png,tga,sca,scm,scmap,sfd,xwb,xsb,xgs)
set_tests_properties(parser_real_files PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 600)

# How long the path search takes on real maps. No test, because that depends on the computer.
add_executable(osc_path_bench path_search_bench.cpp)
target_link_libraries(osc_path_bench PRIVATE osc::map)

# A second program for the first start: it does not link the renderer or the simulation, which
# shows that choosing the settings needs no window, no Lua and no game.
add_executable(osc_first_run_tests
    test_host_config_precedence.cpp   # the required gate
    test_first_run_contracts.cpp      # anti-drift invariants
    test_config_persistence.cpp
    test_command_line.cpp
    test_content_validation.cpp
    test_start_again.cpp
)
target_link_libraries(osc_first_run_tests PRIVATE
    Catch2::Catch2WithMain
    osc::config
    osc::platform
    osc::content
)
# Tests write here and nowhere else.
target_compile_definitions(osc_first_run_tests PRIVATE
    OSC_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/first-run-artifacts"
    OSC_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

# Only with OSC_ENABLE_WMA_TRANSCODE.
if(OSC_ENABLE_WMA_TRANSCODE)
    target_sources(osc_tests PRIVATE test_audio_wma.cpp)
    target_compile_definitions(osc_tests PRIVATE OSC_ENABLE_WMA_TRANSCODE)
endif()

target_link_libraries(osc_tests PRIVATE
    unofficial::shaderc::shaderc
    vk-bootstrap::vk-bootstrap  # gpu_probe: a device with no window
    Catch2::Catch2WithMain
    osc::core
    osc::vfs
    osc::map
    osc::lua
    osc::blueprints
    osc::sim
    osc::renderer
    osc::video
    osc::audio
    osc::app  # for the test that takes a match apart
    osc::bootstrap  # the setup screen
    ZLIB::ZLIB          # test_frame_capture decodes what write_png emitted
)

# Tests write here and nowhere else.
target_compile_definitions(osc_tests PRIVATE
    OSC_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/test-artifacts")

# The tables in tests/data are read when the tests run.
target_compile_definitions(osc_tests PRIVATE
    OSC_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    OSC_TEST_RESOURCE_DIR="${CMAKE_BINARY_DIR}/resources")

if(MSVC)
    # As the program itself: names of files are UTF-8, and the main thread has 8 MB.
    foreach(tests osc_tests osc_first_run_tests osc_parser_sweep)
        target_sources(${tests} PRIVATE "${CMAKE_SOURCE_DIR}/cmake/utf8.manifest")
        target_link_options(${tests} PRIVATE /STACK:8388608)
    endforeach()
endif()

include(Catch)
# Silent. Not without sound altogether, or the tests of it would check nothing.
catch_discover_tests(osc_tests PROPERTIES ENVIRONMENT "OSC_MUTE_AUDIO=1")

# Every test once more, all in one process: each has a process of its own above, so nothing
# there shows a test that spoils something for the next one. By name, because that is always the
# same order and mixes the files. Alone, because it writes to the same folders.
add_test(NAME osc_tests_single_process
         COMMAND osc_tests --order lex)
set_tests_properties(osc_tests_single_process PROPERTIES
    ENVIRONMENT "OSC_MUTE_AUDIO=1"
    RUN_SERIAL TRUE
    TIMEOUT 900)

# The tests that draw, once more under Metal's own checks: a draw without its descriptor
# set reads what lies there instead, and only now and then the GPU trips over it.
add_test(NAME gpu_tests_checked
         COMMAND "${CMAKE_COMMAND}"
                 -DTESTS=$<TARGET_FILE:osc_tests>
                 -P ${CMAKE_SOURCE_DIR}/tests/check_gpu_tests_checked.cmake)
set_tests_properties(gpu_tests_checked PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 900)
if(NOT APPLE)
    # There is no Metal elsewhere. ctest says "Disabled" and does not count it as passed.
    set_tests_properties(gpu_tests_checked PROPERTIES DISABLED TRUE)
endif()

# There is no sound in this one.
catch_discover_tests(osc_first_run_tests)

# The environment names the game's folder, and the log has to say so. Needs no game: the init
# file is not there on purpose. The text decides and not the exit code.
add_test(NAME first_run_env_override
         COMMAND $<TARGET_FILE:opensupcom>
                 --init /osc-test/no-such-init.lua --ticks 1)
set_tests_properties(first_run_env_override PROPERTIES
    ENVIRONMENT "OSC_FA_PATH=/osc-test/fa-from-env"
    PASS_REGULAR_EXPRESSION
        "FA path:.*/osc-test/fa-from-env.*environment OSC_FA_PATH")

# And an option counts more than the environment.
add_test(NAME first_run_cli_beats_env
         COMMAND $<TARGET_FILE:opensupcom>
                 --init /osc-test/no-such-init.lua
                 --fa-path /osc-test/fa-from-cli --ticks 1)
set_tests_properties(first_run_cli_beats_env PROPERTIES
    ENVIRONMENT "OSC_FA_PATH=/osc-test/fa-from-env"
    PASS_REGULAR_EXPRESSION
        "FA path:.*/osc-test/fa-from-cli.*command-line --fa-path")

# A wrong value is reported by its name and where it came from.
add_test(NAME first_run_invalid_override_names_itself
         COMMAND $<TARGET_FILE:opensupcom>
                 --init /osc-test/no-such-init.lua --ticks 1)
set_tests_properties(first_run_invalid_override_names_itself PROPERTIES
    ENVIRONMENT "OSC_PROFILE=nonsense"
    PASS_REGULAR_EXPRESSION
        "OSC_PROFILE \\(environment\\).*expected retail or faf")

# config.json is read, and counts less than the environment. By a file in tests/data.
add_test(NAME first_run_reads_config_json
         COMMAND $<TARGET_FILE:opensupcom>
                 --config "${CMAKE_CURRENT_SOURCE_DIR}/data/first_run_config.json"
                 --init /osc-test/no-such-init.lua --ticks 1)
set_tests_properties(first_run_reads_config_json PROPERTIES
    # Whoever has loaded .opensupcom.env has these set, and they would count more.
    ENVIRONMENT_MODIFICATION
        "OSC_FA_PATH=unset:;OSC_FAF_PATH=unset:;OSC_PROFILE=unset:"
    PASS_REGULAR_EXPRESSION
        "FA path:.*/osc-test/fa-from-json.*config\\.json content\\.faPath")

add_test(NAME first_run_env_beats_config_json
         COMMAND $<TARGET_FILE:opensupcom>
                 --config "${CMAKE_CURRENT_SOURCE_DIR}/data/first_run_config.json"
                 --init /osc-test/no-such-init.lua --ticks 1)
set_tests_properties(first_run_env_beats_config_json PROPERTIES
    ENVIRONMENT "OSC_FA_PATH=/osc-test/fa-from-env"
    PASS_REGULAR_EXPRESSION
        "FA path:.*/osc-test/fa-from-env.*environment OSC_FA_PATH")

# Without any settings and without a game the setup screen comes up. Needs a graphics card, else
# exit code 77. --first-run-frames ends it.
add_test(NAME first_run_reaches_interactive_frame
         COMMAND "${CMAKE_COMMAND}"
                 -DENGINE=$<TARGET_FILE:opensupcom>
                 -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/first-run-frame
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/run_first_run_frame.cmake")
set_tests_properties(first_run_reaches_interactive_frame PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 180)

# The same when the settings name a folder that is gone.
add_test(NAME stale_config_reopens_setup
         COMMAND "${CMAKE_COMMAND}"
                 -DENGINE=$<TARGET_FILE:opensupcom>
                 -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/stale-config-frame
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/run_stale_config_frame.cmake")
set_tests_properties(stale_config_reopens_setup PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 180)

# And what was found on the computer is on it: two runs that differ in that alone.
add_test(NAME discovery_candidates_are_shown
         COMMAND "${CMAKE_COMMAND}"
                 -DENGINE=$<TARGET_FILE:opensupcom>
                 -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/discovery-candidates
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/run_discovery_candidates.cmake")
set_tests_properties(discovery_candidates_are_shown PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 240)

# The same for the finished app, from another folder and without the source.
if(APPLE)
    add_test(NAME installed_bundle_gate
             # The build folder; the script adds /OpenSupcom.app.
             COMMAND "${CMAKE_COMMAND}" -E env "${OSC_BASH}"
                     "${CMAKE_SOURCE_DIR}/tools/test_installed_bundle.sh"
                     "${CMAKE_BINARY_DIR}"
             WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    # Alone, because it moves the build tree's own files out of the way for a moment.
    set_tests_properties(installed_bundle_gate PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300 RUN_SERIAL TRUE)
endif()

# No function that scripts call may get lost: tools/binding_ledger.py --check against its
# baseline, also for each class. Needs no game.
foreach(profile faf vanilla)
    add_test(NAME factory_pose_${profile}
        COMMAND "${CMAKE_COMMAND}" -DENGINE=$<TARGET_FILE:opensupcom>
            -DPROFILE=${profile} -P "${CMAKE_SOURCE_DIR}/tests/check_factory_pose_gate.cmake")
    set_tests_properties(factory_pose_${profile} PROPERTIES TIMEOUT 330 SKIP_RETURN_CODE 77)
endforeach()
# Pictures are deleted after a test has passed, and of those that failed only a few are kept.
add_test(NAME capture_dirs_selftest
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/test_capture_dirs.py")
add_test(NAME beam_material_capture
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_beam_material_capture.py"
        --engine "$<TARGET_FILE:opensupcom>"
        --output "${CMAKE_CURRENT_BINARY_DIR}/beam-material-capture")
set_tests_properties(beam_material_capture PROPERTIES TIMEOUT 520 SKIP_RETURN_CODE 77)
add_test(NAME bomber_helper_capture
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_bomber_helper_capture.py"
        --engine "$<TARGET_FILE:opensupcom>"
        --output "${CMAKE_CURRENT_BINARY_DIR}/bomber-helper-capture")
set_tests_properties(bomber_helper_capture PROPERTIES TIMEOUT 420 SKIP_RETURN_CODE 77)
add_test(NAME projectile_marker_capture
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_projectile_marker_capture.py"
        --engine "$<TARGET_FILE:opensupcom>"
        --output "${CMAKE_CURRENT_BINARY_DIR}/projectile-marker-capture")
set_tests_properties(projectile_marker_capture PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77)
foreach(osc_po_game faf vanilla)
    add_test(NAME performance_overlay_capture_${osc_po_game}
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_performance_overlay_capture.py"
            --engine "$<TARGET_FILE:opensupcom>" --game ${osc_po_game}
            --output "${CMAKE_CURRENT_BINARY_DIR}/performance-overlay-capture")
    set_tests_properties(performance_overlay_capture_${osc_po_game}
        PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
endforeach()

add_test(NAME air_refueling_faf
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_air_refueling.py"
            --engine $<TARGET_FILE:opensupcom>)
set_tests_properties(air_refueling_faf PROPERTIES TIMEOUT 660 SKIP_RETURN_CODE 77)
add_test(NAME patrol_staging_faf
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_patrol_staging.py"
        --engine $<TARGET_FILE:opensupcom>)
set_tests_properties(patrol_staging_faf PROPERTIES TIMEOUT 660 SKIP_RETURN_CODE 77)
add_test(NAME attack_precedence_faf
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_attack_precedence.py"
            --engine $<TARGET_FILE:opensupcom>)
set_tests_properties(attack_precedence_faf PROPERTIES TIMEOUT 360 SKIP_RETURN_CODE 77)
add_test(
    NAME twin_run_determinism_cross_process
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/twin_run_determinism.py"
            -- $<TARGET_FILE:osc_determinism_probe>
)

# The same numbers as when tests/data/determinism-digest.tsv was made: another compiler or
# option would show here. Whether two kinds of processor agree is only shown when both have run
# it against that file. First the test of the checker itself.
add_test(
    NAME determinism_digest_fixtures
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/test_determinism_digest.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)
add_test(
    NAME determinism_digest_pin
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/determinism_digest.py"
            --probe $<TARGET_FILE:osc_determinism_probe> --check
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)
set_tests_properties(determinism_digest_pin PROPERTIES SKIP_RETURN_CODE 77)

add_test(
    NAME binding_ledger_check
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/binding_ledger.py" --check
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

# The tables of refs/ and tools/ have names and no text of the games or of FAF.
add_test(NAME refs_names_only_fixtures
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/test_check_refs.py")
add_test(NAME refs_names_only
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_refs.py")

# What goes into the app, and that no licence is missing there.
add_test(NAME audit_payload_fixtures
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/test_audit_payload.py")
# And that it runs on another Mac than this one.
if(APPLE)
    add_test(NAME installed_bundle_check_fixtures
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/test_check_app.py")
endif()

# The commit a program was built from, in small repositories with and without tags.
add_test(NAME verify_stamp_fixtures
    COMMAND "${CMAKE_COMMAND}" -E env "${OSC_BASH}" "${CMAKE_SOURCE_DIR}/tools/test_verify_stamp.sh")

# No binding reads an argument as a type that the scripts never pass, and none has two of them
# swapped. Reads the scripts of the games; 77 without them.
add_test(
    NAME binding_argtypes_fixtures
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/test_check_binding_argtypes.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)
add_test(
    NAME binding_argtypes_scan
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_binding_argtypes.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)
set_tests_properties(binding_argtypes_scan PROPERTIES SKIP_RETURN_CODE 77)

# main.cpp must not grow: its lines, its options and its blocks.
add_test(
    NAME main_cpp_ratchet_fixtures
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/test_check_main_cpp_ratchet.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)
add_test(
    NAME main_cpp_ratchet_scan
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_main_cpp_ratchet.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

# Which functions do nothing, against tools/live_stubs.tsv, so that a real one is not
# replaced by accident. After writing one, make that file again with --dump-stubs.
add_test(
    NAME binding_stub_surface_check
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -DREF=${CMAKE_SOURCE_DIR}/tools/live_stubs.tsv
            -P ${CMAKE_SOURCE_DIR}/tests/check_stub_surface.cmake
)

# No function that the engine has registered may get lost (tools/offered_bindings.tsv).
add_test(
    NAME binding_mirror_surface_check
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -DREF=${CMAKE_SOURCE_DIR}/tools/offered_bindings.tsv
            -P ${CMAKE_SOURCE_DIR}/tests/check_offered_bindings.cmake
)

# Every function with bad arguments: an error is fine, a crash is not. See
# tests/check_conformance.cmake.
add_test(
    NAME binding_conformance_check
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -P ${CMAKE_SOURCE_DIR}/tests/check_conformance.cmake
)

# The C++ list of functions that the scripts define themselves agrees with the table. And the
# globals that the engine fills are there.
add_test(
    NAME engine_globals_check
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_engine_globals.py"
            --engine $<TARGET_FILE:opensupcom>
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)
set_tests_properties(engine_globals_check PROPERTIES SKIP_RETURN_CODE 77)

# Is every function in the right Lua state? Against tools/live_bindings.tsv, so without a
# game. Files made without a match are refused.
add_test(
    NAME state_placement_gate
    COMMAND "${CMAKE_COMMAND}" -E env "${OSC_BASH}"
            "${CMAKE_SOURCE_DIR}/tools/test_state_placement_gate.sh"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)
set_tests_properties(state_placement_gate PROPERTIES SKIP_RETURN_CODE 77)

# The lobby hears none of its own messages before its interface is there. FAF warns about that,
# and vanilla does not.
add_test(
    NAME lobby_flow_gate_faf
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -DPROFILE=faf
            -P ${CMAKE_SOURCE_DIR}/tests/check_lobby_flow_gate.cmake)
set_tests_properties(lobby_flow_gate_faf PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 300)

# The lobby's launch button: GameLaunched comes once and nothing fails.
add_test(
    NAME lobby_launch_gate_faf
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -DPROFILE=faf
            -DWORKDIR=${CMAKE_BINARY_DIR}/Testing/lobby-launch-faf
            -P ${CMAKE_SOURCE_DIR}/tests/check_lobby_launch_gate.cmake)
set_tests_properties(lobby_launch_gate_faf PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 600)

# And after that there is a world to be seen.
add_test(NAME lobby_world_capture_population_guard
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/test_lobby_world_capture.py")
add_test(NAME finish_exit_pixel_predicates
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tests/test_finish_exit_pixels.py")
add_test(NAME lobby_world_visible_faf
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_lobby_world_capture.py"
            --engine $<TARGET_FILE:opensupcom>)
set_tests_properties(lobby_world_visible_faf PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 300)

add_test(NAME hud_layout_faf
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_hud_layout.py"
            --engine $<TARGET_FILE:opensupcom>)
set_tests_properties(hud_layout_faf PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 400 RUN_SERIAL TRUE)

add_test(NAME command_graph_capture_faf
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_command_graph_capture.py"
            --engine $<TARGET_FILE:opensupcom>)
set_tests_properties(command_graph_capture_faf PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 700 RUN_SERIAL TRUE)

# The result of a match: that the scripts work it out for the watched army, and that it is on
# the screen.
add_test(NAME gameover_result_chain_faf
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_gameover_result_chain.py"
            --engine $<TARGET_FILE:opensupcom>)
set_tests_properties(gameover_result_chain_faf PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 900)
add_test(NAME gameover_screen_faf
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_gameover_screen.py"
            --engine $<TARGET_FILE:opensupcom>)
set_tests_properties(gameover_screen_faf PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 400)

add_test(NAME session_escape_faf
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_session_escape.py"
            --engine $<TARGET_FILE:opensupcom>)
set_tests_properties(session_escape_faf PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 400)

# The lobby and the background behind it appear in the same frame.
add_test(NAME lobby_pictures_capture_faf
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_lobby_pictures_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --output ${CMAKE_CURRENT_BINARY_DIR}/lobby-pictures-capture)
set_tests_properties(lobby_pictures_capture_faf PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 400)

# A radar contact moves smoothly between two ticks.
add_test(NAME blip_interpolation_faf
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_blip_interpolation.py"
            --engine $<TARGET_FILE:opensupcom>)
set_tests_properties(blip_interpolation_faf PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 400)

# The contracts of bindings, in the menu and in a match, which together have to reach every row.
# 77 without a game.
add_test(
    NAME contract_boots
    COMMAND "${CMAKE_COMMAND}" -E env
            "OSC_ENGINE=$<TARGET_FILE:opensupcom>"
            "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/run_contract_boots.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)
set_tests_properties(contract_boots PROPERTIES SKIP_RETURN_CODE 77)
add_test(
    NAME contract_boots_fixtures
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/test_run_contract_boots.py")

# And whether a function is the engine's or a script's. Against files, so without a game.
add_test(
    NAME live_surface_gate
    COMMAND "${CMAKE_COMMAND}" -E env "${OSC_BASH}"
            "${CMAKE_SOURCE_DIR}/tools/test_live_surface_gate.sh"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)
set_tests_properties(live_surface_gate PROPERTIES SKIP_RETURN_CODE 77)

# The table of functions that no game has agrees with what is there;
# tools/invented_triage_status.py --write makes it anew.
# Below: a binding that takes a table reads the fields that the scripts give it. Needs the
# games' scripts (OSC_VANILLA_LUA, OSC_FAF_LUA) and says which it found.
add_test(
    NAME lua_in_cpp
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/audit_lua_in_cpp.py" --check
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

add_test(
    NAME boundary_shape_check
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/boundary_shapes.py"
            --corpus-optional --check
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)
set_tests_properties(boundary_shape_check PROPERTIES SKIP_RETURN_CODE 77)

add_test(
    NAME invented_triage_status_check
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/invented_triage_status.py" --check
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

add_test(
    NAME binding_deprecated_check
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_deprecated_list.py"
            --engine $<TARGET_FILE:opensupcom>
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

# Every loop over a hash table is listed with a reason why its order does not matter. First the
# test of the checker itself.
add_test(
    NAME unordered_iteration_detector_fixtures
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/test_audit_unordered_iteration.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

add_test(
    NAME unordered_iteration_audit
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/audit_unordered_iteration.py" --check
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

# Nothing in a match may calculate with what each system does in its own way (core/maths.h).
add_test(
    NAME system_maths_fixtures
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/test_audit_system_maths.py")
add_test(
    NAME system_maths
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/audit_system_maths.py" --check)

# Every place that can write, delete or rename a file is listed with where that goes.
add_test(
    NAME file_writes_fixtures
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/test_audit_file_writes.py")
add_test(
    NAME file_writes
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/audit_file_writes.py" --check)

# No shader of ours is a copy of one of the game's, also not in other words.
add_test(
    NAME shader_copies_fixtures
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/test_audit_shader_copies.py")
add_test(
    NAME shader_copies
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/audit_shader_copies.py")
set_tests_properties(shader_copies PROPERTIES SKIP_RETURN_CODE 77)

# Which folder may include which. First the test of the checker itself.
add_test(
    NAME include_boundary_fixtures
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/test_include_boundary.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

add_test(
    NAME include_boundary_gate
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/include_boundary.py" check
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

# Nobody outside changes the match but by the gate for a player's input.
add_test(
    NAME sim_writes_audit_fixtures
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/test_audit_sim_writes.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

add_test(
    NAME sim_writes_audit
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/audit_sim_writes.py" --check
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

# The option table and the code that reads it agree.
add_test(
    NAME command_line_audit_fixtures
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/test_audit_command_line.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

add_test(
    NAME command_line_audit
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/audit_command_line.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

# A search through a program must not end at the first byte that is no instruction, or it finds
# too little.
add_test(
    NAME disasm_coverage_fixtures
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/test_disasm_coverage.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

add_test(
    NAME disasm_coverage_gate
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/audit_disasm_coverage.py" --check
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

# Two functions of retail and FAF are only compared when the programs themselves say that they
# are the same one, by the table of bindings, the class names or a call. In three parts: the
# rule itself, with made-up data; the table against refs/retail_bindings.txt; and a pair whose
# answer is known. The last two need both programs and capstone, else 77.
add_test(
    NAME pe_anchor_fixtures
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/test_pe_anchor.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

add_test(
    NAME pe_anchor_binding_table
    COMMAND "${OSC_BASH}" "${CMAKE_SOURCE_DIR}/tools/pe_python.sh"
            "${CMAKE_SOURCE_DIR}/tools/pe_anchor.py" --selftest
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)
set_tests_properties(pe_anchor_binding_table PROPERTIES SKIP_RETURN_CODE 77)

add_test(
    NAME divergence_pairing_gate
    COMMAND "${OSC_BASH}" "${CMAKE_SOURCE_DIR}/tools/pe_python.sh"
            "${CMAKE_SOURCE_DIR}/tools/faf_divergence_audit.py"
            --selftest-mispair
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)
set_tests_properties(divergence_pairing_gate PROPERTIES SKIP_RETURN_CODE 77)

# Every key that the games bind has a name here, or it would do nothing and say nothing. By
# keyNames.lua, as in the program. 77 without a game.
add_test(
    NAME keymap_vocabulary_audit
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/audit_keymap_vocabulary.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)
set_tests_properties(keymap_vocabulary_audit PROPERTIES SKIP_RETURN_CODE 77)

# And in the running program, see tests/check_keymap_gate.cmake.
foreach(osc_km_profile faf vanilla)
    add_test(
        NAME keymap_gate_${osc_km_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_km_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_keymap_gate.cmake)
    set_tests_properties(keymap_gate_${osc_km_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()
# One press is one action: no key of the game's map is also asked for in our own code.
add_test(
    NAME keymap_shadow_audit
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/audit_keymap_shadows.py"
            --glfw-include "$<TARGET_PROPERTY:glfw,INTERFACE_INCLUDE_DIRECTORIES>"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)
set_tests_properties(keymap_shadow_audit PROPERTIES SKIP_RETURN_CODE 77)

foreach(osc_ds_profile faf vanilla)
    add_test(
        NAME deshadow_gate_${osc_ds_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_ds_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_deshadow_gate.cmake)
    set_tests_properties(deshadow_gate_${osc_ds_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# The scripts of a skirmish install no trigger for LOSNow. FAF.
add_test(
    NAME intel_probe_gate_faf
    COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=faf
                -P ${CMAKE_SOURCE_DIR}/tests/check_intel_probe.cmake)
set_tests_properties(intel_probe_gate_faf PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 300)

# FAF's own gridpresence.lua fails in some versions. No other thread may, and no more often than
# there are AIs.
add_test(
    NAME gridpresence_tolerance_gate_faf
    COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPython3_EXECUTABLE=${Python3_EXECUTABLE}
                -P ${CMAKE_SOURCE_DIR}/tests/check_gridpresence_tolerance.cmake)
set_tests_properties(gridpresence_tolerance_gate_faf PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 600)

# The checker itself: it refuses another script's error, and too many.
add_test(
    NAME gridpresence_tolerance_fixtures
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/test_check_gridpresence_signatures.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

# Everything downloaded from the vault is mounted, as many as there are on the disk.
add_test(
    NAME vault_mounts_gate_faf
    COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -P ${CMAKE_SOURCE_DIR}/tests/check_vault_mounts.cmake)
set_tests_properties(vault_mounts_gate_faf PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 300)

# The AI builds a navy on a map with water. One thread of its scripts is known to fail there.
add_test(
    NAME naval_ai_census_gate_faf
    COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -P ${CMAKE_SOURCE_DIR}/tests/check_naval_ai_census.cmake)
set_tests_properties(naval_ai_census_gate_faf PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 900)

# What a picture of the match says is what the match says, however long it has gone on.
foreach(osc_picture_profile faf vanilla)
    add_test(NAME match_pictures_${osc_picture_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_picture_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_match_pictures.cmake)
    set_tests_properties(match_pictures_${osc_picture_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# What happens again and again in a match is not in a player's log.
add_test(NAME quiet_log_faf
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_quiet_log.py"
            --engine $<TARGET_FILE:opensupcom>)
set_tests_properties(quiet_log_faf PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 660)

# Ships on SCMP_020: they turn and move, fight each other, and keep apart when they cross.
foreach(profile faf vanilla)
    add_test(
        NAME naval_gate_${profile}
        COMMAND "${CMAKE_COMMAND}"
                    -DENGINE=$<TARGET_FILE:opensupcom>
                    -DPROFILE=${profile}
                    -P ${CMAKE_SOURCE_DIR}/tests/check_naval_gate.cmake)
    set_tests_properties(naval_gate_${profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 600)
endforeach()

# A match without a window can have its interface as well, and the buttons at the top work.
foreach(osc_hu_profile faf vanilla)
    add_test(
        NAME hudui_gate_${osc_hu_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_hu_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_hudui_gate.cmake)
    set_tests_properties(hudui_gate_${osc_hu_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# The list of a factory and the bars of the economy show what is there.
foreach(osc_up_profile faf vanilla)
    add_test(
        NAME uipanels_gate_${osc_up_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_up_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_uipanels_gate.cmake)
    set_tests_properties(uipanels_gate_${osc_up_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# The checker of the compatibility baseline, on made-up measurements. Needs no game and no GPU.
add_test(
    NAME compatibility_screenshot_fixtures
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/test_compatibility_screenshots.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

# The table of what every type of unit did in a match finds one that is built, fires and does
# nothing, on made-up matches. Needs no game.
add_test(
    NAME unit_tally_fixtures
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/test_unit_tally.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

# The check of contracts tells its faults apart, with rows made for that. Needs no game.
add_test(
    NAME binding_contract_selftest
    COMMAND $<TARGET_FILE:opensupcom> --contract-selftest
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

# The real contracts are checked by contract_boots below.

# The same list of loops as clang sees them, which also finds those behind a function or an
# alias. Skipped without libclang. tools/audit_python.sh finds a Python that has it when the
# test runs.
set(OSC_AUDIT_PYTHON "${CMAKE_SOURCE_DIR}/tools/audit_python.sh")
# The checker itself.
add_test(
    NAME unordered_iteration_ast_fixtures
    COMMAND "${CMAKE_COMMAND}" -E env "${OSC_BASH}" "${OSC_AUDIT_PYTHON}"
            "${CMAKE_SOURCE_DIR}/tools/test_audit_unordered_iteration_ast.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)
set_tests_properties(unordered_iteration_ast_fixtures PROPERTIES
    SKIP_RETURN_CODE 2
    TIMEOUT 300)

add_test(
    NAME unordered_iteration_ast_crosscheck
    COMMAND "${CMAKE_COMMAND}" -E env "${OSC_BASH}" "${OSC_AUDIT_PYTHON}"
            "${CMAKE_SOURCE_DIR}/tools/audit_unordered_iteration_ast.py"
            --check --db "${CMAKE_BINARY_DIR}/compile_commands.json"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)
set_tests_properties(unordered_iteration_ast_crosscheck PROPERTIES
    SKIP_RETURN_CODE 2
    TIMEOUT 900)
# Skipped here without libclang; in CI --require makes that a failure.

# With ASan and UBSan: tests/run_asan_smoke.sh, by hand, because it needs a build of its own.
# See docs/testing/gates.md.

# Every map of the game is loaded to its last byte, without a warning, and has the markers and
# deposits of tests/data/map-sweep.tsv. tools/sweep_maps.py --update makes that anew. 77 without
# a game.
add_test(
    NAME map_sweep
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/sweep_maps.py"
            --engine $<TARGET_FILE:opensupcom>
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
set_tests_properties(map_sweep PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 2400)

# --ai-armies N makes a match of N, for 4 and for 8.
add_test(
    NAME nway_skirmish
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -P "${CMAKE_CURRENT_SOURCE_DIR}/run_nway_skirmish.cmake")
set_tests_properties(nway_skirmish PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)

# Two AIs fight: both kill something and neither stands about. FAF, 8000 ticks on SCMP_009. Not
# beside other long ones.
add_test(
    NAME army_war_gate
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_army_war_gate.cmake")
set_tests_properties(army_war_gate PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 900
    RUN_SERIAL TRUE)

# Two players on a map for eight make two armies.
add_test(
    NAME phantom_army_gate
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_phantom_army_gate.cmake")
set_tests_properties(phantom_army_gate PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 600)

# No thread of the scripts dies, and nothing critical is logged. First the test of the checker
# itself. For a list of all errors in a match: tools/error_budget.py --run.
# Below: armies count from 1 in Lua and from 0 here, and every place where one becomes the other
# is listed.
add_test(
    NAME index_base_audit
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/audit_index_base.py" --check
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_test(
    NAME error_budget_fixtures
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/test_error_budget.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

# Each plays the match itself, two AIs on SCMP_039, and checks that it got as far as it should.
# Two tests, so that one sees which of the two it was. 77 without a game.
foreach(osc_eb_invariant threads critical)
    add_test(
        NAME error_invariant_${osc_eb_invariant}
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tools/error_budget.py"
                --profile faf --run --check
                --invariant ${osc_eb_invariant}
                --engine $<TARGET_FILE:opensupcom>
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
    set_tests_properties(error_invariant_${osc_eb_invariant} PROPERTIES
        SKIP_RETURN_CODE 77
        # The tool has its own limit of 900 s and says more.
        TIMEOUT 1200
        # Not beside each other, or the times would mean nothing.
        RUN_SERIAL TRUE)
endforeach()

# The same with ships, on SCMP_020, and longer.
add_test(
    NAME error_invariant_naval_threads
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/error_budget.py"
            --profile faf-naval --run --check
            --invariant threads
            --engine $<TARGET_FILE:opensupcom>
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
set_tests_properties(error_invariant_naval_threads PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 1200
    RUN_SERIAL TRUE)


# The commander's second weapon, in both games: its script class is there and it can be paused,
# aimed and switched. FAF's own class is only asked for in FAF.
foreach(osc_oc_profile faf vanilla)
    add_test(
        NAME overcharge_gate_${osc_oc_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_oc_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_overcharge_gate.cmake)
    set_tests_properties(overcharge_gate_${osc_oc_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# Every unit gets the class of its script, however the script names it. Three ways of doing
# that, in both games.
foreach(osc_tc_profile faf vanilla)
    add_test(
        NAME typeclass_gate_${osc_tc_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_tc_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_typeclass_gate.cmake)
    set_tests_properties(typeclass_gate_${osc_tc_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# Nukes and tactical missiles are fired by the scripts, from the right weapon and with their
# damage. Both games.
foreach(osc_silo_profile faf vanilla)
    add_test(
        NAME silo_fire_gate_${osc_silo_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_silo_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_silo_fire_gate.cmake)
    set_tests_properties(silo_fire_gate_${osc_silo_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# The nuke hits from far away, and its target loses health.
foreach(osc_silo_profile faf vanilla)
    add_test(
        NAME silo_fire_terminal_gate_${osc_silo_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_silo_profile}
                -DRANGE=300
                -P ${CMAKE_SOURCE_DIR}/tests/check_silo_fire_gate.cmake)
    set_tests_properties(silo_fire_terminal_gate_${osc_silo_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 600)
endforeach()

# How often weapons against aircraft hit, slow ones and all together. Both games.
foreach(osc_aa_profile faf vanilla)
    add_test(
        NAME aa_gate_${osc_aa_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_aa_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_aa_gate.cmake)
    set_tests_properties(aa_gate_${osc_aa_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# A weapon whose missiles are counted fires only when it has some. The games differ in which
# weapons those are.
foreach(osc_mag_profile faf vanilla)
    add_test(
        NAME magazine_gate_${osc_mag_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_mag_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_magazine_gate.cmake)
    set_tests_properties(magazine_gate_${osc_mag_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# Turrets turn to their target and do not fire before. Both games.
foreach(osc_aim_profile faf vanilla)
    add_test(
        NAME aim_gate_${osc_aim_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_aim_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_aim_gate.cmake)
    set_tests_properties(aim_gate_${osc_aim_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# How far ahead of a moving target weapons aim. The games differ there. See
# tests/check_lead_gate.cmake.
foreach(osc_lead_profile faf vanilla)
    add_test(
        NAME lead_gate_${osc_lead_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_lead_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_lead_gate.cmake)
    set_tests_properties(lead_gate_${osc_lead_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# The sounds of units, from the blueprint to the ear. Both games. See
# tests/check_unitsound_gate.cmake.
foreach(osc_usnd_profile faf vanilla)
    add_test(
        NAME unitsound_gate_${osc_usnd_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_usnd_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_unitsound_gate.cmake)
    set_tests_properties(unitsound_gate_${osc_usnd_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# What an army sees: the grid follows the units, by the radius of the blueprint, for each kind
# of sense. Both games. The number of checks counts, too.
foreach(osc_vis_profile faf vanilla)
    add_test(
        NAME vision_gate_${osc_vis_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_vis_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_vision_gate.cmake)
    set_tests_properties(vision_gate_${osc_vis_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# What a script orders while a factory's list is being cleared is cleared too. Both games.
foreach(osc_fq_profile faf vanilla)
    add_test(
        NAME factory_requeue_gate_${osc_fq_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_fq_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_factory_requeue_gate.cmake)
    set_tests_properties(factory_requeue_gate_${osc_fq_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# Units leave the factory first and go to its rally point then. By land and by air, in both
# games. See tests/check_factory_rally_gate.cmake.
foreach(osc_fr_profile faf vanilla)
    add_test(
        NAME factory_rally_gate_${osc_fr_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_fr_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_factory_rally_gate.cmake)
    set_tests_properties(factory_rally_gate_${osc_fr_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# What a map or the game forbids to build is not in the panel and is not built, and allowing it
# again works. Both games.
foreach(osc_br_profile faf vanilla)
    add_test(
        NAME build_restriction_gate_${osc_br_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_br_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_build_restriction_gate.cmake)
    set_tests_properties(build_restriction_gate_${osc_br_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# CreateUnit with an unknown blueprint raises an error, as in retail (exe 0x006d5fe0), and one
# with a known works. Both games.
foreach(osc_cuc_profile faf vanilla)
    add_test(
        NAME createunit_crash_gate_${osc_cuc_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_cuc_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_createunit_gate.cmake)
    set_tests_properties(createunit_crash_gate_${osc_cuc_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# The commander's upgrade, from the panel to what it can build then. Both games. See
# tests/check_acu_upgrade_gate.cmake.
foreach(osc_acu_profile faf vanilla)
    add_test(
        NAME acu_upgrade_gate_${osc_acu_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_acu_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_acu_upgrade_gate.cmake)
    set_tests_properties(acu_upgrade_gate_${osc_acu_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# The beat goes on in a pause, so the scripts hear of the change at the end of a match. Both
# games. See tests/check_gameover_beat_gate.cmake.
# Below: the scripts' clock is fine enough, see tests/check_beat_clock_gate.cmake.
foreach(osc_bc_profile faf vanilla)
    add_test(
        NAME beat_clock_gate_${osc_bc_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_bc_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_beat_clock_gate.cmake)
    set_tests_properties(beat_clock_gate_${osc_bc_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# One beat for each tick and not for each frame. By the program's own count. See
# tests/check_beat_cadence_gate.cmake.
foreach(osc_bcad_profile faf vanilla)
    add_test(
        NAME beat_cadence_gate_${osc_bcad_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_bcad_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_beat_cadence_gate.cmake)
    set_tests_properties(beat_cadence_gate_${osc_bcad_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

foreach(osc_gob_profile faf vanilla)
    add_test(
        NAME gameover_beat_gate_${osc_gob_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_gob_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_gameover_beat_gate.cmake)
    set_tests_properties(gameover_beat_gate_${osc_gob_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# IssueScript with EnhanceTask, by which the AI upgrades its commander. Both games.
foreach(osc_enh_profile faf vanilla)
    add_test(
        NAME enhance_gate_${osc_enh_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_enh_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_enhance_gate.cmake)
    set_tests_properties(enhance_gate_${osc_enh_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# The same in a match of the AI, and why it does not come to that by itself. Both games. See
# tests/check_acu_path_gate.cmake.
foreach(osc_ap_profile faf vanilla)
    add_test(
        NAME acu_path_gate_${osc_ap_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_ap_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_acu_path_gate.cmake)
    set_tests_properties(acu_path_gate_${osc_ap_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 900)
endforeach()

# A commander walks, and round a wall that was built. Both games. See
# tests/check_path_gate.cmake.
foreach(osc_path_profile faf vanilla)
    add_test(
        NAME path_gate_${osc_path_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_path_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_path_gate.cmake)
    set_tests_properties(path_gate_${osc_path_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 600)
endforeach()

# Every unit has the footprint that retail would choose. Both games. See
# tests/check_footprint_gate.cmake.
foreach(osc_fp_profile faf vanilla)
    add_test(
        NAME footprint_gate_${osc_fp_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_fp_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_footprint_gate.cmake)
    set_tests_properties(footprint_gate_${osc_fp_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# The scripts in tests/sim_scripts, each in an ordinary match. What one of them checks is
# written in it. See tests/check_sim_script_gate.cmake.
foreach(osc_script
    wait_ticks
    suspend_thread
    order_callbacks
    reclaim_ends
    factory_at_work
    reclaim_own_income
    pause
    resting_bodies
    completes_once
    water_structures
    first_layer
    allied_targets
    manual_fire
    weapon_range
    tracking_radius
    attack_order
    muzzle_bones
    shot_lifetime
    zero_damage
    beam_interval
    beam_effects
    beam_friends
    beam_geometry
    aim_frame
    aim_walking
    lead_missile
    lead_target
    no_formation
    economy_events
    teleport
    work_range
    walk_to_site
    walk_to_work
    script_orders
    unfinished_factory
    weapon_creation
    split_target
    factory_leaves
    projectile_categories
    ground_taken
    routes
    storage
    immobile
    play_back
    first_rally
    clear_site
    new_ground
    stands_on_ground
    formation_travel
    guards
    stop_and_go
    submarine_depth
    torpedoes
    waders
    attack_ground
    bombers
    experimentals
    dummy_weapons
    target_priorities
    slaved_to_body
    neighbours
    missile_defence
    turret_rest
    activation
    detection
    blips
    weapon_needs_blip
    place_to_build
    threat_squares
    damage_kept
    team_defeat
    site_rules
    threat_map
    terrain_type_change
    work_ends
    reclaim_units
    sacrifice
    helping
    patrol_work
    transport_landing
    transport_orders
    who_takes_orders
    factory_orders
    order_queue
    aircraft_apart
    armor
    trees
    unit_flags
    shield_switch
    shield_help
    repair_refuels
    rotators
    captured
    fell_this_tick
    cargo_fate
    kill_credit
    decay
    fire_check
    idle_chase
    launch_order
    decoys
    share_resources
    unit_cap
    upgrade_hands_over
    killing
    killed_aboard
    killed_unfinished
    hit_vector
    heals_aboard
    plane_down
    bounded_props
    landed_aircraft
    patrol_refuel
    pad_in_turns
    pad_lost
    no_pad
    splash_props
    birthplace
    carrier_launch
    deployed_guns
    air_watch
    what_to_build
    sliders
    wreck_pose
    slopes
    let_loose
    every_unit
    salem_and_beetle
    turns_on_the_spot
    barrel_missiles
    bomb_on_take_off
    torpedo_drop
    shell_speed
    factory_help
    factory_help_ends
    flight_events
    unfinished_orders
    platoon_beat
    homing_turn
    nuke_target
    made_by_script
    carried_factory
    given_at_work
    helpers_wait
    makes_its_share
    shortages
    missile_price
    not_reclaimable
    own_side
    hangs_on_bone
    dome_place
    out_of_a_crowd
    build_beams
    help_in_time
    every_heap
    group_arrives
    map_corner
    unit_states
    guard_ends
    army_accounts
    fabricators
    shot_range
    transport_waits
    economy_trend
    zigzag
    flares
    beam_lead
    begins_and_dies
    passing_targets
    works_by_itself
    gives_up
    on_the_pad
    turret_switched_off
    comes_ashore
    firing_range
    homing_crowd
    wet_layers
    out_of_sight
    build_on_wreck
    beat_order
    speed_multiplier
    shell_and_barrel
    last_orders
)
    foreach(osc_script_profile faf vanilla)
        add_test(
            NAME ${osc_script}_gate_${osc_script_profile}
            COMMAND "${CMAKE_COMMAND}"
                    -DENGINE=$<TARGET_FILE:opensupcom>
                    -DPROFILE=${osc_script_profile}
                    -DSCRIPT=${osc_script}.lua
                    -P ${CMAKE_SOURCE_DIR}/tests/check_sim_script_gate.cmake)
        set_tests_properties(${osc_script}_gate_${osc_script_profile} PROPERTIES
            SKIP_RETURN_CODE 77
            TIMEOUT 300)
    endforeach()
endforeach()

add_test( # Only FAF's Loyalist has the script that this is about.
    NAME loyalists_gate_faf
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -DPROFILE=faf
            -DSCRIPT=loyalists.lua
            -P ${CMAKE_SOURCE_DIR}/tests/check_sim_script_gate.cmake)
set_tests_properties(loyalists_gate_faf PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 300)

add_test( # The shell that drills is one of FAF's.
    NAME shell_strikes_twice_gate_faf
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -DPROFILE=faf
            -DSCRIPT=shell_strikes_twice.lua
            -P ${CMAKE_SOURCE_DIR}/tests/check_sim_script_gate.cmake)
set_tests_properties(shell_strikes_twice_gate_faf PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 300)

# From the death of the commanders to the end of the match, for each way to win.
foreach(osc_victory demoralization domination eradication sandbox)
    foreach(osc_victory_profile faf vanilla)
        add_test(
            NAME defeat_${osc_victory}_gate_${osc_victory_profile}
            COMMAND "${CMAKE_COMMAND}"
                    -DENGINE=$<TARGET_FILE:opensupcom>
                    -DPROFILE=${osc_victory_profile}
                    -DSCRIPT=defeat.lua
                    -DVICTORY=${osc_victory}
                    -P ${CMAKE_SOURCE_DIR}/tests/check_sim_script_gate.cmake)
        set_tests_properties(defeat_${osc_victory}_gate_${osc_victory_profile} PROPERTIES
            SKIP_RETURN_CODE 77
            TIMEOUT 300)
    endforeach()
endforeach()
add_test( # FAF's own mode
    NAME defeat_decapitation_gate_faf
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -DPROFILE=faf
            -DSCRIPT=defeat.lua
            -DVICTORY=decapitation
            -P ${CMAKE_SOURCE_DIR}/tests/check_sim_script_gate.cmake)
set_tests_properties(defeat_decapitation_gate_faf PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 300)

# One seed repeats a match, two seeds differ.
foreach(osc_seed_profile faf vanilla)
    add_test(
        NAME sim_seed_gate_${osc_seed_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_seed_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_sim_seed_gate.cmake)
    set_tests_properties(sim_seed_gate_${osc_seed_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# The same match without a window and with an observer in front of it.
foreach(osc_watched_profile faf vanilla)
    add_test(NAME watched_match_gate_${osc_watched_profile}
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_watched_match.py"
                --engine $<TARGET_FILE:opensupcom> --profile ${osc_watched_profile})
    set_tests_properties(watched_match_gate_${osc_watched_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 600 PROCESSORS 2)
endforeach()

# A match with a player, written into its file and played again from it.
foreach(osc_replay_profile faf vanilla)
    add_test(NAME replay_gate_${osc_replay_profile}
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_replay.py"
                --engine $<TARGET_FILE:opensupcom> --profile ${osc_replay_profile})
    set_tests_properties(replay_gate_${osc_replay_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 600)
endforeach()

# The match beside the drawing is the same match, no frame waits for it, and it can be left at any moment.
foreach(osc_thread_profile faf vanilla)
    add_test(NAME match_thread_gate_${osc_thread_profile}
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_match_thread.py"
                --engine $<TARGET_FILE:opensupcom> --profile ${osc_thread_profile})
    set_tests_properties(match_thread_gate_${osc_thread_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 900 RUN_SERIAL TRUE)
endforeach()

# Replays in the menu: found in the list, watched, meddled with, and what cannot be played.
foreach(osc_replay_profile faf vanilla)
    add_test(NAME replay_menu_gate_${osc_replay_profile}
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_replay_menu.py"
                --engine $<TARGET_FILE:opensupcom> --profile ${osc_replay_profile})
    set_tests_properties(replay_menu_gate_${osc_replay_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 600)
endforeach()

# From the setup screen to a watched replay, nothing changes outside our own folders.
add_test(
    NAME own_folders_fixtures
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_own_folders.py" --selftest)
foreach(osc_own_profile faf vanilla)
    add_test(NAME own_folders_gate_${osc_own_profile}
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_own_folders.py"
                --engine $<TARGET_FILE:opensupcom> --profile ${osc_own_profile})
    set_tests_properties(own_folders_gate_${osc_own_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 900)
endforeach()

# A garbage collection takes nothing that is alive out of FAF's weak tables.
add_test(
    NAME weak_tables_gate_faf
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -P ${CMAKE_SOURCE_DIR}/tests/check_weak_tables_gate.cmake)
set_tests_properties(weak_tables_gate_faf PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 900)

# Threats, as the AI asks for them. Both games. See tests/check_threat_gate.cmake.
foreach(osc_threat_profile faf vanilla)
    add_test(
        NAME threat_gate_${osc_threat_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_threat_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_threat_gate.cmake)
    set_tests_properties(threat_gate_${osc_threat_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# Platoons. Both games.
foreach(osc_platoon_profile faf vanilla)
    add_test(
        NAME platoon_gate_${osc_platoon_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_platoon_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_platoon_gate.cmake)
    set_tests_properties(platoon_gate_${osc_platoon_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# The file of every mesh is found. Both games, because FAF has kinds that vanilla does not. See
# tests/check_meshpath_gate.cmake.
foreach(osc_mp_profile faf vanilla)
    add_test(
        NAME meshpath_gate_${osc_mp_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_mp_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_meshpath_gate.cmake)
    set_tests_properties(meshpath_gate_${osc_mp_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# And every mesh has the size of its unit, also as a wreck. Both games. See
# tests/check_meshscale_gate.cmake.
# Below: a unit that dies in the air leaves its wreck on the ground (FAF) or none (vanilla), see
# tests/check_airwreck_gate.cmake.
foreach(osc_aw_profile faf vanilla)
    add_test(
        NAME airwreck_gate_${osc_aw_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_aw_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_airwreck_gate.cmake)
    set_tests_properties(airwreck_gate_${osc_aw_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# No aircraft stands still in the air. See tests/check_airmove_gate.cmake.
foreach(osc_am_profile faf vanilla)
    add_test(
        NAME airmove_gate_${osc_am_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_am_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_airmove_gate.cmake)
    set_tests_properties(airmove_gate_${osc_am_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# An aircraft that is being built stays on the factory. See tests/check_airbuild_gate.cmake.
foreach(osc_ab_profile faf vanilla)
    add_test(
        NAME airbuild_gate_${osc_ab_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_ab_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_airbuild_gate.cmake)
    set_tests_properties(airbuild_gate_${osc_ab_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# One that is shot comes down, once. See tests/check_aircrash_gate.cmake.
foreach(osc_ac_profile faf vanilla)
    add_test(
        NAME aircrash_gate_${osc_ac_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_ac_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_aircrash_gate.cmake)
    set_tests_properties(aircrash_gate_${osc_ac_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# The AI builds only where it may, and when it is there. See tests/check_buildsite_gate.cmake.
foreach(osc_bs_profile faf vanilla)
    add_test(
        NAME buildsite_gate_${osc_bs_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_bs_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_buildsite_gate.cmake)
    set_tests_properties(buildsite_gate_${osc_bs_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# Units on land and water stay on the map. See tests/check_mapbounds_gate.cmake.
foreach(osc_mb_profile faf vanilla)
    add_test(
        NAME mapbounds_gate_${osc_mb_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_mb_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_mapbounds_gate.cmake)
    set_tests_properties(mapbounds_gate_${osc_mb_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# The beams of building end with it. See tests/check_buildbeam_gate.cmake.
foreach(osc_bb_profile faf vanilla)
    add_test(
        NAME buildbeam_gate_${osc_bb_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_bb_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_buildbeam_gate.cmake)
    set_tests_properties(buildbeam_gate_${osc_bb_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# The same for the other factions, and for a unit that helps.
foreach(osc_bb_profile faf vanilla)
    foreach(osc_bb_commander_faction uef aeon cybran seraphim)
        add_test(NAME buildbeam_commander_${osc_bb_commander_faction}_${osc_bb_profile}
            COMMAND "${CMAKE_COMMAND}" -E env
                OSC_BUILDBEAM_COMMANDER=1 OSC_BUILDBEAM_FACTION=${osc_bb_commander_faction}
                "${CMAKE_COMMAND}" -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_bb_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_buildbeam_gate.cmake)
        set_tests_properties(buildbeam_commander_${osc_bb_commander_faction}_${osc_bb_profile}
            PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
    endforeach()
    foreach(osc_bb_faction aeon cybran seraphim)
        add_test(NAME buildbeam_${osc_bb_faction}_${osc_bb_profile}
            COMMAND "${CMAKE_COMMAND}" -E env
                OSC_BUILDBEAM_FACTION=${osc_bb_faction}
                "${CMAKE_COMMAND}" -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_bb_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_buildbeam_gate.cmake)
        set_tests_properties(buildbeam_${osc_bb_faction}_${osc_bb_profile}
            PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
    endforeach()
    add_test(NAME buildbeam_structure_assist_${osc_bb_profile}
        COMMAND "${CMAKE_COMMAND}" -E env OSC_BUILDBEAM_ASSIST_STRUCTURE=1
            "${CMAKE_COMMAND}" -DENGINE=$<TARGET_FILE:opensupcom>
            -DPROFILE=${osc_bb_profile}
            -P ${CMAKE_SOURCE_DIR}/tests/check_buildbeam_gate.cmake)
    set_tests_properties(buildbeam_structure_assist_${osc_bb_profile}
        PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
endforeach()

# FAF's kennel builds its drone again. Vanilla has none.
add_test(
    NAME kennel_gate
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -DPROFILE=faf
            -P ${CMAKE_SOURCE_DIR}/tests/check_kennel_gate.cmake)
set_tests_properties(kennel_gate PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 300)

# What a transport carries has the class of its script. See tests/check_cargovet_gate.cmake.
foreach(osc_cv_profile faf vanilla)
    add_test(
        NAME cargovet_gate_${osc_cv_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_cv_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_cargovet_gate.cmake)
    set_tests_properties(cargovet_gate_${osc_cv_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# How many units a carrier takes. See tests/check_carrierstorage_gate.cmake.
foreach(osc_cs_profile faf vanilla)
    add_test(
        NAME carrierstorage_gate_${osc_cs_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_cs_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_carrierstorage_gate.cmake)
    set_tests_properties(carrierstorage_gate_${osc_cs_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# A match from the lobby has no units of an army that has no brain. FAF only, whose scripts
# would fail then.
add_test(
    NAME deathstats_gate_faf
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -P ${CMAKE_SOURCE_DIR}/tests/check_deathstats_gate.cmake)
set_tests_properties(deathstats_gate_faf PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 600)

foreach(osc_ms_profile faf vanilla)
    add_test(
        NAME meshscale_gate_${osc_ms_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_ms_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_meshscale_gate.cmake)
    set_tests_properties(meshscale_gate_${osc_ms_profile} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300)
endforeach()

# A match from the lobby with the whole interface. Every line of
# tests/data/reload-select-assertions.txt has to come. See tests/check_reload_select.cmake.
# Alone, because it measures times.
add_test(
    NAME reload_select
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -DRATCHET=${CMAKE_CURRENT_SOURCE_DIR}/data/reload-select-assertions.txt
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_reload_select.cmake")
set_tests_properties(reload_select PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE)

# A click on a unit in a factory's panel, until the factory builds it. See
# tests/check_build_click_gate.cmake. Alone.
add_test(
    NAME build_click_gate
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -DPROFILE=vanilla
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_build_click_gate.cmake")
set_tests_properties(build_click_gate PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE)

# The interface on live units, both games: ids, upgrades, lists of orders. See
# src/diagnostics/live_units_gate.cpp.
foreach(osc_lu_profile faf vanilla)
    add_test(
        NAME live_units_gate_${osc_lu_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_lu_profile}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_live_units_gate.cmake)
    set_tests_properties(live_units_gate_${osc_lu_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE)
endforeach()

# As many orders as clicks on a picture of the construction panel, both games. See
# src/diagnostics/clicks_gate.cpp.
foreach(osc_ck_profile faf vanilla)
    add_test(
        NAME clicks_gate_${osc_ck_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_ck_profile}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_clicks_gate.cmake)
    set_tests_properties(clicks_gate_${osc_ck_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE)
endforeach()

# The keys for orders and for selecting, both games. See tests/check_orders_gate.cmake.
foreach(osc_or_profile faf vanilla)
    add_test(
        NAME orders_gate_${osc_or_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_or_profile}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_orders_gate.cmake)
    set_tests_properties(orders_gate_${osc_or_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE)
endforeach()

# What a session may touch on the host and what it leaves behind, both games.
# See src/diagnostics/session_gate.cpp and tests/check_session_gate.cmake.
foreach(osc_session_profile faf vanilla)
    add_test(
        NAME session_gate_${osc_session_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_session_profile}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_session_gate.cmake)
    set_tests_properties(session_gate_${osc_session_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE)
endforeach()

# A mission from its briefing, and all six with what their own files say of them; and the way
# from the menu through a mission, its films and its end into the next.
foreach(osc_mission_test mission campaign_flow)
    string(REPLACE "_" "-" osc_mission_flag "--${osc_mission_test}-test")
    add_test(
        NAME ${osc_mission_test}_gate_vanilla
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=vanilla
                -DTEST=${osc_mission_test}
                -DFLAG=${osc_mission_flag}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_mission_gate.cmake)
    set_tests_properties(${osc_mission_test}_gate_vanilla PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 900 RUN_SERIAL TRUE)
endforeach()

# A new player's first minutes, both games: a profile, every button of the menu, the
# tutorial that is offered once, the lobby, the match. src/diagnostics/start_gate.cpp.
foreach(osc_start_profile faf vanilla)
    add_test(
        NAME start_gate_${osc_start_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_start_profile}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_start_gate.cmake)
    set_tests_properties(start_gate_${osc_start_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 900 RUN_SERIAL TRUE)
endforeach()

# And before that: from an empty settings folder through the setup screen into the main menu,
# both games, and a second start without the screen.
foreach(osc_first_profile faf vanilla)
    add_test(
        NAME first_start_${osc_first_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_first_profile}
                -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/first-start-${osc_first_profile}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/run_first_start.cmake)
    set_tests_properties(first_start_${osc_first_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 900)
endforeach()

# A run that nobody watches keeps its settings to itself: the options, without a window, and the
# menu's first profile, with pictures.
foreach(osc_prefs_mode headless capture)
    foreach(osc_prefs_profile faf vanilla)
        add_test(
            NAME private_prefs_${osc_prefs_mode}_${osc_prefs_profile}
            COMMAND "${CMAKE_COMMAND}"
                    -DENGINE=$<TARGET_FILE:opensupcom>
                    -DPROFILE=${osc_prefs_profile}
                    -DMODE=${osc_prefs_mode}
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/check_private_prefs.cmake)
        set_tests_properties(private_prefs_${osc_prefs_mode}_${osc_prefs_profile}
            PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
    endforeach()
endforeach()

# Orders with a real mouse in the world. FAF only, because both games have the same scripts for
# that. Alone.
add_test(
    NAME assist_gate_faf
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -DPROFILE=faf
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_assist_gate.cmake")
set_tests_properties(assist_gate_faf PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE)

add_test(
    NAME linebuild_gate_faf
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -DPROFILE=faf
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_linebuild_gate.cmake")
set_tests_properties(linebuild_gate_faf PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE)

# The same click in FAF, whose script draws the panel anew after it. Vanilla's does not.
add_test(
    NAME build_click_gate_faf
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -DPROFILE=faf
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_build_click_gate.cmake")
set_tests_properties(build_click_gate_faf PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE)

# A nuke is shot down, by a beam and by a flare. See tests/check_tmd_gate.cmake. Alone.
add_test(
    NAME tmd_gate
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_tmd_gate.cmake")
set_tests_properties(tmd_gate PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE)

# The AIs and factions in the lobby's lists. See tests/check_lobby_ai_gate.cmake. In real time,
# because the menu waits by the clock.
add_test(
    NAME lobby_ai_gate
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -P "${CMAKE_CURRENT_SOURCE_DIR}/check_lobby_ai_gate.cmake")
set_tests_properties(lobby_ai_gate PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE)

# Open water is drawn and moves. The pictures are kept.
add_test(
    NAME water_surface_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_water_surface_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --contract ${CMAKE_CURRENT_SOURCE_DIR}/data/water-surface-capture.json
            --output ${CMAKE_CURRENT_BINARY_DIR}/water-surface-capture)
set_tests_properties(water_surface_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 360 RUN_SERIAL TRUE)

# A shield is a pale film and no black dome: against the same generator without one.
add_test(
    NAME shield_surface_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_shield_surface_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --contract ${CMAKE_CURRENT_SOURCE_DIR}/data/shield-surface-capture.json
            --output ${CMAKE_CURRENT_BINARY_DIR}/shield-surface-capture)
set_tests_properties(shield_surface_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 360 RUN_SERIAL TRUE)

# Effects inside a shield are seen, and a shot without a model has none.
foreach(game faf vanilla)
    add_test(
        NAME dome_effects_capture_${game}
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tools/check_dome_effects_capture.py"
                --engine $<TARGET_FILE:opensupcom> --game ${game}
                --output ${CMAKE_CURRENT_BINARY_DIR}/dome-effects-capture-${game})
    set_tests_properties(dome_effects_capture_${game} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 360 RUN_SERIAL TRUE)
endforeach()

# A unit that is killed is seen to die: against the same unit alive. See
# tools/check_death_effect_capture.py.
add_test(
    NAME death_effect_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_death_effect_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --contract ${CMAKE_CURRENT_SOURCE_DIR}/data/death-effect-capture.json
            --output ${CMAKE_CURRENT_BINARY_DIR}/death-effect-capture)
set_tests_properties(death_effect_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 360 RUN_SERIAL TRUE)

# The shore: deep water, land, and enough cells with both.
add_test(
    NAME shoreline_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_shoreline_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --output ${CMAKE_CURRENT_BINARY_DIR}/shoreline-capture)
set_tests_properties(shoreline_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 360 RUN_SERIAL TRUE)

# A shadow moves with its unit when the camera moves. Against pictures without a movement.
add_test(
    NAME shadow_pan_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_shadow_pan_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --output ${CMAKE_CURRENT_BINARY_DIR}/shadow-pan-capture)
set_tests_properties(shadow_pan_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 360 RUN_SERIAL TRUE)

# And the light's picture gets smaller when the camera comes closer.
add_test(
    NAME shadow_zoom_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_shadow_zoom_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --output ${CMAKE_CURRENT_BINARY_DIR}/shadow-zoom-capture)
set_tests_properties(shadow_zoom_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 360 RUN_SERIAL TRUE)

# Shadows from four heights, with and without, at the same places on the ground.
add_test(NAME shadow_system_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_shadow_system_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --output ${CMAKE_CURRENT_BINARY_DIR}/shadow-system-capture)
set_tests_properties(shadow_system_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 1200 RUN_SERIAL TRUE)

# The ground lit from four sides shows its slopes. Against the height map.
add_test(
    NAME terrain_normal_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_terrain_normal_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --output ${CMAKE_CURRENT_BINARY_DIR}/terrain-normal-capture)
set_tests_properties(terrain_normal_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 360 RUN_SERIAL TRUE)

# Decals of all four kinds are drawn, with their second texture.
add_test(
    NAME decal_material_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_decal_material_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --contract ${CMAKE_CURRENT_SOURCE_DIR}/data/decal-material-capture.json
            --output ${CMAKE_CURRENT_BINARY_DIR}/decal-material-capture)
set_tests_properties(decal_material_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE)

# The fog of war as it looks, against the same picture without.
add_test(
    NAME fow_vision_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_fow_vision_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --stage ${CMAKE_CURRENT_SOURCE_DIR}/data/fow-vision-units.lua
            --output ${CMAKE_CURRENT_BINARY_DIR}/fow-vision-capture)
set_tests_properties(fow_vision_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE)

# Meshes with materials of their own: nukes, a building begun by the Seraphim, a unit on its way
# in.
add_test(
    NAME mesh_material_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_mesh_material_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --stage ${CMAKE_CURRENT_SOURCE_DIR}/data/mesh-material-effects.lua
            --output ${CMAKE_CURRENT_BINARY_DIR}/mesh-material-capture)
set_tests_properties(mesh_material_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 360 RUN_SERIAL TRUE)

# The icons on the screen have a black sign and a white mark on their army's colour, by their
# pixels.
add_test(
    NAME strategic_icon_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_strategic_icon_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --stage ${CMAKE_CURRENT_SOURCE_DIR}/data/strategic-icon-units.lua
            --output ${CMAKE_CURRENT_BINARY_DIR}/strategic-icon-capture)
set_tests_properties(strategic_icon_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 360 RUN_SERIAL TRUE)

# The camera looks straight down when it is far up, and turns smoothly on the way. By retail's
# rule, and by the picture.
add_test(
    NAME camera_zenith_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_camera_zenith_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --output ${CMAKE_CURRENT_BINARY_DIR}/camera-zenith-capture)
set_tests_properties(camera_zenith_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 360 RUN_SERIAL TRUE)

# A battleship is reflected in the water, against a picture without it.
add_test(
    NAME unit_reflection_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_unit_reflection_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --output ${CMAKE_CURRENT_BINARY_DIR}/unit-reflection-capture)
set_tests_properties(unit_reflection_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 360 RUN_SERIAL TRUE)

# And its reflection moves as it should, with another field of view.
add_test(NAME water_reflection_projection_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_water_reflection_projection_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --output ${CMAKE_CURRENT_BINARY_DIR}/water-reflection-projection-capture)
set_tests_properties(water_reflection_projection_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE)

# Every icon is still there from as far up as possible.
add_test(NAME icon_far_zoom_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_icon_far_zoom_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --output ${CMAKE_CURRENT_BINARY_DIR}/icon-far-zoom-capture)
set_tests_properties(icon_far_zoom_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 900 RUN_SERIAL TRUE)

# And the units themselves for as long as their blueprints say, under their icons.
foreach(osc_afar_game faf vanilla)
    add_test(NAME units_from_afar_capture_${osc_afar_game}
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tools/check_units_from_afar_capture.py"
                --engine $<TARGET_FILE:opensupcom> --game ${osc_afar_game}
                --output ${CMAKE_CURRENT_BINARY_DIR}/units-from-afar-capture)
    set_tests_properties(units_from_afar_capture_${osc_afar_game} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300 RUN_SERIAL TRUE)
endforeach()

# No coloured blocks in the glow. Three pictures of a beam.
add_test(
    NAME bloom_sync_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_bloom_sync_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --output ${CMAKE_CURRENT_BINARY_DIR}/bloom-sync-capture)
set_tests_properties(bloom_sync_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 360 RUN_SERIAL TRUE)

# The same without bloom: ten frames.
foreach(osc_bs_game faf vanilla)
    add_test(NAME default_picture_capture_${osc_bs_game}
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tools/check_bloom_sync_capture.py"
                --engine $<TARGET_FILE:opensupcom>
                --bloom off --game ${osc_bs_game}
                --output ${CMAKE_CURRENT_BINARY_DIR}/default-picture-${osc_bs_game})
    set_tests_properties(default_picture_capture_${osc_bs_game} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 360 RUN_SERIAL TRUE)
endforeach()

# Glow, shadows and icons as the options set them.
foreach(osc_oc_game faf vanilla)
    add_test(NAME options_capture_${osc_oc_game}
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tools/check_options_capture.py"
                --engine $<TARGET_FILE:opensupcom> --game ${osc_oc_game}
                --output ${CMAKE_CURRENT_BINARY_DIR}/options-capture-${osc_oc_game})
    set_tests_properties(options_capture_${osc_oc_game} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 360 RUN_SERIAL TRUE)
endforeach()

# The options for the quality of the picture: more of it at each step, in pictures of one match.
foreach(osc_pq_option antialiasing shadows textures ground fidelity shimmer)
    add_test(NAME picture_quality_capture_${osc_pq_option}
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tools/check_picture_quality_capture.py"
                --engine $<TARGET_FILE:opensupcom> --option ${osc_pq_option}
                --output ${CMAKE_CURRENT_BINARY_DIR}/picture-quality-${osc_pq_option})
    set_tests_properties(picture_quality_capture_${osc_pq_option} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 360 RUN_SERIAL TRUE)
endforeach()

# The sky: its colours are the map's, its option switches it, and nobody who looks down pays for it.
foreach(osc_sky_game faf vanilla)
    add_test(NAME sky_capture_${osc_sky_game}
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tools/check_sky_capture.py"
                --engine $<TARGET_FILE:opensupcom> --game ${osc_sky_game}
                --output ${CMAKE_CURRENT_BINARY_DIR}/sky-capture-${osc_sky_game})
    set_tests_properties(sky_capture_${osc_sky_game} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 360 RUN_SERIAL TRUE)
endforeach()

# The frame of the menu is pixel for pixel what its files say, at two pixels a point.
foreach(osc_ie_game faf vanilla)
    add_test(NAME interface_edges_${osc_ie_game}
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tools/check_interface_edges.py"
                --engine $<TARGET_FILE:opensupcom> --game ${osc_ie_game}
                --output ${CMAKE_CURRENT_BINARY_DIR}/interface-edges-${osc_ie_game})
    set_tests_properties(interface_edges_${osc_ie_game} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300 RUN_SERIAL TRUE)
endforeach()

# The graphics chip is reset under a match: the program ends and says why.
add_test(NAME lost_device_ends_faf
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/check_lost_device.py"
            --engine $<TARGET_FILE:opensupcom>)
set_tests_properties(lost_device_ends_faf PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 300 RUN_SERIAL TRUE)

# A picture drawn while an arrow key or the side of the screen moves the view is all of
# one view: it is the picture from the same place at rest.
foreach(osc_vp_game faf vanilla)
    add_test(NAME view_pan_capture_${osc_vp_game}
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tools/check_view_pan_capture.py"
                --engine $<TARGET_FILE:opensupcom> --game ${osc_vp_game}
                --output ${CMAKE_CURRENT_BINARY_DIR}/view-pan-capture-${osc_vp_game})
    set_tests_properties(view_pan_capture_${osc_vp_game} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 660 RUN_SERIAL TRUE)
endforeach()

# A second map in the same run has its own ground.
add_test(NAME second_match_terrain_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_second_match_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --output ${CMAKE_CURRENT_BINARY_DIR}/second-match-capture)
set_tests_properties(second_match_terrain_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 660 RUN_SERIAL TRUE)

# An enemy's tarmac in the fog, against a view without it and one with a tarmac that everybody
# knows of.
add_test(NAME decal_fog_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_decal_fog_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --output ${CMAKE_CURRENT_BINARY_DIR}/decal-fog-capture)
set_tests_properties(decal_fog_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE)

# A match that its own scripts end, won and lost, with fog and without.
foreach(osc_end_profile faf vanilla)
    add_test(NAME match_end_capture_${osc_end_profile}
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tools/check_match_end_capture.py"
                --engine $<TARGET_FILE:opensupcom> --game ${osc_end_profile}
                --output ${CMAKE_CURRENT_BINARY_DIR}/match-end-capture-${osc_end_profile})
    set_tests_properties(match_end_capture_${osc_end_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 900 RUN_SERIAL TRUE)
endforeach()

# The score screen says how it went, on every page, and leads back to the menu and into the next
# match.
foreach(osc_score_profile faf vanilla)
    add_test(NAME score_screen_${osc_score_profile}
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/tools/check_score_screen.py"
                --engine $<TARGET_FILE:opensupcom> --game ${osc_score_profile}
                --output ${CMAKE_CURRENT_BINARY_DIR}/score-screen-${osc_score_profile})
    set_tests_properties(score_screen_${osc_score_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 900 RUN_SERIAL TRUE)
endforeach()

# FAF's shapes on the map are drawn, and grow with the zoom. Against pictures without.
add_test(
    NAME map_paint_capture
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_map_paint_capture.py"
            --engine $<TARGET_FILE:opensupcom>
            --output ${CMAKE_CURRENT_BINARY_DIR}/map-paint-capture)
set_tests_properties(map_paint_capture PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 900 RUN_SERIAL TRUE)

# What must hold with any files of any game: a match of the AI runs the same twice, who is
# allied, menu and match in turn without a complaint, and both are drawn. Sealed is only our own
# table of bindings. To hold one version against another: `compatibility_baseline.py compare
# --against <old>`. The program is named, so that it is this build's. 77 without both games.
# Alone.
add_test(
    NAME compatibility_baseline
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/compatibility_baseline.py" verify
            --engine $<TARGET_FILE:opensupcom>
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
set_tests_properties(compatibility_baseline PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 1800 RUN_SERIAL TRUE)

# No test may be skipped because of something that is easily put right: a path that was read
# when the build was configured, or one of .opensupcom.env that is not exported. See
# tools/check_gate_env.py. Never skipped itself.
add_test(
    NAME gate_env_audit
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_gate_env.py" --check
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

# Every test that can be skipped is listed with a reason in tests/data/skip-census.tsv. How many
# were skipped in a run is counted by tools/run_suite.sh, because no test can see that. Never
# skipped itself.
add_test(
    NAME skip_census_fixtures
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/test_skip_census.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_test(
    NAME skip_census_static
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/skip_census.py" --static
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

# No script reads Defense.ThreatLevel, which is why the engine does not work it out. First the
# test of the checker itself.
add_test(
    NAME threatlevel_absence_fixtures
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_threatlevel_absence.py"
            --self-test
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
add_test(
    NAME threatlevel_absence_scan
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/check_threatlevel_absence.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
set_tests_properties(threatlevel_absence_scan PROPERTIES SKIP_RETURN_CODE 77)


# Every test script is registered, and every test can fail. By ctest's own list, because most
# tests are only found after building. Never skipped itself.
add_test(
    NAME gate_census_fixtures
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/test_gate_census.py"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

add_test(
    NAME gate_census
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/gate_census.py" --check
            --build-dir "${CMAKE_BINARY_DIR}" --config "$<CONFIG>"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
set_tests_properties(gate_census PROPERTIES TIMEOUT 300)

# These need a game, so they have a line in tests/data/skip-census.tsv.

# Kills are counted once, and only the scripts give experience.
foreach(osc_vf_profile faf vanilla)
    add_test(
        NAME vetfeed_gate_${osc_vf_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_vf_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_vetfeed_gate.cmake)
    set_tests_properties(vetfeed_gate_${osc_vf_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300)
endforeach()

# FlattenMapRect levels what is inside and nothing outside. On a slope, or it would not show.
foreach(osc_fl_profile faf vanilla)
    add_test(
        NAME flatten_gate_${osc_fl_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_fl_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_flatten_gate.cmake)
    set_tests_properties(flatten_gate_${osc_fl_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300)
endforeach()

# A building that an engineer has built has level ground and a tarmac. Counted apart.
foreach(osc_tm_profile faf vanilla)
    add_test(
        NAME tarmac_gate_${osc_tm_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_tm_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_tarmac_gate.cmake)
    set_tests_properties(tarmac_gate_${osc_tm_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300)
endforeach()

# The commander's arm points at what it builds. The site is behind it, so that it has to turn.
foreach(osc_ba_profile faf vanilla)
    add_test(
        NAME buildaim_gate_${osc_ba_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_ba_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_buildaim_gate.cmake)
    set_tests_properties(buildaim_gate_${osc_ba_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300)
endforeach()

# A foot that touches the ground is reported once and not at every tick.
foreach(osc_cd_profile faf vanilla)
    add_test(
        NAME collider_gate_${osc_cd_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_cd_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_collider_gate.cmake)
    set_tests_properties(collider_gate_${osc_cd_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300)
endforeach()

# Every console variable that the scripts use is there. Fails if it finds too few of them.
add_test(
    NAME console_var_census
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/console_var_census.py" --check
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
set_tests_properties(console_var_census PROPERTIES SKIP_RETURN_CODE 77)

# -- Weapons and construction --

# A beam does damage and is drawn. See tests/check_beamdamage_gate.cmake.
foreach(osc_bd_profile faf vanilla)
    add_test(
        NAME beamdamage_gate_${osc_bd_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_bd_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_beamdamage_gate.cmake)
    set_tests_properties(beamdamage_gate_${osc_bd_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300)
endforeach()

# A building that is not finished makes nothing and does not shoot. See
# tests/check_construction_gate.cmake.
foreach(osc_ct_profile faf vanilla)
    add_test(
        NAME construction_gate_${osc_ct_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_ct_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_construction_gate.cmake)
    set_tests_properties(construction_gate_${osc_ct_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300)
endforeach()

# Nine generators side by side blow each other up. See tests/check_deathweapon_gate.cmake.
foreach(osc_dw_profile faf vanilla)
    add_test(
        NAME deathweapon_gate_${osc_dw_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_dw_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_deathweapon_gate.cmake)
    set_tests_properties(deathweapon_gate_${osc_dw_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300)
endforeach()

# Another order ends a build in the proper way. See tests/check_workreplacement_gate.cmake.
foreach(osc_wr_profile faf vanilla)
    add_test(
        NAME workreplacement_gate_${osc_wr_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_wr_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_workreplacement_gate.cmake)
    set_tests_properties(workreplacement_gate_${osc_wr_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300)
endforeach()

# Who takes an order to build. See tests/check_buildperm_gate.cmake.
foreach(osc_bp_profile faf vanilla)
    add_test(
        NAME buildperm_gate_${osc_bp_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_bp_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_buildperm_gate.cmake)
    set_tests_properties(buildperm_gate_${osc_bp_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300)
endforeach()

# --smoke-test: blueprints are found, paths are looked for, units part, and bad places are
# refused. One part of it is known to fail and has to. See tests/check_smoke_gate.cmake.
foreach(osc_sm_profile faf vanilla)
    add_test(
        NAME smoke_gate_${osc_sm_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_sm_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_smoke_gate.cmake)
    set_tests_properties(smoke_gate_${osc_sm_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300)
endforeach()

# Every artillery piece of both games hits. See tests/check_artillery_gate.cmake.
foreach(osc_ar_profile faf vanilla)
    add_test(
        NAME artillery_gate_${osc_ar_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_ar_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_artillery_gate.cmake)
    set_tests_properties(artillery_gate_${osc_ar_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 600)
endforeach()

# The classes of weapons, one after the other. Three parts are known to fail in vanilla and have
# to, each with its own message.
foreach(osc_wc_profile faf vanilla)
    add_test(
        NAME weaponclass_gate_${osc_wc_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_wc_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_weaponclass_gate.cmake)
    set_tests_properties(weaponclass_gate_${osc_wc_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300)
endforeach()

# Entity:Destroy() makes no explosion; the scripts do that. Counted while a map with wrecks is
# loaded.
foreach(osc_dv_profile faf vanilla)
    add_test(
        NAME destroyvfx_gate_${osc_dv_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_dv_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_destroyvfx_gate.cmake)
    set_tests_properties(destroyvfx_gate_${osc_dv_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300)
endforeach()

# What the scripts change on the ground is drawn: their decals, and its height.
foreach(osc_rd_profile faf vanilla)
    add_test(
        NAME runtime_decal_gate_${osc_rd_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_rd_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_runtime_decal_gate.cmake)
    set_tests_properties(runtime_decal_gate_${osc_rd_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 600)
endforeach()

# -- The interface without a match, and other whole runs --

# With the number of checks, because the program ends well in any case. The names are written
# out, so that tools/skip_census.py can read them.
foreach(osc_uif_profile faf vanilla)
    foreach(osc_uif_name combo dispatch uiutil_restart gameui)
        set(osc_uif_extra "")
        if(osc_uif_name STREQUAL "combo")
            set(osc_uif_flag --combo-test)
            set(osc_uif_label "combo harness")
            set(osc_uif_pass 10)
        elseif(osc_uif_name STREQUAL "dispatch")
            set(osc_uif_flag --dispatch-test)
            set(osc_uif_label "dispatch harness")
            set(osc_uif_pass 43)
        elseif(osc_uif_name STREQUAL "uiutil_restart")
            set(osc_uif_flag --uiutil-restart-test)
            set(osc_uif_label "uiutil restart harness")
            set(osc_uif_extra --lan) # our own LAN dialog, which it looks at
            set(osc_uif_pass 6)
        else()
            set(osc_uif_flag --gameui-test)
            set(osc_uif_label "game UI harness")
            set(osc_uif_pass 18)
        endif()
        add_test(
            NAME ${osc_uif_name}_harness_${osc_uif_profile}
            COMMAND "${CMAKE_COMMAND}"
                    -DENGINE=$<TARGET_FILE:opensupcom>
                    -DPROFILE=${osc_uif_profile}
                    -DFLAG=${osc_uif_flag}
                    -DLABEL=${osc_uif_label}
                    -DEXTRA=${osc_uif_extra}
                    -DEXPECT_PASS=${osc_uif_pass}
                    -P ${CMAKE_SOURCE_DIR}/tests/check_uifront_harness.cmake)
        set_tests_properties(${osc_uif_name}_harness_${osc_uif_profile} PROPERTIES
            SKIP_RETURN_CODE 77 TIMEOUT 300)
    endforeach()
endforeach()

# The question when a connection is broken off. With FAF one check may fail, a known fault: a
# button without a picture. See tests/check_dialog_skin_gate.cmake.
foreach(osc_ds_profile faf vanilla)
    add_test(
        NAME dialog_skin_gate_${osc_ds_profile}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DPROFILE=${osc_ds_profile}
                -P ${CMAKE_SOURCE_DIR}/tests/check_dialog_skin_gate.cmake)
    set_tests_properties(dialog_skin_gate_${osc_ds_profile} PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 300)
endforeach()

# FAF's lobby, from opening it to the match. FAF only: the test itself does not work with
# vanilla.
add_test(
    NAME faf_launch_gate
    COMMAND "${CMAKE_COMMAND}"
            -DENGINE=$<TARGET_FILE:opensupcom>
            -P ${CMAKE_SOURCE_DIR}/tests/check_faf_launch_gate.cmake)
set_tests_properties(faf_launch_gate PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 300)

# Two commanders that die at once make a draw. And 10,000 ticks without a crash; there is no AI
# in them.
foreach(osc_sh_profile faf vanilla)
    foreach(osc_sh_case draw stress)
        add_test(
            NAME ${osc_sh_case}_harness_${osc_sh_profile}
            COMMAND "${CMAKE_COMMAND}"
                    -DENGINE=$<TARGET_FILE:opensupcom>
                    -DPROFILE=${osc_sh_profile}
                    -DHARNESS=${osc_sh_case}
                    -DEXPECT_AI=OFF
                    -P ${CMAKE_SOURCE_DIR}/tests/check_sim_harness.cmake)
        set_tests_properties(${osc_sh_case}_harness_${osc_sh_profile} PROPERTIES
            SKIP_RETURN_CODE 77 TIMEOUT 600)
    endforeach()
endforeach()

# Two programs over a real connection, and once with a fault that they have to notice. Each with
# a port of its own. Needs no game.
foreach(osc_lan_case "mp_lan_gate|mp|47851"
                     "lan_lobby_gate|lan|47852"
                     "mp_lan_desync_gate|mpdesync|47853")
    string(REPLACE "|" ";" osc_lan_parts "${osc_lan_case}")
    list(GET osc_lan_parts 0 osc_lan_name)
    list(GET osc_lan_parts 1 osc_lan_mode)
    list(GET osc_lan_parts 2 osc_lan_port)
    add_test(
        NAME ${osc_lan_name}
        COMMAND "${CMAKE_COMMAND}"
                -DENGINE=$<TARGET_FILE:opensupcom>
                -DSH_EXE=${OSC_BASH}
                -DMODE=${osc_lan_mode}
                -DPORT=${osc_lan_port}
                -DWORKDIR=${CMAKE_CURRENT_BINARY_DIR}/${osc_lan_name}
                -P ${CMAKE_SOURCE_DIR}/tests/check_lan_gate.cmake)
    set_tests_properties(${osc_lan_name} PROPERTIES TIMEOUT 300)
endforeach()



# The last of all: no test may put a window on somebody's screen. With this the program ends
# with exit code 2 instead (CommandLine::screen).
get_property(osc_all_rows DIRECTORY PROPERTY TESTS)
set_property(TEST ${osc_all_rows} APPEND PROPERTY ENVIRONMENT "OSC_NO_WINDOW=1"
    # For the shell scripts: the Python of the build, which need not be called python3.
    "OSC_PYTHON=${Python3_EXECUTABLE}")
# Some tests call cmake and ctest by name. build.sh may have fetched them, and then they are not on
# the PATH.
get_filename_component(osc_cmake_folder "${CMAKE_COMMAND}" DIRECTORY)
set_property(TEST ${osc_all_rows} APPEND PROPERTY
    ENVIRONMENT_MODIFICATION "PATH=path_list_append:${osc_cmake_folder}")
# The scripts here skip with cmake_language(EXIT 77), which CMake has since 3.29. An older one, as
# in Ubuntu 24.04, stops there with this error, and that would count as failed.
if(CMAKE_VERSION VERSION_LESS 3.29)
    set_property(TEST ${osc_all_rows} APPEND PROPERTY
        SKIP_REGULAR_EXPRESSION "cmake_language called with unknown meta-operation")
endif()
