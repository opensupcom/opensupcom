# Where the games are, asked when a test runs. If the paths were written into the tests when the
# build is configured, a shell without .opensupcom.env would leave them empty for good, and the
# tests would be skipped without anybody noticing. Skipping is exit code 77, here as in the
# tools.
cmake_minimum_required(VERSION 3.26)

# The folder of the game: a -D<out_var>= of the test, else OSC_FA_PATH.
function(osc_resolve_fa_path out_var)
    set(v "${${out_var}}")
    if(NOT v)
        set(v "$ENV{OSC_FA_PATH}")
    endif()
    set(${out_var} "${v}" PARENT_SCOPE)
endfunction()

# OSC_FAF_PATH (--faf-data) and OSC_FAF_INIT (--init) have to belong to the same FAF.
# init_faf.lua mounts the scripts beside itself, so with only one of them changed the run would
# have the data of one version and the scripts of another. Checked for the usual layout,
# <folder>/bin/init_faf.lua.
function(osc_assert_faf_corpus_pair init)
    set(faf_path "$ENV{OSC_FAF_PATH}")
    if(NOT faf_path OR NOT init)
        return()
    endif()
    get_filename_component(init_bin "${init}" DIRECTORY)
    get_filename_component(init_bin_name "${init_bin}" NAME)
    if(NOT init_bin_name STREQUAL "bin")
        return()
    endif()
    get_filename_component(init_tree "${init_bin}" DIRECTORY)
    get_filename_component(init_tree "${init_tree}" REALPATH)
    get_filename_component(want_tree "${faf_path}" REALPATH)
    if(NOT init_tree STREQUAL want_tree)
        message(FATAL_ERROR
            "FAF corpus mismatch -- this run would mix two trees, so any number "
            "it produced would be attributed to a corpus that was never loaded.\n"
            "  OSC_FAF_PATH (gamedata) : ${want_tree}\n"
            "  OSC_FAF_INIT (lua)      : ${init_tree}  <- from ${init}\n"
            "Switching corpus means switching BOTH:\n"
            "  export OSC_FAF_PATH=\"${want_tree}\"\n"
            "  export OSC_FAF_INIT=\"${want_tree}/bin/init_faf.lua\"\n"
            "(.opensupcom.env hardcodes OSC_FAF_INIT, so sourcing it and then "
            "exporting only OSC_FAF_PATH is exactly how this happens.)")
    endif()
endfunction()

# The init file of a profile, faf or vanilla. OSC_INIT for any other.
function(osc_resolve_init out_var profile)
    set(v "${${out_var}}")
    if(NOT v)
        if(profile STREQUAL "faf")
            set(v "$ENV{OSC_FAF_INIT}")
        else()
            set(v "$ENV{OSC_VANILLA_INIT}")
        endif()
    endif()
    if(NOT v)
        set(v "$ENV{OSC_INIT}")
    endif()
    if(profile STREQUAL "faf")
        osc_assert_faf_corpus_pair("${v}")
    endif()
    set(${out_var} "${v}" PARENT_SCOPE)
endfunction()

# Skips (77) and says which variable is missing. Whether that could have been avoided is for
# gate_env_audit to say.
function(osc_require_game_install label fa_path init)
    if(NOT fa_path OR NOT IS_DIRECTORY "${fa_path}")
        message(STATUS
            "${label}: no FA install at '${fa_path}' (set OSC_FA_PATH — "
            "source ./.opensupcom.env) — SKIPPED, not passed")
        cmake_language(EXIT 77)
    endif()
    if(NOT init OR NOT EXISTS "${init}")
        message(STATUS
            "${label}: no init lua at '${init}' (set OSC_VANILLA_INIT / "
            "OSC_FAF_INIT — source ./.opensupcom.env) — SKIPPED, not passed")
        cmake_language(EXIT 77)
    endif()
endfunction()
