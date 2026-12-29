# `--buildperm-test`: who takes an order to build. Retail asks what the unit is, FACTORY,
# ENGINEER, POD or NEEDMOBILEBUILD (exe 0x006f6d6f), and not whether it has a BuildableCategory.
#   1   in the game's files: no unit declares RULEUCC_Build, and some have a BuildRate and no BuildableCategory
#   2   a scout takes no such order, from a script or from a player
#   2a  a Monkeylord does, and begins
#   2b  and it is finished only if the unit has a BuildRate. FAF gives units without one 0
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("buildperm gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --buildperm-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[buildperm\\][^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "buildperm gate (${PROFILE}):\n  ${evidence_msg}")
endif()

set(repro
    "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
    "    --map /maps/SCMP_009/SCMP_009_scenario.lua --buildperm-test --ticks 10")

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "buildperm gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n${repro}")
endif()

if(NOT all MATCHES "Buildperm test: 5/5 passed")
    message(FATAL_ERROR
        "buildperm gate (${PROFILE}) did not report 5/5 (engine exit ${rc}); "
        "one of the phases did not run at all — a skipped phase is as bad "
        "as a failed one.\n"
        "Reproduce:\n${repro}")
endif()
