# The tests that draw, under Metal's own checks: nothing may read past the end of what is bound
# to it. A draw that does not bind its descriptor set reads what lies there instead. Mostly
# nobody notices, but now and then the graphics chip fails, and with it every program that is
# drawing.
# Argument: TESTS, the osc_tests program.
cmake_minimum_required(VERSION 3.26)
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env MTL_DEBUG_LAYER=1 MTL_DEBUG_LAYER_ERROR_MODE=nslog
            MTL_SHADER_VALIDATION=1 MTL_SHADER_VALIDATION_REPORT_TO_STDERR=1
            MTL_SHADER_VALIDATION_FAIL_MODE=zerofill OSC_MUTE_AUDIO=1
            "${TESTS}" "[gpu]"
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null)
set(all "${out}${err}")

if(all MATCHES "no Vulkan (instance|device)[^\n]*")
    message(STATUS "gpu tests, checked: ${CMAKE_MATCH_0}")
    message(STATUS "SKIP")
    cmake_language(EXIT 77)
endif()
# Both kinds have to be on, or this asks nothing.
foreach(kind API GPU)
    if(NOT all MATCHES "Metal ${kind} Validation Enabled")
        message(FATAL_ERROR "gpu tests, checked: Metal's ${kind} checks were not on")
    endif()
endforeach()

# "Invalid Metal usage" is what a shader did, "... Errors Validation" what a call did; the
# line after either says what.
string(REGEX MATCHALL "(Invalid Metal usage: |Errors? Validation\n)[^\n]*" said "${all}")
if(said)
    list(LENGTH said count)
    list(REMOVE_DUPLICATES said)
    string(REPLACE ";" "\n  " said "${said}")
    message(FATAL_ERROR "gpu tests, checked: ${count} complaints\n  ${said}")
endif()
if(NOT all MATCHES "All tests passed \\([0-9]+ assertions in ([0-9]+) test cases\\)" OR NOT rc EQUAL 0)
    message(FATAL_ERROR "gpu tests, checked: the tests did not pass (exit ${rc})")
endif()
message(STATUS "gpu tests, checked: ${CMAKE_MATCH_1} tests, and Metal has nothing to say")
