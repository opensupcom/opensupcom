#include "sim/surface_spline.hpp"
#include "sim/surface_steering.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>

using namespace osc;
using namespace osc::sim;
using Catch::Approx;

namespace {
SurfaceSplineParameters parameters() {
    SurfaceSplineParameters p;
    p.max_speed = 5;
    p.reverse_speed = 3;
    p.acceleration = 2;
    p.brake = 4;
    p.turn_rate_degrees = 90;
    p.footprint_x = 2;
    p.footprint_z = 6;
    return p;
}
float magnitude(Vector3 v) { return std::hypot(v.x, v.z); }
} // namespace

TEST_CASE("native bounded turn chooses its authored side for an exact U-turn",
          "[motion][surface-spline]") {
    const auto turn = surface_turn_vector({0, 0, 1}, {0, 0, -10}, .1f);
    // In the plane (x,-z). 0 counts as positive.
    CHECK(turn.x > 0);
    CHECK(turn.z > 0);
    const auto opposite = surface_turn_vector({0, 0, -1}, {0, 0, 10}, .1f);
    CHECK(opposite.x < 0);
    CHECK(opposite.z < 0);
}

TEST_CASE("spline horizon and first acceleration follow native parameters",
          "[motion][surface-spline]") {
    auto p = parameters();
    const auto ordinary = generate_surface_spline(p, {}, {0, 0, 1000}, 1);
    REQUIRE(ordinary.size() == p.horizon);
    CHECK(ordinary.front().velocity.z == Approx(p.brake * .01f));
    CHECK(ordinary[1].velocity.z - ordinary[0].velocity.z ==
          Approx(p.acceleration * .01f));
    for (const auto &point : ordinary)
        CHECK(magnitude(point.velocity) <= p.max_speed * .1f + 1e-6f);
    p.turn_radius = p.turn_rate_degrees + 1;
    CHECK(generate_surface_spline(p, {}, {0, 0, 1000}, 1).size() ==
          3 * p.horizon);
}

TEST_CASE("local sidestep doubles response without changing maximum speed",
          "[motion][surface-spline]") {
    const auto p = parameters();
    const auto ordinary = generate_surface_spline(p, {}, {100, 0, 100}, 1);
    const auto side = generate_surface_spline(p, {}, {100, 0, 100}, 2);
    REQUIRE_FALSE(ordinary.empty());
    REQUIRE_FALSE(side.empty());
    CHECK(magnitude(side.front().velocity) ==
          Approx(2 * magnitude(ordinary.front().velocity)));
    const float ordinary_angle =
        std::atan2(ordinary.front().forward.x, ordinary.front().forward.z);
    const float side_angle =
        std::atan2(side.front().forward.x, side.front().forward.z);
    CHECK(side_angle == Approx(2 * ordinary_angle).margin(.0001f));
    for (const auto &point : side)
        CHECK(magnitude(point.velocity) <= p.max_speed * .1f + 1e-6f);
}

TEST_CASE("spline continuation reproduces the unconsumed lookahead sample",
          "[motion][surface-spline]") {
    const auto p = parameters();
    SurfaceSplinePoint checkpoint;
    const auto first =
        generate_surface_spline(p, {}, {0, 0, 1000}, 1, {}, true, &checkpoint);
    REQUIRE(first.size() == p.horizon);
    CHECK(checkpoint.position.z == first[first.size() - 2].position.z);
    const auto second =
        generate_surface_spline(p, checkpoint, {0, 0, 1000}, 1, {}, false);
    REQUIRE_FALSE(second.empty());
    CHECK(second.front().position.z == first.back().position.z);
    CHECK(second.front().velocity.z == first.back().velocity.z);
    CHECK(second.front().mode == first.back().mode);
}

