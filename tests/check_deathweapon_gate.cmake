# `--deathweapon-test`: nine power generators (ueb1301) side by side blow each other up. The one
# in the middle is killed by Damage(), so that the game's own scripts run; every neighbour loses
# health. Then one more is killed, and all are gone. Not all at the first time, which would mean
# that the damage was done more than once. By health, because a unit is still there for a while
# after its death. The numbers are read from the blueprints.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("death-weapon gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --deathweapon-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[deathweapon\\][^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "death-weapon gate (${PROFILE}):\n  ${evidence_msg}")
endif()

set(repro
    "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
    "    --map /maps/SCMP_009/SCMP_009_scenario.lua --deathweapon-test --ticks 10")

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "death-weapon gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n${repro}")
endif()

# First: nine were there.
if(NOT all MATCHES "\\[deathweapon\\] grid up: 9 alive")
    message(FATAL_ERROR
        "death-weapon gate (${PROFILE}) never stood up its 9-generator grid "
        "(engine exit ${rc}); the cascade below it would assert nothing.\n"
        "Reproduce:\n${repro}")
endif()

# 9, then fewer, then 0.
if(NOT all MATCHES "\\[PASS\\] deathweapon: 9 -> [0-8] -> 0\\.")
    message(FATAL_ERROR
        "death-weapon gate (${PROFILE}) did not report the 9 -> N -> 0 cascade "
        "(engine exit ${rc}); the chain reaction was not asserted.\n"
        "Reproduce:\n${repro}")
endif()
