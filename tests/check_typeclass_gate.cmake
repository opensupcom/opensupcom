# `--typeclass-test`: a unit gets the class of its script. The scripts name it in three ways: by
# the unit's name, by another name, or as a local; the engine takes what the script calls
# TypeClass.
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("typeclass gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --typeclass-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

# Logged in any case.
string(REGEX MATCH "\\[typeclass\\][^\n]*ownClass=[^\n]*" evidence "${all}")
if(evidence)
    message(STATUS "typeclass gate (${PROFILE}): ${evidence}")
endif()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "typeclass gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --typeclass-test")
endif()

# By the number: with 0 of 3 it has found none of the units.
if(NOT evidence)
    message(FATAL_ERROR
        "typeclass gate (${PROFILE}) exited 0 but printed no evidence line — "
        "the run never reached the probe, so nothing was asserted.")
endif()
string(REGEX MATCH "ownClass=([0-9]+)" _m "${evidence}")
if(NOT _m OR CMAKE_MATCH_1 EQUAL 0)
    message(FATAL_ERROR
        "typeclass gate (${PROFILE}) exited 0 but asserted NOTHING "
        "(${evidence}). Every shipped corpus contains uel0101, so a zero "
        "denominator means the probe units are unreachable — not that the "
        "engine is correct.")
endif()
