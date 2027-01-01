# 3.26 has `cmake -E copy_directory_if_different`, which stages the setup screen's files.
cmake_minimum_required(VERSION 3.26)

# macOS: for 26 and later, whatever system builds it, so that what we try is what others get.
# FORCE, because CMake keeps an empty value from before. The libraries: cmake/triplets.
if(NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET 26.0 CACHE STRING "The oldest macOS that this is for" FORCE)
endif()

# The version stands here and nowhere else: osc::log::version(), Info.plist and the release
# take it from here.
project(OpenSupcom VERSION 0.3.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Without a build type a makefile build has no -O at all, and says nothing.
get_property(OSC_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT OSC_MULTI_CONFIG AND NOT CMAKE_BUILD_TYPE)
    message(STATUS "No CMAKE_BUILD_TYPE given: RelWithDebInfo")
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING
        "Debug, Release, RelWithDebInfo or MinSizeRel" FORCE)
endif()

include(cmake/same_numbers.cmake)

if(MSVC)
    # An error of Lua leaves C++ functions by longjmp, which destroys their objects here. With
    # CMake's /EHsc the compiler takes it that no C function does so, loses count of the objects
    # and corrupts the heap. The test [unwind] looks after this.
    string(REPLACE "/EHsc" "/EHs" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
else()
    # A printf with a value too few reads whatever lies in memory.
    add_compile_options(-Werror=format)
    # A message names its place in the code from this folder on, and the program does not say
    # on whose computer, in which folder it was built.
    add_compile_options("-fmacro-prefix-map=${CMAKE_SOURCE_DIR}/=")
endif()

# AddressSanitizer and UBSan, for tests/run_asan_smoke.sh. Slow. It goes on after an error
# unless ASAN_OPTIONS says otherwise. A float that fits no whole number is another one on ARM
# than on Intel; and variables that nobody has set begin with a pattern, so that a match that
# reads one comes out another.
option(OSC_ENABLE_ASAN "Build with AddressSanitizer + UBSan" OFF)
if(OSC_ENABLE_ASAN)
    add_compile_definitions(OSC_SANITIZERS=1)
    if(MSVC)
        add_compile_options(/fsanitize=address /Zi)
    else()
        add_compile_options(-fsanitize=address,undefined,float-cast-overflow
            -fsanitize-recover=address -fno-omit-frame-pointer -g
            -ftrivial-auto-var-init=pattern)
        add_link_options(-fsanitize=address,undefined)
    endif()
endif()

# ThreadSanitizer, for tests/run_tsan_smoke.sh: two threads at the same memory without an order between
# them. Very slow.
option(OSC_ENABLE_TSAN "Build with ThreadSanitizer" OFF)
if(OSC_ENABLE_TSAN)
    if(MSVC OR OSC_ENABLE_ASAN)
        message(FATAL_ERROR "OSC_ENABLE_TSAN needs Clang or GCC, and a build without OSC_ENABLE_ASAN")
    endif()
    add_compile_definitions(OSC_SANITIZERS=1)
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=thread)
endif()

# The build packs small archives for the tests with it, and most tests run it.
find_package(Python3 COMPONENTS Interpreter)
if(NOT Python3_Interpreter_FOUND)
    message(FATAL_ERROR "The build needs Python 3 and did not find it. Install it, "
        "or say where it is with -DPython3_EXECUTABLE=<path>.")
endif()

