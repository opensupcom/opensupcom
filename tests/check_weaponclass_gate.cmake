# `--weaponclass-test`: weapons and deaths, thirteen parts, each at a place of its own with more
# than the longest range in between.
#   deathnuke       a commander's death kills units nearby, and costs buildings what the blueprint and the armour in the game's files say
#   beam, pd        a point defence with a beam and one with shells hit
#   cargo           a transport that is killed takes its cargo along; that there was some is checked first
#   unload          and an ordinary unloading does not
#   structdmg       buildings take damage
#   victimprobe     the same gun at the same range against three kinds of target
#   cloak           a unit with a cloak switches it on, and one without does not
#   aircrash        an aircraft that falls damages what it falls on
#   aircrash-water  and also comes to its end in water
#   stun-fired      a Medusa's grenade stuns
#   stun-move       a stunned unit stops, keeps its order and goes on
#   stun-fire       a stunned weapon stops and goes on
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("weapon-class gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --weaponclass-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

set(repro
    "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
    "    --map /maps/SCMP_009/SCMP_009_scenario.lua --weaponclass-test --ticks 10")

# The results of the parts. The last line has no colon and is not one of them.
string(REGEX MATCHALL "\\[PASS\\] [a-z0-9-]+:" pass_raw "${all}")
string(REGEX MATCHALL "\\[FAIL\\] [a-z0-9-]+:" fail_raw "${all}")
set(got_pass "")
foreach(l IN LISTS pass_raw)
    string(REGEX REPLACE "^\\[PASS\\] (.*):$" "\\1" l "${l}")
    list(APPEND got_pass "${l}")
endforeach()
set(got_fail "")
foreach(l IN LISTS fail_raw)
    string(REGEX REPLACE "^\\[FAIL\\] (.*):$" "\\1" l "${l}")
    list(APPEND got_fail "${l}")
endforeach()
list(SORT got_pass)
list(SORT got_fail)
string(REPLACE ";" ", " got_pass_msg "${got_pass}")
string(REPLACE ";" ", " got_fail_msg "${got_fail}")
message(STATUS "weapon-class gate (${PROFILE}):\n  PASS: ${got_pass_msg}\n"
               "  FAIL (pinned, see this file's header): ${got_fail_msg}")

if(PROFILE STREQUAL "faf")
    set(want_pass
        "aircrash" "aircrash-water" "beam" "cargo" "cloak" "deathnuke"
        "pd" "structdmg" "stun-fire" "stun-fired"
        "stun-move" "unload" "victimprobe")
    set(want_fail "")
    set(want_pinned "")
else()
    # All of them pass, in both games.
    set(want_pass
        "aircrash" "aircrash-water" "beam" "cargo" "cloak" "deathnuke"
        "pd" "structdmg" "stun-fire" "stun-fired"
        "stun-move" "unload" "victimprobe")
    set(want_fail "")
    set(want_pinned "")
endif()
list(SORT want_pass)
list(SORT want_fail)

if(NOT got_pass STREQUAL want_pass)
    string(REPLACE ";" ", " want_pass_msg "${want_pass}")
    message(FATAL_ERROR
        "weapon-class gate (${PROFILE}): the set of PASSING phases moved.\n"
        "  expected: ${want_pass_msg}\n"
        "  measured: ${got_pass_msg}\n"
        "A phase that gained a pass is good news and still fails here — move "
        "its label from want_fail to want_pass in this file. A phase that lost "
        "one is a regression.\n"
        "Reproduce:\n${repro}")
endif()

if(NOT got_fail STREQUAL want_fail)
    string(REPLACE ";" ", " want_fail_msg "${want_fail}")
    message(FATAL_ERROR
        "weapon-class gate (${PROFILE}): the set of FAILING phases moved.\n"
        "  pinned:   ${want_fail_msg}\n"
        "  measured: ${got_fail_msg}\n"
        "Reproduce:\n${repro}")
endif()

# If one is known to fail it has to fail with its own message.
foreach(needle IN LISTS want_pinned)
    string(FIND "${all}" "${needle}" pos)
    if(pos EQUAL -1)
        message(FATAL_ERROR
            "weapon-class gate (${PROFILE}): a pinned failure is failing for a "
            "different reason — '${needle}' is not in this output.\n"
            "Reproduce:\n${repro}")
    endif()
endforeach()

# The last line and the exit code have to agree with that.
if(want_fail STREQUAL "")
    set(want_aggregate "\\[PASS\\] weapon-class gates")
    set(want_rc 0)
else()
    set(want_aggregate "\\[FAIL\\] weapon-class gates")
    set(want_rc 1)
endif()
if(NOT all MATCHES "${want_aggregate}")
    message(FATAL_ERROR
        "weapon-class gate (${PROFILE}): no aggregate verdict, or the aggregate "
        "disagrees with the phase pins above (engine exit ${rc}, expected "
        "${want_rc}).\n"
        "Reproduce:\n${repro}")
endif()
if(NOT rc EQUAL want_rc)
    message(FATAL_ERROR
        "weapon-class gate (${PROFILE}): engine exit ${rc}, expected "
        "${want_rc} for this profile's pin set. The exit code is the gate's "
        "own `failures` counter and must move with the phases.\n"
        "Reproduce:\n${repro}")
endif()

# The count of aircraft that died is there, also when it is 0.
if(NOT all MATCHES "\\[gate\\] air deaths \\(how many did not fall")
    message(FATAL_ERROR
        "weapon-class gate (${PROFILE}): the count of aircraft that died was never "
        "printed — the run did not reach the end of the gate.\n"
        "Reproduce:\n${repro}")
endif()
