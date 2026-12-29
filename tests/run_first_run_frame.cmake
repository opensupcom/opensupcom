# Without settings, without a game and without any OSC_* variable the setup screen comes up. 77
# without a window.
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "first-run frame: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()

# A home folder without anything, made anew each time.
file(REMOVE_RECURSE "${WORKDIR}")
file(MAKE_DIRECTORY "${WORKDIR}/home")
file(MAKE_DIRECTORY "${WORKDIR}/out")

# `cmake -E env`, because execute_process has no ENVIRONMENT_MODIFICATION and would not say so.
# --config keeps the run away from the settings of whoever runs it: on macOS HOME does not move
# that folder. HOME is for Linux.
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            "HOME=${WORKDIR}/home"
            --unset=OSC_FA_PATH
            --unset=OSC_FAF_PATH
            --unset=OSC_INIT
            --unset=OSC_PROFILE
            "${ENGINE}"
            --config "${WORKDIR}/home/config.json"
            --faf-data "${WORKDIR}/no-such-faf"
            --hidden-window
            --first-run-frames 8
            --capture-dir "${WORKDIR}/out"
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
)

set(log "${out}${err}")

# Without Vulkan it cannot be tested.
if(log MATCHES "windowing_extensions_not_present" OR
   log MATCHES "Failed to create Vulkan instance" OR
   log MATCHES "No window could be opened")
    message(STATUS "first-run frame: no usable window on this host — skipping")
    cmake_language(EXIT 77)
endif()

if(NOT log MATCHES "first run: no usable content configured")
    message(FATAL_ERROR
        "the engine did not enter first-run setup with an empty profile.\n${log}")
endif()

# Said before the first window, or a start after a crash would wait for an answer whether to
# bring the windows back.
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin" AND
   NOT log MATCHES "macOS brings back no windows after a crash.*FRAME-GATE")
    message(FATAL_ERROR "macOS was not told to bring back no windows.\n${log}")
endif()

# It is no error that there are no settings.
if(log MATCHES "\\[error\\]")
    message(FATAL_ERROR
        "first run logged an error; missing configuration is normal "
        "operation, not a failure.\n${log}")
endif()

if(NOT log MATCHES "FRAME-GATE presented=1")
    message(FATAL_ERROR
        "first run never presented a frame — the shell built a model and drew "
        "nothing, which is exactly the failure this gate exists for.\n${log}")
endif()

if(NOT EXISTS "${WORKDIR}/out/first_run.png")
    message(FATAL_ERROR "no capture written to ${WORKDIR}/out")
endif()

file(SIZE "${WORKDIR}/out/first_run.png" png_bytes)
# There is something in the picture. What it is, is checked in test_shell_raster.cpp.
if(png_bytes LESS 2000)
    message(FATAL_ERROR
        "capture is only ${png_bytes} bytes — suspiciously close to an empty "
        "frame.")
endif()

if(NOT rc EQUAL 0)
    message(FATAL_ERROR "engine exited ${rc}\n${log}")
endif()

message(STATUS "first-run frame: presented, ${png_bytes} byte capture")
