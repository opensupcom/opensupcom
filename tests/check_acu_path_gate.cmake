# `--acu-path-test`: a commander is upgraded in a match of two AIs (SCMP_039, 24,000 ticks), in
# both games. The program goes on after somebody has won, and gives the order at the first tick
# at which army 1 has a commander and an income that pays for it, with 2400 ticks to go. So it
# does not matter how the match goes.
#   A   the order was given, and the run has gone its full length
#   B   the commander lives, and there is a group of builders 'ACUUpgrades'
#   B2  the commander has an EngineerManager
#   C   why the AI does not do it by itself. Vanilla: its own SortBuilderList drops all builders with a priority of 0. FAF: they are there, and either have a priority of 0 or conditions that are not met
#   D   the upgrade is finished, paid for by the army's income
# The commander cannot be hurt, because the fight is not what is tested. The AI's scripts may
# take the order away; then it is given again, and the log says how often. It has a platoon of
# its own, because units in the pool are sent to defend a base.
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("acu-path gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --ai-skirmish
            --ai-armies 2
            --map /maps/scmp_039/scmp_039_scenario.lua
            --ticks 24000
            --acu-path-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[acu-path\\][^\n]*" evidence "${all}")
foreach(line IN LISTS evidence)
    message(STATUS "acu-path gate (${PROFILE}): ${line}")
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "acu-path gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --ai-skirmish --ai-armies 2 --map /maps/scmp_039/scmp_039_scenario.lua \\\n"
        "    --ticks 24000 --acu-path-test")
endif()

# Both numbers, so that a part that does not run is noticed as well.
string(REGEX MATCH "ACU path test: ([0-9]+)/([0-9]+) passed" tally "${all}")
if(NOT tally)
    message(FATAL_ERROR
        "acu-path gate (${PROFILE}) exited 0 but printed no "
        "`ACU path test: N/M passed` tally — the run never reached the probe, "
        "so nothing was asserted.")
endif()
set(got   "${CMAKE_MATCH_1}")
set(total "${CMAKE_MATCH_2}")
message(STATUS "acu-path gate (${PROFILE}): ${got}/${total} assertions passed")
if(NOT total EQUAL 5)
    message(FATAL_ERROR
        "acu-path gate (${PROFILE}) ran ${total} assertions, expected 5 "
        "(A run integrity, B denominator, B2 considered, C the measured "
        "mechanism per corpus, D completion in the canonical run). A part "
        "that stops running is a silent skip.")
endif()
if(NOT got EQUAL total)
    message(FATAL_ERROR
        "acu-path gate (${PROFILE}): only ${got} of ${total} assertions "
        "passed.")
endif()
