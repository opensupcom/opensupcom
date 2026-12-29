# No function crashes on bad arguments. `--conformance` calls each of them in both Lua states:
# with none, with nil, with four times nil, and with wrong types. An error is a good answer, and
# so is none at all.
# Argument: ENGINE.
cmake_minimum_required(VERSION 3.26)
execute_process(
    COMMAND "${ENGINE}" --conformance
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  ignored
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null      # dofile()/loadfile() would otherwise read stdin
)
if(NOT rc EQUAL 0)
    # Each line is written at once, so the last ones name the function.
    string(REPLACE "\n" ";" lines "${out}")
    list(LENGTH lines n)
    set(tail "")
    if(n GREATER 1)
        math(EXPR last "${n} - 2")
        list(GET lines ${last} tail)
    endif()
    message(FATAL_ERROR
        "a binding crashed the process on hostile arguments (exit ${rc}).\n"
        "Last completed probe: ${tail}\n"
        "The binding that crashed is the NEXT one in sorted order. Reproduce:\n"
        "  ${ENGINE} --conformance < /dev/null | tail -5")
endif()

# It must have called some.
string(REGEX MATCHALL "\n" newlines "${out}")
list(LENGTH newlines count)
if(count LESS 5000)
    message(FATAL_ERROR
        "conformance sweep only produced ${count} probes; expected >5000. "
        "Did the binding surface collapse, or the walker stop early?")
endif()
