# `--silo-fire-test`: an order for a nuke or a tactical missile fires the weapon that the
# blueprint names, by the game's script and with its damage. The games differ: FAF waits while
# the unit holds its fire, and each has its own way of handing over the damage of a nuke. The
# test takes either.
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("silo fire gate (${PROFILE})" "${FA_PATH}" "${INIT}")

# RANGE goes to the program as OSC_SILO_RANGE. With 300 there are only nukes, and each has to
# hit and to do its full damage. Without it the targets are 30 ogrids away.
set(range_prefix "")
if(RANGE)
    set(range_prefix "${CMAKE_COMMAND}" -E env "OSC_SILO_RANGE=${RANGE}")
endif()

execute_process(
    COMMAND ${range_prefix} "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --silo-fire-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

# Logged in any case.
string(REGEX MATCH "\\[silo-fire\\] ORDER:[^\n]*" evidence "${all}")
if(evidence)
    message(STATUS "silo fire gate (${PROFILE}): ${evidence}")
endif()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "silo fire gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --silo-fire-test")
endif()

# Without this line the test has not run.
if(NOT evidence)
    message(FATAL_ERROR
        "silo fire gate (${PROFILE}) exited 0 but printed no ORDER summary — "
        "the run never reached the probe, so nothing was asserted.")
endif()
