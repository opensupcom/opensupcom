# In some versions of FAF its own gridpresence.lua fails: it reckons with a label that a cell
# does not know when all of the cell cannot be walked on. The engine has no part in that. So a
# thread may die here, but only in that script and at most once for each AI.
# tools/check_gridpresence_signatures.py decides, and has a test of its own.
cmake_minimum_required(VERSION 3.26)

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "faf")
osc_require_game_install("gridpresence tolerance gate (faf)" "${FA_PATH}" "${INIT}")

set(AI_ARMIES 2)
set(TICKS 1500)

set(ENV{OSC_MUTE_AUDIO} "1")
execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/scmp_039/scmp_039_scenario.lua
            --ai-skirmish --ai-armies "${AI_ARMIES}"
            --ticks "${TICKS}"
            --log-level info
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
unset(ENV{OSC_MUTE_AUDIO})

# There is no CMAKE_BINARY_DIR in a script, so the log goes into a folder for temporary files.
if("$ENV{TMPDIR}" STREQUAL "")
    set(tmpdir "/tmp")
else()
    set(tmpdir "$ENV{TMPDIR}")
endif()
string(RANDOM LENGTH 8 rnd)
set(capture_file "${tmpdir}/gridpresence-capture-${rnd}.log")
file(WRITE "${capture_file}" "${out}${err}")

execute_process(
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_LIST_DIR}/../tools/check_gridpresence_signatures.py"
            --log-file "${capture_file}"
            --ai-armies "${AI_ARMIES}"
    RESULT_VARIABLE check_rc
    OUTPUT_VARIABLE chk_out
    ERROR_VARIABLE  chk_err
)
if(NOT check_rc EQUAL 0)
    message(FATAL_ERROR "gridpresence tolerance gate failed (rc=${check_rc}).\n"
                        "${chk_out}${chk_err}")
endif()
