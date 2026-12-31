#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "diagnostics/mesh_extent_probe.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/unit.hpp"
#include "sim/mat4.hpp"

TEST_CASE("mesh extent sees below-ground geometry with an above-ground root", "[renderer]") {
    osc::sim::Unit unit;
    unit.set_position({10, 3, 20});
    unit.set_scale(1, 2, 1);
    unit.animated_bone_matrices().resize(2);
    osc::sim::mat4_translation(unit.animated_bone_matrices()[0].data(), 0, 0, 0);
    osc::sim::mat4_translation(unit.animated_bone_matrices()[1].data(), 0, -2, 0);
    osc::sim::SCMMesh mesh;
    mesh.vertices.resize(2);
    mesh.vertices[0].py = 1;
    mesh.vertices[0].bone_indices[0] = 1;
    mesh.vertices[1].py = 4;
    const auto flat = [](float, float) { return 2.f; };
    const auto sample = osc::diagnostics::measure_mesh_extent(unit, mesh, 1, 1, flat);
    REQUIRE(sample.vertices == 2);
    CHECK(sample.root_clearance == Catch::Approx(1));
    CHECK(sample.min_clearance == Catch::Approx(-1));
    CHECK(sample.below == 1);
    unit.hide_bone(1);
    const auto hidden = osc::diagnostics::measure_mesh_extent(unit, mesh, 1, 1, flat);
    CHECK(hidden.vertices == 1);
    CHECK(hidden.hidden == 1);
    CHECK(hidden.below == 0);
    unit.show_bone(1);
    const auto growth = osc::diagnostics::measure_mesh_extent(unit, mesh, .5f, .25f, flat);
    CHECK(growth.min_clearance == Catch::Approx(-.75f));
    CHECK(unit.position().y == 3);
}

TEST_CASE("extent samples terrain at each transformed vertex and rejects bad bones", "[renderer]") {
    osc::sim::Unit unit;
    unit.set_position({10, 3, 20});
    osc::sim::SCMMesh mesh;
    mesh.vertices.resize(2);
    mesh.vertices[0].px = 2;
    mesh.vertices[1].px = -2;
    auto slope = [](float x, float) { return x - 8.f; };
    auto sample = osc::diagnostics::measure_mesh_extent(unit, mesh, 1, 1, slope);
    CHECK(sample.root_clearance == Catch::Approx(1));
    CHECK(sample.below == 1);
    CHECK(sample.min_clearance == Catch::Approx(-1));
    unit.animated_bone_matrices().resize(1);
    osc::sim::mat4_translation(unit.animated_bone_matrices()[0].data(), 0, 0, 0);
    mesh.vertices[0].bone_indices[0] = 7;
    sample = osc::diagnostics::measure_mesh_extent(unit, mesh, 1, 1, slope);
    CHECK(sample.invalid_bones == 1);
    CHECK(sample.vertices == 1);
}
