# `--assist-test`: an engineer helps another, by the mouse and with the interface.
#   1  a right click on a friend is an order to guard, for the cursor as well as for the click, and it names the friend
#   2  the button "assist" and then a click on the friend do the same
#   3  the building grows faster with a helper than without, in two equal times of the same build
# The program says itself if there was no place for it, or if the building was finished too
# early. The paths come from the environment, see osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "assist: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("assist (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            "OSC_MUTE_AUDIO=1"
            --unset=VK_ICD_FILENAMES
            "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --assist-test
            --log-level info
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    INPUT_FILE /dev/null)
set(log "${out}${err}")

set(missing "")
foreach(expected
        "assist phase 1 resolver: right-click on friendly"
        "assist phase 1 click: right-click on friendly"
        "assist phase 2 panel: "
        "assist phase 2 button: the assist click armed command mode"
        "assist phase 2 target: the armed assist click put Guard"
        "assist phase 3 doer: the factory advances")
    if(NOT log MATCHES "\\[PASS\\] ${expected}")
        set(missing "${missing}\n  ${expected}")
    endif()
endforeach()

if(missing OR NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[(FAIL|PASS)\\][^\n]*" verdicts "${log}")
    string(REPLACE ";" "\n  " verdicts "${verdicts}")
    message(FATAL_ERROR
        "--assist-test FAILED on ${PROFILE} (engine exit ${rc}).\n"
        "Missing assertions:${missing}\n"
        "Harness verdicts:\n  ${verdicts}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} "
        "--assist-test --log-level info")
endif()

message(STATUS "assist (${PROFILE}): all assertions reached, engine exit 0")
