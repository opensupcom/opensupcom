# `--acuupgrade-test`: the upgrades of a commander.
#   A  they are in the panel
#   B  one that is ordered is finished
#   C  the commander can build more then
#   D  the scripts hear when another army is watched
#   E  the avatars are drawn anew after that without an error
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("acu upgrade gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --acuupgrade-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[acuupgrade\\][^\n]*" evidence "${all}")
foreach(line IN LISTS evidence)
    message(STATUS "acu upgrade gate (${PROFILE}): ${line}")
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "acu upgrade gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --acuupgrade-test")
endif()

# Without a line the test has not run, whatever the exit code says.
if(NOT evidence)
    message(FATAL_ERROR
        "acu upgrade gate (${PROFILE}) exited 0 but printed no [acuupgrade] "
        "evidence line — the run never reached the probe, so nothing was "
        "asserted.")
endif()

# Every part, in both games:
#   E1    UnitData has an entry that is `false`
#   E2    the change of army goes on past it
#   E3    `faction` is there for an army that exists
#   E4 D  AvatarUpdate is among the functions of the beat
#   E4 A  without the sync table it does raise an error
#   E4 B  with it, none from the first beat on
foreach(part A B C D E1 E2 E3 "E4 D" "E4 A" "E4 B")
    string(REGEX MATCH "\\[acuupgrade\\] ${part}:" saw "${all}")
    if(NOT saw)
        message(FATAL_ERROR
            "acu upgrade gate (${PROFILE}) exited 0 without running part "
            "${part} — that layer was never measured.")
    endif()
endforeach()
