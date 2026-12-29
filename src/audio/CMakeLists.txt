add_library(osc_audio STATIC
    xwb_parser.cpp
    xsb_parser.cpp
    xgs_parser.cpp
    sound_manager.cpp
    music_player.cpp
)
add_library(osc::audio ALIAS osc_audio)

# Off unless OSC_ENABLE_WMA_TRANSCODE is set: the game's own sounds need no transcoding.
if(OSC_ENABLE_WMA_TRANSCODE)
    target_sources(osc_audio PRIVATE wma_transcoder.cpp)
    target_compile_definitions(osc_audio PRIVATE OSC_ENABLE_WMA_TRANSCODE)
endif()

target_include_directories(osc_audio PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_include_directories(osc_audio SYSTEM PRIVATE ${CMAKE_SOURCE_DIR}/third_party/miniaudio)
# For stb_vorbis, see the top of sound_manager.cpp.
target_include_directories(osc_audio SYSTEM PRIVATE ${CMAKE_SOURCE_DIR}/third_party)
target_link_libraries(osc_audio
    PUBLIC osc::core
    PRIVATE spdlog::spdlog
)
