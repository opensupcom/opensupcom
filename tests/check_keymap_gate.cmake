# `--keymap-test`: from a key to what it does. See src/diagnostics/keymap_gate.cpp. The key beside the left
# Shift has a name in FAF (Chevron) and none in vanilla.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("keymap gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --keymap-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

# The numbers are logged in any case.
foreach(key "CENSUS:" "INSTALL:" "ACTIONS:" "RESULT:")
    string(REGEX MATCHALL "\\[keymap\\] ${key}[^\n]*" lines "${all}")
    foreach(line ${lines})
        message(STATUS "keymap gate (${PROFILE}): ${line}")
    endforeach()
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[keymap\\] \\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "keymap gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --keymap-test")
endif()

# Without this line the test has not run.
string(REGEX MATCH "\\[keymap\\] RESULT:[^\n]*" evidence "${all}")
if(NOT evidence)
    message(FATAL_ERROR
        "keymap gate (${PROFILE}) exited 0 but printed no RESULT summary — the "
        "run never reached the probe, so nothing was asserted.")
endif()
