# Finds the game and checks its folder, by mounting its archives as the game does. Without Lua,
# a window or the simulation; tools/include_boundary.py checks that.
add_library(osc_content STATIC
    content_validation.cpp
    discovery.cpp
    game_version.cpp
)
add_library(osc::content ALIAS osc_content)

target_include_directories(osc_content PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(osc_content
    PUBLIC osc::config osc::vfs osc::core
)

# Small archives for the tests, made at build time, because the check looks into real ones.
set(OSC_FIRST_RUN_FIXTURE_DIR
    "${CMAKE_BINARY_DIR}/tests/first-run-artifacts/fixtures")
add_custom_command(
    OUTPUT "${OSC_FIRST_RUN_FIXTURE_DIR}/.stamp"
    COMMAND "${CMAKE_COMMAND}" -E make_directory
            "${CMAKE_BINARY_DIR}/tests/first-run-artifacts"
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/build_first_run_fixtures.py"
            "${OSC_FIRST_RUN_FIXTURE_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${OSC_FIRST_RUN_FIXTURE_DIR}/.stamp"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/build_first_run_fixtures.py"
    COMMENT "First-run: build fixture .scd/.nx2 archives"
    VERBATIM
)
add_custom_target(osc_first_run_fixtures
    DEPENDS "${OSC_FIRST_RUN_FIXTURE_DIR}/.stamp")
add_dependencies(osc_content osc_first_run_fixtures)
