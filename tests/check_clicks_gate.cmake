# `--clicks-test`: as many orders as clicks on a picture of the construction panel. See
# src/diagnostics/clicks_gate.cpp.
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "clicks: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("clicks (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "OSC_MUTE_AUDIO=1"
            "${ENGINE}" --init "${INIT}" --fa-path "${FA_PATH}"
            --clicks-test --log-level info
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    INPUT_FILE /dev/null)
set(log "${out}${err}")

string(REGEX MATCHALL "\\[clicks\\] (\\[(PASS|FAIL)\\]|RESULT)[^\n]*" lines "${log}")
foreach(line ${lines})
    message(STATUS "${PROFILE}: ${line}")
endforeach()

# A run that never reached the end of the gate asserted nothing, whatever its
# exit code says.
if(NOT log MATCHES "\\[clicks\\] RESULT: [1-9][0-9]* passed, 0 failed")
    message(FATAL_ERROR "clicks gate (${PROFILE}) failed or never finished "
                        "(exit ${rc})")
endif()
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "clicks gate (${PROFILE}) exited ${rc}")
endif()
