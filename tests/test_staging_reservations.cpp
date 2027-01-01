#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include "one_tick.hpp"

#include "lua/lua_state.hpp"
#include "sim/bone_data.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/army_brain.hpp"

namespace {
struct Pads {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::sim::BoneData bones;
    osc::sim::Unit *platform, *a, *b, *c;
    Pads() {
        bones.bones.resize(2);
        for (int i=0; i<2; ++i) {
            auto& bone = bones.bones[i];
            bone.name = "Attachpoint_" + std::to_string(i);
            bone.world_position = {static_cast<float>(4*i-2), 3, 0};
            bones.name_to_index["attachpoint_"+std::to_string(i)] = i;
        }
        auto make = [&] {
            auto p = std::make_unique<osc::sim::Unit>();
            auto* u = p.get();
            u->set_health(100); u->set_max_health(100);
            u->set_army(1);
            sim.entity_registry().register_entity(std::move(p));
            return u;
        };
        platform=make(); a=make(); b=make(); c=make();
        platform->add_category("AIRSTAGINGPLATFORM");
        platform->add_category("STRUCTURE");
        platform->set_bone_data(&bones);
        platform->set_position({10, 2, 20});
    }
    auto& registry() { return sim.entity_registry(); }
    void stage_patrol() {
        platform->add_category("AIRSTAGINGPLATFORM"); platform->add_category("STRUCTURE");
        platform->add_command_cap("RULEUCC_Transport"); platform->snapshot_command_caps();
        platform->set_staging_scan_radius(300); platform->set_refueling_multiplier(50);
        a->set_motion_type("RULEUMT_Air"); a->set_layer("Air"); a->set_air_winged(true);
        a->set_position({8,18,0}); a->set_current_altitude(18);
        a->set_velocity({0,0,10}); a->set_max_airspeed(15); a->set_turn_rate_rad(1);
        a->set_fuel_use_time(100); a->set_fuel_recharge_rate(2); a->set_fuel_ratio(.1f);
        a->add_command_cap("RULEUCC_Dock");
        a->air_destination_parameters().start_turn_distance=9;
        osc::sim::UnitCommand patrol;
        patrol.type=osc::sim::CommandType::Patrol; patrol.target_pos={8,18,100}; patrol.command_id=77;
        a->push_command(patrol,true);
    }
};
}

TEST_CASE("Approaching aircraft reserve distinct pads before attachment", "[staging]") {
    Pads f;
    REQUIRE(f.a->reserve_transport_slot(*f.platform, f.registry()));
    REQUIRE(f.b->reserve_transport_slot(*f.platform, f.registry()));
    CHECK(f.platform->cargo_ids().empty());
    CHECK(f.a->reserved_transport_slot().anchor != f.b->reserved_transport_slot().anchor);
    CHECK_FALSE(f.c->reserve_transport_slot(*f.platform, f.registry()));
    const auto second = f.b->reserved_transport_slot().anchor;
    f.a->release_transport_reservation(f.registry());
    f.b->attach_to_transport(f.platform, f.registry(), f.lua.raw());
    CHECK(f.b->attach_bone() == f.bones.bones[second].name);
    CHECK(f.b->reserved_transport() == 0);
    CHECK(f.b->position().x == Catch::Approx(
        osc::sim::entity_bone_world_position(*f.platform, second).x));
    CHECK(f.c->reserve_transport_slot(*f.platform, f.registry()));
}

TEST_CASE("Dead or transferred reservation owners cannot strand pad capacity", "[staging]") {
    Pads f;
    REQUIRE(f.a->reserve_transport_slot(*f.platform, f.registry()));
    REQUIRE(f.b->reserve_transport_slot(*f.platform, f.registry()));
    SECTION("dead owner") { f.a->mark_destroyed(); }
    SECTION("transferred owner") { f.a->set_army(2); }
    REQUIRE(f.c->reserve_transport_slot(*f.platform, f.registry()));
    CHECK(f.c->reserved_transport_slot().anchor == f.a->reserved_transport_slot().anchor);
}

