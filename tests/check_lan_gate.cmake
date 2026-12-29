# Two programs over a real connection. One waits, the other connects, and only both together can
# say whether it went well: their checksums have to agree. With `--mp-desync` one of them goes
# wrong on purpose, and then both have to notice. Needs no game.
# Arguments:
#   ENGINE  the program
#   MODE    mp | lan | mpdesync
#   PORT    another one for each test, because they may run at the same time
cmake_minimum_required(VERSION 3.26)
if(MODE STREQUAL "lan")
    set(HOST_FLAG --lan-host)
    set(JOIN_FLAG --lan-join)
    set(EXTRA "")
    set(TAG "[lan]")
    set(LABEL "lan lobby gate")
elseif(MODE STREQUAL "mpdesync")
    set(HOST_FLAG --mp-host)
    set(JOIN_FLAG --mp-join)
    set(EXTRA --mp-desync)
    set(TAG "[mp]")
    set(LABEL "mp lan gate (injected desync)")
else()
    set(HOST_FLAG --mp-host)
    set(JOIN_FLAG --mp-join)
    set(EXTRA "")
    set(TAG "[mp]")
    set(LABEL "mp lan gate")
endif()

set(repro
    "  ${ENGINE} ${HOST_FLAG} --mp-port ${PORT} ${EXTRA} &\n"
    "  ${ENGINE} ${JOIN_FLAG} 127.0.0.1 --mp-port ${PORT} ${EXTRA}")

# The first has to listen before the second calls, so it runs in the background.
find_program(SH_EXE sh REQUIRED)
set(hostlog "${WORKDIR}/host.log")
set(joinlog "${WORKDIR}/join.log")
file(MAKE_DIRECTORY "${WORKDIR}")

if(EXTRA)
    set(extra_sh "${EXTRA}")
else()
    set(extra_sh "")
endif()

# One shell for both, which waits for both and gives both exit codes.
set(script "${WORKDIR}/run.sh")
file(WRITE "${script}"
"#!/bin/sh\n"
"\"$1\" $2 --mp-port $4 $5 > \"$6\" 2>&1 &\n"
"hp=$!\n"
"sleep 3\n"
"\"$1\" $3 127.0.0.1 --mp-port $4 $5 > \"$7\" 2>&1 &\n"
"jp=$!\n"
"wait $hp; hr=$?\n"
"wait $jp; jr=$?\n"
"echo \"HOST_RC=$hr JOIN_RC=$jr\"\n"
"exit 0\n")

execute_process(
    COMMAND "${SH_EXE}" "${script}" "${ENGINE}" "${HOST_FLAG}" "${JOIN_FLAG}"
            "${PORT}" "${extra_sh}" "${hostlog}" "${joinlog}"
    OUTPUT_VARIABLE driver_out
    ERROR_VARIABLE  driver_err
    RESULT_VARIABLE driver_rc
    TIMEOUT 180)

if(NOT EXISTS "${hostlog}" OR NOT EXISTS "${joinlog}")
    message(FATAL_ERROR
        "${LABEL}: one of the two processes produced no log at all "
        "(driver rc ${driver_rc}).\n${driver_out}${driver_err}\n"
        "Reproduce:\n${repro}")
endif()
file(READ "${hostlog}" hostall)
file(READ "${joinlog}" joinall)

if(NOT driver_out MATCHES "HOST_RC=([0-9]+) JOIN_RC=([0-9]+)")
    message(FATAL_ERROR
        "${LABEL}: the two-process driver did not report both exit codes "
        "(rc ${driver_rc}) — one of the engines was still running when the "
        "driver gave up, so neither verdict below can be trusted.\n"
        "${driver_out}${driver_err}\nReproduce:\n${repro}")
endif()
set(host_rc "${CMAKE_MATCH_1}")
set(join_rc "${CMAKE_MATCH_2}")
message(STATUS "${LABEL}: host exit ${host_rc}, client exit ${join_rc}")

if(NOT host_rc EQUAL 0 OR NOT join_rc EQUAL 0)
    message(FATAL_ERROR
        "${LABEL} FAILED (host ${host_rc}, client ${join_rc}).\n"
        "--- host ---\n${hostall}\n--- client ---\n${joinall}\n"
        "Reproduce:\n${repro}")
endif()

# They have met. Otherwise two checksums could agree by chance.
if(NOT hostall MATCHES "LockstepSession attached")
    message(FATAL_ERROR
        "${LABEL}: the HOST never attached a LockstepSession, so it measured "
        "nothing.\n--- host ---\n${hostall}\nReproduce:\n${repro}")
endif()
if(NOT joinall MATCHES "LockstepSession attached")
    message(FATAL_ERROR
        "${LABEL}: the CLIENT never attached a LockstepSession, so it measured "
        "nothing.\n--- client ---\n${joinall}\nReproduce:\n${repro}")
endif()

if(MODE STREQUAL "lan")
    set(host_re "HOST RESULT tick=([0-9]+) checksum=(0x[0-9a-f]+) rng=(0x[0-9a-f]+) desynced=([a-z]+) dropped=([0-9]+)")
    set(join_re "CLIENT RESULT tick=([0-9]+) checksum=(0x[0-9a-f]+) rng=(0x[0-9a-f]+) desynced=([a-z]+) dropped=([0-9]+)")
