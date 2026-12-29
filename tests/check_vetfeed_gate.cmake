# `--vetfeed-test`: kills and experience. The engine adds one to the killer's stat KILLS after
# OnKilled (exe 0x00698af3, FAF 0x00692063), by which vanilla's scripts make veterans. FAF's
# scripts give experience by mass.
# Counted, because too much would not be seen otherwise: 1 kill for the killer and 0 for the
# unit beside it, and one call of OnKilledUnit.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("vetfeed gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --vetfeed-test
            --ticks 40
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[vetfeed\\][^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "vetfeed gate (${PROFILE}):\n  ${evidence_msg}")
endif()

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "vetfeed gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --vetfeed-test --ticks 40")
endif()

# Which game it is, by its own script.
if(NOT all MATCHES "\\[vetfeed\\] loaded /lua/sim/Unit.lua")
    message(FATAL_ERROR
        "vetfeed gate (${PROFILE}) never established which corpus it mounted "
        "(engine exit ${rc}) — the profile rule was not read at all.")
endif()
if(NOT all MATCHES "Vetfeed test: 4/4 passed")
    message(FATAL_ERROR
        "vetfeed gate (${PROFILE}) did not report 4/4 (engine exit ${rc}); "
        "a phase that stopped being run is as bad as one that failed.")
endif()
