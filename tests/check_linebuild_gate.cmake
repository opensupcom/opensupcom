# `--linebuild-test`: a line of buildings by dragging, which is the engine's work in retail.
#   spacing  8 ogrids are 9 places for a building of 1x1 and 5 for one of 2x2, and no way at all is one
#   press    the button alone orders nothing yet
#   drag     letting go orders several, one beside the other
# The program looks for 24 free places in a row and says if there are none. The paths come from
# the environment, see osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "linebuild: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("linebuild (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            "OSC_MUTE_AUDIO=1"
            --unset=VK_ICD_FILENAMES
            "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --linebuild-test
            --log-level info
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    INPUT_FILE /dev/null)
set(log "${out}${err}")

set(missing "")
foreach(expected
        "linebuild spacing: 8-ogrid drag"
        "linebuild press: the press anchors the drag"
        "linebuild drag: a .+-ogrid drag queued")
    if(NOT log MATCHES "\\[PASS\\] ${expected}")
        set(missing "${missing}\n  ${expected}")
    endif()
endforeach()

# More than one.
if(NOT log MATCHES "drag queued ([2-9]|[1-9][0-9]+) ueb1101 build orders")
    set(missing "${missing}\n  the drag queued at least 2 build orders")
endif()

if(missing OR NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[(FAIL|PASS)\\][^\n]*" verdicts "${log}")
    string(REPLACE ";" "\n  " verdicts "${verdicts}")
    message(FATAL_ERROR
        "--linebuild-test FAILED on ${PROFILE} (engine exit ${rc}).\n"
        "Missing assertions:${missing}\n"
        "Harness verdicts:\n  ${verdicts}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} "
        "--linebuild-test --log-level info")
endif()

message(STATUS "linebuild (${PROFILE}): all assertions reached, "
               "engine exit 0")
