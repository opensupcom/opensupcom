# `--hudui-test`: a match without a window can have its interface as well. It is built by the
# engine's own create_game_interface; then the button for the pause stops the game, and F2 calls
# ToggleScoreControl exactly once.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("hudui gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --hudui-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

foreach(key "RESULT:")
    string(REGEX MATCHALL "\\[hudui\\] ${key}[^\n]*" lines "${all}")
    foreach(line ${lines})
        message(STATUS "hudui gate (${PROFILE}): ${line}")
    endforeach()
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[hudui\\] \\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "hudui gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --hudui-test")
endif()

# Without this line the test has not run.
string(REGEX MATCH "\\[hudui\\] RESULT:[^\n]*" evidence "${all}")
if(NOT evidence)
    message(FATAL_ERROR
        "hudui gate (${PROFILE}) exited 0 but printed no RESULT summary — "
        "the run never reached the probe, so nothing was asserted.")
endif()
