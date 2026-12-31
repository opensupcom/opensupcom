# Which functions do nothing: `--dump-stubs` against tools/live_stubs.tsv.
# Arguments: ENGINE, REF.
cmake_minimum_required(VERSION 3.26)
execute_process(
    COMMAND "${ENGINE}" --dump-stubs
    OUTPUT_VARIABLE live
    ERROR_VARIABLE  ignored
    RESULT_VARIABLE rc
    ENCODING UTF-8 # or CMake takes the code page on Windows
)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "opensupcom --dump-stubs failed (exit ${rc})")
endif()

file(READ "${REF}" want)

# In any order, because Lua's tables have none.
string(REPLACE "\n" ";" live_l "${live}")
string(REPLACE "\n" ";" want_l "${want}")
list(SORT live_l)
list(SORT want_l)
if(NOT live_l STREQUAL want_l)
    # Which ones.
    string(REPLACE "\n" ";" live_lines "${live}")
    string(REPLACE "\n" ";" want_lines "${want}")
    set(msg "")
    foreach(l IN LISTS live_lines)
        if(l AND NOT l MATCHES "^#" AND NOT l IN_LIST want_lines)
            set(msg "${msg}\n  NEW STUB (a real binding became a no-op?): ${l}")
        endif()
    endforeach()
    foreach(l IN LISTS want_lines)
        if(l AND NOT l MATCHES "^#" AND NOT l IN_LIST live_lines)
            set(msg "${msg}\n  NO LONGER A STUB (implemented — regenerate): ${l}")
        endif()
    endforeach()
    message(FATAL_ERROR
        "live stub surface differs from ${REF}:${msg}\n\n"
        "If this is intended, record it:\n"
        "  ./build-rel/opensupcom --dump-stubs > tools/live_stubs.tsv\n"
        "  python3 tools/binding_ledger.py --update-baseline")
endif()
