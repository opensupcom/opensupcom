# `--kennel-test`: FAF's kennel builds its drone again when that is destroyed. Its script asks
# for the drone's blueprint in capital letters, and the names of blueprints are the same in any
# case. No thread of the scripts may die. See test_kennel in src/diagnostics/building_suite.cpp.
# Arguments: ENGINE, PROFILE (faf; vanilla has no kennel).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("kennel gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --kennel-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "KENNEL TEST[^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "kennel gate (${PROFILE}):\n  ${evidence_msg}")
endif()

# Without this line the test has not run.
string(REGEX MATCH "KENNEL TEST: PASS[^\n]*" verdict "${all}")
if(NOT verdict)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "kennel gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --kennel-test")
endif()

message(STATUS "kennel gate (${PROFILE}): ${verdict}")
