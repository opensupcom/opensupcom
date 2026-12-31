# `--artillery-test`: every artillery piece of the game hits. Each fires at a building without weapons, from a place of its own on an empty map without props.
# For that everything has to be right at once: the angle, gravity, the ground, the target's box,
# and reloading.
# The places are searched for: both ends on the map and dry, with the ground between them below
# the straight line, and level enough under the gun that its muzzle is not in a slope. If there
# is none at 60 % of the range, a shorter distance is taken; the log has it.
# With shells that break into others (xab2307) every part has to have called its OnImpact, so
# that a chain that is broken is told from one that misses.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("artillery gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --artillery-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[arty\\][^\n]*" evidence "${all}")
if(evidence)
    string(REPLACE ";" "\n  " evidence_msg "${evidence}")
    message(STATUS "artillery gate (${PROFILE}):\n  ${evidence_msg}")
endif()

set(repro
    "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
    "    --map /maps/SCMP_009/SCMP_009_scenario.lua --artillery-test --ticks 10")

# First how many there are.
if(NOT all MATCHES "\\[arty\\] discovered ([0-9]+) artillery blueprints")
    message(FATAL_ERROR
        "artillery gate (${PROFILE}): no blueprint census line (engine exit "
        "${rc}) — the gate did not reach discovery.\n"
        "Reproduce:\n${repro}")
endif()
set(discovered "${CMAKE_MATCH_1}")
if(discovered LESS 1)
    message(FATAL_ERROR
        "artillery gate (${PROFILE}): 0 artillery blueprints discovered — every "
        "assertion below would be vacuous.\n"
        "Reproduce:\n${repro}")
endif()

# Each of them has to have been tried. One without a place would look like one that hits.
if(NOT all MATCHES
       "\\[arty\\] asserted ([0-9]+) of ([0-9]+) discovered subjects \\(([0-9]+) skipped for want of a site\\), ([0-9]+) failed")
    message(FATAL_ERROR
        "artillery gate (${PROFILE}): no aggregate census line (engine exit "
        "${rc}). Without it a run that asserted one subject looks like a run "
        "that asserted all of them.\n"
        "Reproduce:\n${repro}")
endif()
set(asserted "${CMAKE_MATCH_1}")
set(census   "${CMAKE_MATCH_2}")
set(skipped  "${CMAKE_MATCH_3}")
set(n_fail   "${CMAKE_MATCH_4}")
message(STATUS "artillery gate (${PROFILE}): asserted ${asserted} of "
               "${census} discovered, ${skipped} skipped, ${n_fail} failed")

if(NOT skipped EQUAL 0)
    message(FATAL_ERROR
        "artillery gate (${PROFILE}): ${skipped} of ${census} subjects were "
        "SKIPPED for want of a shooter/target pair on this map. A skip is not a "
        "pass — either the map changed or the site search did.\n"
        "Reproduce:\n${repro}")
endif()
if(NOT asserted EQUAL census)
    message(FATAL_ERROR
        "artillery gate (${PROFILE}): ${asserted} of ${census} discovered "
        "subjects were asserted. The census must cover everything it "
        "discovers.\n"
        "Reproduce:\n${repro}")
endif()

# The original has 15 of them, and no version of FAF has taken one away.
if(discovered LESS 15)
    message(FATAL_ERROR
        "artillery gate (${PROFILE}): only ${discovered} artillery blueprints "
        "discovered. Read the `[arty] subjects` line above.\n"
        "Reproduce:\n${repro}")
endif()

# Every shot has to come as near as the blueprint promises: FiringRandomness at that range,
# and DamageRadius. The program works both out from the blueprint.
set(not_asked "")
if(PROFILE STREQUAL "faf")
    set(not_asked uel0401)
endif()
set(relation_violations "")
set(held 0)
foreach(arty_line ${evidence})
    if(arty_line MATCHES "^\\[arty\\] ([a-z0-9]+) \\([A-Z0-9]+\\) firedTicks=[0-9]+ .*closest=(-?[0-9.]+) bound=([0-9.]+)")
        set(arty_unit "${CMAKE_MATCH_1}")
        set(arty_closest "${CMAKE_MATCH_2}")
        set(arty_bound "${CMAKE_MATCH_3}")
        math(EXPR held "${held} + 1")
        if(NOT arty_unit IN_LIST not_asked
           AND NOT arty_closest LESS 0
           AND NOT arty_closest LESS_EQUAL arty_bound)
            string(APPEND relation_violations
                   "\n  ${arty_unit}: closest ${arty_closest} > "
                   "authored bound ${arty_bound}")
        endif()
    endif()