TEST_CASE(
    "reverse and rotate-on-spot select different native spline modes",
    "[motion][surface-spline]") {
    auto p = parameters();
    const auto reverse = generate_surface_spline(p, {}, {0, 0, -100}, 0);
    REQUIRE_FALSE(reverse.empty());
    CHECK(reverse.front().mode == 5);
    CHECK(reverse.front().velocity.x * reverse.front().forward.x +
              reverse.front().velocity.z * reverse.front().forward.z <
          0);
    p.rotate_on_spot = true;
    const auto rotate = generate_surface_spline(p, {}, {0, 0, -100}, 0);
    REQUIRE_FALSE(rotate.empty());
    CHECK(rotate.front().mode == 7);
    p.rotate_on_spot = false;
    p.reverse_speed = 0;
    CHECK(generate_surface_spline(p, {}, {0, 0, -100}, 0).front().mode == 7);
}

TEST_CASE(
    "spline world queries observe future positions without mutating input",
    "[motion][surface-spline]") {
    const auto p = parameters();
    SurfaceSplinePoint initial;
    unsigned heights = 0;
    SurfaceSplineEnvironment env;
    env.height = [&](Vector3 position) {
        ++heights;
        return position.z * .25f;
    };
    const auto points =
        generate_surface_spline(p, initial, {0, 0, 100}, 1, env);
    REQUIRE(heights == points.size());
    REQUIRE_FALSE(points.empty());
    CHECK(initial.position.z == 0);
    CHECK(initial.velocity.z == 0);
    for (const auto &point : points)
        CHECK(point.position.y == point.position.z * .25f);
    // On its goal already: one step and not a whole circle.
    CHECK(generate_surface_spline(p, initial, {.1f, 0, .1f}, 0).size() == 1);
}

TEST_CASE(
    "stop splines brake to rest and collision yields hold seven samples",
    "[motion][surface-spline]") {
    const auto p = parameters();
    SurfaceSplinePoint initial;
    initial.velocity = {.3f, 0, .4f};
    const auto stop = generate_surface_stop_spline(p, initial, 3);
    const auto yield = generate_surface_stop_spline(p, initial, 4);
    REQUIRE_FALSE(stop.empty());
    REQUIRE(yield.size() >= 7);
    CHECK(stop.front().velocity.z == Approx(.5f - p.brake * .01f));
    CHECK(yield.front().velocity.z == Approx(.5f - p.brake * .02f));
    CHECK(stop.front().velocity.x == 0);
    CHECK(stop.back().mode == 8);
    CHECK(stop.back().velocity.z == 0);
    CHECK(yield.back().mode == 8);
    CHECK(yield.back().velocity.z == 0);
    CHECK(yield.back().position.z < stop.back().position.z);
    for (size_t i = 1; i < stop.size(); ++i)
        CHECK(magnitude(stop[i].velocity) <= magnitude(stop[i - 1].velocity));
    initial.velocity = {0, 0, -.05f};
    const auto reverse = generate_surface_stop_spline(p, initial, 3);
    REQUIRE_FALSE(reverse.empty());
    CHECK(reverse.front().mode == 2);
    CHECK(reverse.front().position.z < initial.position.z);
    CHECK(reverse.front().forward.z == initial.forward.z);
    initial.velocity = {};
    CHECK(generate_surface_stop_spline(p, initial, 3).size() == 1);
    CHECK(generate_surface_stop_spline(p, initial, 4).size() == 7);
}

