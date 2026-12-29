# `--buildsite-test`: the AI builds only where it may, and only when it is there. Retail looks
# for the nearest place that will do, and so does find_valid_build_site.
#   1   a building for land that is ordered far out on water: refused
#   1b  a little way off the shore: built, on land. Otherwise refusing everything would do
#   2   60 ogrids away: begun only within the engineer's MaxBuildDistance
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("buildsite gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --buildsite-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[buildsite\\][^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "buildsite gate (${PROFILE}):\n  ${evidence_msg}")
endif()

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "buildsite gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --buildsite-test --ticks 10")
endif()

# Both have to have run, which the exit code does not say.
if(NOT all MATCHES "\\[PASS\\] Test 1b:")
    message(FATAL_ERROR
        "buildsite gate (${PROFILE}) never asserted the SNAP branch (Test 1b) — "
        "the nearest-valid-position search was not exercised at all "
        "(engine exit ${rc}).")
endif()
if(NOT all MATCHES "Buildsite test: 6/6 passed")
    message(FATAL_ERROR
        "buildsite gate (${PROFILE}) did not report 6/6 (engine exit ${rc}); "
        "a test that stopped being run is as bad as one that failed.")
endif()
