# `--carrierstorage-test`: AddUnitToStorage. A carrier takes as many units as its StorageSlots
# say, however many bones it has.
#   0  what the blueprints and skeletons say: ues0401 150 places and 8 bones, urs0303 50 and one, uea0107 no places
#   1  ues0401 takes 10
#   2  urs0303 takes 3
#   3  and 50, and the next one raises retail's error (exe 0x006d4450)
#   4  uea0107 takes none that way
#   5  those inside know that they are stored
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("carrier-storage gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --carrierstorage-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

set(repro
    "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
    "    --map /maps/SCMP_009/SCMP_009_scenario.lua --carrierstorage-test --ticks 10")

string(REGEX MATCHALL "\\[(PASS|FAIL)\\] Test [0-9][^\n]*" verdicts "${all}")
string(REGEX MATCHALL "\\[carrierstorage\\][^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "carrier-storage gate (${PROFILE}):\n  ${evidence_msg}")
endif()

if(verdicts)
    string(REPLACE ";" "\n  " verdicts_msg "${verdicts}")
    message(STATUS "carrier-storage gate (${PROFILE}) verdicts:\n  ${verdicts_msg}")
endif()

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "carrier-storage gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n${repro}")
endif()

# The full number, because a part that does not run would not be noticed otherwise.
if(NOT all MATCHES "Carrier-storage test: 6/6 passed")
    message(FATAL_ERROR
        "carrier-storage gate (${PROFILE}) did not report 6/6 (engine exit "
        "${rc}); a phase that stopped being run is as bad as one that "
        "failed.\nReproduce:\n${repro}")
endif()

# And the skeletons were really loaded.
if(NOT all MATCHES "\\[carrierstorage\\] ues0401: corpus StorageSlots=150")
    message(FATAL_ERROR
        "carrier-storage gate (${PROFILE}) never printed its denominator "
        "line (engine exit ${rc}) — the fixture's bone/slot census was not "
        "measured at all.\nReproduce:\n${repro}")
endif()
