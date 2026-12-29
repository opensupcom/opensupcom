# `--artillery-test`: every artillery piece of the game hits, 16 in FAF and 15 in vanilla. Each
# fires at a building without weapons, from a place of its own on an empty map without props.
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

if(PROFILE STREQUAL "faf")
    if(NOT discovered EQUAL 16)
        message(FATAL_ERROR
            "artillery gate (faf): ${discovered} artillery blueprints "
            "discovered, pinned at 16. Read the "
            "`[arty] subjects` line above, and if the new list is right "
            "change the number here.\n"
            "Reproduce:\n${repro}")
    endif()

    # Every shot has to come as near as the blueprint promises: FiringRandomness at that range,
    # and DamageRadius. The program works both out from the blueprint.
    set(arty_pinned_faf uel0401)
    set(relation_violations "")
    foreach(arty_line ${evidence})
        if(arty_line MATCHES "^\[arty\] ([a-z0-9]+) \([A-Z0-9]+\) firedTicks=[0-9]+ .*closest=(-?[0-9.]+) bound=([0-9.]+)")
            set(arty_unit "${CMAKE_MATCH_1}")
            set(arty_closest "${CMAKE_MATCH_2}")
            set(arty_bound "${CMAKE_MATCH_3}")
            list(FIND arty_pinned_faf "${arty_unit}" _pinned)
            if(_pinned EQUAL -1
               AND NOT arty_closest LESS 0
               AND NOT arty_closest LESS_EQUAL arty_bound)
                string(APPEND relation_violations
                       "\n  ${arty_unit}: closest ${arty_closest} > "
                       "authored bound ${arty_bound}")
            endif()
        endif()
    endforeach()
    if(NOT relation_violations STREQUAL "")
        message(FATAL_ERROR
            "artillery gate (faf): the accuracy relation is violated — "
            "a shot chain never got inside its authored scatter envelope "
            "although the damage was enough. A shell that is aimed "
            "for one speed and flies at another does this:${relation_violations}\n"
            "Reproduce:\n${repro}")
    endif()

    # Which FAF it is, by the program's own words.
    set(corpus "")
    if(all MATCHES "game tree: [^\n]*units\\.nx2 ([0-9]+) bytes")
        set(nx2 "${CMAKE_MATCH_1}")
        if(nx2 STREQUAL "109577686")
            set(corpus "faf@3836")
        elseif(nx2 STREQUAL "49716709")
            set(corpus "faf@nx2-49716709")
        endif()
    endif()
    if(corpus STREQUAL "")
        message(FATAL_ERROR
            "artillery gate (faf): could not identify the mounted FAF corpus "
            "from the engine's `game tree:` line, so there is no expected set "
            "to compare against. An UNRECOGNISED tree must not adopt another "
            "tree's pin — that is how a gate reads green while measuring "
            "something nobody has ever looked at. Add the tree's units.nx2 "
            "size and its expected failures here, deliberately.\n"
            "Reproduce:\n${repro}")
    endif()

    # How many may fail with this version. Written out for each, because CMake would cut a list
    # at every semicolon.
    if(corpus STREQUAL "faf@3836")
        set(expected_n 0)
        set(expected_desc "none — native averaged projectile integration, prop-free lane (old urb2303 miss included trees)")
    else()
        # The older version. None may fail.
        set(expected_n 0)
        set(expected_desc "none")
    endif()

    if(NOT n_fail EQUAL ${expected_n})
        string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
        string(REPLACE ";" "\n  " fails "${fails}")
        message(FATAL_ERROR
            "artillery gate (faf, corpus ${corpus}): ${n_fail} of 16 subjects "
            "failed, pinned at ${expected_n} (${expected_desc}). If this is "
            "fewer, one of them is FIXED — move it out of the pinned block "
            "below, which will go red first, and that is the point.\n  "
            "${fails}\n"
            "Reproduce:\n${repro}")
    endif()

    # By the number that is expected.
    if(expected_n EQUAL 0)
        if(NOT all MATCHES "\\[PASS\\] artillery gates")
            message(FATAL_ERROR
                "artillery gate (faf, corpus ${corpus}): pinned at zero "
                "failures but the aggregate PASS line is missing (engine "
                "exit ${rc}).\n"
                "Reproduce:\n${repro}")
        endif()
    else()
        if(NOT all MATCHES "\\[FAIL\\] artillery gates \\(${expected_n} failures\\)")
            message(FATAL_ERROR
                "artillery gate (faf, corpus ${corpus}): the aggregate line does "
                "not report exactly ${expected_n} failures (engine exit ${rc}).\n"
                "Reproduce:\n${repro}")
        endif()
    endif()

    # xab2307 hits. Its scripts divide by 10 * GetCurrentSpeed(), which is a speed per tick.
    if(corpus STREQUAL "faf@3836")
        if(NOT all MATCHES
               "\\[PASS\\] artillery xab2307 \\(EXP\\): [0-9]+ damage delivered over 928 ogrids on a high arc")
            message(FATAL_ERROR
                "artillery gate (faf, corpus ${corpus}): "
                "xab2307 no longer delivers damage over 928 "
                "ogrids on the current tree. The frag-census line above "
                "should read shell02 156/156 and shell03 936/900.\n"
                "Reproduce:\n${repro}")
        endif()

        # And all three kinds of its shells have called their OnImpact, as many as have hit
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
                    "artillery gate (faf, corpus ${corpus}): xab2307's "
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

    if(corpus STREQUAL "faf@3836")
        # uel0401 does some damage. On a slope its muzzle would be below the ground, and the
        # shell would end there, as in retail.
        if(NOT all MATCHES
               "\\[PASS\\] artillery uel0401 \\(EXP\\): [1-9][0-9]* damage delivered over [0-9]+ ogrids")
            message(FATAL_ERROR
                "artillery gate (faf, corpus ${corpus}): "
                "uel0401 no longer delivers damage from a site whose "
                "terrain stays below its hull top. Either the fixture audit "
                "regressed or the chain broke; read the [arty] lines above.\n"
                "Reproduce:\n${repro}")
        endif()
    else()
        # The older version again: nothing more to check.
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
            "it the uel0401 phase can be handed a site that pre-kills its "
            "shells and read as an engine failure.\n"
            "Reproduce:\n${repro}")
    endif()
