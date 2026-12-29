# `--airbuild-test`: an aircraft that is being built stays on the factory. The scripts attach it
# to the factory's bone (AttachBoneTo) and let go of it when it is finished; the engine has to
# keep it there.
# Test 8 takes it off the bone halfway, to see that one that is not finished does not fly by
# itself either. Test 6 is the other way round: a finished one does leave. Test 9 lets two more
# follow without a rally point.
# Arguments: ENGINE, PROFILE (faf | vanilla). Both, because their scripts and their times
# differ.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("airbuild gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --airbuild-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[airbuild\\][^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "airbuild gate (${PROFILE}):\n  ${evidence_msg}")
endif()

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "airbuild gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --airbuild-test --ticks 10")
endif()

# The full number, because a part that does not run would not be noticed otherwise.
if(NOT all MATCHES "Airbuild test: 9/9 passed")
    message(FATAL_ERROR
        "airbuild gate (${PROFILE}) did not report 9/9 (engine exit ${rc}); "
        "the under-construction aircraft was not asserted at all.")
endif()
