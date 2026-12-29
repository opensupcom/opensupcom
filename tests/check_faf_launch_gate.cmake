# `--faf-launch-test`: FAF's lobby is opened from the menu, its launch button is clicked, and
# the match begins with its armies. FAF only: with vanilla the test itself does not work,
# because it reads a global that is not there.
# Argument: ENGINE.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/osc_verdict_count.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "faf")
osc_require_game_install("faf launch gate" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --faf-launch-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

set(repro "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} --faf-launch-test")

string(REGEX MATCHALL "\\[PASS\\][^\n]*" passes "${all}")
string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
# See osc_verdict_count.cmake.
osc_count_literal(n_pass "${all}" "[PASS]")
osc_count_literal(n_fail "${all}" "[FAIL]")
string(REPLACE ";" "\n  " evidence "${passes}")
message(STATUS "faf launch gate: ${n_pass} pass, ${n_fail} fail, engine exit "
               "${rc}\n  ${evidence}")

# First: it has begun.
if(NOT all MATCHES "=== FAF Lobby Launch Test ===")
    message(FATAL_ERROR
        "faf launch gate: the harness banner is absent (engine exit ${rc}) — "
        "--faf-launch-test was never dispatched, so nothing was measured.\n"
        "Reproduce:\n${repro}")
endif()

# Neither good nor bad: the test itself has broken down, and not the lobby.
if(n_pass EQUAL 0 AND n_fail EQUAL 0)
    message(FATAL_ERROR
        "faf launch gate: the harness reached its banner and then printed "
        "NEITHER a [PASS] nor a [FAIL] (engine exit ${rc}): "
        "the run died inside a probe rather than reporting a verdict, so this "
        "says nothing about the lobby.\n"
        "Reproduce:\n${repro}")
endif()

if(NOT rc EQUAL 0)
    string(REPLACE ";" "\n  " fail_msg "${fails}")
    message(FATAL_ERROR
        "faf launch gate FAILED (engine exit ${rc}).\n  ${fail_msg}\n"
        "Reproduce:\n${repro}")
endif()

# Each of the three parts by name.
foreach(phase
        "\\[PASS\\] hosted lobby reached"
        "\\[PASS\\] Launch Game click"
        "\\[PASS\\] FAF lobby launch reached game state")
    if(NOT all MATCHES "${phase}")
        message(FATAL_ERROR
            "faf launch gate: phase matching '${phase}' did not report. The "
            "chain is host -> click -> game state; a missing phase means the "
            "green above covers less than it did when this was sealed.\n"
            "Reproduce:\n${repro}")
    endif()
endforeach()

if(NOT n_pass EQUAL 3)
    message(FATAL_ERROR
        "faf launch gate: ${n_pass} [PASS] lines, sealed at 3. Raise this "
        "number here if a phase was added; investigate if one vanished.\n"
        "Reproduce:\n${repro}")
endif()

# A match without armies is none.
if(NOT all MATCHES "reached game state \\(([0-9]+) armies\\)")
    message(FATAL_ERROR
        "faf launch gate: the game-state line carries no army count.\n"
        "Reproduce:\n${repro}")
endif()
if(CMAKE_MATCH_1 LESS 2)
    message(FATAL_ERROR
        "faf launch gate: launch reached a game state with ${CMAKE_MATCH_1} "
        "army/armies. A skirmish launch must produce at least two.\n"
        "Reproduce:\n${repro}")
endif()
