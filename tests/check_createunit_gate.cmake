# `--createunit-crash-test`: CreateUnit with an unknown blueprint raises an error, as in retail,
# and does not crash.
#   A  'zeb9999', which neither game has: an error
#   B  'uel0201', which both have: a unit
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("createunit crash gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --createunit-crash-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[createunit\\][^\n]*" evidence "${all}")
foreach(line IN LISTS evidence)
    message(STATUS "createunit crash gate (${PROFILE}): ${line}")
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "createunit crash gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --createunit-crash-test")
endif()

# Both lines have to be there, whatever the exit code says.
if(NOT evidence)
    message(FATAL_ERROR
        "createunit crash gate (${PROFILE}) exited 0 but printed no "
        "[createunit] evidence line — the run never reached the probe, so "
        "nothing was asserted.")
endif()

string(REGEX MATCH "\\[createunit\\] A: nonsense id .*-> raised:" saw_a "${all}")
string(REGEX MATCH "\\[createunit\\] B: valid id .*-> entity ([1-9][0-9]*)" saw_b "${all}")
if(NOT saw_a)
    message(FATAL_ERROR
        "createunit crash gate (${PROFILE}): part A printed no 'raised:' "
        "evidence — the binding returned instead of raising, so the crash "
        "survival was not measured in the direction retail defines.")
endif()
if(NOT saw_b)
    message(FATAL_ERROR
        "createunit crash gate (${PROFILE}): part B printed no entity id — "
        "the denominator (a valid id still creates a unit) was not measured, "
        "so part A's survival is vacuous.")
endif()
