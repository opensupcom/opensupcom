add_library(osc_sim STATIC
    air_destination.cpp
    air_combat.cpp
    air_flight.cpp
    anim_cache.cpp
    armor_definition.cpp
    army_brain.cpp
    bone_cache.cpp
    bone_data.cpp
    beam_trace.cpp
    entity.cpp
    formation_layout.cpp
    formation_instance.cpp
    surface_steering.cpp
    surface_spline.cpp
    manipulator.cpp
    platoon.cpp
    prop.cpp
    prop_ledger.cpp
    starting_layer.cpp
    sca_parser.cpp
    scm_parser.cpp
    unit.cpp
    unit_pod_assist.cpp
    unit_site.cpp
    unit_transport.cpp
    weapon.cpp
    coverage_audit.cpp
    aa_stats.cpp
    combat_tally.cpp
    projectile.cpp
    collision_beam.cpp
    navigator.cpp
    route.cpp
    surface_contact.cpp
    entity_registry.cpp
    thread_manager.cpp
    command_codec.cpp
    lockstep_session.cpp
    order_rules.cpp
    net_transport.cpp
    sim_input.cpp
    sim_state.cpp
    sync_parts.cpp
    build_site.cpp
    influence_map.cpp
    decoy.cpp
)
add_library(osc::sim ALIAS osc_sim)

target_include_directories(osc_sim PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(osc_sim
    PUBLIC osc::core osc::map lua50
    PRIVATE spdlog::spdlog osc::vfs osc::blueprints
)

# Winsock for the TCP transport (POSIX sockets need no extra link).
if(WIN32)
    target_link_libraries(osc_sim PRIVATE ws2_32)
endif()
