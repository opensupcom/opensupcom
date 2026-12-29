# `--airwreck-test`: a unit that dies in the air leaves its wreck on the ground. The scripts of
# both games put it there if the unit's layer is 'Air', so whoever is in a transport has to be
# in the layer of the transport.
# FAF leaves three wrecks for three such units, all on the ground. Vanilla leaves none, because
# its blueprints say WreckageLayers.Air = false, which again only works with the right layer.
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("airwreck gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --airwreck-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

# How high the transport was, and how many wrecks were in the air.
string(REGEX MATCHALL "\\[AIRWRECK\\][^\n]*(carrier is|killing )[^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "airwreck gate (${PROFILE}):\n  ${evidence_msg}")
endif()

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "airwreck gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --airwreck-test --ticks 10")
endif()

# The last test. Without it the run has ended too early.
if(NOT all MATCHES "\\[PASS\\] Test 7:")
    message(FATAL_ERROR
        "airwreck gate (${PROFILE}) never reached its Test 7 verdict — the "
        "passenger half was not asserted at all (engine exit ${rc}).")
endif()
if(NOT all MATCHES "Airwreck test: 7/7 passed")
    message(FATAL_ERROR
        "airwreck gate (${PROFILE}) did not report 7/7 (engine exit ${rc}); "
        "a test that stopped being run is as bad as one that failed.")
endif()
