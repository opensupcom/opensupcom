# Where files go, and the system's folder dialog. Knows nothing of the engine. What a .mm file
# defines, another file has to define for the other systems.
add_library(osc_platform STATIC
    platform_paths.cpp
    directory_picker.cpp
    notice.cpp
    show_in_folder.cpp
    start_again.cpp
    system_facts.cpp
    # The ones for Windows and Linux are compiled everywhere and empty on other systems; the .mm
    # one can only be built on a Mac.
    platform_paths_win.cpp
    platform_paths_linux.cpp
)
add_library(osc::platform ALIAS osc_platform)

if(APPLE)
    # For Objective-C++.
    enable_language(OBJCXX)
    target_sources(osc_platform PRIVATE
        platform_paths_mac.mm
        directory_picker_mac.mm
        machine_state_mac.mm
        show_in_folder_mac.mm
        start_again_mac.mm
        trash_mac.mm)
    set_source_files_properties(platform_paths_mac.mm PROPERTIES
        LANGUAGE OBJCXX)
    set_source_files_properties(directory_picker_mac.mm machine_state_mac.mm
                                show_in_folder_mac.mm start_again_mac.mm trash_mac.mm PROPERTIES
        LANGUAGE OBJCXX)
    find_library(OSC_FOUNDATION_LIB Foundation)
    if(OSC_FOUNDATION_LIB)
        target_link_libraries(osc_platform PUBLIC "${OSC_FOUNDATION_LIB}")
    endif()
    # notice.cpp: an alert without an application of its own.
    find_library(OSC_COREFOUNDATION_LIB CoreFoundation)
    if(OSC_COREFOUNDATION_LIB)
        target_link_libraries(osc_platform PUBLIC "${OSC_COREFOUNDATION_LIB}")
    endif()
    # system_facts.cpp and machine_state_mac.mm: the model, its graphics cores, its battery.
    find_library(OSC_IOKIT_LIB IOKit)
    if(OSC_IOKIT_LIB)
        target_link_libraries(osc_platform PUBLIC "${OSC_IOKIT_LIB}")
    endif()
    # directory_picker_mac.mm drives NSOpenPanel, which lives in AppKit.
    find_library(OSC_APPKIT_LIB AppKit)
    if(OSC_APPKIT_LIB)
        target_link_libraries(osc_platform PUBLIC "${OSC_APPKIT_LIB}")
    endif()
endif()

target_include_directories(osc_platform PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(osc_platform
    PUBLIC spdlog::spdlog fmt::fmt
)

if(WIN32)
    # The native Windows arm needs the Known Folders and COM allocator APIs.
    target_link_libraries(osc_platform PRIVATE ole32 shell32)
endif()

# Where the program's files are once it is installed.
if(UNIX AND NOT APPLE)
    target_compile_definitions(osc_platform PRIVATE
        OSC_PACKAGED_PREFIX="${CMAKE_INSTALL_PREFIX}")
endif()
