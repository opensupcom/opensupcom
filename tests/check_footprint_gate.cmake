# `--path-test` with OSC_FOOTPRINT_CENSUS: every unit has the footprint that retail would choose
# from the game's own /lua/footprints.lua. See osc::test::test_footprints in
# src/diagnostics/path_suite.cpp.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("footprint gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "OSC_FOOTPRINT_CENSUS=1"
            "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --path-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[(PASS|FAIL)\\] footprint[^\n]*" evidence "${all}")
foreach(line IN LISTS evidence)
    message(STATUS "footprint gate (${PROFILE}): ${line}")
endforeach()

string(REGEX MATCH "Footprint test: ([0-9]+)/([0-9]+) passed" tally "${all}")
if(NOT tally)
    message(FATAL_ERROR
        "footprint gate (${PROFILE}): no tally (exit ${rc}), so nothing was "
        "asserted.")
endif()
set(got   "${CMAKE_MATCH_1}")
set(total "${CMAKE_MATCH_2}")
if(NOT rc EQUAL 0 OR NOT got EQUAL 4 OR NOT total EQUAL 4)
    message(FATAL_ERROR
        "footprint gate (${PROFILE}): ${got}/${total} passed, 4/4 required "
        "(exit ${rc}).\nReproduce:\n"
        "  OSC_FOOTPRINT_CENSUS=1 ${ENGINE} --init ${INIT} \\\n"
        "    --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --path-test")
endif()

# No unit was registered before that file was read.
if(all MATCHES "registered with no footprint specs loaded")
    message(FATAL_ERROR
        "footprint gate (${PROFILE}): a blueprint load ran without "
        "/lua/footprints.lua (see the engine's warning).")
endif()