endforeach()
if(NOT held EQUAL discovered)
    message(FATAL_ERROR
        "artillery gate (${PROFILE}): only ${held} of ${discovered} say how near they came.\n"
        "Reproduce:\n${repro}")
endif()
if(NOT relation_violations STREQUAL "")
    message(FATAL_ERROR
        "artillery gate (${PROFILE}): the accuracy relation is violated — "
        "a shot chain never got inside its authored scatter envelope "
        "although the damage was enough. A shell that is aimed "
        "for one speed and flies at another does this:${relation_violations}\n"
        "Reproduce:\n${repro}")
endif()

# All of them hit.
if(NOT n_fail EQUAL 0 OR NOT all MATCHES "\\[PASS\\] artillery gates")
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "artillery gate (${PROFILE}): ${n_fail} of ${discovered} subjects failed "
        "(engine exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n${repro}")
endif()

# No gun stands where the ground rises into it: footprintRise is no more than its SizeY.
string(REGEX MATCH
    "\\[arty\\] fixture audit: ([0-9]+) of ([0-9]+) subjects stand with the terrain below their hull top"
    _audit_match "${all}")
set(_audit_ok "")
set(_audit_den "")
if(_audit_match)
    set(_audit_ok "${CMAKE_MATCH_1}")
    set(_audit_den "${CMAKE_MATCH_2}")
endif()
if(NOT _audit_match OR NOT _audit_ok EQUAL _audit_den)
    message(FATAL_ERROR
        "artillery gate (${PROFILE}): the fixture audit is missing "
        "or disagrees ('${_audit_match}') — every subject must stand with "
        "the terrain below its hull top (footprintRise <= sizeY). Without "
        "it uel0401 can be handed a site that pre-kills its "
        "shells and read as an engine failure.\n"
        "Reproduce:\n${repro}")
endif()

if(PROFILE STREQUAL "faf")
    # xab2307 hits from afar. Its scripts divide by 10 * GetCurrentSpeed(), which is a speed per
    # tick. And uel0401 does some damage: on a slope its muzzle would be below the ground, and the
    # shell would end there, as in retail.
    foreach(gun xab2307 uel0401)
        if(NOT all MATCHES
               "\\[PASS\\] artillery ${gun} \\(EXP\\): [1-9][0-9]* damage delivered over [0-9]+ ogrids")
            message(FATAL_ERROR
                "artillery gate (faf): ${gun} no longer delivers damage. "
                "Read the [arty] lines above.\n"
                "Reproduce:\n${repro}")
        endif()
    endforeach()

    # And all three kinds of the shells of xab2307 have called their OnImpact, as many as have hit
    # something.
    # A pattern has to be one literal in CMake, and MATCHES in an if() overwrites
    # CMAKE_MATCH_<n>, so these are copied first.
    foreach(gen aiffragmentationsensorshell01 aiffragmentationsensorshell02
                aiffragmentationsensorshell03)
        string(REGEX MATCH
            "${gen}_proj\\.bp:created=[0-9]+ impactEvents=([0-9]+) callableOnImpact=([0-9]+) handled=([0-9]+)"
            _census_match "${all}")
        set(_census_events "")
        set(_census_callable "")
        set(_census_handled "")
        if(_census_match)
            set(_census_events "${CMAKE_MATCH_1}")
            set(_census_callable "${CMAKE_MATCH_2}")
            set(_census_handled "${CMAKE_MATCH_3}")
        endif()
        if(NOT _census_match
           OR NOT _census_events EQUAL _census_callable
           OR NOT _census_callable EQUAL _census_handled)
            message(FATAL_ERROR
                "artillery gate (faf): xab2307's "
                "${gen} generation is missing from the census or its "
                "counters disagree — every impacted fragment must have a "
                "callable OnImpact that ran (impactEvents == "
                "callableOnImpact == handled). The "
                "sum of the damage does not show it. "
                "Read the frag-census line above.\n"
                "Reproduce:\n${repro}")
        endif()
    endforeach()
endif()
