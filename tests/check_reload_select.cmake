# `--reload-select-test`: a match as from the lobby with the whole interface: selecting, orders,
# placing buildings, the sync table, callbacks, build bots, upgrades of factories and rally
# points. Every line of tests/data/reload-select-assertions.txt has to come and to pass. Not all
# of the test passes yet, so the file has what does; a new line is named, and the file can be
# made again.
# Arguments: ENGINE, RATCHET (that file). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "reload-select: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "vanilla")
osc_require_game_install("reload-select" "${FA_PATH}" "${INIT}")

if(NOT EXISTS "${RATCHET}")
    message(FATAL_ERROR
        "reload-select: no ratchet at '${RATCHET}'. This gate refuses to pass "
        "against an absent expectation — that is the vacuous green it exists "
        "to prevent.")
endif()

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            "OSC_MUTE_AUDIO=1"
            --unset=VK_ICD_FILENAMES
            "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --reload-select-test
            --log-level info
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    INPUT_FILE /dev/null)
set(log "${out}${err}")

# As the file was made: digits become N, because some lines have times in them, and semicolons
# become commas, because CMake would cut the list there.
string(REPLACE ";" "," log "${log}")
set(reached "")
string(REPLACE "\n" ";" log_lines "${log}")
foreach(l IN LISTS log_lines)
    if(l MATCHES "\\[PASS\\] (.+)$")
        set(label "${CMAKE_MATCH_1}")
        string(REGEX REPLACE "[0-9]+" "N" label "${label}")
        list(APPEND reached "${label}")
    endif()
endforeach()

file(READ "${RATCHET}" ratchet_text)
string(REPLACE ";" "," ratchet_text "${ratchet_text}")
string(REPLACE "\n" ";" expected "${ratchet_text}")
list(FILTER expected EXCLUDE REGEX "^#( |$)")
list(FILTER expected EXCLUDE REGEX "^$")
list(LENGTH expected n_expected)
list(LENGTH reached n_reached)
if(n_expected EQUAL 0)
    message(FATAL_ERROR
        "reload-select: the ratchet at '${RATCHET}' declares no assertions. "
        "An empty expectation passes vacuously against anything.")
endif()

# An empty list is a failure.
set(missing "")
foreach(e IN LISTS expected)
    if(NOT e IN_LIST reached)
        set(missing "${missing}\n  ${e}")
    endif()
endforeach()

if(missing)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" fails "${log}")
    string(REPLACE ";" "\n  " fails "${fails}")
    message(FATAL_ERROR
        "--reload-select-test REGRESSED: ${n_reached} of ${n_expected} "
        "ratcheted assertions reached (engine exit ${rc}).\n"
        "Missing:${missing}\n"
        "Reported failures:\n  ${fails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} "
        "--reload-select-test --log-level info")
endif()

# New ones are named.
set(extra "")
foreach(r IN LISTS reached)
    if(NOT r IN_LIST expected)
        set(extra "${extra}\n  ${r}")
    endif()
endforeach()
if(extra)
    message(STATUS
        "reload-select: ${n_reached} assertions reached, ${n_expected} "
        "ratcheted — RAISE THE RATCHET (tests/data/reload-select-assertions.txt) "
        "to hold these too:${extra}")
else()
    message(STATUS "reload-select: ${n_reached} of ${n_expected} ratcheted "
                   "assertions reached")
endif()

# The exit code does not count as long as the end of the test fails; the file's head says where.
if(NOT rc EQUAL 0)
    string(REGEX MATCH "\\[FAIL\\][^\n]*" first_fail "${log}")
    message(STATUS "reload-select: known frontier — ${first_fail}")
endif()
