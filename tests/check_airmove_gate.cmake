# `--airmove-test`: no aircraft stands still in the air. A scout, an interceptor, a gunship and
# one without a MinAirspeed in its blueprint fly somewhere and are left alone. Only what is in
# the layer Air counts, and going straight down is moving, too. MinAirspeed is the least speed
# of an aircraft (Moho 0x1010f680), and without one it is MaxAirspeed.
# Arguments: ENGINE, PROFILE (faf | vanilla). Both, because their speeds and scripts differ.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("airmove gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --airmove-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[airmove\\][^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "airmove gate (${PROFILE}):\n  ${evidence_msg}")
endif()

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "airmove gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --airmove-test --ticks 10")
endif()

# The full number. Tests 4 to 6 are about the events of movement: each reaches TopSpeed, its
# effects are made, and there is no event 'Moving'.
if(NOT all MATCHES "Airmove test: 6/6 passed")
    message(FATAL_ERROR
        "airmove gate (${PROFILE}) did not report 6/6 (engine exit ${rc}); "
        "the aircraft census was not asserted at all.")
endif()