else()
    if(NOT discovered EQUAL 15)
        message(FATAL_ERROR
            "artillery gate (vanilla): ${discovered} artillery blueprints "
            "discovered, pinned at 15. THE SUBJECT SET HAS MOVED — read the "
            "`[arty] subjects` roster above and re-pin deliberately.\n"
            "Reproduce:\n${repro}")
    endif()
    # As above: every shot comes as near as it should.
    set(relation_violations "")
    foreach(arty_line ${evidence})
        if(arty_line MATCHES "^\[arty\] ([a-z0-9]+) \([A-Z0-9]+\) firedTicks=[0-9]+ .*closest=(-?[0-9.]+) bound=([0-9.]+)")
            set(arty_unit "${CMAKE_MATCH_1}")
            set(arty_closest "${CMAKE_MATCH_2}")
            set(arty_bound "${CMAKE_MATCH_3}")
            if(NOT arty_closest LESS 0
               AND NOT arty_closest LESS_EQUAL arty_bound)
                string(APPEND relation_violations
                       "\n  ${arty_unit}: closest ${arty_closest} > "
                       "authored bound ${arty_bound}")
            endif()
        endif()
    endforeach()
    if(NOT relation_violations STREQUAL "")
        message(FATAL_ERROR
            "artillery gate (vanilla): the accuracy relation is "
            "violated — a shot chain never got inside its authored scatter "
            "envelope although the damage was enough:"
            "${relation_violations}\nReproduce:\n${repro}")
    endif()

    # All of vanilla's hit.
    if(NOT n_fail EQUAL 0)
        string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
        string(REPLACE ";" "\n  " fails "${fails}")
        message(FATAL_ERROR
            "artillery gate (vanilla): ${n_fail} of 15 subjects failed.\n"
            "  ${fails}\nReproduce:\n${repro}")
    endif()
    # As above: no gun stands where the ground rises into it.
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
            "artillery gate (vanilla): the fixture audit is missing or "
            "disagrees ('${_audit_match}') — every subject must stand with the "
            "terrain below its hull top (footprintRise <= sizeY).\n"
            "Reproduce:\n${repro}")
    endif()
    if(NOT all MATCHES "\\[PASS\\] artillery gates")
        message(FATAL_ERROR
            "artillery gate (vanilla): the aggregate PASS line is missing "
            "(engine exit ${rc}).\n"
            "Reproduce:\n${repro}")
    endif()
endif()
