# `--lobby-flow-test`: FAF's lobby hears none of its own messages before its interface is there.
# It sends 30 options while it starts, and in retail they come back later, as over a network. If
# they came at once, its UpdateGame() would warn. FAF only: vanilla does not warn.
# Arguments: ENGINE, PROFILE (faf). The paths come from the environment, see osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("lobby flow gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --lobby-flow-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[lobbyflow\\][^\n]*" evidence "${all}")
foreach(line IN LISTS evidence)
    message(STATUS "lobby flow gate (${PROFILE}): ${line}")
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "lobby flow gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} --lobby-flow-test")
endif()

# Without this line the test has not run.
if(NOT evidence)
    message(FATAL_ERROR
        "lobby flow gate (${PROFILE}) exited 0 but printed no [lobbyflow] "
        "evidence line — the run never reached the probe, so nothing was "
        "asserted.")
endif()

# And it says 0.
string(REGEX MATCH "\\[lobbyflow\\] pre-UI UpdateGame warnings = 0 " saw "${all}")
if(NOT saw)
    message(FATAL_ERROR
        "lobby flow gate (${PROFILE}): the pre-UI UpdateGame warning count was "
        "not 0. Put the synchronous BroadcastData loopback back and this gate "
        "reports 30.")
endif()

# CreateTimer is there and works. It is a function of FAF's own scripts, which the lobby needs.
string(REGEX MATCH "\\[createtimer\\] RESULT: type=function roundtrip=true" ct_saw "${all}")
if(NOT ct_saw)
    message(FATAL_ERROR
        "lobby flow gate (${PROFILE}): the CreateTimer probe did not "
        "report type=function roundtrip=true. CreateTimer comes from shipped "
        "FAF Lua (system/utils.lua via globalInit's doscript), not from the "
        "engine — if this fails, globalInit's doscript chain or CurrentTime "
        "broke, NOT a missing binding.")
endif()
