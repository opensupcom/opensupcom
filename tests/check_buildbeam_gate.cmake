# `--buildbeam-test`: the beams of building end with it. The scripts make them in OnStartBuild
# and take them away in OnStopBuild, so the engine has to call each once. While something is
# built there are beams, and soon afterwards none: built by an engineer, by a factory, with a
# helper, given up halfway, and repaired. Garbage is collected in the middle, because the
# scripts hold their beams weakly.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("buildbeam gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env OSC_BEAM_TRACE=1 "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --buildbeam-test
            --ticks 0
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

# OSC_BUILDBEAM_* choose the faction, the commander, and who helps.
set(trace_variant "$ENV{OSC_BUILDBEAM_FACTION}-$ENV{OSC_BUILDBEAM_COMMANDER}-$ENV{OSC_BUILDBEAM_ASSIST_STRUCTURE}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/buildbeam-trace-${PROFILE}-${trace_variant}.log" "${all}")
string(REGEX MATCHALL "\\[beam-owner\\] create[^\n]*" trace_creates "${all}")
list(LENGTH trace_creates trace_count)
string(REGEX MATCHALL "\\[beam-owner\\] create[^\n]*task=UNRESOLVED" trace_unknown "${all}")
list(LENGTH trace_unknown unknown_count)
if(trace_count EQUAL 0 OR NOT unknown_count EQUAL 0
   OR NOT all MATCHES "\\[beam-owner\\] Destroy tick="
   OR NOT all MATCHES "\\[beam-owner\\] end tick=")
    message(FATAL_ERROR "beam owner trace (${PROFILE}/${trace_variant}): ${trace_count} creates, ${unknown_count} unresolved; require a nonempty fully attributed fixture plus end/Destroy stacks")
endif()
message(STATUS "beam owner trace (${PROFILE}/${trace_variant}): ${trace_count}/${trace_count} creates attributed, end and Destroy observed")

# The numbers, for whoever reads a failure.
string(REGEX MATCHALL "\\[beam\\][^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "buildbeam gate (${PROFILE}):\n  ${evidence_msg}")
endif()

string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
if(fails)
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "buildbeam gate FAILED on ${PROFILE} (engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --buildbeam-test --ticks 0")
endif()

# There were beams at all.
if(NOT all MATCHES "\\[beam\\] post-completion: OnStartBuild=[0-9]+ OnStopBuild=[0-9]+ live_beams=[0-9]+ ")
    message(FATAL_ERROR
        "buildbeam gate (${PROFILE}) never reported the post-completion tally "
        "(engine exit ${rc}); a test that stopped before the verdict is as bad "
        "as one that failed.")
endif()

# The full number, because a part that does not run would not be noticed otherwise.
if(NOT all MATCHES "Beam test: 22/22 passed" OR NOT rc EQUAL 0)
    message(FATAL_ERROR
        "buildbeam gate (${PROFILE}) did not report 22/22 (engine exit ${rc}); "
        "a test that stopped being run is as bad as one that failed.")
endif()
