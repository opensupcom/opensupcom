# `--tmd-test`: a tactical missile is shot down. By a beam (urb4201), and by a flare that turns
# it away (uab4201). The same missile at the same place does damage when the defender holds its
# fire.
# The paths come from the environment, see osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)

if(NOT DEFINED ENGINE OR NOT EXISTS "${ENGINE}")
    message(STATUS "tmd: no engine binary at '${ENGINE}'")
    cmake_language(EXIT 77)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "vanilla")
osc_require_game_install("tmd" "${FA_PATH}" "${INIT}")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            "OSC_MUTE_AUDIO=1"
            --unset=VK_ICD_FILENAMES
            "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_039/SCMP_039_scenario.lua
            --tmd-test
            --log-level info
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    INPUT_FILE /dev/null)
set(log "${out}${err}")

set(missing "")
foreach(expected
        "tmd urb4201: acquisition works"
        "tmd urb4201: hold-fire control damages defender"
        "tmd urb4201: INTERCEPTED"
        "tmd uab4201: acquisition works"
        "tmd uab4201: hold-fire control damages defender"
        "tmd uab4201: INTERCEPTED")
    if(NOT log MATCHES "\\[PASS\\] ${expected}")
        set(missing "${missing}\n  ${expected}")
    endif()
endforeach()

# How it was done, and not only that it was.
foreach(defender urb4201 uab4201)
    if(NOT log MATCHES "\\[tmd-causal\\] ${defender} watched=[1-9][0-9]* terminal=(interception|expiry) pos=\\([^\n]+defenderDamage=0 ")
        set(missing "${missing}\n  ${defender} per-projectile causal observation")
    endif()
endforeach()

# The game has such weapons and such missiles.
if(NOT log MATCHES "\\[tmd-denom\\] antiProjWeapons=[1-9][0-9]* tacticalMissileProjectiles=[1-9][0-9]*")
    set(missing "${missing}\n  corpus denominator (antiProjWeapons / tacticalMissileProjectiles both > 0)")
endif()

# The flare's own script was asked.
if(NOT log MATCHES "\\[tmd-flare\\] uab4201: flareDispatches=[1-9][0-9]*")
    set(missing "${missing}\n  [tmd-flare] uab4201 flareDispatches > 0 (redirect sphere was exercised)")
endif()

if(missing OR NOT rc EQUAL 0)
    string(REGEX MATCHALL "\\[(FAIL|PASS)\\][^\n]*" verdicts "${log}")
    string(REPLACE ";" "\n  " verdicts "${verdicts}")
    message(FATAL_ERROR
        "--tmd-test FAILED (engine exit ${rc}).\n"
        "Missing assertions:${missing}\n"
        "Harness verdicts:\n  ${verdicts}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} "
        "--map /maps/SCMP_039/SCMP_039_scenario.lua --tmd-test --log-level info")
endif()

message(STATUS "tmd: all 6 causal/control verdicts reached, denominators non-empty, "
               "engine exit 0")
