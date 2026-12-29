# One of the four tests of the interface without a match: `--combo-test`, `--dispatch-test`,
# `--uiutil-restart-test`, `--gameui-test`. They end well even when nothing was checked, so the
# number of checks is given and has to be exact.
# Arguments:
#   ENGINE       the program
#   PROFILE      faf | vanilla
#   FLAG         the option
#   LABEL        its name for the messages
#   EXTRA        more options, if any
#   EXPECT_PASS  how many lines with [PASS]
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/osc_verdict_count.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("${LABEL} (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            "${FLAG}" ${EXTRA}
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

set(repro
    "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} ${FLAG} ${EXTRA}")

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
# Not list(LENGTH), which counts wrongly when a message has a semicolon. See
# osc_verdict_count.cmake.
osc_count_literal(n_pass "${all}" "[PASS]")
osc_count_literal(n_fail "${all}" "[FAIL]")
message(STATUS "${LABEL} (${PROFILE}): ${n_pass} [PASS], ${n_fail} [FAIL], "
               "engine exit ${rc}")

if(NOT rc EQUAL 0)
    string(REPLACE ";" "\n  " fail_msg "${fails}")
    message(FATAL_ERROR
        "${LABEL} FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fail_msg}\n"
        "Reproduce:\n${repro}")
endif()

# It has checked something at all.
if(n_pass EQUAL 0)
    message(FATAL_ERROR
        "${LABEL} (${PROFILE}) exited 0 and printed NO [PASS] line — the run "
        "never reached an assertion, so nothing was measured. A harness "
        "must not return 0 without having asserted something.\n"
        "Reproduce:\n${repro}")
endif()

if(NOT n_fail EQUAL 0)
    string(REPLACE ";" "\n  " fail_msg "${fails}")
    message(FATAL_ERROR
        "${LABEL} (${PROFILE}) exited 0 but printed ${n_fail} [FAIL] line(s) — "
        "the harness reported a failure its return value swallowed, which is "
        "the `--enhance-test` shape.\n  ${fail_msg}\n"
        "Reproduce:\n${repro}")
endif()

if(NOT n_pass EQUAL ${EXPECT_PASS})
    message(FATAL_ERROR
        "${LABEL} (${PROFILE}): ${n_pass} [PASS] line(s), expected "
        "${EXPECT_PASS}. If assertions were ADDED, raise EXPECT_PASS at the "
        "registration in tests/CMakeLists.txt. If they went MISSING, a "
        "subject stopped being measured and the green above is over a "
        "smaller population than it was sealed on.\n"
        "Reproduce:\n${repro}")
endif()
