# `--flatten-test`: a building with Physics.FlattenSkirt levels the ground under it for good,
# and nothing around it. How it levels is up to the scripts: vanilla to the unit's own height,
# newer FAF to a slope between the four corners (FlattenGradientMapRect).
#   A   the ground was uneven before
#   B   afterwards every corner is on the plane between the four outer ones
#   B2  and something has changed
#   C   two ogrids further out nothing has
#   D   which of the two ways it was
#   E   a building over the edge of the map: FAF's script then divides by 0, and the ground there gets the greatest height, as in retail (exe 0x00477e94)
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("flatten gate (${PROFILE})" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --flatten-test
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[flatten\\][^\n]*" evidence "${all}")
foreach(line IN LISTS evidence)
    message(STATUS "flatten gate (${PROFILE}): ${line}")
endforeach()

if(NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${all}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "flatten gate FAILED on ${PROFILE} (exit ${rc}).\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --flatten-test")
endif()

# Without a line the test has not run.
if(NOT evidence)
    message(FATAL_ERROR
        "flatten gate (${PROFILE}) exited 0 but printed no [flatten] "
        "evidence line — the run never reached the probe.")
endif()

# As many as there are. How many that is depends on the blueprint.
string(REGEX MATCH
    "\\[flatten\\] B: ([0-9]+)/([0-9]+) skirt vertices lie on" saw_b "${all}")
if(NOT saw_b)
    message(FATAL_ERROR
        "flatten gate (${PROFILE}): no `[flatten] B: N/M skirt vertices lie "
        "on ...` line — the inside arm never ran.")
endif()
set(b_ok "${CMAKE_MATCH_1}")
set(b_n  "${CMAKE_MATCH_2}")
if(b_n LESS 9 OR NOT b_ok EQUAL b_n)
    message(FATAL_ERROR
        "flatten gate (${PROFILE}): B is ${b_ok}/${b_n} — every vertex of a "
        "rect of at least 3x3 must lie on the surface through its own "
        "corners.")
endif()

string(REGEX MATCH "\\[flatten\\] B2: ([0-9]+)/([0-9]+) skirt vertices actually"
       saw_b2 "${all}")
if(NOT saw_b2 OR CMAKE_MATCH_1 LESS 1)
    message(FATAL_ERROR
        "flatten gate (${PROFILE}): B2 reports no moved vertex — the flatten "
        "did nothing and B measured the untouched relief.")
endif()

string(REGEX MATCH "\\[flatten\\] C: 4/4" saw_c "${all}")
if(NOT saw_c)
    message(FATAL_ERROR
        "flatten gate (${PROFILE}): the C evidence line does not show 4/4 "
        "untouched — the outside arm did not run to completion.")
endif()

# One of the two ways was named.
string(REGEX MATCH "\\[flatten\\] D: (LEVEL|GRADIENT)[^\n]*" saw_d "${all}")
if(NOT saw_d)
    message(FATAL_ERROR
        "flatten gate (${PROFILE}): the D arm named neither LEVEL nor "
        "GRADIENT — the corpus's mechanism was never identified.")
endif()
message(STATUS "flatten gate (${PROFILE}): mechanism ${saw_d}")

# E has run. How many calls had such a height, out of how many; with vanilla's way none.
string(REGEX MATCH "\\[flatten\\] E: ([0-9]+)/([0-9]+) FlattenMapRect" saw_e "${all}")
set(e_ok "${CMAKE_MATCH_1}")
set(e_n  "${CMAKE_MATCH_2}")
string(REGEX MATCH "\\[flatten\\] E: [0-9]+ NaN FlattenMapRect calls" saw_e_level "${all}")
if(saw_e)
    if(NOT e_ok EQUAL e_n OR e_n LESS 1)
        message(FATAL_ERROR
            "flatten gate (${PROFILE}): E is ${e_ok}/${e_n} "
            "— the zero-width skirt must turn EVERY per-vertex call NaN.")
    endif()
    string(REGEX MATCH "\\[flatten\\] E2: ([0-9]+)/([0-9]+) edge vertices" saw_e2 "${all}")
    if(NOT saw_e2 OR NOT CMAKE_MATCH_1 EQUAL CMAKE_MATCH_2)
        message(FATAL_ERROR
            "flatten gate (${PROFILE}): E2 is missing or not N/N — retail's "
            "NaN wall (raw 65535) was not written, or the arm never ran.")
    endif()
elseif(NOT saw_e_level)
    message(FATAL_ERROR
        "flatten gate (${PROFILE}): no [flatten] E evidence line — the "
        "off-map part never ran.")
endif()
