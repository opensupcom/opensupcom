# OnBeat comes once for each tick and not for each frame, as in retail (exe 0x00843810). The
# numbers come from the program's own loop, which logs them at its end. With --capture-frames
# each frame is 1/60 s, so there are exactly 6 frames for each tick.
#   frames > 0 and beats > 0
#   beats == ticks + paused    none is lost, and none comes from elsewhere
#   frames > beats
#   5.0 <= frames/beats <= 7.0
# The game is paused from frame 60 to frame 120. The figures of how even the frames were have
# those 60 apart, and all others but the few before the first tick and the last.
# Arguments: ENGINE, PROFILE (faf | vanilla). The paths come from the environment, see
# osc_game_env.cmake.
cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("beat cadence gate (${PROFILE})" "${FA_PATH}" "${INIT}")

set(capdir "${CMAKE_CURRENT_BINARY_DIR}/beat-cadence-${PROFILE}")
file(REMOVE_RECURSE "${capdir}")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            "OSC_STAGE_UI_LUA=if osc_stage_run == 1 then SessionRequestPause() else SessionResume() end"
            "OSC_STAGE_UI_FRAME=60,120"
            "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --capture-frames 180
            --capture-dir "${capdir}"
    OUTPUT_VARIABLE out
    ERROR_VARIABLE  err
    RESULT_VARIABLE rc
    INPUT_FILE /dev/null
)
set(all "${out}${err}")

string(REGEX MATCHALL "\\[beatcadence\\][^\n]*" evidence "${all}")
foreach(line IN LISTS evidence)
    message(STATUS "beat cadence gate (${PROFILE}): ${line}")
endforeach()

string(FIND "${all}" "[capture] no window, so no frame to save" no_window)
if(NOT rc EQUAL 0 AND NOT no_window EQUAL -1)
    message(STATUS "beat cadence gate (${PROFILE}): no window to draw in — SKIPPED, not passed")
    cmake_language(EXIT 77)
endif()
if(NOT rc EQUAL 0)
    message(FATAL_ERROR
        "beat cadence gate (${PROFILE}): the engine exited ${rc}.\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua \\\n"
        "    --capture-frames 180 --capture-dir ${capdir}")
endif()

# Without this line the loop has not run.
if(NOT evidence)
    message(FATAL_ERROR
        "beat cadence gate (${PROFILE}) exited 0 but printed no [beatcadence] "
        "summary — main()'s frame loop never ran, so nothing was asserted.")
endif()

string(REGEX MATCH
    "\\[beatcadence\\] frames=([0-9]+) sim_ticks=([0-9]+) beats=([0-9]+) paused_beats=([0-9]+)"
    m "${all}")
if(NOT m)
    message(FATAL_ERROR
        "beat cadence gate (${PROFILE}): the [beatcadence] line did not carry "
        "the four counters this gate reads. Line(s):\n  ${evidence}")
endif()
set(frames ${CMAKE_MATCH_1})
set(ticks  ${CMAKE_MATCH_2})
set(beats  ${CMAKE_MATCH_3})
set(pbeats ${CMAKE_MATCH_4})

if(frames LESS 1 OR beats LESS 1)
    message(FATAL_ERROR
        "beat cadence gate (${PROFILE}): VACUOUS — frames=${frames} "
        "beats=${beats}. A zero denominator satisfies every ratio below.")
endif()

math(EXPR expect "${ticks} + ${pbeats}")
if(NOT beats EQUAL expect)
    message(FATAL_ERROR
        "beat cadence gate (${PROFILE}): OnBeat ran ${beats} time(s) for "
        "${ticks} sim tick(s) + ${pbeats} paused beat(s) = ${expect}. "
        "gamemain.lua:436 — 'this function is called whenever the sim beats'.")
endif()

if(pbeats LESS 1)
    message(FATAL_ERROR "beat cadence gate (${PROFILE}): the pause had no beats, so it was none")
endif()

string(REGEX MATCH "\\[frames\\] playing: ([0-9]+) in " m "${all}")
set(playing "${CMAKE_MATCH_1}")
string(REGEX MATCH "\\[frames\\] paused: ([0-9]+) in " m "${all}")
set(standing "${CMAKE_MATCH_1}")
if(NOT standing EQUAL 60)
    message(FATAL_ERROR
        "beat cadence gate (${PROFILE}): the pause lasted 60 frames, and the log says '${standing}'")
endif()
math(EXPR uncounted "${frames} - ${playing} - ${standing}")
if(uncounted LESS 1 OR uncounted GREATER 10)
    message(FATAL_ERROR
        "beat cadence gate (${PROFILE}): of ${frames} frames ${playing} played and ${standing} paused. "
        "Only those up to the first tick, about 7, and the last are not counted.")
endif()

if(NOT frames GREATER beats)
    message(FATAL_ERROR
        "beat cadence gate (${PROFILE}): frames=${frames} is not greater than "
        "beats=${beats}. With dt pinned at 1/60 s and SECONDS_PER_TICK 0.1 a "
        "frame loop must out-run the beat 6:1; equality is the per-frame "
        "defect or a renderer that stopped drawing.")
endif()

math(EXPR ratio_x100 "(${frames} * 100) / ${beats}")
if(ratio_x100 LESS 500 OR ratio_x100 GREATER 700)
    message(FATAL_ERROR
        "beat cadence gate (${PROFILE}): frames/beats = ${ratio_x100}/100, "
        "outside [5.00, 7.00]. Pinned dt (1/60 s) over a 0.1 s tick means "
        "exactly 6 frames per beat; anything else means the beat is not "
        "riding the sim tick.")
