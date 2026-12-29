# FAF's AI builds a navy on a map with water: SCMP_020, 12,000 ticks. It builds naval factories
# and ships of several kinds, forms NavalForceAI platoons, and no thread dies in
# SetUpAttackVectorsToArmy.
cmake_minimum_required(VERSION 3.26)

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "faf")
osc_require_game_install("naval ai census gate (faf)" "${FA_PATH}" "${INIT}")

set(TICKS 12000)
# One match says little: the AI forms between 5 and 16 fleets, depending on the seed. This one
# has the most of eight that were tried.
set(SEED 1)

set(LOG "${CMAKE_CURRENT_BINARY_DIR}/naval-ai-census.log")
set(ENV{OSC_MUTE_AUDIO} "1")
execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_020/SCMP_020_scenario.lua
            --ai-skirmish --ai-armies 2
            --ticks "${TICKS}"
            --seed "${SEED}"
            --log-level debug
    OUTPUT_FILE "${LOG}"
    ERROR_FILE  "${LOG}"
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
unset(ENV{OSC_MUTE_AUDIO})
# With --log-level debug, for what is begun. Only the lines that are needed go into CMake.
file(STRINGS "${LOG}" log_lines ENCODING UTF-8
     REGEX "start_build: |FormPlatoon: |SetUpAttackVectorsToArmy|\\[(warning|error|critical)\\]")
list(LENGTH log_lines read)
set(all "exit ${rc}, ${read} lines read; the whole log: ${LOG}")

# 1. Naval factories are begun by engineers.
set(naval_builders 0)
foreach(line ${log_lines})
    if(line MATCHES "start_build: entity #[0-9]+ building (ueb|uab|urb|xsb)0103 ")
        math(EXPR naval_builders "${naval_builders} + 1")
    endif()
endforeach()
if(naval_builders LESS 1)
    message(FATAL_ERROR "naval ai census: no naval factory begun in "
        "${TICKS} ticks — the AI built no naval infrastructure, so NOTHING "
        "downstream of this line can be measured. An empty population must "
        "fail, not pass.\n${all}")
endif()

# 2. Fleets are formed.
set(naval_forces 0)
foreach(line ${log_lines})
    if(line MATCHES "FormPlatoon: .* plan='NavalForceAI'")
        math(EXPR naval_forces "${naval_forces} + 1")
    endif()
endforeach()
if(naval_forces LESS 1)
    message(FATAL_ERROR "naval ai census: no NavalForceAI platoon formed in "
        "${TICKS} ticks — the AI never fielded a navy it built.\n${all}")
endif()

# 3. Of how many kinds the ships are.
string(REGEX MATCHALL "building (ues|urs|uas|xss)0[1-4]0[0-9] "
       hull_raw "${log_lines}")
set(hull_hits "")
foreach(h ${hull_raw})
    string(REGEX MATCH "(ues|urs|uas|xss)0[1-4]0[0-9]" hull "${h}")
    list(APPEND hull_hits "${hull}")
endforeach()
set(hulls "")
foreach(h ${hull_hits})
    list(FIND hulls "${h}" _seen)
    if(_seen EQUAL -1)
        list(APPEND hulls "${h}")
    endif()
endforeach()
list(LENGTH hulls hull_count)
if(hull_count LESS 3)
    message(FATAL_ERROR "naval ai census: only ${hull_count} distinct naval "
        "unit id(s) are begun (${hulls}); a real navy build shows at least "
        "several hull classes.\n${all}")
endif()

# 4. No thread has died there.
set(vector_deaths 0)
foreach(line ${log_lines})
    if(line MATCHES "SetUpAttackVectorsToArmy.*nil value")
        math(EXPR vector_deaths "${vector_deaths} + 1")
    endif()
endforeach()
message(STATUS "naval ai census: builders=${naval_builders} "
               "forces=${naval_forces} hulls=${hull_count} "
               "attack-vector thread deaths=${vector_deaths} (forbidden)")
if(vector_deaths GREATER 0)
    message(FATAL_ERROR "naval ai census: ${vector_deaths} "
        "SetUpAttackVectorsToArmy thread death(s) — the attack-vector "
        "binding regressed.\n${all}")
endif()

message(STATUS "naval ai census: PASS — the AI builds and fields a navy "
               "unaided on SCMP_020 (see counts above). It does not "
               "measure whether the ships fight.")
