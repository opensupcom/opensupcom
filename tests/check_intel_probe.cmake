# On SCMP_001 no script of FAF installs a trigger for what an army sees: the list is looked at
# many times and is always empty. If a new version of FAF does install one, this fails, and the
# triggers need a test of their own. The numbers of calls are logged. The binding itself is
# tested in test_entity_category_string.cpp.
# Arguments: ENGINE, PROFILE (faf).
cmake_minimum_required(VERSION 3.26)

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("intel probe gate (${PROFILE})" "${FA_PATH}" "${INIT}")

set(ENV{OSC_INTEL_PROBE} "1")
execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_001/SCMP_001_scenario.lua
            --ticks 300
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
unset(ENV{OSC_INTEL_PROBE})
set(all "${out}${err}")

string(REGEX MATCHALL "\\[intel-probe\\][^\n]*" probed_lines "${all}")
if(NOT probed_lines)
    message(FATAL_ERROR "intel probe gate (${PROFILE}): no [intel-probe] "
                        "lines at all — OSC_INTEL_PROBE did not reach the "
                        "engine. Output:\n${all}")
endif()
foreach(p ${probed_lines})
    message(STATUS "intel probe gate (${PROFILE}): ${p}")
endforeach()

# Without it the counters were off, and 0 would mean nothing.
set(armed FALSE)
foreach(p ${probed_lines})
    if("${p}" MATCHES "enabled")
        set(armed TRUE)
    endif()
endforeach()
if(NOT armed)
    message(FATAL_ERROR "intel probe gate (${PROFILE}): probe lines present "
                        "but no 'enabled' marker — inconsistent "
                        "instrumentation.")
endif()

if(NOT rc EQUAL 0)
    message(FATAL_ERROR "intel probe gate (${PROFILE}): engine exited "
                        "${rc}; boot must succeed for the probe to mean "
                        "anything. Output:\n${all}")
endif()

string(REGEX MATCH "IntelTriggerList samples=([0-9]+) max_entries=([0-9]+)"
       trig_line "${all}")
if(NOT trig_line)
    message(FATAL_ERROR "intel probe gate (${PROFILE}): no IntelTriggerList "
                        "sample line — OSC_INTEL_PROBE did not run. Output:\n"
                        "${all}")
endif()
set(samples "${CMAKE_MATCH_1}")
set(max_entries "${CMAKE_MATCH_2}")

if(samples LESS_EQUAL 0)
    message(FATAL_ERROR "intel probe gate (${PROFILE}): 0 samples over a "
                        "300-tick run — the sampler never fired, so this "
                        "gate proves nothing (denominator zero).")
endif()

if(NOT max_entries EQUAL 0)
    message(FATAL_ERROR "intel probe gate (${PROFILE}): IntelTriggerList "
                        "held ${max_entries} entries on a plain skirmish "
                        "boot of SCMP_001. Some script of this version installs "
                        "them, which this gate says none does.\n${all}")
endif()

message(STATUS "intel probe gate (${PROFILE}): trigger list empty across "
               "${samples} samples — no skirmish script installs intel "
               "triggers on SCMP_001.")
