# The picture of a match, tick after tick, against one that is made anew: 3,000 ticks with eight
# computer players, trees that burn, wrecks that are reclaimed.
cmake_minimum_required(VERSION 3.26)

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("match pictures (${PROFILE})" "${FA_PATH}" "${INIT}")

set(ENV{OSC_MUTE_AUDIO} "1")
execute_process(
    COMMAND "${ENGINE}" --init "${INIT}" --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --ai-skirmish --ai-armies 8 --seed 4711 --ticks 3000 --pictures
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  out
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
if(NOT out MATCHES "\\[pictures\\] ([0-9]+) compared, ([0-9]+) wrong; the last has ([0-9]+) units, ([0-9]+) others, ([0-9]+) props")
    string(LENGTH "${out}" length)
    set(from 0)
    if(length GREATER 3000)
        math(EXPR from "${length} - 3000")
    endif()
    string(SUBSTRING "${out}" ${from} -1 end)
    message(FATAL_ERROR "match pictures (${PROFILE}): no report; exit ${rc}\n${end}")
endif()
set(report "${CMAKE_MATCH_0}")
if(NOT CMAKE_MATCH_2 EQUAL 0 OR CMAKE_MATCH_1 LESS 60 OR CMAKE_MATCH_3 LESS 50 OR CMAKE_MATCH_5 LESS 500)
    string(REGEX MATCHALL "\\[pictures\\] tick[^\n]*" wrong "${out}")
    message(FATAL_ERROR "match pictures (${PROFILE}): ${report}\n${wrong}")
endif()
message(STATUS "match pictures (${PROFILE}): ${report}")
