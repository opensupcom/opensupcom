# osc_embed_lua(<target> <group> <folder>): the .lua files of the folder become part of the target.
# C++ includes "scripts/<group>.hpp" and says scripts::<group>::<file name>; scripts/embedded_script.hpp
# runs them. A new file is found by itself, a wrong name does not compile.
function(osc_embed_lua target group folder)
    get_filename_component(_dir "${folder}" ABSOLUTE)
    file(GLOB _lua CONFIGURE_DEPENDS "${_dir}/*.lua")
    set(_out "${CMAKE_BINARY_DIR}/embedded_lua/scripts")
    set(_cpp "${_out}/${group}.cpp")
    set(_hpp "${_out}/${group}.hpp")
    add_custom_command(
        OUTPUT "${_cpp}" "${_hpp}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/cmake/embed_lua.py"
                "${group}" "${_dir}" "${_hpp}" "${_cpp}"
        DEPENDS ${_lua} "${CMAKE_SOURCE_DIR}/cmake/embed_lua.py"
        COMMENT "Packing the Lua of ${group}"
        VERBATIM)
    target_sources(${target} PRIVATE "${_cpp}" "${_hpp}")
    target_include_directories(${target} PRIVATE "${CMAKE_BINARY_DIR}/embedded_lua")

    # `cmake --build <folder> --target osc_embedded_lua` packs the Lua and compiles nothing, for
    # tools that read the source with its headers.
    add_custom_target(osc_embed_${group} DEPENDS "${_cpp}" "${_hpp}")
    add_dependencies(${target} osc_embed_${group})
    if(NOT TARGET osc_embedded_lua)
        add_custom_target(osc_embedded_lua)
    endif()
    add_dependencies(osc_embedded_lua osc_embed_${group})
endfunction()
