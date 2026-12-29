# `--gameover-beat-test`: the beat goes on in a pause. At the end of a match the game is paused
# and nobody's army is watched any more; the scripts have to hear of that, or avatars.lua fails
# at every beat.
#   clock  how fine the scripts' clock is, by which one part of the test waits
#   D0     the scripts' list of functions for the beat is run at all
#   D1     AvatarUpdate is in it, and one of our own behind it
#   A      without the beat it does fail, and nothing behind it is called
#   B      with it nothing fails, and ours is called every time
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("game-over beat gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --gameover-beat-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[gameoverbeat\\][^\n]*" evidence "${all}")
foreach(line IN LISTS evidence)
    message(STATUS "game-over beat gate (${PROFILE}): ${line}")
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "game-over beat gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --gameover-beat-test")
endif()

# Without a line the test has not run.
if(NOT evidence)
    message(FATAL_ERROR
        "game-over beat gate (${PROFILE}) exited 0 but printed no "
        "[gameoverbeat] evidence line — the run never reached the probe, so "
        "nothing was asserted.")
endif()

# Every part, in both games.
foreach(part "clock" "D0" "D1" "A" "B")
    string(REGEX MATCH "\\[gameoverbeat\\] ${part}:" saw "${all}")
    if(NOT saw)
        message(FATAL_ERROR
            "game-over beat gate (${PROFILE}) exited 0 without running part "
            "${part} — that layer was never measured.")
    endif()
endforeach()
