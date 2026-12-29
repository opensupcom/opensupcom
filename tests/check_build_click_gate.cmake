# `--build-click-test`: a click on a unit in a factory's panel, until the factory builds it. A
# match as from the lobby, with the game's own panel of a UEF T3 air factory; the button of the
# Broadsword (uea0305) is clicked with a real mouse, and the building has to get on.
# FAF's script draws the panel anew after the click (RefreshUI) and vanilla's does not, which is
# checked, too.
# In a run of its own, because it needs time that other tests in one match would miss. Every
# line has to be there, whatever the exit code says. The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "build-click: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("build-click (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            "OSC_MUTE_AUDIO=1"
            --unset=VK_ICD_FILENAMES
            "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --build-click-test
            --log-level info
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    INPUT_FILE /dev/null)
set(log "${out}${err}")

set(missing "")
foreach(expected
        "build click: build panel offers"
        "build click mechanism: an injected rollover raise disarms the click"
        "build click: the click became a BuildFactory/uea0305 command"
        "build click: the build click starts production"
        "structure click: a click on a building puts it in the commander")
    if(NOT log MATCHES "\\[PASS\\] ${expected}")
        set(missing "${missing}\n  ${expected}")
    endif()
endforeach()

# Where the two games differ.
if(PROFILE STREQUAL "faf")
    if(NOT log MATCHES "\\[PASS\\] refresh faf: the click fired RefreshUI\\(\\) [1-9][0-9]* time\\(s\\)")
        set(missing "${missing}\n  [PASS] refresh faf: RefreshUI fired >= 1 time during the click")
    endif()
else()
    if(NOT log MATCHES "\\[PASS\\] refresh vanilla: RefreshUI did not fire during the click")
        set(missing "${missing}\n  [PASS] refresh vanilla: RefreshUI did not fire during the click")
    endif()
endif()

if(missing OR NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[(FAIL|PASS)\\][^\n]*" verdicts "${log}")
    string(REPLACE ";" "\n  " verdicts "${verdicts}")
    message(FATAL_ERROR
        "--build-click-test FAILED on ${PROFILE} (engine exit ${rc}).\n"
        "Missing assertions:${missing}\n"
        "Harness verdicts:\n  ${verdicts}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} "
        "--build-click-test --log-level info")
endif()

message(STATUS "build-click (${PROFILE}): all assertions reached, "
               "engine exit 0")
