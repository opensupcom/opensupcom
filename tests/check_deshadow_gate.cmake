# `--deshadow-test`: one press of a key is one action. For each binding of the game that our own
# code once asked for as well, it counts how often the script's function is called. That no such
# code comes back is checked by tools/audit_keymap_shadows.py.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("deshadow gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --deshadow-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

foreach(key "CENSUS:" "RESOLVE:" "SPEED:" "RESULT:")
    string(REGEX MATCHALL "\\[deshadow\\] ${key}[^\n]*" lines "${all}")
    foreach(line ${lines})
        message(STATUS "deshadow gate (${PROFILE}): ${line}")
    endforeach()
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[deshadow\\] \\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "deshadow gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --deshadow-test")
endif()

# Without this line the test has not run.
string(REGEX MATCH "\\[deshadow\\] RESULT:[^\n]*" evidence "${all}")
if(NOT evidence)
    message(FATAL_ERROR
        "deshadow gate (${PROFILE}) exited 0 but printed no RESULT summary — "
        "the run never reached the probe, so nothing was asserted.")
endif()
