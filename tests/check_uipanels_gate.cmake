# `--uipanels-test`: what two panels show. A match as from the lobby on SCMP_039, with the
# game's own interface.
#   Q1      the rows of the factory's list add up to the orders that it has
#   Q2      and so do those that construction.lua shows
#   Q3      DecreaseBuildCountInQueue takes away what it says
#   E1      GetEconomyTotals answers all 12 fields with numbers
#   E2      a mass storage adds what its blueprint says
#   E3, E4  the bars of the economy show these numbers
#   E5, E6  what is reclaimed: in the army's account, in its income, and on the bar
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("uipanels gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --uipanels-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

foreach(key "RESULT:" "fixture:")
    string(REGEX MATCHALL "\\[uipanels\\] ${key}[^\n]*" lines "${all}")
    foreach(line ${lines})
        message(STATUS "uipanels gate (${PROFILE}): ${line}")
    endforeach()
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\] uipanels[^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "uipanels gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} --uipanels-test")
endif()

# The result, and that there was a factory with orders.
string(REGEX MATCH "\\[uipanels\\] RESULT:[^\n]*" evidence "${all}")
if(NOT evidence)
    message(FATAL_ERROR
        "uipanels gate (${PROFILE}) exited 0 but printed no RESULT summary — "
        "the run never reached the probe, so nothing was asserted.")
endif()
string(REGEX MATCH "holds ([0-9]+) queued build" queued "${all}")
if(NOT queued OR CMAKE_MATCH_1 STREQUAL "0")
    message(FATAL_ERROR
        "uipanels gate (${PROFILE}): the fixture queued no production, so the "
        "queue assertions were vacuous.")
endif()
