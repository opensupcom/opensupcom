# `--buildrestrict-test`: what an army may not build is not in the panel and is not built.
#   A  a restriction by a category works, and works again when it is taken back
#   B  FAF: a factory can become a support factory only when there is a headquarters. Vanilla has none
#   C, E  FAF only
#   D  what a commander is offered, and what not
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("build restriction gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --buildrestrict-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[buildrestrict\\][^\n]*" evidence "${all}")
foreach(line IN LISTS evidence)
    message(STATUS "build restriction gate (${PROFILE}): ${line}")
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "build restriction gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --buildrestrict-test")
endif()

# Without a line the test has not run.
if(NOT evidence)
    message(FATAL_ERROR
        "build restriction gate (${PROFILE}) exited 0 but printed no "
        "[buildrestrict] evidence line — the run never reached the probe, so "
        "nothing was asserted.")
endif()

# A and D run in both games.
foreach(part A D)
    string(REGEX MATCH "\\[buildrestrict\\] ${part}:" saw "${all}")
    if(NOT saw)
        message(FATAL_ERROR
            "build restriction gate (${PROFILE}) exited 0 without running part "
            "${part} — that layer was never measured.")
    endif()
endforeach()

# D by its numbers: all that has to be offered is, and nothing of what must not be, out of more
# than 0.
string(REGEX MATCH
    "a FRESH uel0001 is offered ([0-9]+) unit\\(s\\)\\; ([0-9]+) of ([0-9]+) that BUILTBYCOMMANDER\\*UEF - gated names, and ([0-9]+) of ([0-9]+) that the gate forbids"
    d_counts "${all}")
if(NOT d_counts)
    message(FATAL_ERROR
        "build restriction gate (${PROFILE}): part D printed no census line, "
        "so neither direction of the ACU tech gate was measured.")
endif()
set(d_have    "${CMAKE_MATCH_2}")
set(d_want    "${CMAKE_MATCH_3}")
set(d_leaked  "${CMAKE_MATCH_4}")
set(d_gated   "${CMAKE_MATCH_5}")
message(STATUS "build restriction gate (${PROFILE}): ACU offered "
               "${d_have}/${d_want} required, ${d_leaked}/${d_gated} forbidden")
if(d_want LESS 1 OR d_gated LESS 1)
    message(FATAL_ERROR
        "build restriction gate (${PROFILE}): part D's denominators are "
        "${d_want} must-offer and ${d_gated} forbidden — a zero on either "
        "makes the assertion vacuous.")
endif()
if(NOT d_have EQUAL d_want)
    message(FATAL_ERROR
        "build restriction gate (${PROFILE}): the commander is offered only "
        "${d_have} of the ${d_want} units it must be — OVER-restricted.")
endif()
if(NOT d_leaked EQUAL 0)
    message(FATAL_ERROR
        "build restriction gate (${PROFILE}): ${d_leaked} of ${d_gated} "
        "restricted units reached the panel — UNDER-restricted.")
endif()
