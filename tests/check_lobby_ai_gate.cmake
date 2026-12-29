# `--lobby-ai-test`: the lists of the lobby, opened from the menu: the AIs and the factions,
# with a click on each. In real time, because the menu fades out by the clock before the lobby
# is made. Without a match. The paths come from the environment, see osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "lobby-ai: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "vanilla")
osc_require_game_install("lobby-ai" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            "OSC_MUTE_AUDIO=1"
            --unset=VK_ICD_FILENAMES
            "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --lobby-ai-test
            --log-level info
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    INPUT_FILE /dev/null)
set(log "${out}${err}")

set(missing "")
foreach(expected
        "slot ItemLists populated"
        "B17: faction combo opens and a row click changes the selection"
        "AI dropdown introspection complete")
    if(NOT log MATCHES "\\[PASS\\] ${expected}")
        set(missing "${missing}\n  ${expected}")
    endif()
endforeach()

# At least one list has entries.
if(NOT log MATCHES "Lobby AI test: [0-9]+ ItemLists, [1-9][0-9]* with items")
    set(missing "${missing}\n  ItemList census with >= 1 populated list")
endif()

if(missing OR NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[(FAIL|PASS)\\][^\n]*" verdicts "${log}")
    string(REPLACE ";" "\n  " verdicts "${verdicts}")
    message(FATAL_ERROR
        "--lobby-ai-test FAILED (engine exit ${rc}).\n"
        "Missing assertions:${missing}\n"
        "Harness verdicts:\n  ${verdicts}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} "
        "--lobby-ai-test --log-level info")
endif()

message(STATUS "lobby-ai: all 3 verdicts reached, ItemLists populated, "
               "engine exit 0")