find_package(ZLIB REQUIRED)
find_package(unofficial-minizip CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(fmt CONFIG REQUIRED)
find_package(Vulkan REQUIRED)
find_package(glfw3 CONFIG REQUIRED)
find_package(VulkanMemoryAllocator CONFIG REQUIRED)
find_package(vk-bootstrap CONFIG REQUIRED)
find_package(unofficial-shaderc CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

add_subdirectory(third_party/core-math)
add_subdirectory(third_party/lua-5.0)

# Warnings, for our own code: everything added below, not the two above, and third_party/ and
# the vcpkg packages are SYSTEM headers. Keep them at none. Off are the two that say nothing
# here: a parameter that a signature has to have, and a struct whose other fields are zero on
# purpose (Vulkan's).
if(MSVC)
    add_compile_options(/W4)
    # The sources are UTF-8; without this Visual C++ reads them in the code page of the computer.
    add_compile_options(/utf-8)
    # windows.h defines min and max as macros, and drags the old winsock in.
    add_compile_definitions(NOMINMAX= WIN32_LEAN_AND_MEAN=)
else()
    add_compile_options(-Wall -Wextra
                        -Wno-unused-parameter -Wno-missing-field-initializers)
endif()

# First, because these two know nothing of the others: the setup screen's settings are tested
# without a window, Lua or a game.
add_subdirectory(src/config)
add_subdirectory(src/platform)

add_subdirectory(src/core)
include(cmake/embed_lua.cmake)
add_subdirectory(src/scripts)
add_subdirectory(src/vfs)
add_subdirectory(src/map)
add_subdirectory(src/sim)
add_subdirectory(src/picture)
add_subdirectory(src/audio)
add_subdirectory(src/video)
add_subdirectory(src/ui)
add_subdirectory(src/renderer)
add_subdirectory(src/lua)
add_subdirectory(src/blueprints)
add_subdirectory(src/app)

# These need the ones above.
add_subdirectory(src/content)
add_subdirectory(src/bootstrap)

# The program, and in src/diagnostics/ the tests that need a running one.
add_executable(opensupcom
    src/main.cpp
    src/setup_screen.cpp
    src/match_beat.cpp
    src/windowed_session.cpp
    src/diagnostics/aa_contract_gate.cpp
    src/diagnostics/ai_suite.cpp
    src/diagnostics/aim_gates.cpp
    src/diagnostics/air_gates.cpp
    src/diagnostics/aircraft_suite.cpp
    src/diagnostics/artillery_gate.cpp
    src/diagnostics/binding_report.cpp
    src/diagnostics/boot_blocks.cpp
    src/diagnostics/build_restriction_gate.cpp
    src/diagnostics/building_site_gates.cpp
    src/diagnostics/building_suite.cpp
    src/diagnostics/capture_fixtures.cpp
    src/diagnostics/cargo_suite.cpp
    src/diagnostics/clicks_gate.cpp
    src/diagnostics/clock_gates.cpp
    src/diagnostics/construction_gates.cpp
    src/diagnostics/damage_gates.cpp
    src/diagnostics/deshadow_gate.cpp
    src/diagnostics/formation_capture.cpp
    src/diagnostics/hudui_gate.cpp
    src/diagnostics/keymap_gate.cpp
    src/diagnostics/kills_suite.cpp
    src/diagnostics/live_units_gate.cpp
    src/diagnostics/lobby_gates.cpp
    src/diagnostics/match_gates.cpp
    src/diagnostics/maui_gate.cpp
    src/diagnostics/mesh_extent_probe.cpp
    src/diagnostics/mesh_suite.cpp
    src/diagnostics/minimap_gate.cpp
    src/diagnostics/missile_gates.cpp
    src/diagnostics/campaign_flow_gate.cpp
    src/diagnostics/mission_gate.cpp
    src/diagnostics/mission_play_gate.cpp
    src/diagnostics/mouse_gate.cpp
    src/diagnostics/mouse_order_gates.cpp
    src/diagnostics/move_census.cpp
    src/diagnostics/movement_gates.cpp
    src/diagnostics/order_path.cpp
    src/diagnostics/orders_gate.cpp
    src/diagnostics/panels_gate.cpp
    src/diagnostics/path_suite.cpp
    src/diagnostics/picture_series.cpp
    src/diagnostics/profile_run.cpp
    src/diagnostics/reload_select_gate.cpp
    src/diagnostics/session_gate.cpp
    src/diagnostics/sim_script_suite.cpp
    src/diagnostics/skirmish.cpp
    src/diagnostics/skirmish_ai_report.cpp
    src/diagnostics/skirmish_commander_upgrade.cpp
    src/diagnostics/skirmish_report.cpp
    src/diagnostics/smoke_run.cpp
    src/diagnostics/sound_suite.cpp
    src/diagnostics/start_gate.cpp
    src/diagnostics/suite_tools.cpp
    src/diagnostics/ui_combo_suite.cpp
    src/diagnostics/ui_events_suite.cpp
    src/diagnostics/ui_frames.cpp
    src/diagnostics/unit_gates.cpp
    src/diagnostics/upgrade_gates.cpp
    src/diagnostics/vision_gate.cpp
    src/diagnostics/weapon_gates.cpp
)
if(MSVC)
    # Without it a player called Jörg has no maps, and one called Łukasz cannot start the program.
    target_sources(opensupcom PRIVATE cmake/utf8.manifest)
    # The main thread has 1 MB otherwise, and 8 MB on a Mac and on Linux. Scripts that call each other deeply need it.
    target_link_options(opensupcom PRIVATE /STACK:8388608)
endif()
target_link_libraries(opensupcom PRIVATE
    osc::scripts  # our own Lua
    osc::core
    osc::vfs
    osc::sim
    osc::map
    osc::audio
    osc::video
    osc::ui
    osc::renderer
    osc::lua
    osc::blueprints
    osc::app
    osc::config  # where the paths and settings come from
    osc::platform  # the system's folders
    osc::content  # finds and checks the game and FAF
    osc::bootstrap  # the setup screen
)

osc_embed_lua(opensupcom diagnostics src/diagnostics/scripts)

# The macOS app. Behind the program, because it is made around it.
include(cmake/osc_bundle.cmake)

# Reads sounds in xWMA, with ffmpeg and only on POSIX. No sound of the game has that format, so
# it is off.
option(OSC_ENABLE_WMA_TRANSCODE "Build the POSIX xWMA->PCM (ffmpeg) transcoder" OFF)

# The setup screen's files, beside the program, where it looks for them. A target and not a
# POST_BUILD step, because these files can change without the program being linked again. First
# those that are no longer needed are deleted, because copying only adds.
add_custom_target(osc_bootstrap_beside_binary ALL
    COMMAND ${CMAKE_COMMAND}
            -DSTAGE=$<TARGET_FILE_DIR:opensupcom>/bootstrap
            -DSOURCE=${CMAKE_BINARY_DIR}/resources/bootstrap
            -P "${CMAKE_SOURCE_DIR}/tools/prune_staged_bundle.cmake"
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${CMAKE_BINARY_DIR}/resources/bootstrap"
            "$<TARGET_FILE_DIR:opensupcom>/bootstrap"
    COMMENT "Staging the bootstrap bundle next to the binary")
add_dependencies(osc_bootstrap_beside_binary osc_bootstrap_bundle)
add_dependencies(opensupcom osc_bootstrap_beside_binary)

option(OSC_BUILD_TESTS "Build unit tests" ON)
if(OSC_BUILD_TESTS)
    find_package(Catch2 3 CONFIG REQUIRED)
    enable_testing()
    add_subdirectory(tests)
endif()
