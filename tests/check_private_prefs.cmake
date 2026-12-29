# A run that nobody watches does not touch the player's settings (src/app/preferences_dir.hpp)
# or logs (osc::log::start), and its own do not get there. Its log is read here, too: it begins
# like a player's.
# Arguments: ENGINE, PROFILE (faf | vanilla), MODE (headless | capture).
# The player is a home folder made here, with a Game.prefs and a saved game. Nobody's real
# folder is touched.
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "private prefs: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()
if(WIN32)
    message(STATUS "private prefs: the Windows known folders cannot be moved for one process")
    cmake_language(EXIT 77)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("private prefs (${PROFILE})" "${FA_PATH}" "${INIT}")

string(RANDOM LENGTH 8 run)
set(work "${CMAKE_CURRENT_BINARY_DIR}/private-prefs-${MODE}-${PROFILE}-${run}")
set(home "${work}/home")
file(MAKE_DIRECTORY "${work}/tmp")
if(APPLE)
    set(player "${home}/Library/Application Support/OpenSupcom")
    set(logs "${home}/Library/Logs/OpenSupcom")
else()
    set(player "${home}/.config/opensupcom")
    set(logs "${home}/.local/state/opensupcom")
endif()
set(log_file "${logs}/opensupcom-unattended.log")
# On macOS the second one is needed as well.
set(env "HOME=${home}" "CFFIXED_USER_HOME=${home}"
        "XDG_CONFIG_HOME=${home}/.config" "XDG_STATE_HOME=${home}/.local/state"
        "TMPDIR=${work}/tmp" "OSC_MUTE_AUDIO=1")

macro(fail)
    file(REMOVE_RECURSE "${work}")
    message(FATAL_ERROR "private prefs (${MODE}, ${PROFILE}): " ${ARGN})
endmacro()

# First a run that ends early, to see that the home folder is really the one made here.
# Otherwise the next one could write into somebody's own.
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env ${env}
            "${ENGINE}" --ticks 1 --fa-path "${work}/no-game-here"
    OUTPUT_QUIET ERROR_QUIET INPUT_FILE /dev/null)
if(NOT EXISTS "${log_file}")
    fail("the engine did not log to ${log_file}, so the player's folder is not "
         "the gate's own. Stopped before touching anything.")
endif()

file(WRITE "${player}/Game.prefs" [=[{"profile": {"current": 1, "profiles": [
  {"Name": "SomebodyElse", "options": {"master_volume": 12, "mine": true}}]}}
]=])
file(WRITE "${player}/savegames/SomebodyElse/mine.SCFASaveGame" "mine")
file(WRITE "${logs}/opensupcom.log" "the player's last match")

# All but logs and caches.
function(snapshot out)
    file(GLOB_RECURSE files LIST_DIRECTORIES false "${home}/*")
    list(FILTER files EXCLUDE REGEX "/Library/(Logs|Caches)/|/\\.local/state/|/\\.cache/")
    list(SORT files)
    set(result "")
    foreach(f IN LISTS files)
        file(SHA256 "${f}" hash)
        file(TIMESTAMP "${f}" time "%s")
        string(APPEND result "${f} ${hash} ${time}\n")
    endforeach()
    set(${out} "${result}" PARENT_SCOPE)
endfunction()
snapshot(before)
execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1.1) # one-second timestamps

if(MODE STREQUAL "headless")
    set(args --ticks 1) # the front end makes the first profile, and saves it
else()
    set(args --capture-frames 5 --capture-dir "${work}/capture") # makes a profile
endif()
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env ${env}
            "${ENGINE}" --init "${INIT}" --fa-path "${FA_PATH}" ${args}
            --log-level debug
    OUTPUT_VARIABLE out ERROR_VARIABLE err INPUT_FILE /dev/null)
set(log "${out}${err}")
snapshot(after)
file(GLOB left "${work}/tmp/opensupcom-prefs-*")

if(MODE STREQUAL "capture" AND log MATCHES "Vulkan init failed|Failed to create Vulkan")
    file(REMOVE_RECURSE "${work}")
    message(STATUS "private prefs: no Vulkan driver, so nothing to capture")
    cmake_language(EXIT 77)
endif()

if(NOT before STREQUAL after)
    fail("the player's folder changed.\nbefore:\n${before}after:\n${after}")
endif()
if(log MATCHES "Preferences: loaded [^\n]*")
    fail("the run read somebody's settings: ${CMAKE_MATCH_0}")
endif()
# It has saved something, or an unchanged folder would say nothing.
set(saved "")
if(log MATCHES "Preferences: saved [^\n]* to ([^\n]*)")
    set(saved "${CMAKE_MATCH_1}")
endif()
string(FIND "${saved}" "${work}/tmp/opensupcom-prefs-" at)
if(NOT at EQUAL 0)
    fail("the run did not save preferences to a folder of its own (saved: '${saved}')")
endif()
if(left)
    fail("left behind: ${left}")
endif()

file(READ "${logs}/opensupcom.log" match)
file(GLOB numbered "${logs}/opensupcom.[0-9].log")
if(numbered OR NOT match STREQUAL "the player's last match")
    fail("the run touched the player's logs: '${match}' ${numbered}")
endif()
file(READ "${log_file}" text)
string(FIND "${text}" "${home}" at)
if(NOT at EQUAL -1 OR NOT text MATCHES "config: [^\n]*~/|FA path: ")
    fail("the log names the home folder, or not even the game's:\n${text}")
endif()
set(wanted "OpenSupcom v[^\n]*build " "System:  [^\n]* GB" "Game:  [^\n]*Alliance [0-9.]+ \\(")
if(PROFILE STREQUAL "faf")
    list(APPEND wanted "FAF files: [0-9]+ \\(")
endif()
if(MODE STREQUAL "capture")
    list(APPEND wanted "Vulkan GPU: [^\n]")
endif()
foreach(line IN LISTS wanted)
    if(NOT text MATCHES "${line}")
        fail("no line like '${line}' in the log:\n${text}")
    endif()
endforeach()
string(REGEX MATCHALL "\\[profile\\] [a-z]+-exe" profiles "${text}")
if(NOT profiles STREQUAL "[profile] ${PROFILE}-exe")
    fail("the log says '${profiles}' of a ${PROFILE} game")
endif()
file(REMOVE_RECURSE "${work}")
message(STATUS "private prefs (${MODE}, ${PROFILE}): saved to ${saved}; the "
               "player's folder is unchanged and nothing was left behind")
