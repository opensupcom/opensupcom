// The attack patterns of aircraft (sim/air_combat): SupremeCommander.exe
// 0x006c3830 for winged ones, 0x006c4960 for the others.
#include <catch2/catch_test_macros.hpp>

#include "sim/air_combat.hpp"

#include <cmath>

using osc::f32;
using osc::sim::AirCombatBlueprint;
using osc::sim::AirCombatInput;
using osc::sim::AirCombatPhase;
using osc::sim::AirCombatState;
using osc::sim::SimRandom;
using osc::sim::Vector3;

namespace {
AirCombatBlueprint bomber() {
    AirCombatBlueprint bp;
    bp.max_speed = 10;
    bp.min_speed = 6;
    bp.elevation = 18;
    bp.attack_elevation = 12;
    bp.break_off_trigger = 20;
    bp.break_off_distance = 30;
    bp.predict_ahead_for_bomb_drop = 3;
    return bp;
}
AirCombatInput at(Vector3 position, Vector3 target, osc::u32 tick = 1) {
    AirCombatInput in;
    in.tick = tick;
    in.position = position;
    in.target = target;
    return in;
}
f32 length(const Vector3& v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
} // namespace

TEST_CASE("air combat: ahead of it, the target is attacked at full speed", "[air][combat]") {
    SimRandom random;
    AirCombatState state;
    auto in = at({0, 12, 0}, {0, 0, 100});
    const Vector3 way = winged_combat(bomber(), state, in, random);
    CHECK(state.phase == AirCombatPhase::Attack);
    CHECK(std::fabs(length(way) - 10) < 1e-3f);
    CHECK(way.z > 9.9f);
    CHECK(std::fabs(way.y) < 1e-3f); // it is at AttackElevation

    // A target that drives is led by PredictAheadForBombDrop, three seconds.
    in.target_velocity = {0.2f, 0, 0};
    const Vector3 led = winged_combat(bomber(), state, in, random);
    CHECK(std::fabs(led.x / led.z - 6.0f / 100.0f) < 1e-3f);
}

TEST_CASE("air combat: near the target it flies straight on, for the break-off distance",
          "[air][combat]") {
    SimRandom random;
    const auto bp = bomber();
    AirCombatState state;
    state.phase = AirCombatPhase::Attack;
    auto in = at({0, 12, 0}, {5, 0, 10}, 100); // 16.4 away, the trigger is 20
    const Vector3 way = winged_combat(bp, state, in, random);
    REQUIRE(state.phase == AirCombatPhase::BreakOff);
    CHECK(way.x == 0);
    CHECK(way.z == 10); // along its nose, not at the target
    // 30 ogrids at 10 a second, and up to RandomBreakOffDistanceMult as long.
    CHECK(state.until >= 130);
    CHECK(state.until < 145);

    // It does not turn for the target before that time, even with it ahead.
    in = at({0, 12, 40}, {0, 0, 90}, state.until);
    winged_combat(bp, state, in, random);
    CHECK(state.phase == AirCombatPhase::BreakOff);
    in.tick = state.until + 1;
    winged_combat(bp, state, in, random);
    CHECK(state.phase == AirCombatPhase::Attack);
}

TEST_CASE("air combat: with the target behind it comes round", "[air][combat]") {
    SimRandom random;
    const auto bp = bomber();
    AirCombatState state;
    auto in = at({0, 12, 0}, {0, 0, -60}, 50);
    int seen = 0;
    for (int i = 0; i < 60; ++i) {
        state = {};
        const Vector3 way = winged_combat(bp, state, in, random);
        REQUIRE(state.phase >= AirCombatPhase::Turn);
        REQUIRE(state.phase <= AirCombatPhase::TurnFast);
        seen |= 1 << static_cast<int>(state.phase);
        CHECK(way.z < 0);
        CHECK(state.until >= 80);
        CHECK(state.until < 110);
        CHECK(std::fabs(length(way) - (state.phase == AirCombatPhase::TurnFast ? 10 : 6)) < 1e-3f);
    }
    CHECK(seen == 0b111000);

    // Longer than SustainedTurnThreshold in the turn: straight on instead.
    state.phase = AirCombatPhase::Turn;
    state.until = 1000;
    state.turning = 101;
    winged_combat(bp, state, in, random);
    CHECK(state.phase == AirCombatPhase::BreakOff);
}

TEST_CASE("air combat: another aircraft is chased, and not beyond the map", "[air][combat]") {
    SimRandom random;
    const auto bp = bomber();
    AirCombatState state;
    auto in = at({0, 18, 0}, {0, 18, 40});
    in.target_in_air = true;
    in.target_velocity = {0, 0, 1};
    winged_combat(bp, state, in, random);
    CHECK(state.phase == AirCombatPhase::Chase);

    bool inside = false;
    in.on_the_map = [&](f32) { return inside; };
    in.map_centre = {-100, 0, 0};
    const Vector3 way = winged_combat(bp, state, in, random);
    CHECK(state.phase == AirCombatPhase::Return);
    CHECK(way.x < -9);
}

TEST_CASE("air combat: one without wings goes round the target, looking at it", "[air][combat]") {
    SimRandom random;
    auto bp = bomber();
    AirCombatState state;
    auto in = at({0, 12, 0}, {0, 0, 20});
    Vector3 facing;
    const f32 range = 25;
    Vector3 p = in.position;
    for (osc::u32 tick = 1; tick < 400; ++tick) {
        in.tick = tick;
        in.position = p;
        const Vector3 way = circling_flight(bp, state, in, range, random, facing);
        CHECK(length(way) <= bp.max_speed + 1e-3f);
        p.x += way.x * 0.1f;
        p.y += way.y * 0.1f;
        p.z += way.z * 0.1f;
        const f32 r = std::hypot(p.x - in.target.x, p.z - in.target.z);
        if (tick > 60) {
            CHECK(r > range * bp.circling_radius_change_min_ratio - 2);
            CHECK(r < range * bp.circling_radius_change_max_ratio + 2);
        }
        CHECK(facing.x * (in.target.x - in.position.x) + facing.z * (in.target.z - in.position.z) > 0);
    }
    CHECK(std::fabs(p.y - 12) <= 12 * bp.circling_elevation_change_ratio + 0.5f);
}
