include(maths.cmake)

add_library(osc_core STATIC
    log.cpp
    preferences.cpp
    localization.cpp
    own_folder.cpp
    game_state.cpp
    frame_lengths.cpp
    frame_meter.cpp
    match_thread.cpp
    front_end_data.cpp
    game_profile.cpp
    color.cpp
    jpeg_file.cpp
    picture_file.cpp # PNG, TGA, BMP and JPEG
    category_index.cpp
)
add_library(osc::core ALIAS osc_core)

# The commit goes into the program, so that every log says which build it is. Done at every
# build and not only when CMake runs. The header is written only when it changes, so nothing is
# compiled for nothing.
set(OSC_GIT_STAMP_HEADER ${CMAKE_CURRENT_BINARY_DIR}/osc_git_stamp.h)
# It has to be done again whenever git has a new commit, so it depends on the files that git
# itself changes: HEAD and index, by --git-path, because in a worktree they are elsewhere. A
# change that has not been added may be missed; tools/verify_stamp.sh checks that.
set(OSC_GIT_STAMP_DEPS ${CMAKE_CURRENT_SOURCE_DIR}/git_stamp.cmake)
find_package(Git QUIET)
foreach(gitfile HEAD index)
    set(_gitpath "")
    if(GIT_FOUND)
        execute_process(
            COMMAND ${GIT_EXECUTABLE} rev-parse --git-path ${gitfile}
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
            OUTPUT_VARIABLE _gitpath
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
        if(_gitpath AND NOT IS_ABSOLUTE "${_gitpath}")
            set(_gitpath "${CMAKE_SOURCE_DIR}/${_gitpath}")
        endif()
    endif()
    if(NOT _gitpath)
        set(_gitpath "${CMAKE_SOURCE_DIR}/.git/${gitfile}")
    endif()
    if(EXISTS "${_gitpath}")
        list(APPEND OSC_GIT_STAMP_DEPS "${_gitpath}")
    endif()
endforeach()
add_custom_command(
    OUTPUT ${OSC_GIT_STAMP_HEADER}
    COMMAND ${CMAKE_COMMAND}
            -DSRC_DIR=${CMAKE_SOURCE_DIR}
            -DOUT_FILE=${OSC_GIT_STAMP_HEADER}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/git_stamp.cmake
    DEPENDS ${OSC_GIT_STAMP_DEPS}
    COMMENT "Refreshing git stamp"
    VERBATIM
)
set_source_files_properties(${OSC_GIT_STAMP_HEADER} PROPERTIES GENERATED TRUE)
target_sources(osc_core PRIVATE ${OSC_GIT_STAMP_HEADER})
target_include_directories(osc_core PRIVATE ${CMAKE_CURRENT_BINARY_DIR})

# Only this file is compiled again for a new version.
set_source_files_properties(log.cpp PROPERTIES
    COMPILE_DEFINITIONS "OSC_VERSION=\"${PROJECT_VERSION}\"")

# Once now, for the first build.
execute_process(COMMAND ${CMAKE_COMMAND}
    -DSRC_DIR=${CMAKE_SOURCE_DIR}
    -DOUT_FILE=${OSC_GIT_STAMP_HEADER}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/git_stamp.cmake)

target_include_directories(osc_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(osc_core
    PUBLIC osc_maths spdlog::spdlog fmt::fmt lua50 nlohmann_json::nlohmann_json osc_smoke
    PRIVATE ZLIB::ZLIB
)
