# `--factory-requeue-test`: what a script orders while a factory's list is being cleared is
# cleared too. The program logs how many orders came in that way, which must be more than 0, and
# how many of them were there afterwards.
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("factory re-queue gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --factory-requeue-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCH "\\[factory-requeue\\][^\n]*requeued=[^\n]*" evidence "${all}")
if(evidence)
    message(STATUS "factory re-queue gate (${PROFILE}): ${evidence}")
endif()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "factory re-queue gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --factory-requeue-test")
endif()

# Without this line the test has not run.
if(NOT evidence)
    message(FATAL_ERROR
        "factory re-queue gate (${PROFILE}) exited 0 but printed no evidence "
        "line — the run never reached the probe, so nothing was asserted.")
endif()
