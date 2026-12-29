# Two whole runs in a match. `--draw-test`: two commanders that die at once make a draw.
# `--stress-test`: 10,000 ticks without a crash. It says "AI-vs-AI", but there is no AI in it,
# and nothing is built.
# Arguments: ENGINE, PROFILE (faf | vanilla), HARNESS (draw | stress).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("${HARNESS} harness (${PROFILE})" "${FA_PATH}" "${INIT}")

if(HARNESS STREQUAL "draw")
    set(FLAG --draw-test)
else()
    set(FLAG --stress-test)
endif()

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            "${FLAG}"
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

set(repro
    "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
    "    --map /maps/SCMP_009/SCMP_009_scenario.lua ${FLAG}")

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "FAIL[^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fail_msg "${fails}")
    message(FATAL_ERROR
        "${HARNESS} harness FAILED on ${PROFILE} (engine exit ${rc}).\n"
        "  ${fail_msg}\nReproduce:\n${repro}")
endif()

if(HARNESS STREQUAL "draw")
    if(NOT all MATCHES "=== DRAW TEST: simultaneous ACU death ===")
        message(FATAL_ERROR
            "draw harness (${PROFILE}): the banner is absent (engine exit "
            "${rc}) — --draw-test was never dispatched, which is what happens "
            "when the map fails to load and `sim_state` is null. Exit 0 then "
            "means the headless tick loop ran instead, not that the draw rule "
            "holds.\nReproduce:\n${repro}")
    endif()
    if(NOT all MATCHES "PASS — simultaneous defeat returns Draw \\(3\\)")
        message(FATAL_ERROR
            "draw harness (${PROFILE}): the draw verdict is absent (engine "
            "exit ${rc}).\nReproduce:\n${repro}")
    endif()
    message(STATUS "draw harness (${PROFILE}): simultaneous defeat -> Draw (3)")
else()
    if(NOT all MATCHES "=== STRESS TEST: 10000-tick AI-vs-AI ===")
        message(FATAL_ERROR
            "stress harness (${PROFILE}): the banner is absent (engine exit "
            "${rc}) — --stress-test was never dispatched.\n"
            "Reproduce:\n${repro}")
    endif()
    # It has reached the end, and there were units.
    if(NOT all MATCHES "PASS — no crashes in ([0-9]+) ticks")
        message(FATAL_ERROR
            "stress harness (${PROFILE}): the soak never reached its end-of-run "
            "verdict (engine exit ${rc}) — the tick loop stopped early and "
            "nothing said so.\nReproduce:\n${repro}")
    endif()
    set(ticks "${CMAKE_MATCH_1}")
    if(ticks LESS 10000)
        message(FATAL_ERROR
            "stress harness (${PROFILE}): soaked only ${ticks} ticks, expected "
            "10000.\nReproduce:\n${repro}")
    endif()
    if(NOT all MATCHES "Peak entities: ([0-9]+)")
        message(FATAL_ERROR
            "stress harness (${PROFILE}): no peak-entity census line — the "
            "soak's population is unknown, so its green is unreadable.\n"
            "Reproduce:\n${repro}")
    endif()
    set(peak "${CMAKE_MATCH_1}")
    if(peak LESS 1)
        message(FATAL_ERROR
            "stress harness (${PROFILE}): peak entities ${peak} — 10,000 ticks "
            "over an EMPTY sim. The soak passed because there was nothing to "
            "crash.\nReproduce:\n${repro}")
    endif()
    # What each army has built and lost.
    string(REGEX MATCH "Army 0 \\([A-Z_0-9]+\\): kills=([0-9.]+) losses=([0-9.]+) built=([0-9.]+)"
           _m "${all}")
    if(NOT _m)
        message(FATAL_ERROR
            "stress harness (${PROFILE}): no per-army stat line — the report "
            "the soak exists to print is missing.\nReproduce:\n${repro}")
    endif()
    message(STATUS "stress harness (${PROFILE}): ${ticks} ticks, peak ${peak} "
                   "entities, army 0 built=${CMAKE_MATCH_3} kills=${CMAKE_MATCH_1}")
    if(EXPECT_AI)
        if(CMAKE_MATCH_3 LESS 1)
            message(FATAL_ERROR
                "stress harness (${PROFILE}): EXPECT_AI is ON and army 0 built "
                "${CMAKE_MATCH_3} units in 10,000 ticks.\n"
                "Reproduce:\n${repro}")
        endif()
    else()
        # Nothing. If that changes the test should be named otherwise.
        if(CMAKE_MATCH_3 GREATER 0)
            message(FATAL_ERROR
                "stress harness (${PROFILE}): army 0 built ${CMAKE_MATCH_3} "
                "units — production is happening now, so the harness really is "
                "AI-vs-AI. Set EXPECT_AI ON at the registration "
                "in tests/CMakeLists.txt, and delete this check.\n"
                "Reproduce:\n${repro}")
        endif()
    endif()
endif()
