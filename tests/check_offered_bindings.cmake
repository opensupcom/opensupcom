# No function that the engine registers may get lost: `--dump-bindings` against
# tools/offered_bindings.tsv. One that is missing is a failure, one that is new is only named.
# Arguments: ENGINE, REF.
cmake_minimum_required(VERSION 3.26)
execute_process(
    COMMAND "${ENGINE}" --dump-bindings
    OUTPUT_VARIABLE live
    ERROR_VARIABLE  ignored
    RESULT_VARIABLE rc
)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "opensupcom --dump-bindings failed (exit ${rc})")
endif()

file(READ "${REF}" want)

# Without the comments. Before the text is split, because one with a semicolon would become two
# entries.
string(REGEX REPLACE "#[^\n]*\n" "" live "\n${live}")
string(REGEX REPLACE "#[^\n]*\n" "" want "\n${want}")
string(REPLACE "\n" ";" live_l "${live}")
string(REPLACE "\n" ";" want_l "${want}")
set(filtered "")
foreach(l IN LISTS live_l)
    if(l)
        list(APPEND filtered "${l}")
    endif()
endforeach()
set(live_l "${filtered}")
set(filtered "")
foreach(l IN LISTS want_l)
    if(l)
        list(APPEND filtered "${l}")
    endif()
endforeach()
set(want_l "${filtered}")

# In any order, because Lua's tables have none.
list(SORT live_l)
list(SORT want_l)
if(NOT live_l STREQUAL want_l)
    # Which ones.
    set(removed "")
    foreach(l IN LISTS want_l)
        if(NOT l IN_LIST live_l)
            set(removed "${removed}\n  ${l}")
        endif()
    endforeach()
    if(removed)
        message(FATAL_ERROR
            "engine binding surface lost rows vs ${REF}:${removed}\n\n"
            "A C++ registration disappeared. If this is deliberate, reseal:\n"
            "  ./build-rel/opensupcom --dump-bindings > tools/offered_bindings.tsv")
    endif()
    # Only named.
    set(msg "")
    foreach(l IN LISTS live_l)
        if(NOT l IN_LIST want_l)
            set(msg "${msg}\n  ${l}")
        endif()
    endforeach()
    if(msg)
        message(WARNING
            "engine binding surface grew vs ${REF} (implemented bindings):${msg}")
    endif()
endif()
