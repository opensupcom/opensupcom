# `--tarmac-test`: a building that an engineer has built has level ground (A) and a tarmac (B).
# Counted apart, because one can work without the other. It has to be built and not only
# created: the scripts lay the tarmac when the work begins.
#   population  how many were built, of six
#   A FLATTEN   as in check_flatten_gate.cmake. A place that was level before is a failure
#   B TARMAC    the script has a decal, and the engine has one at that place
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("tarmac gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --tarmac-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[tarmac\\][^\n]*" evidence "${all}")
foreach(line IN LISTS evidence)
    message(STATUS "tarmac gate (${PROFILE}): ${line}")
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "tarmac gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --tarmac-test")
endif()

# Without a line the test has not run.
if(NOT evidence)
    message(FATAL_ERROR
        "tarmac gate (${PROFILE}) exited 0 but printed no [tarmac] evidence "
        "line — the run never reached the probe.")
endif()

# All six were built.
string(REGEX MATCH "\\[tarmac\\] population: 6 of 6" saw_pop "${all}")
string(REGEX MATCH "\\[tarmac\\] A FLATTEN: 6 of 6[^\n]*6 of 6" saw_a "${all}")

string(REGEX MATCH "\\[tarmac\\] B TARMAC: 6 of 6[^\n]*6 of 6" saw_b "${all}")
if(NOT saw_pop OR NOT saw_a OR NOT saw_b)
    message(FATAL_ERROR
        "tarmac gate (${PROFILE}): the population/A/B evidence lines do not "
        "all show 6 of 6 — an arm did not run to completion over the full "
        "population.")
endif()
