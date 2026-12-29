# `--dialog-skin-test`: the question when a connection is broken off has a button with a
# picture, also when the options have never been opened. Five checks. The known fault: with FAF
# the button of UIUtil.ShowInfoDialog gets no picture and so has no size, and check B19.3 fails.
# With FAF this test accepts that one fault or none, so a version without it is no failure.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/osc_verdict_count.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("dialog skin gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --dialog-skin-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

set(repro
    "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} --dialog-skin-test")

string(REGEX MATCHALL "\\[PASS\\] B19[^\n]*" passes "${all}")
string(REGEX MATCHALL "\\[FAIL\\] B19[^\n]*" fails "${all}")
# Not list(LENGTH), which counts wrongly when a message has a semicolon. See
# osc_verdict_count.cmake.
osc_count_literal(n_pass "${all}" "[PASS] B19")
osc_count_literal(n_fail "${all}" "[FAIL] B19")
string(REPLACE ";" "\n  " evidence "${passes};${fails}")
message(STATUS "dialog skin gate (${PROFILE}): ${n_pass} pass, ${n_fail} fail, "
               "engine exit ${rc}\n  ${evidence}")

# First: the menu was there.
if(NOT all MATCHES "B19\\.1: UIUtil\\.UIFile resolves through a skin at boot")
    message(FATAL_ERROR
        "dialog skin gate (${PROFILE}): no B19.1 line at all (engine exit "
        "${rc}) — the front-end boot never reached the skin probe, so the "
        "verdict below would be vacuous.\n"
        "Reproduce:\n${repro}")
endif()

if(PROFILE STREQUAL "faf" AND NOT n_fail EQUAL 0)
    # The known fault and no other.
    if(NOT all MATCHES "\\[FAIL\\] B19\\.3: the Abort Connect button has a sized skin texture")
        string(REPLACE ";" "\n  " fail_msg "${fails}")
        message(FATAL_ERROR
            "dialog skin gate (faf): ${n_fail} failed, and the known fault, "
            "B19.3, is not among them.\n  ${fail_msg}\n"
            "Reproduce:\n${repro}")
    endif()
    if(NOT n_fail EQUAL 1)
        message(FATAL_ERROR
            "dialog skin gate (faf): ${n_fail} failed. One is the known "
            "fault, B19.3, the others are new.\nReproduce:\n${repro}")
    endif()
    if(NOT n_pass EQUAL 4)
        message(FATAL_ERROR
            "dialog skin gate (faf): beside the known fault ${n_pass} of 4 "
            "checks passed. One of them did not run.\n"
            "Reproduce:\n${repro}")
    endif()
    # The lobby's own button is all right.
    if(NOT all MATCHES "\\[PASS\\] B19\\.5: the LOBBY Abort Connect button has a sized skin texture")
        message(FATAL_ERROR
            "dialog skin gate (faf): B19.5 does not pass. The known fault is "
            "only in ShowInfoDialog; now the lobby has it too.\n"
            "Reproduce:\n${repro}")
    endif()
    # And the program came to its end, and says so by its exit code.
    if(NOT rc STREQUAL "1" OR NOT all MATCHES "Dialog skin test: 4/5 passed")
        message(FATAL_ERROR
            "dialog skin gate (faf): the engine did not end as it does with one "
            "failed check: exit ${rc}.\nReproduce:\n${repro}")
    endif()
    message(STATUS "dialog skin gate (faf): the known fault B19.3 and no other")
else()
    if(NOT n_fail EQUAL 0)
        string(REPLACE ";" "\n  " fail_msg "${fails}")
        message(FATAL_ERROR
            "dialog skin gate FAILED on ${PROFILE} (engine exit ${rc}).\n"
            "  ${fail_msg}\nReproduce:\n${repro}")
    endif()
    if(NOT n_pass EQUAL 5)
        message(FATAL_ERROR
            "dialog skin gate (${PROFILE}): ${n_pass} of 5 B19 assertions "
            "reported. A phase that silently stopped running reads exactly "
            "like one that passed.\nReproduce:\n${repro}")
    endif()
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR
            "dialog skin gate (${PROFILE}): all five assertions passed but "
            "the engine exited ${rc}.\nReproduce:\n${repro}")
    endif()
endif()