else()
    set(host_re "HOST RESULT: tick=([0-9]+) checksum=(0x[0-9a-f]+) desynced=([a-z]+)")
    set(join_re "CLIENT RESULT: tick=([0-9]+) checksum=(0x[0-9a-f]+) desynced=([a-z]+)")
endif()

if(NOT hostall MATCHES "${host_re}")
    message(FATAL_ERROR
        "${LABEL}: the host printed no RESULT line (exit 0) — it exited "
        "cleanly without ever finishing the match.\n--- host ---\n${hostall}\n"
        "Reproduce:\n${repro}")
endif()
set(host_tick "${CMAKE_MATCH_1}")
set(host_sum "${CMAKE_MATCH_2}")
if(MODE STREQUAL "lan")
    set(host_rng "${CMAKE_MATCH_3}")
    set(host_desync "${CMAKE_MATCH_4}")
else()
    set(host_desync "${CMAKE_MATCH_3}")
endif()

if(NOT joinall MATCHES "${join_re}")
    message(FATAL_ERROR
        "${LABEL}: the client printed no RESULT line (exit 0).\n"
        "--- client ---\n${joinall}\nReproduce:\n${repro}")
endif()
set(join_tick "${CMAKE_MATCH_1}")
set(join_sum "${CMAKE_MATCH_2}")
if(MODE STREQUAL "lan")
    set(join_rng "${CMAKE_MATCH_3}")
    set(join_desync "${CMAKE_MATCH_4}")
else()
    set(join_desync "${CMAKE_MATCH_3}")
endif()

message(STATUS "${LABEL}: host tick=${host_tick} sum=${host_sum} "
               "desynced=${host_desync}; client tick=${join_tick} "
               "sum=${join_sum} desynced=${join_desync}")

if(host_tick LESS 1 OR NOT host_tick EQUAL join_tick)
    message(FATAL_ERROR
        "${LABEL}: the two sides ran different tick counts (host ${host_tick}, "
        "client ${join_tick}) — comparing their checksums would be comparing "
        "different runs.\nReproduce:\n${repro}")
endif()

if(MODE STREQUAL "mpdesync")
    # With the fault: they must not agree.
    if(host_sum STREQUAL join_sum)
        message(FATAL_ERROR
            "${LABEL}: --mp-desync injected a divergence and the two "
            "checksums are still IDENTICAL (${host_sum}). The lockstep "
            "comparison is not comparing — every green sync lane above is "
            "vacuous.\nReproduce:\n${repro}")
    endif()
    if(NOT host_desync STREQUAL "true" OR NOT join_desync STREQUAL "true")
        message(FATAL_ERROR
            "${LABEL}: checksums diverged but desynced=${host_desync}/"
            "${join_desync} — the divergence was not DETECTED, only present.\n"
            "Reproduce:\n${repro}")
    endif()
else()
    if(NOT host_sum STREQUAL join_sum)
        message(FATAL_ERROR
            "${LABEL}: DESYNC — host checksum ${host_sum}, client "
            "${join_sum} at tick ${host_tick}.\n"
            "--- host ---\n${hostall}\n--- client ---\n${joinall}\n"
            "Reproduce:\n${repro}")
    endif()
    if(NOT host_desync STREQUAL "false" OR NOT join_desync STREQUAL "false")
        message(FATAL_ERROR
            "${LABEL}: the checksums match but a side reported "
            "desynced=${host_desync}/${join_desync}.\n"
            "Reproduce:\n${repro}")
    endif()
    if(MODE STREQUAL "lan")
        if(NOT host_rng STREQUAL join_rng)
            message(FATAL_ERROR
                "${LABEL}: the lobby seed did not propagate — host rng "
                "${host_rng}, client ${join_rng}. Matching checksums over "
                "different rng streams would mean the sim is not consuming "
                "the seed.\nReproduce:\n${repro}")
        endif()
        if(NOT hostall MATCHES "launch barrier reached: scenario='([^']+)' seed=(0x[0-9a-f]+)")
            message(FATAL_ERROR
                "${LABEL}: the host never reached the launch barrier, so the "
                "lobby half of the lifecycle was never exercised.\n"
                "Reproduce:\n${repro}")
        endif()
        set(host_scen "${CMAKE_MATCH_1}")
        if(NOT joinall MATCHES "launch barrier reached: scenario='([^']+)' seed=(0x[0-9a-f]+)")
            message(FATAL_ERROR
                "${LABEL}: the client never reached the launch barrier.\n"
                "Reproduce:\n${repro}")
        endif()
        if(NOT host_scen STREQUAL "${CMAKE_MATCH_1}")
            message(FATAL_ERROR
                "${LABEL}: host and client launched DIFFERENT scenarios "
                "('${host_scen}' vs '${CMAKE_MATCH_1}') — the config the host "
                "advertised is not the one the client applied.\n"
                "Reproduce:\n${repro}")
        endif()
    endif()
endif()
