# From an empty settings folder through the setup screen into the main menu, and there again at
# the next start, with the setup screen asked for and left with Back, and out of it by our own box. The setup screen is filled in by --first-run-autoapply, which clicks and types
# as a player does.
# Arguments: ENGINE, PROFILE (faf | vanilla), WORKDIR (a folder of its own). 77 without a window
# or a game.
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "first start: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("first start (${PROFILE})" "${FA_PATH}" "${INIT}")

file(REMOVE_RECURSE "${WORKDIR}")
file(MAKE_DIRECTORY "${WORKDIR}/home")

set(fill --first-run-autoapply "${FA_PATH}")
set(faf_env --unset=OSC_FAF_PATH)
set(says "\\[profile\\] vanilla-exe")
if(PROFILE STREQUAL "faf")
    # A FAF folder as it comes from a Windows computer: its archives, what starts it, and
    # its client's settings, which name folders of that computer. No maps.
    get_filename_component(bin "${INIT}" DIRECTORY)
    get_filename_component(tree "${bin}" DIRECTORY)
    set(FAF "${WORKDIR}/FAF Björn")
    file(COPY "${INIT}" DESTINATION "${FAF}/bin")
    file(CREATE_LINK "${tree}/gamedata" "${FAF}/gamedata" SYMBOLIC)
    set(client "${CMAKE_CURRENT_LIST_DIR}/data/fa_path_client_fixture.lua")
    file(COPY_FILE "${client}" "${FAF}/fa_path.lua")
    list(APPEND fill --first-run-autoapply-faf "${FAF}")
    set(faf_env "OSC_FAF_PATH=${FAF}")
    set(says "\\[profile\\] faf-exe")
endif()

# What start() expects the program to end with.
set(exit 0)

# HOME alone does not isolate this on macOS; --config does (run_first_run_frame.cmake).
function(start name environment)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env
                "HOME=${WORKDIR}/home" "OSC_MUTE_AUDIO=1" ${environment}
                --unset=OSC_FA_PATH --unset=OSC_INIT --unset=OSC_PROFILE
                "${ENGINE}" --config "${WORKDIR}/home/config.json" --hidden-window ${ARGN}
        RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err INPUT_FILE /dev/null
        TIMEOUT 240)
    set(log "${out}${err}")
    if(log MATCHES "windowing_extensions_not_present|Failed to create Vulkan instance|No window could be opened|no window, so no frame")
        message(STATUS "first start: no usable window on this host — skipping")
        cmake_language(EXIT 77)
    endif()
    if(NOT rc STREQUAL "${exit}")
        message(FATAL_ERROR "${PROFILE}, ${name}: exit ${rc}, and not ${exit}\n${log}")
    endif()
    set(log "${log}" PARENT_SCOPE)
endfunction()

function(expect_menu name)
    if(NOT log MATCHES "${says}" OR NOT log MATCHES "Front-end menu CreateUI\\(\\) succeeded")
        message(FATAL_ERROR "${PROFILE}, ${name}: no menu of this game\n${log}")
    endif()
    if(log MATCHES "\\[(error|critical)\\][^\n]*")
        message(FATAL_ERROR "${PROFILE}, ${name}: ${CMAKE_MATCH_0}\n${log}")
    endif()
    # A menu is a picture full of small things; a black one is a few kilobytes.
    file(SIZE "${WORKDIR}/${name}/frame_300.png" bytes)
    if(bytes LESS 300000)
        message(FATAL_ERROR "${PROFILE}, ${name}: the picture has only ${bytes} bytes")
    endif()
    message(STATUS "${PROFILE}, ${name}: the main menu, ${bytes} bytes of it")
endfunction()

start(first "${faf_env}" ${fill} --first-run-click button.log,choice.log --capture-frames 300 --capture-dir "${WORKDIR}/first")
if(NOT log MATCHES "first run: no usable content configured" OR
   NOT log MATCHES "autoapply Continue enabled=1")
    message(FATAL_ERROR "${PROFILE}: the setup screen was not there, or did not let go\n${log}")
