# `--vision-test`: what an army sees.
#   A  the radius in the blueprint is the radius on the grid: light just inside, dark just outside
#   B  the grid follows the unit, and what was seen stays known
#   C  radar, vision and omni are apart, and so are never seen, seen, and in sight
#   D  a VizMarker lights the place for its army and its allies and nobody else, goes out when its time is over, and can change its army
#   E  a sensor shell lights where it comes down
#   F  what an alliance with the civilians changes beside that, and SetAllianceOneWay
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("vision gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --vision-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

# The numbers are logged in any case.
foreach(key "CENSUS:" "RESULT:" "A: " "B: " "C: ")
    string(REGEX MATCH "\\[vision\\] ${key}[^\n]*" line "${all}")
    if(line)
        message(STATUS "vision gate (${PROFILE}): ${line}")
    endif()
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "vision gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --vision-test")
endif()

# Both numbers, so that a part that does not run is noticed as well.
string(REGEX MATCH "vision test: ([0-9]+)/([0-9]+) passed" tally "${all}")
if(NOT tally)
    message(FATAL_ERROR
        "vision gate (${PROFILE}) exited 0 but printed no tally — the run "
        "never reached the probe, so nothing was asserted.")
endif()
# 45 checks.
if(NOT CMAKE_MATCH_1 EQUAL 45 OR NOT CMAKE_MATCH_1 EQUAL CMAKE_MATCH_2)
    message(FATAL_ERROR
        "vision gate (${PROFILE}) tally is '${tally}' — expected 'vision "
        "test: 45/45 passed'. A shrunken or failing tally is a failure, not "
        "a skip.")
endif()
