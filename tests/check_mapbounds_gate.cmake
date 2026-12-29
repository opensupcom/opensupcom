# `--mapbounds-test`: units on land and water stay on the map, from the first tick on (exe
# 0x0074c4de). No order names a place off the map (0x006f6779), so each part first gives one
# that is refused and then one at the edge.
#   1  the ground in play is the whole map
#   2  twelve land units push each other at the west edge: none is ever outside, and one was at the edge
#   3  eight ships at the edge of a smaller part of the map
#   4  an aircraft does go outside
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("mapbounds gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/scmp_039/scmp_039_scenario.lua
            --mapbounds-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[mapbounds\\][^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "mapbounds gate (${PROFILE}):\n  ${evidence_msg}")
endif()

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "mapbounds gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/scmp_039/scmp_039_scenario.lua --mapbounds-test --ticks 10")
endif()

# All four, by number.
if(NOT all MATCHES "Mapbounds test: 4/4 passed")
    message(FATAL_ERROR
        "mapbounds gate (${PROFILE}) did not report 4/4 (engine exit ${rc}); "
        "a test that stopped being run is as bad as one that failed.")
endif()
