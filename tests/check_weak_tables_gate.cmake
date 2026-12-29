# FAF keeps units, props, decals and manipulators in tables that hold them weakly, so a garbage
# collection takes out what nobody else holds. The engine has to hold whatever is alive, or the
# scripts would lose it. One match of the AI: at each checkpoint every such table is looked at,
# all garbage is collected, and it is looked at again (src/lua/weak_tables.hpp). The dead may
# go, as in retail.
# Argument: ENGINE. FAF only, because vanilla's tables hold what is in them.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "faf")
osc_require_game_install("weak tables gate" "${FA_PATH}" "${INIT}")

set(ticks 8000)
set(every 500)
math(EXPR expected "${ticks} / ${every}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "OSC_MUTE_AUDIO=1" "OSC_LUA_WEAK_CHECK=${every}"
            --unset=VK_ICD_FILENAMES
            "${ENGINE}" --fa-path "${FA_PATH}" --init "${INIT}"
            --ai-skirmish --map /maps/SCMP_009/SCMP_009_scenario.lua
            --ai-personality turtle --seed 11 --ticks ${ticks}
    OUTPUT_VARIABLE log ERROR_VARIABLE err RESULT_VARIABLE rc
    INPUT_FILE /dev/null)
set(log "${log}${err}")

string(REGEX MATCHALL "\\[weak\\] tick=[^\n]*" checks "${log}")
string(REGEX MATCHALL "\\[FAIL\\] weak tables: [^\n]*" lost "${log}")
list(LENGTH checks count)
foreach(line IN LISTS checks)
    message(STATUS "weak tables gate: ${line}")
endforeach()
if(NOT count EQUAL expected)
    message(FATAL_ERROR "weak tables gate: ${count} of ${expected} checkpoints (exit ${rc})")
endif()
if(lost)
    string(REPLACE ";" "\n  " lost "${lost}")
    message(FATAL_ERROR "weak tables gate: the engine does not hold what is alive\n  ${lost}")
endif()
foreach(line IN LISTS checks)
    if(NOT line MATCHES "living=[1-9]")
        message(FATAL_ERROR "weak tables gate: nothing alive was in a weak table: ${line}")
    endif()
    if(line MATCHES "unrecognised")
        message(FATAL_ERROR "weak tables gate: a handle of a kind the check does not know: ${line}")
    endif()
endforeach()
# At the last checkpoint there was something of every kind.
list(POP_BACK checks last)
foreach(kind units props decals manipulators)
    if(NOT last MATCHES "[1-9][0-9]* ${kind}")
        message(FATAL_ERROR "weak tables gate: no ${kind} among them: ${last}")
    endif()
endforeach()
message(STATUS "weak tables gate: nothing alive was lost at ${expected} collections")
