# `--aim-test`: turrets turn to their target and hit it, in both games. The numbers of weapons
# come from the game's files and are logged.
#   A to F  a turret turns, does not fire before it points at the target, and hits up and down a slope
#   G       no shot when the ground is in between (retail: Moho 0x101c38d0). At the places that the test of slopes leaves out
#   H0, H   a target that drives in a straight line is hit, and one that turns every 1.5 s is not
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("aim gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --aim-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

# Logged in any case.
foreach(key "CENSUS:" "RESULT:" "A: " "B: " "C: " "D: " "E: " "G: " "H0:" "H: ")
    string(REGEX MATCH "\\[aim\\] ${key}[^\n]*" line "${all}")
    if(line)
        message(STATUS "aim gate (${PROFILE}): ${line}")
    endif()
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "aim gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --aim-test")
endif()

# Without this line the test has not run, whatever the exit code says.
string(REGEX MATCH "\\[aim\\] RESULT:[^\n]*" evidence "${all}")
if(NOT evidence)
    message(FATAL_ERROR
        "aim gate (${PROFILE}) exited 0 but printed no RESULT summary — the run "
        "never reached the probe, so nothing was asserted.")
endif()
