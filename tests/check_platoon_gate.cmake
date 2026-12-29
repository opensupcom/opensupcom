# `--platoon-test`: the functions for platoons. 13 checks, and every one of them has to have
# run.
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("platoon gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --platoon-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "platoon gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --platoon-test")
endif()

string(REGEX MATCH "Platoon test: ([0-9]+)/([0-9]+) checks passed" tally "${all}")
if(NOT tally)
    message(FATAL_ERROR
        "platoon gate (${PROFILE}) exited 0 but printed no "
        "`Platoon test: N/M checks passed` tally — the run never reached "
        "the probe, so nothing was asserted.")
endif()
set(got   "${CMAKE_MATCH_1}")
set(total "${CMAKE_MATCH_2}")
message(STATUS "platoon gate (${PROFILE}): ${got}/${total} checks passed")
if(NOT total EQUAL 13)
    message(FATAL_ERROR
        "platoon gate (${PROFILE}) ran ${total} checks, expected 13. A part "
        "that stops running is a silent skip.")
endif()
if(NOT got EQUAL total)
    message(FATAL_ERROR
        "platoon gate (${PROFILE}): only ${got} of ${total} checks passed.")
endif()
