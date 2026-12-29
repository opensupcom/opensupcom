# `--aa-test`: how often weapons against aircraft hit. All that the game has on land stand in
# the middle, and aircraft of every speed fly across. A shot counts when it is made for a target
# in the air, and hits when it touches it or when its script does damage there. By weapon, speed
# and range, so that the log shows where it goes wrong.
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("aa gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --aa-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[aa\\] (AIM-RELATION|CONTROL-RELATIONS|TRAVERSE:)[^\n]*" relations "${all}")
message(STATUS "aa gate (${PROFILE}) relations: ${relations}")

# Logged in any case.
string(REGEX MATCH "\\[aa\\] RESULT:[^\n]*" evidence "${all}")
if(evidence)
    message(STATUS "aa gate (${PROFILE}): ${evidence}")
endif()
string(REGEX MATCHALL "\\[aa-stats\\] (TOTAL|WEAPON)[^\n]*" stats "${all}")
if(stats)
    string(REPLACE ";" "\n  " stats "${stats}")
    message(STATUS "aa gate (${PROFILE}) breakdown:\n  ${stats}")
endif()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "aa gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --aa-test")
endif()

# Without this line the test has not run, whatever the exit code says.
if(NOT evidence OR NOT all MATCHES "\\[aa\\] CONTROL-RELATIONS: stationary aircraft contacts 8/8; target-height bursts 6/6; failures=0")
    message(FATAL_ERROR
        "aa gate (${PROFILE}) exited 0 without both the corpus RESULT and "
        "the complete passing control census — not all checks ran.")
endif()
