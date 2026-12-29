#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include "sim/air_flight.hpp"
#include "sim/manipulator.hpp"
#include "sim/unit.hpp"

using namespace osc::sim;

TEST_CASE("Air destination damping uses original 3D distance", "[air-destination]") {
    AirDestinationParameters p;
    p.move=2; p.move_damping=4;
    CHECK(air_destination_damping(p,0,12)==4);
    CHECK(air_destination_damping(p,6,12)==2);
    CHECK(air_destination_damping(p,10,12)==Catch::Approx(1.2));
    CHECK(air_destination_damping(p,15,12)==p.move);
}

TEST_CASE("A winged aircraft flies to a pad at its own height and comes down onto the place", "[air-destination]") {
    AirDestinationParameters p;
    p.start_turn_distance=9;
    AirFlightInput i;
    i.position={0,18,0}; i.velocity={0,0,15}; i.target={0,3,60};
    i.max_speed=15; i.elevation=18; i.landing=true; i.place_height=3.f;
    AirFlightState state;
    state.body.initialized=true;
    bool landed=false;
    float lowest_on_the_way=1e9f;
    for (int t=0;t<3000 && !landed;++t) {
        const auto result=step_air_flight(p,state,i,.1f);
        INFO("tick=" << t << " p=" << result.position.x << ',' << result.position.y << ',' << result.position.z);
        REQUIRE(std::isfinite(result.position.x));
        if (std::hypot(i.position.x-i.target.x,i.position.z-i.target.z)>p.start_turn_distance)
            lowest_on_the_way=std::min(lowest_on_the_way,i.position.y);
        if (result.landed) {
            CHECK(result.position.y==i.position.y); // stop momentum, do not snap
            CHECK(std::hypot(result.position.x-i.target.x,result.position.z-i.target.z)<.5f);
            CHECK(std::abs(result.position.y-i.target.y)<.2f);
        }
        i.position=result.position; i.velocity=result.velocity;
        i.orientation=result.orientation;
        landed=result.landed;
    }
    REQUIRE(landed);
    CHECK(lowest_on_the_way>12);
}

TEST_CASE("Destination and ordinary air paths share the once-per-tick guard", "[air-destination]") {
    Unit u;
    u.set_motion_type("RULEUMT_Air"); u.set_air_winged(true);
    u.set_position({0,20,0}); u.set_current_altitude(20);
    u.set_max_airspeed(15); u.set_turn_rate_rad(1);
    auto& nav=u.navigator();
    nav.begin_motion_tick();
    nav.land_at({0,3,5},{0,0,1},3.f);
    nav.update_air(u,.1);
    const auto p=u.position();
    nav.set_goal({30,0,30});
    nav.update_air(u,.1);
    nav.update_air_idle(u,.1);
    CHECK(u.position().x==p.x);
    CHECK(u.position().y==p.y);
    CHECK(u.position().z==p.z);
}

// Both programs turn an aircraft at its blueprint's rate; the multiplier, which the
// scripts set to a quarter when the tank is dry, is read nowhere (exe 0x006c45fe).
TEST_CASE("SetTurnMult does not reach an aircraft", "[air-destination]") {
    Unit slow,plain;
    for (auto* u:{&slow,&plain}) {
        u->set_motion_type("RULEUMT_Air"); u->set_air_winged(true); u->set_layer("Air");
        u->set_position({0,20,0}); u->set_elevation_target(20);
        u->set_max_airspeed(15); u->set_turn_rate_rad(1);
        u->navigator().set_goal({100,20,0});
    }
    slow.set_turn_mult(.25f);
    for (int t=0;t<30;++t)
        for (auto* u:{&slow,&plain}) {
            u->navigator().begin_motion_tick();
            u->navigator().update_air(*u,.1);
        }
    CHECK(plain.position().x>1);
    CHECK(slow.position().x==plain.position().x);
    CHECK(slow.position().z==plain.position().z);
}

TEST_CASE("Air rotation preserves the physical centre rather than the entity origin", "[air-destination]") {
    AirDestinationParameters p;
    p.centre_of_mass={0,2,0};
    AirDestinationInput i;
    i.winged=false; i.target={0,10,0}; i.position=i.target;
    i.target_forward={1,0,0}; i.orientation=euler_to_quat(0,.3f,0);
    AirDestinationState state;
    const auto r=step_air_control(p,state,i,{},{},{0,0,1},.1f);
    const auto before=quat_rotate(i.orientation,p.centre_of_mass);
    const auto after=quat_rotate(r.orientation,p.centre_of_mass);
    CHECK(r.position.x+after.x==Catch::Approx(i.position.x+before.x));
    CHECK(r.position.y+after.y==Catch::Approx(i.position.y+before.y));
    CHECK(r.position.z+after.z==Catch::Approx(i.position.z+before.z));
}

TEST_CASE("Non-winged BankForward controls the forward acceleration tilt", "[air-destination]") {
    AirDestinationInput i;
    i.winged=false; i.position={0,10,0}; i.target={0,10,5};
    i.velocity={0,0,2}; i.elevation=i.altitude=10;
    AirDestinationState a,b;
    a.initialized=b.initialized=true;
    AirDestinationParameters p;
    const auto level=step_air_control(p,a,i,{0,0,5},{0,0,1},{0,0,1},.1f);
    p.bank_forward=true;
    const auto tilted=step_air_control(p,b,i,{0,0,5},{0,0,1},{0,0,1},.1f);
    CHECK(level.orientation.x==0);
    CHECK(std::abs(tilted.orientation.x)>0);
    CHECK(a.previous_velocity.z==i.velocity.z);
}
