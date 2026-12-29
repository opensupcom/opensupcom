# The settings name a folder of the game that is gone: the setup screen comes up again, and no
# error. 77 without a window.
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "stale config: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()

file(REMOVE_RECURSE "${WORKDIR}")
file(MAKE_DIRECTORY "${WORKDIR}/home")

# In order, but for the folder, which is not there.
file(WRITE "${WORKDIR}/home/config.json"
"{\n  \"schemaVersion\": 1,\n  \"content\": {\n    \"faPath\": \"${WORKDIR}/moved-away\",\n    \"profile\": \"retailOnly\"\n  }\n}\n")

# --config keeps the run away from the settings of whoever runs it, see
# run_first_run_frame.cmake.
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            "HOME=${WORKDIR}/home"
            --unset=OSC_FA_PATH
            --unset=OSC_FAF_PATH
            --unset=OSC_INIT
            --unset=OSC_PROFILE
            "${ENGINE}"
            --config "${WORKDIR}/home/config.json"
            --hidden-window
            --first-run-frames 6
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
)

set(log "${out}${err}")

if(log MATCHES "windowing_extensions_not_present" OR
   log MATCHES "Failed to create Vulkan instance" OR
   log MATCHES "No window could be opened")
    message(STATUS "stale config: no usable window on this host — skipping")
    cmake_language(EXIT 77)
endif()

# It says which folder is gone.
if(NOT log MATCHES "no longer usable")
    message(FATAL_ERROR
        "a config.json pointing at a missing folder did not report the folder "
        "as unusable.\n${log}")
endif()

if(NOT log MATCHES "first run: no usable content configured")
    message(FATAL_ERROR
        "a moved installation did not reopen setup — this is the dead end the "
        "setup screen exists to replace.\n${log}")
endif()

# And there is a screen.
if(NOT log MATCHES "FRAME-GATE presented=1")
    message(FATAL_ERROR
        "setup reopened but presented no frame.\n${log}")
endif()

if(NOT rc EQUAL 0)
    message(FATAL_ERROR "engine exited ${rc}\n${log}")
endif()

message(STATUS "stale config: moved installation reopens setup")