TEST_CASE("predictive response separates yielding from partner braking",
          "[motion][surface-spline]") {
    SurfacePredictionBody receiver, partner;
    receiver.position = {1, 0, 5};
    receiver.size_x = partner.size_x = 2;
    receiver.size_z = partner.size_z = 4;
    partner.tick_velocity = {0, 0, .3f};
    auto response = surface_yield_response(receiver, partner, false, true,
                                            true, true, 0, 0);
    REQUIRE(response.event == 2);
    CHECK(response.stop_partner);
    CHECK(response.target.x > receiver.position.x);
    CHECK(response.target.z == Approx(receiver.position.z).margin(1e-5));
    const float clearance = std::max(receiver.size_x, receiver.size_z) +
                            std::max(partner.size_x, partner.size_z) + .5f;
    CHECK(response.target.x - receiver.position.x == Approx(clearance));
    const auto formed = surface_yield_response(receiver, partner, true, true,
                                                true, true, 0, 0);
    CHECK_FALSE(formed.stop_partner);
    CHECK(formed.target.z > receiver.position.z);
    CHECK(formed.target.x < response.target.x);
    // One that crosses in front of it makes it brake and not step aside.
    receiver.position = {5, 0, 1};
    CHECK(surface_yield_response(receiver, partner, false, true,
                                 false, false, 0, 0).event == 4);
    partner.tick_velocity = {};
    CHECK(surface_yield_response(receiver, partner, false, true,
                                 false, false, 0, 0).event == 0);
}

TEST_CASE("retail steering priority uses formation metadata before geometry",
          "[motion][surface-spline]") {
    SurfacePriorityBody a, b;
    a.id = 1; b.id = 2;
    a.footprint = b.footprint = 2;
    a.moving = true;
    CHECK_FALSE(surface_has_priority(a, b));
    CHECK(surface_has_priority(b, a)); // idle preference without a formation leader
    a.formation = b.formation = 8;
    a.leader = b.leader = a.id;
    CHECK(surface_has_priority(a, b)); // leader precedes the idle preference
    CHECK_FALSE(surface_has_priority(b, a));
    a.leader = b.leader = 0;
    b.moving = true;
    a.formation_row = 10;
    b.formation_row = 20;
    CHECK(surface_has_priority(a, b));
    CHECK_FALSE(surface_has_priority(b, a));
    b.formation_row = 10;
    a.formation_distance = 4;
    b.formation_distance = 8;
    CHECK(surface_has_priority(a, b));
    b.formation_distance = 4;
    CHECK_FALSE(surface_has_priority(a, b));
    CHECK_FALSE(surface_has_priority(b, a)); // directed preference, NOT std::sort
    a.immobile = true;
    CHECK(surface_has_priority(a, b));
    CHECK_FALSE(surface_has_priority(b, a));
}

TEST_CASE("predictive scheduler samples future paths and preserves earlier contacts",
          "[motion][surface-spline]") {
    SurfacePredictionBody a, b;
    a.size_x = b.size_x = a.size_z = b.size_z = 2;
    b.position = {0, 0, 10};
    std::vector<SurfaceSplinePoint> path(10);
    for (size_t i = 0; i < path.size(); ++i) path[i].position = {0, 0, float(i)};
    const SurfaceTrajectoryView trajectory{path.data(), path.size(), 0};
    SurfacePredictionState state;
    consider_surface_prediction(state, 100, 2, a, b, trajectory, {}, true, false);
    REQUIRE(state.pending);
    CHECK(state.partner == 2);
    // They touch at 8, and retail looks at 0, 3, 6 and 9.
    CHECK(state.due_tick == 109);
    CHECK(state.partner_position.z == b.position.z);
    const auto prior = state;
    b.position.z = 20;
    consider_surface_prediction(state, 100, 3, a, b, trajectory, {}, true, true);
    CHECK(state.partner == prior.partner);
    CHECK(state.due_tick == prior.due_tick);
    // Looked at again, the old one does not count any more.
    consider_surface_prediction(state, 100, 2, a, b, trajectory, {}, true, true);
    CHECK_FALSE(state.pending);
    CHECK(state.partner == 0);
    b.position = {};
    const SurfaceTrajectoryView exhausted{path.data(), path.size(), path.size()};
    consider_surface_prediction(state, 100, 2, a, b, exhausted, trajectory, true, false);
    CHECK_FALSE(state.pending);
    consider_surface_prediction(state, 100, 2, a, b, {}, trajectory, true, false);
    CHECK(state.pending); // NO path is not an exhausted path
    CHECK(state.due_tick == 100);
}
