# Runs a file of tests/sim_scripts in an ordinary match, and all that it records has to pass.
# See osc::test::test_sim_script in src/diagnostics/sim_script_suite.cpp; each script says what
# it checks.
# Arguments:
#   ENGINE   the program
#   PROFILE  faf | vanilla
#   SCRIPT   the file
#   VICTORY  how the match is won, for the script's global `victory`; may be left out
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("${SCRIPT} (${PROFILE})" "${FA_PATH}" "${INIT}")

set(script "${CMAKE_CURRENT_LIST_DIR}/sim_scripts/${SCRIPT}")
if(VICTORY)
    file(READ "${script}" body)
    set(script "${CMAKE_CURRENT_BINARY_DIR}/${VICTORY}_${PROFILE}_${SCRIPT}")
    file(WRITE "${script}" "rawset(_G, 'victory', '${VICTORY}')\n${body}")
endif()
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "OSC_SIM_SCRIPT=${script}"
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

string(REGEX MATCHALL "\\[(PASS|FAIL)\\] [^\n]*|Forked-thread error[^\n]*"
       evidence "${all}")
foreach(line IN LISTS evidence)
    message(STATUS "${SCRIPT} (${PROFILE}): ${line}")
endforeach()

string(REGEX MATCH "Sim script test: ([0-9]+)/([0-9]+) passed" tally "${all}")
if(NOT tally)
    message(FATAL_ERROR
        "${SCRIPT} (${PROFILE}): no tally (exit ${rc}), so nothing was asserted.")
endif()
if(NOT rc EQUAL 0 OR NOT CMAKE_MATCH_1 EQUAL CMAKE_MATCH_2)
    message(FATAL_ERROR
        "${SCRIPT} (${PROFILE}): ${CMAKE_MATCH_1}/${CMAKE_MATCH_2} passed "
        "(exit ${rc}).\nReproduce:\n"
        "  OSC_SIM_SCRIPT=${script} ${ENGINE} --init ${INIT} \\\n"
        "    --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --path-test")
endif()
