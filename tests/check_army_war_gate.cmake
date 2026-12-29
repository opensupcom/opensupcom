# Two AIs of FAF really fight: 8000 ticks on SCMP_009. Each army has killed at least 8, has at
# least 50 units, and no more than 85 % of them are idle. In an ordinary match these numbers are
# about 85, 250 and 55 %. The exit code is 0, because no thread of the scripts may die.
# Skipped (77) without a game. The paths come from the environment, see osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "army war gate: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "faf")
osc_require_game_install("army war gate" "${FA_PATH}" "${INIT}")

if(NOT IS_DIRECTORY "${FA_PATH}/maps/SCMP_009")
    message(STATUS "army war gate: SCMP_009 not in this install — skipping")
    cmake_language(EXIT 77)
endif()

# Everything that is read here is logged as info.
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            "OSC_MUTE_AUDIO=1"
            --unset=VK_ICD_FILENAMES
            "${ENGINE}"
            --fa-path "${FA_PATH}"
            --init "${INIT}"
            --ai-skirmish
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --ai-personality adaptive
            --ticks 8000
            --log-level info
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)

set(log "${out}${err}")

# First, because the last lines of a run that has crashed may look well.
if(NOT log MATCHES "Tick 8000:")
    message(FATAL_ERROR
        "army war gate: run did not reach tick 8,000 (engine exit ${rc}) — "
        "a short run is a FAILURE, not a pass")
endif()

if(NOT rc EQUAL 0)
    string(REGEX MATCH "[^\n]*\\[FAIL\\][^\n]*" fail "${log}")
    message(FATAL_ERROR
        "army war gate: engine exited ${rc} — --ai-skirmish's own gates "
        "failed: ${fail}")
endif()

# The last ones of each army count.
foreach(army 1 2)
    string(REGEX MATCHALL
        "army ${army} score: built=[0-9]+ killed=[0-9]+ lost=[0-9]+"
        score_lines "${log}")
    string(REGEX MATCHALL
        "army ${army}: units=[0-9]+ idle=[0-9]+ building=[0-9]+"
        census_lines "${log}")
    if(NOT score_lines OR NOT census_lines)
        message(FATAL_ERROR
            "army war gate: no census/score lines for army ${army} in a "
            "full 8,000-tick log — the instrument, not the behaviour, is "
            "what is missing")
    endif()
    list(GET score_lines -1 score)
    list(GET census_lines -1 census)
    string(REGEX MATCH "killed=([0-9]+)" _ "${score}")
    set(killed "${CMAKE_MATCH_1}")
    string(REGEX MATCH "units=([0-9]+) idle=([0-9]+)" _ "${census}")
    set(units "${CMAKE_MATCH_1}")
    set(idle "${CMAKE_MATCH_2}")

    if(killed LESS 8)
        message(FATAL_ERROR
            "army war gate: army ${army} killed ${killed} units in 8,000 "
            "ticks (floor 8; measured 84/86 at this tick): it "
            "hardly fights. Last lines:\n  ${census}\n  "
            "${score}")
    endif()
    if(units LESS 50)
        message(FATAL_ERROR
            "army war gate: army ${army} fields only ${units} units at tick "
            "8,000 (floor 50; measured 236/276) — the idle denominator is "
            "too small to read")
    endif()
    # idle * 100 <= 85 * units
    math(EXPR idle_pct_x100 "${idle} * 100")
    math(EXPR idle_limit "${units} * 85")
    if(idle_pct_x100 GREATER idle_limit)
        message(FATAL_ERROR
            "army war gate: army ${army} is ${idle}/${units} idle at tick "
            "8,000 (>85%; measured 58%/49%). "
            "Last lines:\n  ${census}\n  ${score}")
    endif()
    message(STATUS
        "army war gate: army ${army} OK — killed=${killed}, "
        "units=${units}, idle=${idle}")
endforeach()

message(STATUS "army war gate: both armies kill and are not parked (8,000 ticks)")
