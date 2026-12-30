# `--capture-lobby-launch`: a match from FAF's own lobby. The launch button is clicked at frame
# 120. In retail LaunchGame calls GameLaunched, which closes the lobby before its own message
# comes back (exe 0x007c5ebc).
#   1  the button was clicked
#   2  GameLaunched was called
#   3  exactly one match was asked for
#   4  no line with [error]
#   5  from loading to the match
# And then there is a world to be seen.
# Arguments: ENGINE, PROFILE (faf). The paths come from the environment, see osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("lobby launch gate (${PROFILE})" "${FA_PATH}" "${INIT}")

file(REMOVE_RECURSE "${WORKDIR}")
file(MAKE_DIRECTORY "${WORKDIR}/out")
set(profile_args)
if(PROFILE STREQUAL "faf" AND NOT "$ENV{OSC_FAF_PATH}" STREQUAL "")
    list(APPEND profile_args --faf-data "$ENV{OSC_FAF_PATH}")
endif()

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            ${profile_args}
            --capture-lobby-launch
            --capture-frames 900
            --camera-x 650 --camera-z 380 --camera-dist 260
            --camera-yaw 0 --camera-pitch 1.3 --camera-fov 0.785398
            --capture-dir "${WORKDIR}/out"
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(log "${out}${err}")
file(WRITE "${WORKDIR}/run.log" "${log}")

# Without a Vulkan device there is nothing to test.
if(log MATCHES "windowing_extensions_not_present" OR
   log MATCHES "Failed to create Vulkan instance" OR
   log MATCHES "No window could be opened")
    message(STATUS "lobby launch gate (${PROFILE}): no usable window on this host — skipping")
    cmake_language(EXIT 77)
endif()

if(NOT rc EQUAL 0)
    message(FATAL_ERROR "lobby launch gate (${PROFILE}): engine exit ${rc}; ${WORKDIR}/run.log")
endif()

# First: the button was clicked.
if(NOT log MATCHES "lobbylaunch. shipped launch button click delivered")
    message(FATAL_ERROR
        "lobby launch gate (${PROFILE}): the shipped launch button was never "
        "clicked — the run never reached the lobby, so nothing was asserted.\n"
        "Reproduce:\n  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} "
        "--capture-lobby-launch --capture-frames 900 --capture-dir out")
endif()

if(NOT log MATCHES "lobbylaunch. GameLaunched fired")
    message(FATAL_ERROR
        "lobby launch gate (${PROFILE}): GameLaunched never fired — the "
        "lobby's retail launch teardown (lobby.lua:5442) did not run, so the "
        "host's deferred 'Launch' loopback can deliver into a live lobby and "
        "re-launch the session. See lobby_LaunchGame in "
        "src/lua/bindings/ui_lobby.cpp.")
endif()

string(REGEX MATCHALL "Launch requested" launches "${log}")
list(LENGTH launches n_launches)
if(NOT n_launches EQUAL 1)
    message(FATAL_ERROR
        "lobby launch gate (${PROFILE}): ${n_launches} session launches, "
        "expected exactly 1. 2 means the deferred 'Launch' broadcast loopback "
        "delivered after lobby teardown and re-launched mid-game — the "
        "destroyed-comm drop in lobby_BroadcastData is missing.")
endif()

if(log MATCHES "\\[error\\]")
    string(REGEX MATCHALL "\\[error\\][^\n]*" errors "${log}")
    string(REPLACE ";" "\n  " errors "${errors}")
    message(FATAL_ERROR
        "lobby launch gate (${PROFILE}): errors during lobby launch:\n"
        "  ${errors}\nThe playtest shape is a Forked-thread error at "
        "/lua/ui/uiutil.lua:235 (nil mapHeight) — SessionGetScenarioInfo "
        "answering without 'size' mid-load (terrain not loaded yet).")
endif()

if(NOT log MATCHES "GameState: loading -> game")
    message(FATAL_ERROR
        "lobby launch gate (${PROFILE}): the session never reached the game "
        "state after the launch — the launch did not complete.")
endif()

# By the pixels, against a match that was started at once. The log alone would also be well with
# a black picture.
if(DEFINED ENV{OSC_PYTHON})
    set(PYTHON "$ENV{OSC_PYTHON}")
else()
    find_program(PYTHON NAMES python3 REQUIRED)
endif()
execute_process(
    COMMAND "${PYTHON}" "${CMAKE_CURRENT_LIST_DIR}/../tools/check_lobby_world_pair.py"
            --engine "${ENGINE}" --work "${WORKDIR}" --init "${INIT}" --fa-path "${FA_PATH}"
    RESULT_VARIABLE pixels_rc)
if(NOT pixels_rc EQUAL 0)
    message(FATAL_ERROR "lobby launch gate (${PROFILE}): paired pixel check failed; ${WORKDIR}")
endif()

message(STATUS "lobby launch gate (${PROFILE}): paired world pixels visible; 1 launch, GameLaunched fired, "
               "0 errors, reached game")