TEST_CASE("Single pad departure preserves the other occupant and departure pose", "[staging]") {
    Pads f;
    REQUIRE(f.a->reserve_transport_slot(*f.platform, f.registry()));
    REQUIRE(f.b->reserve_transport_slot(*f.platform, f.registry()));
    f.a->attach_to_transport(f.platform, f.registry(), f.lua.raw());
    f.b->attach_to_transport(f.platform, f.registry(), f.lua.raw());
    REQUIRE(f.platform->cargo_ids().size() == 2);
    const auto before = f.a->position();
    f.platform->detach_cargo(f.a->entity_id(), f.registry(), f.lua.raw());
    REQUIRE(f.platform->cargo_ids().size() == 1);
    CHECK(f.platform->cargo_ids().front() == f.b->entity_id());
    CHECK(f.a->transport_id() == 0);
    CHECK(f.b->transport_id() == f.platform->entity_id());
    CHECK(f.a->position().x == before.x);
    CHECK(f.a->position().y == before.y);
    CHECK(f.a->position().z == before.z);
    CHECK(f.c->reserve_transport_slot(*f.platform, f.registry()));
}

TEST_CASE("Docked aircraft follow the posed bone rather than platform centre", "[staging]") {
    Pads f;
    REQUIRE(f.a->reserve_transport_slot(*f.platform, f.registry()));
    const auto bone = f.a->reserved_transport_slot().anchor;
    f.a->attach_to_transport(f.platform, f.registry(), f.lua.raw());
    f.platform->set_position({25, 8, 30});
    f.platform->set_orientation(osc::sim::euler_to_quat(1, 0, 0));
    osc::sim::SimContext ctx{f.registry(), f.lua.raw(), nullptr,
                             nullptr, nullptr, nullptr, &f.sim};
    one_tick(*f.a, .1, ctx);
    const auto expected = osc::sim::entity_bone_world_position(*f.platform, bone);
    CHECK(f.a->position().x == Catch::Approx(expected.x));
    CHECK(f.a->position().y == Catch::Approx(expected.y));
    CHECK(f.a->position().z == Catch::Approx(expected.z));
    const auto axis = osc::sim::quat_rotate(f.a->orientation(), {0,0,1});
    const auto forward = osc::sim::entity_bone_world_axis(*f.platform, bone, 2);
    CHECK(axis.x == Catch::Approx(forward.x));
    CHECK(axis.z == Catch::Approx(forward.z));
}

TEST_CASE("Repair packets retain partial credit and compete by the limiting resource", "[staging]") {
    using namespace osc::sim;
    ResourceRequest repair{{5,.5},{}};
    ResourceRequest energy_only{{5,0},{}};
    ResourceRequest* requests[]={&repair,&energy_only};
    const auto spent=allocate_resource_requests(requests,{10,.25});
    CHECK(spent[0]==Catch::Approx(7.5));
    CHECK(spent[1]==Catch::Approx(.25));
    CHECK(repair.credit[0]==Catch::Approx(2.5));
    CHECK(energy_only.funded());
    CHECK_FALSE(repair.funded());
    const auto remainder=allocate_resource_requests(requests,{2.5,.25});
    CHECK(remainder[0]==Catch::Approx(2.5));
    CHECK(repair.funded());
}

TEST_CASE("What is to be paid in full closes in on its price in 32 bits, as in the original", "[staging][silo]") {
    // One silo's block of 4 mass beside builders that ask for all the rest, in an army that has
    // `part` of what is asked: beats a block. Worked out with the exe's own steps (single
    // floats, 0x007793b0 to 0x007794ef); in 64 bits those short of mass take twice as many.
    using namespace osc::sim;
    struct Row { osc::f64 share, part, beats; }; // 0 beats: never
    for (const Row row : {Row{.5, .7, 2}, Row{.2, .8, 4}, Row{.2, .7, 9}, Row{.2, .6, 13}, Row{.2, .5, 19},
                          Row{.05, .9, 7}, Row{.05, .7, 14}, Row{.05, .4, 0}}) {
        ResourceRequest block{rounded({0, 4}), {}};
        ResourceRequest others{rounded({0, 4 * (1 - row.share) / row.share}), {}};
        ResourceRequest* requests[] = {&block, &others};
        const osc::f64 income = (others.desired[1] + block.desired[1]) * row.part;
        osc::f64 store = 0;
        int blocks = 0;
        for (int beat = 0; beat < 6000; ++beat) {
            others.credit = {};
            store = std::max(0.0, store + income - allocate_resource_requests(requests, {0, store + income})[1]);
            if (block.funded()) { ++blocks; block.credit = {}; }
        }
        INFO("the silo asks for " << row.share << ", the army has " << row.part);
        CHECK((blocks ? 6000.0 / blocks : 0.0) == Catch::Approx(row.beats).margin(.15));
    }
}

