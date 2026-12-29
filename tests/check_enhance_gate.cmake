# `--enhance-test`: a script orders an upgrade (IssueScript, EnhanceTask), it is finished, and
# so is a second one behind it.
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("enhance gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --enhance-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[enhance\\][^\n]*" evidence "${all}")
foreach(line IN LISTS evidence)
    message(STATUS "enhance gate (${PROFILE}): ${line}")
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "enhance gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --enhance-test")
endif()

# Both numbers, so that a part that does not run is noticed as well.
string(REGEX MATCH "Enhance test: ([0-9]+)/([0-9]+) passed" tally "${all}")
if(NOT tally)
    message(FATAL_ERROR
        "enhance gate (${PROFILE}) exited 0 but printed no "
        "`Enhance test: N/M passed` tally — the run never reached the probe, "
        "so nothing was asserted.")
endif()
set(got   "${CMAKE_MATCH_1}")
set(total "${CMAKE_MATCH_2}")
message(STATUS "enhance gate (${PROFILE}): ${got}/${total} assertions passed")
if(NOT total EQUAL 9)
    message(FATAL_ERROR
        "enhance gate (${PROFILE}) ran ${total} assertions, expected 9 "
        "(A denominator, B order completes, C vanilla's loop-exit condition, "
        "D FAF's loop-exit condition, E the queued second order, F "
        "SimUnitEnhancements, G an unknown TaskName is not bent onto "
        "EnhanceTask; H/I authored upgrade effects survive GC then retire). "
        "A part that stops running is a silent skip.")
endif()
if(NOT got EQUAL total)
    message(FATAL_ERROR
        "enhance gate (${PROFILE}): only ${got} of ${total} assertions passed.")
endif()
