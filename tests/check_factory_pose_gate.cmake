cmake_minimum_required(VERSION 3.26)
include("${CMAKE_CURRENT_LIST_DIR}/osc_game_env.cmake")
osc_resolve_fa_path(FA_PATH)
osc_resolve_init(INIT "${PROFILE}")
osc_require_game_install("factory pose (${PROFILE})" "${FA_PATH}" "${INIT}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E env
    "OSC_FACTORY_POSE_CENSUS=${CMAKE_CURRENT_LIST_DIR}/data/factory_pose_census.lua"
    "${ENGINE}" --init "${INIT}" --fa-path "${FA_PATH}"
    --map /maps/SCMP_009/SCMP_009_scenario.lua --buildbeam-test --ticks 1
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 300)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/factory-pose-${PROFILE}.log" "${out}\n${err}")
if(NOT result EQUAL 0 OR NOT out MATCHES "\\[PASS\\] factory pose: 72 cases / 120 completed products"
   OR NOT out MATCHES "MESH_EXTENT_POPULATION products=120 resolved=true")
    message(FATAL_ERROR "Factory pose ${PROFILE} failed (${result}); see factory-pose-${PROFILE}.log\n${out}\n${err}")
endif()
message(STATUS "factory pose ${PROFILE}: 72 cases / 120 products passed")
