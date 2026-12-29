# Maps from the vault are mounted: as many as there are folders on the disk, counted here, and
# at least one. Without any the test is skipped (77).
cmake_minimum_required(VERSION 3.26)

include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "faf")
osc_require_game_install("vault mounts gate (${PROFILE})" "${FA_PATH}" "${INIT}")

# In FAF's folder, where its client puts them, and not in the game's.
set(FAF_ROOT "$ENV{OSC_FAF_PATH}")
if(NOT IS_DIRECTORY "${FAF_ROOT}")
    message(STATUS "vault mounts gate (${PROFILE}): no FAF root "
                   "(OSC_FAF_PATH unset) — nothing to measure here")
    cmake_language(EXIT 77)
endif()

set(VAULT_MAPS_DIR "${FAF_ROOT}/user/My Games/Gas Powered Games/Supreme Commander Forged Alliance/maps")

if(NOT IS_DIRECTORY "${VAULT_MAPS_DIR}")
    message(STATUS "vault mounts gate (${PROFILE}): no downloaded maps at "
                   "${VAULT_MAPS_DIR} — nothing to measure here")
    cmake_language(EXIT 77)
endif()

# Folders with a *_scenario.lua, as the game's script counts them.
file(GLOB children RELATIVE "${VAULT_MAPS_DIR}" "${VAULT_MAPS_DIR}/*")
set(M 0)
foreach(child ${children})
    if(IS_DIRECTORY "${VAULT_MAPS_DIR}/${child}")
        file(GLOB scen "${VAULT_MAPS_DIR}/${child}/*_scenario.lua")
        list(LENGTH scen has_scen)
        if(has_scen GREATER 0)
            math(EXPR M "${M} + 1")
        endif()
    endif()
endforeach()

if(M EQUAL 0)
    message(STATUS "vault mounts gate (${PROFILE}): ${VAULT_MAPS_DIR} has "
                   "map directories but none with a scenario file")
    cmake_language(EXIT 77)
endif()

set(ENV{OSC_MUTE_AUDIO} "1")
execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --ticks 20
            --log-level info
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
unset(ENV{OSC_MUTE_AUDIO})
set(all "${out}${err}")

string(REGEX MATCH "\\[vault\\] vault maps mounted: ([0-9]+)" kline "${all}")
if(NOT kline)
    message(FATAL_ERROR "vault mounts gate (${PROFILE}): no '[vault] vault "
                        "maps mounted:' census in the log — instrument or "
                        "corpus drifted.\n${all}")
endif()
set(K "${CMAKE_MATCH_1}")

if(NOT K GREATER 0)
    message(FATAL_ERROR "vault mounts gate (${PROFILE}): mounted 0 of ${M} "
                        "vault maps.\n${all}")
endif()

if(NOT K EQUAL M)
    message(FATAL_ERROR "vault mounts gate (${PROFILE}): mounted K=${K} of "
                        "M=${M} vault maps. Every on-disk map with a "
                        "scenario file must mount; a mismatch means maps are "
                        "silently skipped.\n${all}")
endif()

message(STATUS "vault mounts gate (${PROFILE}): mounted K=${K} of M=${M} "
               "disk-read vault maps.")
