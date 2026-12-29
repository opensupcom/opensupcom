# A match from the lobby with two players has two armies and no more, though the map has places
# for eight. With more there would be units whose army has no brain, and FAF's scripts would
# fail for them (AddUnitStat). One player and one easy AI, 3000 ticks, by --full-smoke-test.
# Argument: ENGINE.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "faf")
osc_require_game_install("death-stats gate" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --full-smoke-test
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --ai-personality easy
            --deathstats-probe
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(log "${out}${err}")

# First: it has run to its end.
if(NOT log MATCHES "tick 3000/3000")
    message(FATAL_ERROR
        "death-stats gate: run did not reach tick 3000 (engine exit ${rc}) — "
        "a short run is a FAILURE, not a pass")
endif()

# The program's own checks.
string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${log}")
if(fails)
    string(REPLACE ";" "\n  " fails_msg "${fails}")
    message(FATAL_ERROR
        "death-stats gate: engine self-gates failed (exit ${rc}):\n"
        "  ${fails_msg}")
endif()

# Exactly the two armies.
if(NOT log MATCHES "ListArmies: 1=ARMY_1 2=ARMY_2[ \n]")
    message(FATAL_ERROR
        "death-stats gate: reloaded session does not hold exactly the 2 "
        "configured armies — phantom armies would raise AddUnitStat errors")
endif()

# No such error.
string(REGEX MATCHALL
    "attempt to call method `AddUnitStat' \\(a nil value\\)" errs "${log}")
list(LENGTH errs n_errs)
if(NOT n_errs EQUAL 0)
    message(FATAL_ERROR
        "death-stats gate: ${n_errs} AddUnitStat nil error(s) in the lobby "
        "reload path — orphan armies are back:\n"
        "  ${errs}")
endif()

# Nor the one with the older name.
string(REGEX MATCHALL
    "attempt to call method `GetUnitStat' \\(a nil value\\)" gerrs "${log}")
list(LENGTH gerrs n_gerrs)
if(NOT n_gerrs EQUAL 0)
    message(FATAL_ERROR
        "death-stats gate: ${n_gerrs} GetUnitStat nil error(s) — same orphan-"
        "army family")
endif()

message(STATUS "death-stats gate: 0 AddUnitStat errors over 3000 lobby-path "
               "ticks, exactly 2 armies in the reloaded session")
