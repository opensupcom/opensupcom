# `--phantom-army-test`: two players on a map for eight make two armies, and the map's own
# civilians. SCMP_009 names two such armies, ARMY_9 and NEUTRAL_CIVILIAN, in ExtraArmies, which
# retail's engine reads itself (exe 0x007c512a).
#   1  there are 2 players and 2 civilians
#   2  ListArmies() and ArmyBrains have 4, and 2 of ArmySetup say Civilian = true
#   3  there are 2 commanders, counted by the engine, because an army without a brain could not be asked
#   4  each of them has a brain with the class of its script, and can be hurt without an error
# Skipped (77) without a game. The paths come from the environment, see osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "phantom-army: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "faf")
osc_require_game_install("phantom-army" "${FA_PATH}" "${INIT}")

if(NOT IS_DIRECTORY "${FA_PATH}/maps/SCMP_009")
    message(STATUS "phantom-army: SCMP_009 not in this install — skipping")
    cmake_language(EXIT 77)
endif()

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            "OSC_MUTE_AUDIO=1"
            --unset=VK_ICD_FILENAMES
            "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --phantom-army-test
            --log-level info
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    INPUT_FILE /dev/null)
set(log "${out}${err}")

set(missing "")
foreach(expected
        "SimState army count == 2 player \\+ 2 civilian"
        "ListArmies\\(\\)==4, ArmyBrains==4, 2 ArmySetup entries carry Civilian=true, and ARMY_9 is one of them"
        "exactly 2 COMMAND units"
        "DoTakeDamage runs clean"
        "fields exactly 2 player armies and the map's 2 ExtraArmies")
    if(NOT log MATCHES "\\[PASS\\][^\n]*${expected}")
        set(missing "${missing}\n  ${expected}")
    endif()
endforeach()

# And none of the errors of a brain without its class.
if(log MATCHES "attempt to call method `(OnPlayCommanderUnderAttackVO|AddUnitStat)'")
    set(missing "${missing}\n  stub-brain nil-method error present in log")
endif()

if(missing OR NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[(FAIL|PASS)\\][^\n]*" verdicts "${log}")
    string(REPLACE ";" "\n  " verdicts "${verdicts}")
    message(FATAL_ERROR
        "--phantom-army-test FAILED (engine exit ${rc}).\n"
        "Missing assertions:${missing}\n"
        "Harness verdicts:\n  ${verdicts}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} "
        "--phantom-army-test --log-level info")
endif()

message(STATUS "phantom-army: all 5 assertions reached (sizing, ExtraArmies, Civilian field), engine exit 0")
