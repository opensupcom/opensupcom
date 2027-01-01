#include "one_tick.hpp"

#include "sim/air_flight.hpp"
#include "sim/unit.hpp"
#include "sim/manipulator.hpp"
#include "map/heightmap.hpp"
#include "map/terrain.hpp"
#include "core/game_profile.hpp"
#include "lua/lua_state.hpp"
#include "sim/sim_state.hpp"
#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

using namespace osc;
using namespace osc::sim;
namespace {
using Json=nlohmann::json;
Vector3 vector(const Json& j) { return {j.at(0),j.at(1),j.at(2)}; }
}

TEST_CASE("Air landing publishes transitions once and departure restores Air in both profiles", "[air-flight]") {
    struct ProfileGuard {
        GameProfile saved=game_profile();
        ~ProfileGuard() { set_game_profile(saved); }
    } guard;
    for (auto profile:{GameProfile::VanillaExe,GameProfile::FafExe}) {
        set_game_profile(profile);
        lua::LuaState lua;
        SimState sim(lua.raw(),nullptr);
        auto owner=std::make_unique<Unit>();
        auto& u=*owner;
        u.set_motion_type("RULEUMT_Air");u.set_layer("Air");
        u.set_position({0,.05f,0});u.set_elevation_target(.05f);
        u.set_max_airspeed(12);u.set_auto_land_time(.1f);
        REQUIRE(lua.do_string(R"(
            changes={}
            return {OnLayerChange=function(self,new,old)
                table.insert(changes,new..'>'..old)
            end}
        )").ok());
        u.set_lua_table_ref(luaL_ref(lua.raw(),LUA_REGISTRYINDEX));
        sim.entity_registry().register_entity(std::move(owner));
        SimContext ctx{sim.entity_registry(),lua.raw(),nullptr,nullptr,nullptr,nullptr,&sim};
        for (int n=0;n<30;++n) one_tick(u, .1, ctx);
        REQUIRE(u.navigator().air_landed());
        CHECK(u.layer()=="Land");
        REQUIRE(lua.do_string("assert(table.getn(changes)==1 and changes[1]=='Land>Air')").ok());
        u.set_auto_land_time(0);u.set_elevation_target(20);
        u.navigator().set_goal({0,20,100});
        one_tick(u, .1, ctx);
        CHECK_FALSE(u.navigator().air_landed());
        CHECK(u.layer()=="Air");
        REQUIRE(lua.do_string("assert(table.getn(changes)==2 and changes[2]=='Air>Land')").ok());
        one_tick(u, .1, ctx);
        REQUIRE(lua.do_string("assert(table.getn(changes)==2)").ok());
    }
}

TEST_CASE("An aircraft whose hull touches first is down as well", "[air-flight][landing]") {
    // The exe's own test (0x006c656e): close enough to the place, and low enough OR
    // on the layer it was sent to. It never counted as landed while it lay on a slope.
    AirDestinationParameters p;
    AirFlightInput input;
    input.position={10,.7f,10};
    input.target={10.1f,0,10};
    input.landing=true;
    input.elevation=8;
    input.max_speed=10;
    for (const bool touches : {false,true}) {
        AirFlightState state;
        input.is_down=touches;
        CHECK(step_air_flight(p,state,input,.1f).landed==touches);
    }
    input.target={11,0,10}; // not over it yet
    AirFlightState state;
    CHECK_FALSE(step_air_flight(p,state,input,.1f).landed);
}

TEST_CASE("Air attachment release seeds the native destination without issuing a command", "[air-flight]") {
    std::ifstream file(std::filesystem::path(OSC_TEST_SOURCE_DIR)/"data/air-detach-native.json");
    REQUIRE(file.good());
    const auto fixture=Json::parse(file);
    REQUIRE(fixture.size()==2);
    for (const auto& profile:fixture) {
        REQUIRE(profile.at("rows").size()==24);
        for (const auto& row:profile.at("rows")) {
            Unit unit;
            unit.set_motion_type("RULEUMT_Air");
            unit.set_position(vector(row.at("position")));
            const auto& q=row.at("parent_q");
            unit.navigator().release_air_attachment(unit,{q[1],q[2],q[3],q[0]});
            const auto target=unit.navigator().air_hold_target();
            const auto native=vector(row.at("target"));
            CHECK(std::abs(target.x-native.x)<1e-5f);
            CHECK(std::abs(target.y-native.y)<1e-5f);
            CHECK(std::abs(target.z-native.z)<1e-5f);
            CHECK_FALSE(unit.navigator().is_moving());
        }
    }
}

TEST_CASE("Ordinary navigator consumes native air control and ignores legacy acceleration", "[air-flight]") {
    std::ifstream file(std::filesystem::path(OSC_TEST_SOURCE_DIR)/"data/air-flight-native.json");
    REQUIRE(file.good());
    const auto fixture=Json::parse(file);
    REQUIRE(fixture.at("profiles").size()==2);
    for (const auto& [profile,population]:fixture.at("profiles").items()) {
        REQUIRE(population.at("rows").size()==512);
        for (unsigned index:{0u,107u}) {
            const auto& row=population.at("rows").at(index);
            const bool winged=row.at("input").at("winged");
            REQUIRE(winged==(index==107));
            Unit slow,fast;
            for (Unit* u:{&slow,&fast}) {
                u->set_motion_type("RULEUMT_Air");u->set_layer("Air");
                u->set_position({100,20,100});u->set_velocity({});
                u->set_air_winged(winged);u->set_elevation_target(20);
                u->set_max_airspeed(12);u->set_turn_rate_rad(1);
                u->set_bank_factor(.5f);u->set_collision_mass(2);
                auto& p=u->air_destination_parameters();
                p.move=1;p.move_damping=4;p.lift=2;p.lift_damping=3;
                p.inertia={1,2,3};
                u->navigator().set_goal({120,20,140});
            }
            slow.set_accel_rate(.001f); fast.set_accel_rate(10000.f);
            for (unsigned tick=0;tick<50;++tick) {
                for (Unit* u:{&slow,&fast}) {
                    u->navigator().begin_motion_tick();
                    if(u->navigator().is_moving()) u->navigator().update_air(*u,.1);
                    else u->navigator().update_air_idle(*u,.1);
                }
                const auto a=slow.position(),b=fast.position();
                CHECK(a.x==b.x);CHECK(a.y==b.y);CHECK(a.z==b.z);
                CHECK(slow.velocity().x==fast.velocity().x);
                CHECK(slow.velocity().z==fast.velocity().z);
                if (tick==0) {
                    const auto& native=row.at("native");
                    INFO(profile << " winged=" << winged);
                    CHECK(std::abs(a.x-native.at("position").at(0).get<f32>())<3e-5f);
                    CHECK(std::abs(a.y-native.at("position").at(1).get<f32>())<3e-5f);
                    CHECK(std::abs(a.z-native.at("position").at(2).get<f32>())<3e-5f);
                    CHECK(std::abs(slow.velocity().x-native.at("v").at(0).get<f32>())<1e-5f);
                    CHECK(std::abs(slow.velocity().z-native.at("v").at(2).get<f32>())<1e-5f);
                    CHECK(std::abs(slow.orientation().w-native.at("q").at(0).get<f32>())<2e-6f);
                }
            }
        }
    }
}

TEST_CASE("Air terrain lookahead agrees with native maximum tiers", "[air-flight]") {
    std::ifstream file(std::filesystem::path(OSC_TEST_SOURCE_DIR)/"data/air-terrain-native.json");
    REQUIRE(file.good());
    const auto fixture=Json::parse(file);
    REQUIRE(fixture.at("maps").size()==4);
    for (const auto& j:fixture.at("maps")) {
        const auto width=j.at("width").get<u32>(),height=j.at("height").get<u32>();
        const auto raw=j.at("raw").get<std::vector<u16>>();
        REQUIRE(raw.size()==size_t(width+1)*(height+1));
        REQUIRE(j.at("rows").size()==54);
        map::Heightmap map(width,height,1.f/128,raw);
        for (const auto& row:j.at("rows")) {
            INFO(row.dump());
            CHECK(map.get_air_lookahead_height(row.at("x"),row.at("z"),row.at("radius"))
                  ==row.at("height").get<f32>());
        }
        // The largest heights of each area are made anew; compared with a map made from the
        // same heights.
        REQUIRE(map.flatten_rect(1,1,3,3,80.f));
        auto changed=raw;
        for (u32 z=1;z<4;++z) for (u32 x=1;x<4;++x) changed[size_t(z)*(width+1)+x]=10240;
        map::Heightmap rebuilt(width,height,1.f/128,std::move(changed));
        for (const auto& row:j.at("rows"))
            CHECK(map.get_air_lookahead_height(row.at("x"),row.at("z"),row.at("radius"))
                  ==rebuilt.get_air_lookahead_height(row.at("x"),row.at("z"),row.at("radius")));
    }
}

TEST_CASE("Air CanFlyLow selects terrain versus water for local altitude and lookahead", "[air-flight]") {
    const auto saved=game_profile();
    set_game_profile(GameProfile::FafExe); // isolate altitude from vanilla contact impulses
    map::Terrain wet(map::Heightmap(16,16,1.f,std::vector<u16>(17*17,0)),4,true);
    for (bool low:{false,true}) {
        map::Terrain dry(map::Heightmap(16,16,1.f,std::vector<u16>(17*17,low?0:4)),0,false);
        Unit a,b;
        for (auto* u:{&a,&b}) {
            u->set_motion_type("RULEUMT_Air");u->set_layer("Air");
            u->set_position({4,4.5f,4});u->set_elevation_target(20);
            u->set_air_can_fly_low(low);u->set_max_airspeed(12);
            u->navigator().set_goal({14,20,14});
        }
        for (int n=0;n<20;++n) {
            a.navigator().begin_motion_tick();b.navigator().begin_motion_tick();
            a.navigator().update_air(a,.1,&wet);b.navigator().update_air(b,.1,&dry);
            CHECK(a.position().x==b.position().x);
            CHECK(a.position().y==b.position().y);
            CHECK(a.position().z==b.position().z);
        }
    }
    set_game_profile(saved);
}

TEST_CASE("Ordinary air body step agrees with installed native profiles", "[air-flight]") {
    // Made by tools/probe_air_control.py from retail's own code, not from ours. The file says
    // of which program, and with which numbers. No game is needed here.
    std::ifstream file(std::filesystem::path(OSC_TEST_SOURCE_DIR)/"data/air-flight-native.json");
    REQUIRE(file.good());
    const auto fixture=Json::parse(file);
    REQUIRE(fixture.at("seed")==748);
    REQUIRE(fixture.at("states_per_profile")==512);
    REQUIRE(fixture.at("profiles").size()==2);
    for (const auto& [profile,population]:fixture.at("profiles").items()) {
        INFO("profile=" << profile);
        REQUIRE(population.at("rows").size()==512);
        REQUIRE(population.at("sha256").get<std::string>().size()==64);
        unsigned index=0;
        for (const auto& row:population.at("rows")) {
            INFO("native fixture=" << index++);
            const auto& j=row.at("input");
            AirDestinationParameters p;
            const auto gains=j.value("gains",Json{1,4,2,3,3,3,3,3});
            p.move=gains[0];p.move_damping=gains[1];p.lift=gains[2];p.lift_damping=gains[3];
            p.turn=gains[4];p.turn_damping=gains[5];p.roll=gains[6];p.roll_damping=gains[7];
            p.inertia=vector(j.value("inertia",Json{1,2,3}));
            p.centre_of_mass=vector(j.value("centre",Json{0,0,0}));
            p.bank_forward=j.value("bank_forward",false);
            p.start_turn_distance=j.value("start_turn",3.f);
            p.lift_factor=j.value("lift_factor",5.f);
            AirFlightInput i;
            i.position=vector(j.value("position",Json{100,20,100}));
            i.velocity=vector(j.value("v",Json{0,0,0}));
            i.target=vector(j.value("target",Json{120,20,140}));
            i.target_forward=vector(j.value("final_forward",Json{0,0,1}));
            const auto q=j.value("q",Json{1,0,0,0});
            i.orientation={q[1],q[2],q[3],q[0]};
            i.mass=j.value("mass",2.f);i.max_speed=j.value("max_speed",12.f);
            i.turn_speed=j.value("turn_speed",1.f);i.bank_factor=j.value("bank",.5f);
            i.elevation=j.value("elevation",20.f);i.winged=j.value("winged",false);
            i.ground=j.value("ground",0.f);i.lookahead_ground=j.value("lookahead_ground",0.f);
            i.half_lookahead_ground=j.value("half_lookahead_ground",i.lookahead_ground);
            i.lookahead_distance=std::min(i.max_speed*5.f,std::hypot(i.target.x-i.position.x,i.target.z-i.position.z));
            i.speed_through=j.value("speed_through",false);
            i.landing=j.value("landing",false);i.moving_down=j.value("moving_down",false);
            i.landing_mode=j.value("mode",0)==2;
            i.transportation=j.value("transportation",false);
            i.target_chaser_damping=profile=="faf" && j.value("target_chaser",false);
            AirFlightState state;
            state.body.initialized=true;
            state.body.angular_momentum=vector(j.value("momentum",Json{0,0,0}));
            state.body.previous_velocity=vector(j.value("previous_v",j.value("v",Json{0,0,0})));
            state.filtered_ground=j.value("filtered_ground",0.f);
            auto actual=step_air_flight(p,state,i,.1f);
            if (profile=="moho" && j.contains("contact_points")) {
                const auto size=j.value("size",Json{4,4,4});
                if (i.position.y-i.ground<=2*std::max(float(size[0]),float(size[2]))) {
                    std::vector<AirGroundContact> contacts;
                    for (const auto& c:j.at("contact_points")) {
                        auto point=quat_rotate(actual.orientation,{c[0],c[1],c[2]});
                        point.x+=actual.position.x;point.y+=actual.position.y;point.z+=actual.position.z;
                        // The radius decides whether it answers at all (Moho 0x1029b0ad), not
                        // how low it may be (0x1029b10f).
                        if (point.y<=i.ground+float(c[3])-j.value("ground_collision_offset",0.f))
                            contacts.push_back({point,i.ground});
                    }
                    resolve_air_ground_contact(p,state,i.mass,actual,contacts);
                }
            }
            const auto& expected=row.at("native");
            const auto check=[&](f32 value,f32 native,f32 tolerance) {
                CHECK(std::isfinite(value));
                CHECK(std::abs(value-native)<=tolerance);
            };
            const auto check_vector=[&](Vector3 v,const char* key,f32 tolerance) {
                check(v.x,expected.at(key).at(0),tolerance);
                check(v.y,expected.at(key).at(1),tolerance);
                check(v.z,expected.at(key).at(2),tolerance);
            };
            // A little more than the rounding of a float at these places, because the two
            // programs calculate in another order.
            check_vector(actual.position,"position",3e-5f);
            check_vector(actual.velocity,"v",1e-5f);
            check_vector(state.body.angular_momentum,"momentum",1e-4f);
            check(actual.orientation.w,expected.at("q").at(0),2e-6f);
            check(actual.orientation.x,expected.at("q").at(1),2e-6f);
            check(actual.orientation.y,expected.at("q").at(2),2e-6f);
            check(actual.orientation.z,expected.at("q").at(3),2e-6f);
            check(state.filtered_ground,expected.at("filtered_ground"),1e-5f);
        }
    }
}
