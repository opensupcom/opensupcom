# The macOS app, made around the finished program. The main CMakeLists.txt includes this behind
# add_executable(opensupcom). Only on macOS.
if(NOT APPLE)
    return()
endif()

# This file's own folder, because within a function it would be the caller's.
set(OSC_BUNDLE_CMAKE_DIR "${CMAKE_CURRENT_LIST_DIR}")

function(_osc_apply_bundle_rules)
    if(NOT TARGET opensupcom)
        message(FATAL_ERROR
            "osc_bundle.cmake: include it after add_executable(opensupcom)")
    endif()

    # -- 1. The icon --
    # Made from src/bootstrap/assets/opensupcom-logo.png, with sips and iconutil of macOS. It is
    # 1024x1024, so every size is made smaller and none larger. Where it comes from is written
    # in cmake/PROVENANCE.txt.
    set(OSC_BUNDLE_PNG
        "${CMAKE_SOURCE_DIR}/src/bootstrap/assets/opensupcom-logo.png")
    set(OSC_BUNDLE_ICON_NAME "AppIcon")
    set(OSC_BUNDLE_ICONSET_DIR "${CMAKE_BINARY_DIR}/AppIcon.iconset")
    set(OSC_BUNDLE_ICNS
        "${CMAKE_BINARY_DIR}/${OSC_BUNDLE_ICON_NAME}.icns")

    # The sizes that an .iconset has to have.
    set(_osc_iconset_entries
        "16x16"       "16"
        "16x16@2x"    "32"
        "32x32"       "32"
        "32x32@2x"    "64"
        "128x128"     "128"
        "128x128@2x"  "256"
        "256x256"     "256"
        "256x256@2x"  "512"
        "512x512"     "512"
        "512x512@2x"  "1024")

    set(_osc_iconset_commands)
    while(_osc_iconset_entries)
        list(POP_FRONT _osc_iconset_entries _entry _size)
        set(_out "${OSC_BUNDLE_ICONSET_DIR}/icon_${_entry}.png")
        # -z and not -Z, because an icon is square.
        list(APPEND _osc_iconset_commands
            COMMAND sips -z "${_size}" "${_size}" "${OSC_BUNDLE_PNG}"
                    --out "${_out}")
    endwhile()

    add_custom_command(
        OUTPUT "${OSC_BUNDLE_ICNS}"
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${OSC_BUNDLE_ICONSET_DIR}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${OSC_BUNDLE_ICONSET_DIR}"
        ${_osc_iconset_commands}
        COMMAND iconutil -c icns "${OSC_BUNDLE_ICONSET_DIR}"
                -o "${OSC_BUNDLE_ICNS}"
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${OSC_BUNDLE_ICONSET_DIR}"
        DEPENDS "${OSC_BUNDLE_PNG}"
        COMMENT "Generating AppIcon.icns from opensupcom-logo.png"
        VERBATIM)
    add_custom_target(osc_bundle_icon ALL DEPENDS "${OSC_BUNDLE_ICNS}")

    # -- 2. The app --
    # MACOSX_BUNDLE is not used, because it gives the app and the program in it one name. The
    # app is OpenSupcom.app and the program `opensupcom`. So the target is an ordinary program,
    # and the app is put together around a copy of it. This path is added for the copy, which
    # finds its libraries in Contents/Frameworks.
    set_property(TARGET opensupcom APPEND PROPERTY
                 BUILD_RPATH "@executable_path/../Frameworks")

    set(OSC_APP_DIR "${CMAKE_BINARY_DIR}/OpenSupcom.app")
    set(OSC_APP_CONTENTS "${OSC_APP_DIR}/Contents")

    # -- 1b. Vulkan --
    # Without a loader and a driver of its own the app does not start from the Finder, because
    # no VK_ICD_FILENAMES is set there ("windowing_extensions_not_present"). So the loader and
    # MoltenVK go into Contents/Frameworks. MoltenVK is found by VK_ICD_FILENAMES or in the
    # Vulkan SDK. If it is not found there is a warning, and the app only runs where a driver is
    # set up.
    # Only libraries go there, because codesign takes every file in it for code. The driver's
    # manifest goes to where the loader looks in a bundle (its LoaderDriverInterface.md).
    set(OSC_FRAMEWORKS_DIR "${OSC_APP_CONTENTS}/Frameworks")
    set(OSC_ICD_DIR "${OSC_APP_CONTENTS}/Resources/vulkan/icd.d")

    set(OSC_MOLTENVK_ICD "" CACHE FILEPATH
        "MoltenVK_icd.json to bundle into OpenSupcom.app (empty = autodetect)")
    if(OSC_MOLTENVK_ICD STREQUAL "")
        if(DEFINED ENV{VK_ICD_FILENAMES} AND EXISTS "$ENV{VK_ICD_FILENAMES}")
            set(OSC_MOLTENVK_ICD "$ENV{VK_ICD_FILENAMES}")
        else()
            foreach(_root "$ENV{VULKAN_SDK_ROOT}" "$ENV{VULKAN_SDK}")
                set(_try "${_root}/MoltenVK/MoltenVK/dynamic/dylib/macOS/MoltenVK_icd.json")
                if(NOT _root STREQUAL "" AND EXISTS "${_try}")
                    set(OSC_MOLTENVK_ICD "${_try}")
                    break()
                endif()
            endforeach()
        endif()
    endif()

    if(OSC_MOLTENVK_ICD STREQUAL "" OR NOT EXISTS "${OSC_MOLTENVK_ICD}")
        message(WARNING
            "osc_bundle: no MoltenVK_icd.json found -- OpenSupcom.app will not "
            "start from Finder without VK_ICD_FILENAMES set. Set "
            "-DOSC_MOLTENVK_ICD=<path> or VULKAN_SDK_ROOT.")
    else()
        get_filename_component(_icd_dir "${OSC_MOLTENVK_ICD}" DIRECTORY)
        # The file says where its library is, which is not always beside it.
        file(READ "${OSC_MOLTENVK_ICD}" _icd)
        string(JSON _icd_library GET "${_icd}" ICD library_path)
        get_filename_component(OSC_MOLTENVK_DYLIB "${_icd_library}" ABSOLUTE
            BASE_DIR "${_icd_dir}")
        if(NOT EXISTS "${OSC_MOLTENVK_DYLIB}")
            message(FATAL_ERROR "osc_bundle: ${OSC_MOLTENVK_ICD} names "
                "${_icd_library}, and there is no such file beside it.")
        endif()
        # As seen from the manifest.
        string(JSON _icd SET "${_icd}" ICD library_path
            "\"../../../Frameworks/libMoltenVK.dylib\"")
        set(_icd_bundled "${CMAKE_CURRENT_BINARY_DIR}/MoltenVK_icd.json")
        file(CONFIGURE OUTPUT "${_icd_bundled}" CONTENT "${_icd}\n" @ONLY)

        # Under its real name, with the version, because the program asks for that.
        get_filename_component(_loader "${Vulkan_LIBRARY}" REALPATH)
        get_filename_component(_loader_name "${_loader}" NAME)

        # What an earlier build has left there goes first: another version of the loader, or the
        # files that are no libraries.
        add_custom_target(osc_bundle_vulkan ALL
            COMMAND ${CMAKE_COMMAND} "-DSTAGE=${OSC_FRAMEWORKS_DIR}"
                    "-DKEEP=libMoltenVK.dylib;${_loader_name}"
                    -P "${CMAKE_SOURCE_DIR}/tools/prune_staged_bundle.cmake"
            COMMAND ${CMAKE_COMMAND} -E make_directory
                    "${OSC_FRAMEWORKS_DIR}" "${OSC_ICD_DIR}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${OSC_MOLTENVK_DYLIB}" "${OSC_FRAMEWORKS_DIR}/libMoltenVK.dylib"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_icd_bundled}" "${OSC_ICD_DIR}/MoltenVK_icd.json"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_loader}" "${OSC_FRAMEWORKS_DIR}/${_loader_name}"
            COMMENT "Bundling the Vulkan loader and MoltenVK into OpenSupcom.app"
            VERBATIM)

        # The licences have to go with the libraries (Apache 2.0). Each is looked for near its
        # library and not in the build folder, and it is an error if one is not found. The cache
        # variables are for other places.
        get_filename_component(_loader_dir "${_loader}" DIRECTORY)

        set(OSC_MOLTENVK_LICENCE "" CACHE FILEPATH
            "MoltenVK licence to bundle (empty = autodetect beside the ICD)")
        set(OSC_VULKAN_LOADER_LICENCE "" CACHE FILEPATH
            "Vulkan loader licence to bundle (empty = autodetect beside the loader)")

        # Copies the first one that is there, and fails if none is.
        function(osc_bundle_licence _what _dst)
            set(_tried "")
            foreach(_candidate ${ARGN})
                # Empty ones are not worth a line in the message.
                if(_candidate STREQUAL "" OR _candidate STREQUAL "/LICENSE.txt")
                    continue()
                endif()
                get_filename_component(_real "${_candidate}" REALPATH)
                if(EXISTS "${_real}")
                    add_custom_command(TARGET osc_bundle_vulkan POST_BUILD
                        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                                "${_real}" "${OSC_APP_CONTENTS}/Resources/${_dst}"
                        VERBATIM)
                    return()
                endif()
                string(APPEND _tried "\n    ${_real}")
            endforeach()
            message(FATAL_ERROR
                "osc_bundle: bundling ${_what} but found no licence for it. "
                "Shipping the binary without it breaches Apache-2.0.\n"
                "  Looked at:${_tried}\n"
                "  Set -DOSC_${_what}_LICENCE=<path> if this installation puts "
                "it somewhere else.")
        endfunction()

        osc_bundle_licence(MOLTENVK "LICENSE-MoltenVK.txt"
            "${OSC_MOLTENVK_LICENCE}"
            "${_icd_dir}/../../../../LICENSE"
            # Homebrew and the SDK have none of its own beside it. It is the text of Apache 2.0
            # for every version, and we carry that.
            "${CMAKE_SOURCE_DIR}/LICENSES/third-party/moltenvk.txt")

        osc_bundle_licence(VULKAN_LOADER "LICENSE-Vulkan-Loader.txt"
            "${OSC_VULKAN_LOADER_LICENCE}"
            # In vcpkg it is in share/, beside lib/.
            "${_loader_dir}/../share/vulkan-loader/copyright"
            "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/vulkan-loader/copyright"
            # In the Vulkan SDK.
            "${_loader_dir}/../../LICENSE.txt"
            "$ENV{VULKAN_SDK}/LICENSE.txt")

        add_dependencies(opensupcom osc_bundle_vulkan)
    endif()


    # It must be the name of the file in Contents/MacOS/, or nothing starts.
    set(MACOSX_BUNDLE_EXECUTABLE_NAME      "opensupcom")
    set(MACOSX_BUNDLE_BUNDLE_NAME          "OpenSupcom")
    # The project's own address, the other way round.
    set(MACOSX_BUNDLE_GUI_IDENTIFIER       "org.opensupcom.OpenSupcom")
    set(MACOSX_BUNDLE_ICON_FILE            "${OSC_BUNDLE_ICON_NAME}")
    set(MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")
    set(MACOSX_BUNDLE_LONG_VERSION_STRING  "${PROJECT_VERSION}")
    set(MACOSX_BUNDLE_BUNDLE_VERSION       "${PROJECT_VERSION}")
    set(MACOSX_BUNDLE_COPYRIGHT            "OpenSupcom contributors. Licence: see LICENSE and NOTICE in Resources")
    # Into the build folder and copied from there, so that a build puts it back when it is
    # missing in the app.
    configure_file("${OSC_BUNDLE_CMAKE_DIR}/Info.plist.in"
                   "${CMAKE_BINARY_DIR}/Info.plist")

    # -- 3. The files in the app --
    # The program looks for them in Contents/Resources (src/platform/platform_paths_mac.mm).
    # They are copied from ${CMAKE_BINARY_DIR}/resources/bootstrap, where
    # src/bootstrap/CMakeLists.txt puts them.
    # A target and not a POST_BUILD step, because that only runs when the program is linked
    # again, and an app with missing files would stay broken.
    add_custom_command(
        OUTPUT "${OSC_APP_CONTENTS}/MacOS/opensupcom"
        COMMAND ${CMAKE_COMMAND} -E make_directory
                "${OSC_APP_CONTENTS}/MacOS"
        # A copy, and only when it has changed, or it would have to be signed again.
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:opensupcom>"
                "${OSC_APP_CONTENTS}/MacOS/opensupcom"
        DEPENDS opensupcom "$<TARGET_FILE:opensupcom>"
        COMMENT "Staging the executable into OpenSupcom.app"
        VERBATIM)

    # The Info.plist from the build folder.
    add_custom_target(osc_bundle_app ALL
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_BINARY_DIR}/Info.plist"
                "${OSC_APP_CONTENTS}/Info.plist"
        # All pictures come by the manifest; there is no other folder for them.
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${OSC_BUNDLE_ICNS}"
                "${OSC_APP_CONTENTS}/Resources/${OSC_BUNDLE_ICON_NAME}.icns"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_SOURCE_DIR}/LICENSE"
                "${OSC_APP_CONTENTS}/Resources/LICENSE"
        # The libraries inside the executable: their licences ask that the notices go wherever
        # the program goes.
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_SOURCE_DIR}/NOTICE"
                "${CMAKE_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
                "${OSC_APP_CONTENTS}/Resources"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_SOURCE_DIR}/LICENSES"
                "${OSC_APP_CONTENTS}/Resources/LICENSES"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${OSC_BUNDLE_CMAKE_DIR}/PROVENANCE.txt"
                "${OSC_APP_CONTENTS}/Resources/PROVENANCE.txt"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_SOURCE_DIR}/src/bootstrap/assets/PROVENANCE.txt"
                "${OSC_APP_CONTENTS}/Resources/bootstrap/assets/PROVENANCE.txt"
        DEPENDS "${OSC_APP_CONTENTS}/MacOS/opensupcom" "${OSC_BUNDLE_ICNS}"
        COMMENT "Staging Info.plist, icon, licence and provenance into OpenSupcom.app"
        VERBATIM)
    # Not a dependency of the program, because this one depends on it. ALL is enough.
    add_dependencies(osc_bundle_app osc_bundle_icon)

    # Which has to be there first.
    add_dependencies(opensupcom osc_bundle_icon osc_bootstrap_bundle)

    # A target of its own as well, because these files can change without the program.
    add_custom_target(osc_bootstrap_in_app ALL
        COMMAND ${CMAKE_COMMAND}
                -DSTAGE=${OSC_APP_CONTENTS}/Resources/bootstrap
                -DSOURCE=${CMAKE_BINARY_DIR}/resources/bootstrap
                -P "${CMAKE_SOURCE_DIR}/tools/prune_staged_bundle.cmake"
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
                "${CMAKE_BINARY_DIR}/resources/bootstrap"
                "${OSC_APP_CONTENTS}/Resources/bootstrap"
        COMMENT "Staging the bootstrap bundle into OpenSupcom.app")
    add_dependencies(osc_bootstrap_in_app osc_bootstrap_bundle)
    add_dependencies(opensupcom osc_bootstrap_in_app)

    # -- 4. Installing --
    # The app is complete already, so copying it does the same.
    install(DIRECTORY "${OSC_APP_DIR}" DESTINATION "."
            USE_SOURCE_PERMISSIONS)
endfunction()

_osc_apply_bundle_rules()
