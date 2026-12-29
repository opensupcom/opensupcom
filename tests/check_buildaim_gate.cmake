# `--buildaim-test`: the commander turns its upper body to what it builds. The scripts only make
# the arm (SetupBuildBones); the engine points it at the task at every tick (exe 0x0063d060).
# The place is behind the commander, so that it has to turn, and the unit itself must not turn,
# so that it is the arm and not the way.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("buildaim gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --buildaim-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

foreach(key "CENSUS:" "SETTLED:" "RESULT:")
    string(REGEX MATCH "\\[buildaim\\] ${key}[^\n]*" line "${all}")
    if(line)
        message(STATUS "buildaim gate (${PROFILE}): ${line}")
    endif()
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "buildaim gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --buildaim-test")
endif()

# Without this line the test has not run.
string(REGEX MATCH "\\[buildaim\\] RESULT:[^\n]*" evidence "${all}")
if(NOT evidence)
    message(FATAL_ERROR
        "buildaim gate (${PROFILE}) exited 0 but printed no RESULT summary — "
        "the run never reached the probe, so nothing was asserted.")
endif()
