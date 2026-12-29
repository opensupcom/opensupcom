# --ai-armies N makes a match of N: 4 on SCMP_039 and 8 on SCMP_009. By the program's own count
# of armies, because a match of two would run just as well.
# Argument: ENGINE. The paths come from the environment, see osc_game_env.cmake. Skipped (77)
# without a game.
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "n-way skirmish: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "vanilla")
osc_require_game_install("n-way skirmish" "${FA_PATH}" "${INIT}")

# Without these maps there is nothing to test.
foreach(map_dir SCMP_039 SCMP_009)
    if(NOT IS_DIRECTORY "${FA_PATH}/maps/${map_dir}")
        message(STATUS "n-way skirmish: ${map_dir} not in this install — skipping")
        cmake_language(EXIT 77)
    endif()
endforeach()

# armies;scenario
set(cases
    "4|/maps/scmp_039/scmp_039_scenario.lua"
    "8|/maps/scmp_009/scmp_009_scenario.lua")

foreach(case IN LISTS cases)
    string(REPLACE "|" ";" parts "${case}")
    list(GET parts 0 armies)
    list(GET parts 1 scenario)

    # The count comes before the first tick, but the match has to begin properly. info, because
    # all of the log is kept here.
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env
                "OSC_MUTE_AUDIO=1"
                --unset=VK_ICD_FILENAMES
                "${ENGINE}"
                --fa-path "${FA_PATH}"
                --init "${INIT}"
                --ai-skirmish
                --ai-armies "${armies}"
                --map "${scenario}"
                --ticks 300
                --log-level info
        RESULT_VARIABLE rc
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err)

    set(log "${out}${err}")

    # With the number, and not only that it has passed.
    if(NOT log MATCHES "\\[PASS\\] army census: ${armies}-way skirmish")
        # The program's own lines say what is wrong.
        string(REGEX MATCH "[^\n]*\\[gate\\] army census[^\n]*" census "${log}")
        string(REGEX MATCH "[^\n]*\\[FAIL\\] army census[^\n]*" verdict "${log}")
        message(FATAL_ERROR
            "--ai-armies ${armies} on ${scenario} did not produce a "
            "${armies}-way skirmish (engine exit ${rc}).\n"
            "  ${census}\n  ${verdict}\n"
            "An N-way skirmish must create N armies in SimState, "
            "N entries in ScenarioInfo.ArmySetup, N ArmyBrains, and give all "
            "N units.")
    endif()

    if(NOT rc EQUAL 0)
        # And those with an error.
        set(fails "")
        string(REPLACE "\n" ";" log_lines "${log}")
        foreach(l IN LISTS log_lines)
            if(l MATCHES "\\[FAIL\\]" OR l MATCHES "\\[error\\]")
                set(fails "${fails}\n  ${l}")
            endif()
        endforeach()
        message(FATAL_ERROR
            "--ai-armies ${armies} on ${scenario} passed the census but the "
            "run exited ${rc} — a later gate in --ai-skirmish failed:${fails}")
    endif()

    message(STATUS "n-way skirmish: ${armies}-way on ${scenario} OK")
endforeach()
