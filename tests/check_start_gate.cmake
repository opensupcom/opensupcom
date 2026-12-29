# `--start-test`: a player with empty settings makes a profile, tries every button of the menu,
# says Yes to the tutorial, and plays a match from the lobby. src/diagnostics/start_gate.cpp
# describes the parts.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "start: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("start (${PROFILE})" "${FA_PATH}" "${INIT}")

# A folder without a Game.prefs.
string(RANDOM LENGTH 8 run)
set(settings "${CMAKE_CURRENT_BINARY_DIR}/start-gate-${PROFILE}-${run}")
file(MAKE_DIRECTORY "${settings}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "OSC_MUTE_AUDIO=1"
            "${ENGINE}" --init "${INIT}" --fa-path "${FA_PATH}"
            --config "${settings}/config.json"
            --start-test --log-level info
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    INPUT_FILE /dev/null)
set(log "${out}${err}")
set(saved "")
if(EXISTS "${settings}/Game.prefs")
    file(READ "${settings}/Game.prefs" saved)
endif()
file(REMOVE_RECURSE "${settings}")

string(REGEX MATCHALL "\\[start\\] (\\[(PASS|FAIL)\\]|NOTE|RESULT)[^\n]*" lines "${log}")
foreach(line ${lines})
    message(STATUS "${PROFILE}: ${line}")
endforeach()

if(NOT log MATCHES "\\[start\\] RESULT: [1-9][0-9]* passed, 0 failed")
    message(FATAL_ERROR "start gate (${PROFILE}) failed or never finished (exit ${rc})")
endif()
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "start gate (${PROFILE}) exited ${rc}")
endif()
if(NOT saved MATCHES "rg .*kesson")
    message(FATAL_ERROR "start gate (${PROFILE}): the profile that was made is not in Game.prefs")
endif()