TEST_CASE("Staging repair belongs to the aircraft army and fuel ignores resource starvation", "[staging]") {
    Pads f;
    auto& wrong_army=f.sim.add_army("ARMY_0","other");
    auto& army=f.sim.add_army("ARMY_1","owner");
    wrong_army.set_stored_resources(100,100);
    army.set_stored_resources(0,0);
    f.platform->add_category("AIRSTAGINGPLATFORM");
    f.platform->add_command_cap("RULEUCC_Transport"); f.platform->snapshot_command_caps();
    f.platform->set_staging_repair(500,5,.5);
    f.platform->set_refueling_multiplier(20);
    f.a->set_motion_type("RULEUMT_Air"); f.a->set_fuel_ratio(.1f);
    f.a->set_fuel_use_time(100); f.a->set_fuel_recharge_rate(2);
    f.a->set_health(10);
    REQUIRE(f.a->reserve_transport_slot(*f.platform,f.registry()));
    f.a->attach_to_transport(f.platform,f.registry(),f.lua.raw());
    osc::sim::SimContext ctx{f.registry(),f.lua.raw(),nullptr,nullptr,nullptr,nullptr,&f.sim};
    auto tick=[&] {
        army.update_economy(f.registry(),.1);
        one_tick(*f.a, .1, ctx);
    };
    tick(); tick();
    REQUIRE(f.a->staging_repair_request(f.registry()));
    CHECK(f.a->health()==10);
    CHECK(f.a->fuel_ratio()>.1f);
    army.set_stored_resources(.25,2.5);
    tick();
    CHECK(f.a->health()==10);
    CHECK(f.a->staging_repair_request(f.registry())->credit[0]==Catch::Approx(2.5));
    CHECK(army.get_economy_stored("ENERGY")==Catch::Approx(0));
    army.set_stored_resources(.25,2.5);
    tick();
    CHECK(f.a->health()==60);
    CHECK(wrong_army.get_economy_stored("ENERGY")==100);
    CHECK(f.a->economy().consumption_energy==0);
    f.platform->detach_cargo(f.a->entity_id(),f.registry(),f.lua.raw());
    CHECK_FALSE(f.a->staging_repair_request(f.registry()));
}

TEST_CASE("Patrol staging reserves lands refuels departs and retains the parent order", "[staging]") {
    Pads f;
    f.platform->add_category("AIRSTAGINGPLATFORM"); f.platform->add_category("STRUCTURE");
    f.platform->add_command_cap("RULEUCC_Transport"); f.platform->snapshot_command_caps();
    f.platform->set_staging_scan_radius(300); f.platform->set_refueling_multiplier(50);
    auto& a=*f.a;
    a.set_motion_type("RULEUMT_Air"); a.set_layer("Air"); a.set_air_winged(true);
    a.set_position({8,18,0}); a.set_current_altitude(18);
    a.set_velocity({0,0,10}); a.set_max_airspeed(15); a.set_turn_rate_rad(1);
    a.set_fuel_use_time(100); a.set_fuel_recharge_rate(2); a.set_fuel_ratio(.1f);
    a.add_command_cap("RULEUCC_Dock");
    a.air_destination_parameters().start_turn_distance=9;
    // A script may lower the most that it can have below what it has. The original compares for equal and
    // keeps it on the pad for ever (FAF's patch RefuelUndockFix.hook).
    a.set_max_health(GENERATE(100.0f,80.0f));
    osc::sim::UnitCommand patrol;
    patrol.type=osc::sim::CommandType::Patrol; patrol.target_pos={8,18,100}; patrol.command_id=77;
    a.push_command(patrol,true);
    osc::sim::SimContext ctx{f.registry(),f.lua.raw(),nullptr,nullptr,nullptr,nullptr,&f.sim};
    bool docked=false,departed=false,resumed=false;
    for (int t=0;t<3000;++t) {
        one_tick(a, .1, ctx);
        if (t==0) REQUIRE(a.staging_phase()==osc::sim::Unit::StagingPhase::Approach);
        REQUIRE_FALSE(a.command_queue().empty());
        CHECK(a.command_queue().front().type==osc::sim::CommandType::Patrol);
        docked|=a.staging_phase()==osc::sim::Unit::StagingPhase::Docked;
        departed|=a.staging_phase()==osc::sim::Unit::StagingPhase::Depart;
        if (docked && a.staging_phase()==osc::sim::Unit::StagingPhase::None) { resumed=true; break; }
    }
    CHECK(docked); CHECK(departed); CHECK(resumed);
    CHECK(a.transport_id()==0);
    CHECK(f.platform->cargo_ids().empty());
}

