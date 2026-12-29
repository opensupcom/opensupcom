# GetSystemTimeSeconds() and CurrentTime() are fine enough. Numbers in this Lua are floats, so a
# clock that counts from when the computer was switched on is too coarse after some days for the
# 0.1 s that gamemain.lua compares it with. Ours counts from the start of the program, as
# retail's does (exe 0x0096f7b0).
#   CLOCK    how many different values it gives, and the smallest step
#   WINDOW   50 ms of sleep, measured by the scripts' own expression and by the system's clock
#   PROFILE  the simulation's clock, GetSystemTimeSecondsOnlyForProfileUse, counts real time and not the game's. And there is no GetSystemTimeSecondsOnlyUseForProfileUseRealClock, a name that no version of the game has
# A step may be 0.01 s at most.
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("beat clock gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --beatclock-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[beatclock\\][^\n]*" evidence "${all}")
foreach(line IN LISTS evidence)
    message(STATUS "beat clock gate (${PROFILE}): ${line}")
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "beat clock gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --beatclock-test")
endif()

# Without a line the test has not run.
if(NOT evidence)
    message(FATAL_ERROR
        "beat clock gate (${PROFILE}) exited 0 but printed no [beatclock] "
        "evidence line — the run never reached the probe, so nothing was "
        "asserted.")
endif()

foreach(part "CLOCK" "WINDOW" "PROFILE")
    string(REGEX MATCH "\\[beatclock\\] ${part}:" saw "${all}")
    if(NOT saw)
        message(FATAL_ERROR
            "beat clock gate (${PROFILE}) exited 0 without running part "
            "${part} — that layer was never measured.")
    endif()
endforeach()

# PROFILE has two lines, and both have to be there.
foreach(probe "advanced" "sim-VM type of")
    string(REGEX MATCH "\\[beatclock\\] PROFILE:[^\n]*${probe}" saw "${all}")
    if(NOT saw)
        message(FATAL_ERROR
            "beat clock gate (${PROFILE}) exited 0 without a PROFILE line "
            "containing '${probe}' — that half was never measured.")
    endif()
endforeach()
