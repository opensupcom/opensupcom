# `--session-test`: what a match may touch on the computer, and what it leaves behind.
# src/diagnostics/session_gate.cpp says what each part checks.
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "session: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("session (${PROFILE})" "${FA_PATH}" "${INIT}")

# Settings of its own, with volumes that nobody has by default, to see that a match leaves them
# alone.
string(RANDOM LENGTH 8 run)
set(profile_dir "${CMAKE_CURRENT_BINARY_DIR}/session-gate-${PROFILE}-${run}")
file(WRITE "${profile_dir}/Game.prefs" [=[{"profile": {"current": 1, "profiles": [
  {"Name": "Player", "MenuTutorialPrompt": true, "options": {
    "master_volume": 80, "fx_volume": 60, "music_volume": 35, "vo_volume": 55}}]}}
]=])

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "OSC_MUTE_AUDIO=1"
            "${ENGINE}" --init "${INIT}" --fa-path "${FA_PATH}"
            --config "${profile_dir}/config.json"
            --session-test --log-level info
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    INPUT_FILE /dev/null)
set(log "${out}${err}")
file(REMOVE_RECURSE "${profile_dir}")

string(REGEX MATCHALL "\\[session\\] (\\[(PASS|FAIL)\\]|NOTE|RESULT)[^\n]*" lines "${log}")
foreach(line ${lines})
    message(STATUS "${PROFILE}: ${line}")
endforeach()

# Without this line it has not run to its end.
if(NOT log MATCHES "\\[session\\] RESULT: [1-9][0-9]* passed, 0 failed")
    message(FATAL_ERROR "session gate (${PROFILE}) failed or never finished "
                        "(exit ${rc})")
endif()
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "session gate (${PROFILE}) exited ${rc}")
endif()
