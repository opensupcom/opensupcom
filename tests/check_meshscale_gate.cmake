# `--meshscale-test`: a unit or prop keeps its own scale when a script gives it another mesh.
# The scale belongs to the entity's blueprint; only the wreck of a unit gets its scale from a
# script (SetScale), because its own blueprint has none.
# Arguments: ENGINE, PROFILE (faf | vanilla). FAF has meshes for cloaked units, which vanilla
# has not. The paths come from the environment, see osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("meshscale gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --meshscale-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

# The numbers are logged in any case.
string(REGEX MATCHALL "\\[MESHSCALE\\][^\n]*override pairs[^\n]*" evidence "${all}")
if(evidence)
    message(STATUS "meshscale gate (${PROFILE}): ${evidence}")
endif()

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "meshscale gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --meshscale-test --ticks 10")
endif()

if(NOT evidence)
    message(FATAL_ERROR
        "meshscale gate (${PROFILE}) printed no [MESHSCALE] evidence line — "
        "the run never reached the probe, so nothing was asserted "
        "(engine exit ${rc}).")
endif()
