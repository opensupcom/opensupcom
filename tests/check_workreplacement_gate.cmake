# `--work-replacement-test`: another order ends a build in the proper way, and the scripts hear
# of it (OnStopBuild, OnFailedToBuild). Each with an engineer and a place of its own, and each
# only counts when the build had begun.
#   control        nobody disturbs it: finished, with one OnStopBuild
#   capture        replaced by a player's order to capture
#   reclaim        or to reclaim
#   platoon-move   by platoon:Stop and platoon:MoveToLocation
# A script's own order goes behind the build and does not end it. All 4 have to have run.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("work-replacement gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --work-replacement-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[work-replacement\\]\\[[^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "work-replacement gate (${PROFILE}):\n  ${evidence_msg}")
endif()

set(repro
    "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
    "    --map /maps/SCMP_009/SCMP_009_scenario.lua --work-replacement-test --ticks 10")

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "work-replacement gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n${repro}")
endif()

if(NOT all MATCHES "Work-replacement test: 4/4 passed")
    message(FATAL_ERROR
        "work-replacement gate (${PROFILE}) did not report 4/4 (engine exit "
        "${rc}); one of the four arms did not run at all.\n"
        "Reproduce:\n${repro}")
endif()
