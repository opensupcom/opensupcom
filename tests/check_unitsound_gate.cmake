# `--unitsound-test`: the sounds of a unit. PlayUnitSound and its like are functions of the
# scripts: they read the blueprint's Audio and call entity:PlaySound. Counted are the sounds
# that the unit has, the calls, how many returned true, how many sounds were found in the banks,
# and how many were played.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("unitsound gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --unitsound-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCH "\\[unitsound\\] RESULT:[^\n]*" evidence "${all}")
if(evidence)
    message(STATUS "unitsound gate (${PROFILE}): ${evidence}")
endif()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "unitsound gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --unitsound-test")
endif()

# Without this line the test has not run.
if(NOT evidence)
    message(FATAL_ERROR
        "unitsound gate (${PROFILE}) exited 0 but printed no RESULT summary — "
        "the run never reached the probe, so nothing was asserted.")
endif()

string(REGEX MATCH "entries=[0-9]+" entries_field "${evidence}")
string(REGEX REPLACE "entries=" "" entries "${entries_field}")
if(entries LESS 1)
    message(FATAL_ERROR
        "unitsound gate (${PROFILE}): denominator is entries=${entries} — the "
        "probe found no blueprint Audio entries, so the sweep asserted over an "
        "empty population.")
endif()

# There was at least one call.
string(REGEX MATCH "called=[0-9]+" called_field "${evidence}")
string(REGEX REPLACE "called=" "" called "${called_field}")
if(called LESS 1)
    message(FATAL_ERROR
        "unitsound gate (${PROFILE}): called=0 over entries=${entries} — no "
        "shipped PlayUnitSound call was made, so nothing was measured.")
endif()
