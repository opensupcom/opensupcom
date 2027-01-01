# What was found on the computer is on the setup screen. Two runs that differ in that alone:
#   a. a home folder without anything: 0 found
#   b. with a Steam library that has the game, and a FAF folder: 2 found
# The log has the numbers, and the two pictures have to differ. The same screen always gives the
# same picture, so a difference can only come from the list. 77 without a window.
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "discovery candidates: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()

file(REMOVE_RECURSE "${WORKDIR}")

# The folders only have to be there. One that is not complete is shown as well, so no game is
# needed.
file(MAKE_DIRECTORY "${WORKDIR}/empty-home")
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
    file(MAKE_DIRECTORY "${WORKDIR}/found-home/FAForever")
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    file(MAKE_DIRECTORY "${WORKDIR}/found-home/.local/share/FAForever")
else()
    file(MAKE_DIRECTORY "${WORKDIR}/found-home/Library/Application Support/FAForever")
endif()
file(MAKE_DIRECTORY
     "${WORKDIR}/steamlib/steamapps/common/Supreme Commander Forged Alliance")
file(MAKE_DIRECTORY "${WORKDIR}/a")
file(MAKE_DIRECTORY "${WORKDIR}/b")

# Steam's list of libraries. OSC_STEAM_LIBRARY_VDF names it, so that this computer's own is not
# read.
file(WRITE "${WORKDIR}/libraryfolders.vdf"
"\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"${WORKDIR}/steamlib\"\n\t}\n}\n")

# Only `home` and `vdf` differ. The FAF folder is the same text in both, because it is drawn on
# the screen.
function(run_setup out_dir home vdf out_log)
    set(env_args
        "HOME=${home}"
        --unset=OSC_FA_PATH
        --unset=OSC_FAF_PATH
        --unset=OSC_INIT
        --unset=OSC_PROFILE)
    # There the usual places are in folders with variables of their own.
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
        list(APPEND env_args "ProgramData=${home}" "LOCALAPPDATA=${home}" "ProgramFiles=${home}" "ProgramFiles(x86)=${home}")
    endif()
    if(vdf STREQUAL "")
        list(APPEND env_args --unset=OSC_STEAM_LIBRARY_VDF)
    else()
        list(APPEND env_args "OSC_STEAM_LIBRARY_VDF=${vdf}")
    endif()

    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env ${env_args}
                "${ENGINE}"
                --config "${out_dir}/config.json"
                --faf-data "${WORKDIR}/no-such-faf"
                --hidden-window
                --first-run-frames 6
                --capture-dir "${out_dir}"
        RESULT_VARIABLE rc
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err)
    set(${out_log} "${out}${err}" PARENT_SCOPE)
    set(run_rc ${rc} PARENT_SCOPE)
endfunction()

run_setup("${WORKDIR}/a" "${WORKDIR}/empty-home" "" log_a)
set(rc_a ${run_rc})

# Without Vulkan it cannot be tested. After the first run, so that only one is lost.
if(log_a MATCHES "windowing_extensions_not_present" OR
   log_a MATCHES "Failed to create Vulkan instance" OR
   log_a MATCHES "No window could be opened")
    message(STATUS "discovery candidates: no usable window on this host — skipping")
    cmake_language(EXIT 77)
endif()

run_setup("${WORKDIR}/b" "${WORKDIR}/found-home" "${WORKDIR}/libraryfolders.vdf" log_b)
set(rc_b ${run_rc})

# -- The numbers --
# What was found, and what was shown.
if(NOT log_a MATCHES "discovery: fa=0 faf=0 shown=0 usable=0")
    message(FATAL_ERROR
        "a HOME with nothing installed under it did not produce an empty "
        "candidate list. It names "
        "directories that do not exist.\n${log_a}")
endif()

# One of each. Neither can be used, because the folders are empty.
if(NOT log_b MATCHES "discovery: fa=1 faf=1 shown=2 usable=0")
    message(FATAL_ERROR
        "a Steam library holding a Forged Alliance folder and a FAF data "
        "folder under HOME did not produce exactly 2 candidates.\n${log_b}")
endif()

foreach(run a b)
    if(NOT EXISTS "${WORKDIR}/${run}/first_run.png")
        message(FATAL_ERROR "run ${run} wrote no capture to ${WORKDIR}/${run}")
    endif()
endforeach()

if(NOT rc_a EQUAL 0 OR NOT rc_b EQUAL 0)
    message(FATAL_ERROR "engine exited ${rc_a} / ${rc_b}\n${log_a}\n${log_b}")
endif()

# -- The pictures --
file(SHA256 "${WORKDIR}/a/first_run.png" sha_a)
file(SHA256 "${WORKDIR}/b/first_run.png" sha_b)
if(sha_a STREQUAL sha_b)
    message(FATAL_ERROR
        "the two runs found different things and drew the SAME frame. That is "
        "the exact failure this gate exists for: discovery computed, and "
        "displayed nowhere.")
endif()

message(STATUS
    "discovery candidates: 0 found -> empty state, 2 found -> 2 rows, and the "
    "two frames differ")
