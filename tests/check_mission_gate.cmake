# `--mission-test`: a mission of the campaign starts from its briefing, and is the one that was
# asked for. src/diagnostics/mission_gate.cpp says what is compared with what.
# Arguments: ENGINE, PROFILE (vanilla; FAF's own script keeps its Launch button off).
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "mission: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("mission (${PROFILE})" "${FA_PATH}" "${INIT}")

# A player who has not seen the campaign yet.
string(RANDOM LENGTH 8 run)
set(settings "${CMAKE_CURRENT_BINARY_DIR}/mission-gate-${PROFILE}-${run}")
file(MAKE_DIRECTORY "${settings}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "OSC_MUTE_AUDIO=1"
            "${ENGINE}" --init "${INIT}" --fa-path "${FA_PATH}"
            --config "${settings}/config.json"
            --mission-test --log-level info
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    INPUT_FILE /dev/null)
set(log "${out}${err}")
file(REMOVE_RECURSE "${settings}")

string(REGEX MATCHALL "\\[mission\\] (\\[(PASS|FAIL)\\]|NOTE|RESULT)[^\n]*" lines "${log}")
foreach(line ${lines})
    message(STATUS "${PROFILE}: ${line}")
endforeach()

# Without this line it has not run to its end.
if(NOT log MATCHES "\\[mission\\] RESULT: [1-9][0-9]* passed, 0 failed")
    message(FATAL_ERROR "mission gate (${PROFILE}) failed or never finished (exit ${rc})")
endif()
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "mission gate (${PROFILE}) exited ${rc}")
endif()
