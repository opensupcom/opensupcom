# `--collider-test`: a bone that touches the ground is reported once, when it goes in, and not
# at every tick (Moho 0x10221380). The scripts do 1000 of damage around it each time, so once
# too often would be bad.
# The aircraft is marked as killed, because only then does it stay where the test puts it: a
# flying one goes back to its height. Newer versions of FAF do no damage there, so test 6 takes
# either none, or one call for each time with a radius of 5 and 1000.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("collider gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --collider-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[collider\\][^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "collider gate (${PROFILE}):\n  ${evidence_msg}")
endif()

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "collider gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --collider-test --ticks 10")
endif()

# The full number, because a part that does not run would not be noticed otherwise.
if(NOT all MATCHES "Collider test: 9/9 passed")
    message(FATAL_ERROR
        "collider gate (${PROFILE}) did not report 9/9 (engine exit ${rc}); "
        "the detector's latch was not asserted at all.")
endif()