endif()

message(STATUS
    "beat cadence gate (${PROFILE}): CADENCE PASS — ${beats} beat(s) for "
    "${ticks} tick(s) + ${pbeats} paused beat(s) over ${frames} frame(s) "
    "(${ratio_x100}/100 frames per beat)")

file(REMOVE_RECURSE "${capdir}")

# -- The game's speed --
# In a second run. GetGameSpeed() and GetSimRate() are whole steps, and 0 is the ordinary speed;
# FAF's scripts ask for `rate > 0`. See run_sim_rate_gate.
execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --map /maps/SCMP_009/SCMP_009_scenario.lua
            --simrate-test
    OUTPUT_VARIABLE rout
    ERROR_VARIABLE  rerr
    RESULT_VARIABLE rrc
    INPUT_FILE /dev/null
)
set(rall "${rout}${rerr}")
string(REGEX MATCHALL "\\[simrate\\][^\n]*" revidence "${rall}")
foreach(line IN LISTS revidence)
    message(STATUS "beat cadence gate (${PROFILE}): ${line}")
endforeach()

if(NOT revidence)
    message(FATAL_ERROR
        "beat cadence gate (${PROFILE}): part RATE printed no [simrate] "
        "evidence line — the probe never ran, so nothing was asserted.")
endif()

if(NOT rrc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" rfails "${rall}")
    string(REPLACE ";" "\n  " rfails "${rfails}")
    message(FATAL_ERROR
        "beat cadence gate (${PROFILE}): part RATE FAILED (exit ${rrc}).\n  "
        "${rfails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} \\\n"
        "    --map /maps/SCMP_009/SCMP_009_scenario.lua --simrate-test")
endif()

# -- The tests' own frames --
# The tests without a window make their frames themselves (pump_ui_frames and others) and have
# to follow the same rule. `--pump-cadence-test` runs them and logs what they did, and
# tools/audit_beat_cadence.py finds any other place that calls OnBeat in a loop.
execute_process(
    COMMAND "${ENGINE}"
            --init "${INIT}"
            --fa-path "${FA_PATH}"
            --pump-cadence-test
    OUTPUT_VARIABLE pout
    ERROR_VARIABLE  perr
    RESULT_VARIABLE prc
    INPUT_FILE /dev/null
)
set(pall "${pout}${perr}")
string(REGEX MATCHALL "\\[pumpcadence\\][^\n]*" pevidence "${pall}")
foreach(line IN LISTS pevidence)
    message(STATUS "beat cadence gate (${PROFILE}): ${line}")
endforeach()

if(NOT pevidence)
    message(FATAL_ERROR
        "beat cadence gate (${PROFILE}): part PUMP printed no [pumpcadence] "
        "evidence line — the pumps never ran, so nothing was asserted.")
endif()

if(NOT prc EQUAL 0)
    string(REGEX MATCHALL "\\[FAIL\\][^\n]*" pfails "${pall}")
    string(REPLACE ";" "\n  " pfails "${pfails}")
    message(FATAL_ERROR
        "beat cadence gate (${PROFILE}): part PUMP FAILED (exit ${prc}).\n  "
        "${pfails}\n"
        "Reproduce:\n"
        "  ${ENGINE} --init ${INIT} --fa-path ${FA_PATH} --pump-cadence-test")
endif()

find_package(Python3 COMPONENTS Interpreter QUIET)
if(NOT Python3_Interpreter_FOUND)
    message(FATAL_ERROR
        "beat cadence gate (${PROFILE}): part PUMP needs python3 for the source "
        "half (tools/audit_beat_cadence.py) and did not find one. A skipped "
        "half of a control is a control that is not there.")
endif()

# First the test of the checker itself.
execute_process(
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_LIST_DIR}/../tools/audit_beat_cadence.py" --selftest
    OUTPUT_VARIABLE fout
    ERROR_VARIABLE  ferr
    RESULT_VARIABLE frc
)
string(REGEX MATCH "fixtures: [0-9]+ case\\(s\\), [0-9]+ failing" fsummary "${fout}")
message(STATUS "beat cadence gate (${PROFILE}): ${fsummary}")
if(NOT frc EQUAL 0)
    message(FATAL_ERROR
        "beat cadence gate (${PROFILE}): part PUMP FIXTURES FAILED (exit "
        "${frc}) — the source audit below cannot be trusted.\n${fout}${ferr}")
endif()

execute_process(
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_LIST_DIR}/../tools/audit_beat_cadence.py" --check
    OUTPUT_VARIABLE aout
    ERROR_VARIABLE  aerr
    RESULT_VARIABLE arc
)
string(REGEX MATCH "call_on_beat call sites: [0-9]+[^\n]*" asummary "${aout}")
message(STATUS "beat cadence gate (${PROFILE}): ${asummary}")
if(NOT arc EQUAL 0)
    message(FATAL_ERROR
        "beat cadence gate (${PROFILE}): part PUMP source audit FAILED "
        "(exit ${arc}).\n${aout}${aerr}")
endif()

message(STATUS
    "beat cadence gate (${PROFILE}): PUMP PASS — the harness pumps and "
    "main() share one cadence rule (osc::lua::beats_for_frame), and no "
    "call_on_beat sits inside a frame loop")
