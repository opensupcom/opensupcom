# All chance in the simulation comes from the match's seed. Three matches of the AI in programs
# of their own: two with one seed agree in every part of the digest at every checkpoint, and one
# with another seed does not. In FAF the part lua_state differs between two equal runs, so it is
# left out there, and the sum with it.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("sim seed gate (${PROFILE})" "${FA_PATH}" "${INIT}")

function(run_seed seed out)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env "OSC_MUTE_AUDIO=1"
                --unset=VK_ICD_FILENAMES
                "${ENGINE}" --fa-path "${FA_PATH}" --init "${INIT}"
                --ai-skirmish --map /maps/SCMP_009/SCMP_009_scenario.lua
                --ticks 600 --sync-digest --seed ${seed}
        OUTPUT_VARIABLE log ERROR_VARIABLE err RESULT_VARIABLE rc
        INPUT_FILE /dev/null)
    string(REGEX MATCHALL "SYNC tick=[^\n]*" lines "${log}${err}")
    list(LENGTH lines count)
    if(count LESS 12)
        message(FATAL_ERROR "sim seed gate (${PROFILE}): seed ${seed} gave "
                            "${count} of 12 digests (exit ${rc})")
    endif()
    if(PROFILE STREQUAL "faf")
        string(REGEX REPLACE "(total|lua_state)=[0-9a-f]+ ?" "" lines "${lines}")
    endif()
    set(${out} "${lines}" PARENT_SCOPE)
endfunction()

run_seed(4711 first)
run_seed(4711 again)
run_seed(4712 other)
if(NOT first STREQUAL again)
    message(FATAL_ERROR "sim seed gate (${PROFILE}): two runs with one seed "
                        "differ:\n${first}\n${again}")
endif()
string(REGEX MATCHALL "(entities|unit_orders)=[0-9a-f]+" first_units "${first}")
string(REGEX MATCHALL "(entities|unit_orders)=[0-9a-f]+" other_units "${other}")
if(first_units STREQUAL other_units)
    message(FATAL_ERROR "sim seed gate (${PROFILE}): two seeds gave the same "
                        "game for 600 ticks")
endif()
message(STATUS "sim seed gate (${PROFILE}): one seed repeats, two differ")