TEST_CASE("Staging ownership cancellation releases both approaching and docked pads", "[staging]") {
    Pads f;
    f.stage_patrol();
    osc::sim::SimContext ctx{f.registry(),f.lua.raw(),nullptr,nullptr,nullptr,nullptr,&f.sim};
    bool dock=false;
    SECTION("approaching") { dock=false; }
    SECTION("docked") { dock=true; }
    one_tick(*f.a, .1, ctx);
    if (dock) {
        for (int t=0;t<1000 && !f.a->transport_id();++t) one_tick(*f.a, .1, ctx);
        REQUIRE(f.a->transport_id()==f.platform->entity_id());
    } else REQUIRE(f.a->reserved_transport()==f.platform->entity_id());
    // The new order stays, and the one before is given up.
    f.a->clear_commands();
    osc::sim::UnitCommand move;
    move.type=osc::sim::CommandType::Move; move.target_pos={50,18,50}; move.command_id=88;
    f.a->push_command(move,true);
    one_tick(*f.a, .1, ctx);
    CHECK(f.a->staging_phase()==osc::sim::Unit::StagingPhase::None);
    CHECK(f.a->transport_id()==0);
    CHECK(f.a->reserved_transport()==0);
    CHECK(f.platform->cargo_ids().empty());
    REQUIRE_FALSE(f.a->command_queue().empty());
    CHECK(f.a->command_queue().front().command_id==88);
    REQUIRE(f.b->reserve_transport_slot(*f.platform,f.registry()));
    REQUIRE(f.c->reserve_transport_slot(*f.platform,f.registry()));
}

TEST_CASE("Staging aborts on aircraft death transfer or platform invalidation", "[staging]") {
    Pads f;
    f.stage_patrol();
    osc::sim::SimContext ctx{f.registry(),f.lua.raw(),nullptr,nullptr,nullptr,nullptr,&f.sim};
    one_tick(*f.a, .1, ctx);
    REQUIRE(f.a->reserved_transport()==f.platform->entity_id());
    SECTION("aircraft death") { f.a->mark_destroyed(); }
    SECTION("aircraft transfer") { f.a->set_army(2); }
    SECTION("platform death") { f.platform->mark_destroyed(); }
    SECTION("platform transfer") { f.platform->set_army(2); }
    SECTION("platform becomes busy") { f.platform->set_busy(true); }
    one_tick(*f.a, .1, ctx);
    CHECK(f.a->staging_phase()==osc::sim::Unit::StagingPhase::None);
    CHECK(f.a->reserved_transport()==0);
    CHECK(f.a->transport_id()==0);
    CHECK_FALSE(f.a->staging_repair_request(f.registry()));
}

TEST_CASE("Approaching reservations participate in the determinism digest", "[staging]") {
    Pads f;
    const auto before=f.sim.compute_sync_digest().entities;
    REQUIRE(f.a->reserve_transport_slot(*f.platform,f.registry()));
    CHECK(f.sim.compute_sync_digest().entities!=before);
    f.a->release_transport_reservation(f.registry());
    CHECK(f.sim.compute_sync_digest().entities==before);
}
