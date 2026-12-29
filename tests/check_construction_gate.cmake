# `--construction-test`: a building that is not finished makes nothing and does not shoot. The
# scripts switch both on when it is created, so the engine has to wait.
#   A  when a ueb1101 is finished the income rises by exactly its ProductionPerSecondEnergy
#   B  a half-built ueb2101 does no damage, and the same one finished does. It can be told to hold its fire all the time
# It is marked as unfinished before its first tick, or a shot would get away.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("construction gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --construction-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[construction\\][^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "construction gate (${PROFILE}):\n  ${evidence_msg}")
endif()

set(repro
    "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
    "    --map /maps/SCMP_009/SCMP_009_scenario.lua --construction-test --ticks 10")

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "construction gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n${repro}")
endif()

# Both parts by name, in case one has not run.
foreach(needle
        "[PASS] construction: a half-built generator produced nothing"
        "[PASS] construction: a half-built point defense held fire"
        "[PASS] construction gates")
    string(FIND "${all}" "${needle}" pos)
    if(pos EQUAL -1)
        message(FATAL_ERROR
            "construction gate (${PROFILE}) never printed '${needle}' (engine "
            "exit ${rc}); that half was not asserted.\n"
            "Reproduce:\n${repro}")
    endif()
endforeach()
