# Writes the name of the commit into a header: all 40 digits, and "-dirty" when a
# file that git has was changed. It runs on every build (cmake -P), not once at
# configure, and tools/verify_stamp.sh runs it too, so that both say the same.
#
# Expects: SRC_DIR (a folder of the repository), OUT_FILE (the header).
#
# Tags are left out: a clone may have none, and then the name would be another.
# The file is written only when it changes, or everything that includes it would
# be compiled again.
cmake_minimum_required(VERSION 3.26)

execute_process(
    COMMAND git -C "${SRC_DIR}" describe --always --dirty --abbrev=40 "--exclude=*"
    OUTPUT_VARIABLE COMMIT
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)
if(NOT COMMIT)
    set(COMMIT "unknown")
endif()

set(CONTENT "// Generated at build time by src/core/git_stamp.cmake — do not edit.\n#pragma once\n#define OSC_COMMIT \"${COMMIT}\"\n")

set(EXISTING "")
if(EXISTS "${OUT_FILE}")
    file(READ "${OUT_FILE}" EXISTING)
endif()
if(NOT EXISTING STREQUAL CONTENT)
    file(WRITE "${OUT_FILE}" "${CONTENT}")
endif()
