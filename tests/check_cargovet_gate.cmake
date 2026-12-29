# `--cargovet-test`: what GetCargo returns has the class of its script. FAF's transport asks
# each of its units for GetVeterancyValue, a function of FAF's own scripts. Vanilla has none,
# and there no unit may have it.
# All units of the game are made and asked. In FAF a few build drones have a simpler class on
# purpose, and one of them, URA0004, is not marked as such; it is named here, and any other
# fails.
# The engine never calls the cargo's OnAttachedToTransport: the name is in none of the programs.
# FAF's scripts pass it on, and vanilla's do the same work themselves. In both the weapons of
# the cargo know afterwards that they are in a transport (Test 4b).
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("cargo-vet gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --cargovet-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[cargovet\\][^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "cargo-vet gate (${PROFILE}):\n  ${evidence_msg}")
endif()

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "cargo-vet gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --cargovet-test --ticks 10")
endif()

# The part that asks all units has run.
if(NOT all MATCHES "\\[cargovet\\] corpus sweep")
    message(FATAL_ERROR
        "cargo-vet gate (${PROFILE}) never ran its corpus sweep (engine exit "
        "${rc}) — the population half was not measured at all.")
endif()
# The full number.
if(NOT all MATCHES "Cargo-vet test: 8/8 passed")
    message(FATAL_ERROR
        "cargo-vet gate (${PROFILE}) did not report 8/8 (engine exit ${rc}); "
        "a phase that stopped being run is as bad as one that failed.")
endif()
