# `--destroyvfx-test`: Entity:Destroy() makes no explosion. In retail it only marks the unit and
# puts it into a list (exe 0x00698510, 0x00680580); what is seen when a unit dies is made by the
# scripts.
# Counted while SCMP_009 is loaded, because its script turns 43 units into wrecks in that way.
# In FAF 29 at once, and 14 after their animation; so it goes on for 100 ticks more. The number
# must not be lower, or 0 explosions would say nothing.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("destroy-vfx gate (${PROFILE})" "${FA_PATH}" "${INIT}")

if(PROFILE STREQUAL "faf")
    set(min_teardowns 29)
else()
    set(min_teardowns 43)
endif()

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --destroyvfx-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

set(repro
    "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
    "    --map /maps/SCMP_009/SCMP_009_scenario.lua --destroyvfx-test")

# By the numbers and not by the program's own result.
if(NOT all MATCHES
   "\\[destroyvfx\\] map load \\([^)]*\\): unitTeardowns=([0-9]+) \\(destroyedWithoutBeingKilled=([0-9]+)[^)]*\\) engineDeathEvents=([0-9]+)")
    message(FATAL_ERROR
        "destroy-vfx gate (${PROFILE}): the [destroyvfx] measurement line never "
        "printed, so nothing was measured (engine exit ${rc}).\n"
        "Reproduce:\n${repro}")
endif()
set(teardowns "${CMAKE_MATCH_1}")
set(unkilled  "${CMAKE_MATCH_2}")
set(events    "${CMAKE_MATCH_3}")

message(STATUS "destroy-vfx gate (${PROFILE}): unitTeardowns=${teardowns} "
               "destroyedWithoutBeingKilled=${unkilled} "
               "engineDeathEvents=${events} (floor ${min_teardowns})")

if(teardowns LESS min_teardowns)
    message(FATAL_ERROR
        "destroy-vfx gate (${PROFILE}): only ${teardowns} unit teardown(s) "
        "during the map load, against a measured floor of ${min_teardowns}. "
        "The WRECKAGE group of SCMP_009 has 43 units and the shipped scenario "
        "Lua converts them through Entity:Destroy; a smaller number means this "
        "gate's 'engine invented ${events} explosions' verdict is being read "
        "over a population that is not there.\n"
        "Reproduce:\n${repro}")
endif()

if(NOT events EQUAL 0)
    message(FATAL_ERROR
        "destroy-vfx gate (${PROFILE}): the engine raised ${events} death "
        "event(s) over ${teardowns} unit teardown(s) at map load. Retail's "
        "Entity:Destroy draws nothing — see this file's header for the two "
        "PROVEN extents. Presentation on death belongs to the shipped Lua.\n"
        "Reproduce:\n${repro}")
endif()

# The 100 ticks have run. Copied at once, because the next MATCHES overwrites CMAKE_MATCH_*.
if(NOT all MATCHES
   "\\[destroyvfx\\] after ([0-9]+) settling ticks: unitTeardowns=([0-9]+) \\(\\+([0-9]+) since load\\) engineDeathEvents=([0-9]+)")
    message(FATAL_ERROR
        "destroy-vfx gate (${PROFILE}): the settling measurement never printed, "
        "so only the map load was checked (engine exit ${rc}).\n"
        "Reproduce:\n${repro}")
endif()
set(settle_ticks     "${CMAKE_MATCH_1}")
set(teardowns_after  "${CMAKE_MATCH_2}")
set(teardowns_delta  "${CMAKE_MATCH_3}")
set(events_after     "${CMAKE_MATCH_4}")
message(STATUS "destroy-vfx gate (${PROFILE}): after ${settle_ticks} settling "
               "ticks unitTeardowns=${teardowns_after} (+${teardowns_delta}) "
               "engineDeathEvents=${events_after}")
if(NOT events_after EQUAL 0)
    message(FATAL_ERROR
        "destroy-vfx gate (${PROFILE}): ${events_after} death event(s) by tick "
        "${settle_ticks}. The load raised ${events}, so this is an emission on "
        "a LATER Entity:Destroy — the same call site, the same answer.\n"
        "Reproduce:\n${repro}")
endif()

# And the program's own result agrees.
if(NOT all MATCHES "\\[PASS\\] destroyvfx:")
    message(FATAL_ERROR
        "destroy-vfx gate (${PROFILE}): the numbers pass but the engine did "
        "not print its own [PASS] destroyvfx verdict (exit ${rc}).\n"
        "Reproduce:\n${repro}")
endif()

if(NOT rc EQUAL 0)
    message(FATAL_ERROR
        "destroy-vfx gate (${PROFILE}): engine exited ${rc} while every "
        "assertion above passed — something else in the run failed.\n"
        "Reproduce:\n${repro}")
endif()
