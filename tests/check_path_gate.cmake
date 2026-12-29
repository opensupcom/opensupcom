# `--path-test`: a commander walks. See osc::test::test_path in src/diagnostics/path_suite.cpp.
#   A1  it has moved at least half of the 60 ogrids
#   A2  its height was the ground's
#   A3  it has arrived
#   B1  three generators in a row were built
#   B2  nobody may stand there
#   B3  it walks round them to the other side
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("path gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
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

string(REGEX MATCHALL "\\[path\\][^\n]*" evidence "${all}")
foreach(line IN LISTS evidence)
    message(STATUS "path gate (${PROFILE}): ${line}")
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "path gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --path-test")
endif()

# Both numbers, so that a part that does not run is noticed as well.
string(REGEX MATCH "Path test: ([0-9]+)/([0-9]+) passed" tally "${all}")
if(NOT tally)
    message(FATAL_ERROR
        "path gate (${PROFILE}) exited 0 but printed no "
        "`Path test: N/M passed` tally — the run never reached the probe, "
        "so nothing was asserted.")
endif()
set(got   "${CMAKE_MATCH_1}")
set(total "${CMAKE_MATCH_2}")
message(STATUS "path gate (${PROFILE}): ${got}/${total} assertions passed")
if(NOT total EQUAL 6)
    message(FATAL_ERROR
        "path gate (${PROFILE}) ran ${total} assertions, expected 6 "
        "(A1 moved, A2 terrain-Y, A3 arrival, B1 wall stands, B2 wall "
        "blocks the grid, B3 routed around). A part that stops running is "
        "a silent skip.")
endif()
if(NOT got EQUAL total)
    message(FATAL_ERROR
        "path gate (${PROFILE}): only ${got} of ${total} assertions passed.")
endif()
