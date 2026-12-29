# `--beam-damage-test`: a beam does damage and can be seen. A beam weapon is one with
# BeamCollisionDelay and BeamLifetime, the strongest of the game but for commanders, whose beams
# do not fire by themselves. The target is the building with the most health and no weapons.
# There has to be damage, a beam that has been cast, and a CollisionBeam whose two ends are far
# enough apart to be drawn, counted at every tick.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("beam-damage gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --beam-damage-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[beam\\][^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "beam-damage gate (${PROFILE}):\n  ${evidence_msg}")
endif()

set(repro
    "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
    "    --map /maps/SCMP_009/SCMP_009_scenario.lua --beam-damage-test --ticks 10")

# First: there are any. Without one the program would end well.
if(NOT all MATCHES "\\[beam\\] ([0-9]+) beam weapons in this corpus")
    message(FATAL_ERROR
        "beam-damage gate (${PROFILE}): the gate never reported its beam-weapon "
        "census (engine exit ${rc}) — it did not reach the probe.\n"
        "Reproduce:\n${repro}")
endif()
if(CMAKE_MATCH_1 LESS 1)
    message(FATAL_ERROR
        "beam-damage gate (${PROFILE}): 0 beam weapons in this corpus, so the "
        "gate exits 0 over an EMPTY POPULATION. That is a skip wearing a pass; "
        "the corpus or the discovery predicate is wrong.\n"
        "Reproduce:\n${repro}")
endif()

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "beam-damage gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n${repro}")
endif()

# The good result has to be there, and not only no bad one.
if(NOT all MATCHES "\\[PASS\\] beam ")
    message(FATAL_ERROR
        "beam-damage gate (${PROFILE}) printed no [PASS] beam verdict (engine "
        "exit ${rc}); the beam was not asserted at all.\n"
        "Reproduce:\n${repro}")
endif()
