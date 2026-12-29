# `--aircrash-test`: an aircraft that is shot comes down, once, and is gone afterwards, also
# when it is hit twelve times more on its way.
# "Comes down" and not "OnImpact was called", because the games differ: vanilla's script lets
# half of them explode in the air (DestroyNoFallRandomChance; here it is set so that they fall),
# and FAF's waits for OnImpact. One of them falls into the deepest water of the map, which is
# searched for.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("aircrash gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --aircrash-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[aircrash\\][^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "aircrash gate (${PROFILE}):\n  ${evidence_msg}")
endif()

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "aircrash gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --aircrash-test --ticks 10")
endif()

# The full number, because a part that does not run would not be noticed otherwise.
if(NOT all MATCHES "Aircrash test: 7/7 passed")
    message(FATAL_ERROR
        "aircrash gate (${PROFILE}) did not report 7/7 (engine exit ${rc}); "
        "the crash phase was not asserted at all.")
endif()
