# `--overcharge-test`: the commander's second weapon has the class of its script and works with
# our functions. Vanilla has no class OverchargeWeapon, so that part is only for FAF.
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("overcharge gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --overcharge-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

# Logged in any case.
string(REGEX MATCH "\\[overcharge\\][^\n]*ownClass=[^\n]*" evidence "${all}")
if(evidence)
    message(STATUS "overcharge gate (${PROFILE}): ${evidence}")
endif()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "overcharge gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --overcharge-test")
endif()

# Without this line the test has not run.
if(NOT evidence)
    message(FATAL_ERROR
        "overcharge gate (${PROFILE}) exited 0 but printed no evidence line — "
        "the run never reached the probe, so nothing was asserted.")
endif()
