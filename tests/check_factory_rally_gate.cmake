# `--factory-requeue-test`, its other half: what a factory has built ends up at its rally point.
# Two tanks and two aircraft, by the game's own scripts. The unit first leaves the factory, for
# which FAF's script clears its orders, so the rally point has to come after that. The five
# checks are described at factory_rally_arm in src/diagnostics/construction_gates.cpp.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("factory rally gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "OSC_FACTORY_RALLY=1"
            "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --factory-requeue-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "(\\[(PASS|FAIL)\\] factory-rally|\\[factory-rally\\])[^\n]*" evidence "${all}")
foreach(line IN LISTS evidence)
    message(STATUS "factory rally gate (${PROFILE}): ${line}")
endforeach()

string(REGEX MATCH "Factory rally test: ([0-9]+)/([0-9]+) passed" tally "${all}")
if(NOT tally)
    message(FATAL_ERROR
        "factory rally gate (${PROFILE}): no tally (exit ${rc}), so nothing was "
        "asserted.")
endif()
set(got   "${CMAKE_MATCH_1}")
set(total "${CMAKE_MATCH_2}")
if(NOT rc EQUAL 0 OR NOT got EQUAL 10 OR NOT total EQUAL 10)
    message(FATAL_ERROR
        "factory rally gate (${PROFILE}): ${got}/${total} passed, 10/10 required "
        "(exit ${rc}).\nReproduce:\n"
        "  OSC_FACTORY_RALLY=1 ${ENGINE} --init ${INIT} \\\n"
        "    --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --factory-requeue-test")
endif()