endif()
# Its two things about the log. The folder is only named, because nobody watches this run.
if(NOT log MATCHES "the folder would open with opensupcom[.0-9]*log" OR
   NOT log MATCHES "Detailed log: on for this start alone.*\\[debug\\]")
    message(FATAL_ERROR "${PROFILE}: the log was not shown, or is no detailed one\n${log}")
endif()
expect_menu(first)

if(PROFILE STREQUAL "faf")
    # The game was found all the same, and nothing was written into the client's folder.
    file(GLOB_RECURSE there RELATIVE "${FAF}" "${FAF}/bin/*" "${FAF}/fa_path*")
    file(SHA256 "${client}" before)
    file(SHA256 "${FAF}/fa_path.lua" after)
    if(NOT there STREQUAL "bin/init_faf.lua;fa_path.lua" OR NOT after STREQUAL before)
        message(FATAL_ERROR "the FAF folder is another one after the setup: ${there}")
    endif()
    # Also without that file.
    file(REMOVE "${FAF}/fa_path.lua")
endif()

start(second --unset=OSC_FAF_PATH --capture-frames 300 --capture-dir "${WORKDIR}/second")
if(log MATCHES "first run: [^\n]*")
    message(FATAL_ERROR "${PROFILE}: the second start asks again: ${CMAKE_MATCH_0}\n${log}")
endif()
if(log MATCHES "\\[debug\\]")
    message(FATAL_ERROR "${PROFILE}: the second start has a detailed log as well\n${log}")
endif()
expect_menu(second)

# Asked for with all in order, and left with Back: the same game, and the same settings.
file(READ "${WORKDIR}/home/config.json" before)
start(back --unset=OSC_FAF_PATH --setup --first-run-back --capture-frames 300 --capture-dir "${WORKDIR}/back")
if(NOT log MATCHES "The setup screen is asked for" OR NOT log MATCHES "back into the game as it was")
    message(FATAL_ERROR "${PROFILE}: the setup screen was not there, or has no way back\n${log}")
endif()
expect_menu(back)
file(READ "${WORKDIR}/home/config.json" after)
if(NOT after STREQUAL before)
    message(FATAL_ERROR "${PROFILE}: Back has changed the settings\n${before}\n${after}")
endif()

# A click on Change... in our own box: the program ends, with what no script has saved yet, and only says
# what it would start, because nobody watches this run.
set(click --unset=OSC_FAF_PATH
    "OSC_STAGE_UI_LUA=SetPreference('osc_not_saved', 'but kept') rawset(_G, 'osc_stage_click', 'Change...')")
start(change "${click}" --log-level info)
if(NOT log MATCHES "is to start again with the setup screen: --setup --config [^\n]*/home/config.json --log-level info[^\n]*\n")
    message(FATAL_ERROR "${PROFILE}: a click on Change... does not lead to the setup screen\n${log}")
endif()
file(READ "${WORKDIR}/home/Game.prefs" preferences)
if(NOT preferences MATCHES "osc_not_saved")
    message(FATAL_ERROR "${PROFILE}: the preferences were not saved before the program ended")
endif()
message(STATUS "${PROFILE}, change: the setup screen is asked for")

if(PROFILE STREQUAL "faf")
    # FAF's folder is gone, and the game's is still there: the setup screen again.
    file(RENAME "${FAF}" "${WORKDIR}/moved")
    start(third --unset=OSC_FAF_PATH --first-run-frames 6)
    if(NOT log MATCHES "configured FAF data folder is no longer usable" OR
       NOT log MATCHES "FRAME-GATE presented=1")
        message(FATAL_ERROR "a FAF folder that has gone does not bring the setup screen back\n${log}")
    endif()
    message(STATUS "faf, third: without its folder the setup screen is back")

    # In a run for pictures nobody can click there, so it ends.
    set(exit 1)
    start(fourth --unset=OSC_FAF_PATH --capture-frames 10 --capture-dir "${WORKDIR}/fourth")
    if(NOT log MATCHES "nobody sees this one")
        message(FATAL_ERROR "a capture without FAF's folder does not say what is missing\n${log}")
    endif()
    message(STATUS "faf, fourth: a hidden run ends and says so")
endif()
