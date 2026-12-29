# `--meshpath-test`: the file of every mesh is found. Blueprints.lua makes the meshes of wrecks
# and of units being built by copying another one under a new name, so the path has to come from
# the blueprint's Source and not from its name.
# Arguments: ENGINE, PROFILE (faf | vanilla). FAF has meshes for cloaked units, which vanilla
# has not. The paths come from the environment, see osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("meshpath gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --meshpath-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

# The numbers are logged in any case.
string(REGEX MATCHALL "\\[MESHPATH\\][^\n]*deepcopy-derived[^\n]*" evidence "${all}")
if(evidence)
    message(STATUS "meshpath gate (${PROFILE}): ${evidence}")
endif()

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "meshpath gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --meshpath-test --ticks 10")
endif()

if(NOT evidence)
    message(FATAL_ERROR
        "meshpath gate (${PROFILE}) printed no [MESHPATH] evidence line — "
        "the run never reached the probe, so nothing was asserted "
        "(engine exit ${rc}).")
endif()
