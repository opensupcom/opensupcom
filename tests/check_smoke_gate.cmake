# `--smoke-test`: three things in one run.
#   B5     every blueprint is found by its name
#   B10    a unit inside a new building walks out of it; and 200 orders to a place that cannot be reached make no more than one search in ten ticks
#   B7b.1  no unit ever stands on the ground of a building
#   B7b.2  six units in one place push each other apart by no more in one tick than retail's rule allows (Moho 0x10297480: 0.2 * MaxSpeed)
#   B7b.3  whether they are apart for good within 200 ticks. Only logged, because retail has no such rule
#   B23.1  no generator for land on water
#   B23.2  but on land
#   B23.3  the order itself is dropped, not only shown in red
#   B23.4  a good order does build it
#   B23.5  no second one on top of it
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("smoke gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --smoke-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[(PASS|FAIL)\\] (B7b[^ :]*|B10|B23\\.[0-9])[^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "smoke gate (${PROFILE}):\n  ${evidence_msg}")
endif()
# One text and not a list, because of the semicolons.
set(repro
    "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} --map /maps/SCMP_009/SCMP_009_scenario.lua --smoke-test --ticks 10\n  OSC_B7B_TICKS=N changes the run length")

# -- What has to pass --
foreach(needle
        "[PASS] B10: a unit inside a building footprint walks out"
        "[PASS] B10: 200 orders to an unreachable goal"
        "[PASS] B7b.1 building"
        "[PASS] B7b.2 rate"
        "[PASS] B23.1: can_build_at REFUSES land pgen on water"
        "[PASS] B23.2: can_build_at ACCEPTS land pgen on land"
        "[PASS] B23.3: sim REFUSED build on water"
        "[PASS] B23.4: sim ACCEPTED build on land"
        "[PASS] B23.5: sim REFUSED double-stack")
    string(FIND "${all}" "${needle}" pos)
    if(pos EQUAL -1)
        message(FATAL_ERROR
            "smoke gate (${PROFILE}) never printed '${needle}' (engine exit "
            "${rc}).\n"
            "Reproduce:\n${repro}")
    endif()
endforeach()

# On a map without water they would be skipped. This one has some.
if(all MATCHES "\\[SKIP\\] B23")
    message(FATAL_ERROR
        "smoke gate (${PROFILE}): a B23 check SKIPPED (no water cells found on "
        "SCMP_009?). A skip is not a pass.\n"
        "Reproduce:\n${repro}")
endif()

# -- B7b.2 with all its units --
# 15 pairs in one place.
if(NOT all MATCHES "\\[PASS\\] B7b\\.2 rate: separating 15 coincident pairs moved no body more than ([0-9.]+) on the first tick, within the ([0-9.]+) that AddImpulse")
    message(FATAL_ERROR
        "smoke gate (${PROFILE}): B7b.2 did not report 15 coincident pairs "
        "(engine exit ${rc}). Either the fixture is not a coincident stack any "
        "more, in which case B7b.2 measures nothing, or the assertion's shape "
        "has changed.\n"
        "Reproduce:\n${repro}")
endif()
message(STATUS
    "smoke gate (${PROFILE}): B7b.2 largest first-tick body displacement "
    "${CMAKE_MATCH_1} <= allowance ${CMAKE_MATCH_2} (15 pairs).")

# -- B7b.3 is only logged --
# It has to have been measured.
if(all MATCHES "\\[PASS\\] B7b\\.3 separation: [^\n]*settled at tick [0-9]+[^\n]*")
    set(crowd_settled TRUE)
elseif(all MATCHES "\\[FAIL\\] B7b\\.3 separation: 6 coincident units never settled in 200 ticks \\(want [0-9.]+, best overlap [0-9.]+ at tick [0-9]+, final [0-9.]+[^\n]*")
    set(crowd_settled FALSE)
else()
    message(FATAL_ERROR
        "smoke gate (${PROFILE}): B7b.3 printed no verdict with its evidence "
        "(engine exit ${rc}), so the separation gate did not run or its line "
        "has changed shape.\n"
        "Reproduce:\n${repro}")
endif()
message(STATUS "smoke gate (${PROFILE}): measured: ${CMAKE_MATCH_0}")

# -- The exit code --
# It has to say what B7b.3 says.
if((crowd_settled AND NOT rc EQUAL 0) OR (NOT crowd_settled AND rc EQUAL 0))
    message(FATAL_ERROR
        "smoke gate (${PROFILE}): B7b.3 settled=${crowd_settled} but the engine "
        "exited ${rc}. `run_pathfinding_separation_gate` must return "
        "non-zero exactly when it failed, and `main()` must accumulate it with "
        "the B23/B24 gate rather than short-circuiting past it.\n"
        "Reproduce:\n${repro}")
endif()
# And B23 has run all the same.
message(STATUS
    "smoke gate (${PROFILE}): engine exit ${rc} carries the B7b.3 verdict, "
    "and all five B23/B24 assertions ran in the same boot.")

# -- Nothing else has failed --
string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
foreach(line IN LISTS fails)
    if(NOT line MATCHES "^\\[FAIL\\] B7b\\.3 separation")
        message(FATAL_ERROR
            "smoke gate FAILED on ${PROFILE} (engine exit ${rc}): ${line}\n"
            "Reproduce:\n${repro}")
    endif()
endforeach()

# And it has come to its end.
if(NOT all MATCHES "=== Smoke Test Complete ===")
    message(FATAL_ERROR
        "smoke gate (${PROFILE}): the smoke harness never completed (engine "
        "exit ${rc}) — the B5 blueprint-lookup gate did not pass.\n"
        "Reproduce:\n${repro}")
endif()
