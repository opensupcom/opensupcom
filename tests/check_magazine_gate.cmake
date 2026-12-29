# `--magazine-test`: weapon:CanFire() asks whether there is a missile. A weapon that counts them
# must not say yes when it has none, because the scripts go by that.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("magazine gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --magazine-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

# The numbers are logged in any case.
string(REGEX MATCH "\\[magazine\\] CENSUS:[^\n]*" census "${all}")
string(REGEX MATCH "\\[magazine\\] RESULT:[^\n]*" evidence "${all}")
if(census)
    message(STATUS "magazine gate (${PROFILE}): ${census}")
endif()
if(evidence)
    message(STATUS "magazine gate (${PROFILE}): ${evidence}")
endif()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "magazine gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --magazine-test")
endif()

# Without this line the test has not run.
if(NOT evidence)
    message(FATAL_ERROR
        "magazine gate (${PROFILE}) exited 0 but printed no RESULT summary — "
        "the run never reached the probe, so nothing was asserted.")
endif()
