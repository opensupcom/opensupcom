# `--naval-test`: ships on SCMP_020.
#   M  a ship crosses deep water in a time that fits its speed, and by a fairly straight way (at least 0.7 of what it has covered)
#   E  two enemies fight: there are shells and damage
#   S  two of one army cross each other's way, both arrive, and they are never closer than 1.5 ogrids
# The speeds and ranges come from the blueprints.
# Arguments: ENGINE, PROFILE (faf | vanilla).
cmake_minimum_required(VERSION 3.26)

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("naval gate (${PROFILE})" "${FA_PATH}" "${INIT}")

set(ENV{OSC_MUTE_AUDIO} "1")
execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_020/SCMP_020_scenario.lua
            --naval-test
            --ticks 10
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
unset(ENV{OSC_MUTE_AUDIO})
set(all "${out}${err}")

string(REGEX MATCHALL "\\[naval\\] [MES]:[^\n]*" phase_lines "${all}")
if(phase_lines)
    string(REPLACE ";" "\n  " phase_msg "${phase_lines}")
    message(STATUS "naval gate (${PROFILE}):\n  ${phase_msg}")
endif()

# All three have run.
foreach(phase "M:" "E:" "S:")
    set(found FALSE)
    foreach(line ${phase_lines})
        if(line MATCHES "^\\[naval\\] ${phase} ")
            set(found TRUE)
        endif()
    endforeach()
    if(NOT found)
        message(FATAL_ERROR "naval gate (${PROFILE}): phase ${phase} never "
            "printed — the fixture did not run to that phase (engine exit "
            "${rc}).\n${all}")
    endif()
endforeach()

string(REPLACE "\n" ";" all_lines "${all}")
set(passes 0)
foreach(line ${all_lines})
    if(line MATCHES "\\[PASS\\] naval [MES]:")
        math(EXPR passes "${passes} + 1")
    endif()
endforeach()

message(STATUS "DEBUG passes=${passes} all_lines=${CMAKE_ARGC}")
if(passes LESS 3)
    message(FATAL_ERROR "naval gate (${PROFILE}): only ${passes} of 3 "
        "mechanism phases PASSED (engine exit ${rc}). See the phase lines "
        "above.\n${all}")
endif()

if(NOT all MATCHES "\\[PASS\\] naval gates")
    message(FATAL_ERROR "naval gate (${PROFILE}): no aggregate naval PASS "
        "line (engine exit ${rc}).\n${all}")
endif()

message(STATUS "naval gate (${PROFILE}): all 3 mechanism phases passed.")
