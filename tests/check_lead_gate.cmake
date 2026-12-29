# `--lead-test`: how far ahead of a moving target weapons aim. Vanilla aims where the target
# will be one tick later (exe 0x00638280). FAF does that only if the target has not moved yet in
# this tick (FA-Binary-Patches, Aim.hook), so for one that has it aims where it is. Measured in
# ticks: the target is sent one way and then the other, and the difference is divided by its
# speed.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("lead gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --lead-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

foreach(key "CENSUS:" "RESULT:" "L1 site" "L1 pair" "L1:")
    string(REGEX MATCH "\\[lead\\] ${key}[^\n]*" line "${all}")
    if(line)
        message(STATUS "lead gate (${PROFILE}): ${line}")
    endif()
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "lead gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --lead-test")
endif()

# Without this line the test has not run.
string(REGEX MATCH "\\[lead\\] RESULT:[^\n]*" evidence "${all}")
if(NOT evidence)
    message(FATAL_ERROR
        "lead gate (${PROFILE}) exited 0 but printed no RESULT summary — the "
        "run never reached the probe, so nothing was asserted.")
endif()
