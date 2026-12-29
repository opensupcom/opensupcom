// The map's terrain technique, distance fog and selection brackets.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "renderer/camera.hpp"
#include "renderer/selection_renderer.hpp"
#include "renderer/terrain_technique.hpp"

#include <algorithm>
#include <array>
#include <cmath>

using Catch::Approx;
using namespace osc;
using renderer::TerrainTechnique;
using renderer::terrain_technique;

TEST_CASE("a map is drawn with the terrain.fx technique it names",
          "[renderer]") {
    CHECK(terrain_technique("TTerrain").technique == TerrainTechnique::TTerrain);
    CHECK(terrain_technique("TTerrainXP").technique ==
          TerrainTechnique::TTerrainXP);
    CHECK(terrain_technique("TTerrainGlow").technique ==
          TerrainTechnique::TTerrainGlow);
    // Retail's answer to a name terrain.fx does not have.
    CHECK(terrain_technique("NoSuchThing").technique ==
          TerrainTechnique::TTerrain);
    CHECK_FALSE(terrain_technique("NoSuchThing").known);
    CHECK_FALSE(terrain_technique("").known);
    // FAF's own, not done yet.
    CHECK_FALSE(terrain_technique("Terrain301").known);
    CHECK(terrain_technique("Terrain301").technique ==
          TerrainTechnique::TTerrainXP);
}

TEST_CASE("the fog starts behind what the camera looks at, however "
          "far out it is",
          "[renderer]") {
    for (const f32 distance : {20.0f, 200.0f, 900.0f}) {
        const auto fog = renderer::distance_fog(5.0f, 700.0f, distance, 1.01f);
        CHECK(fog.start > distance);
        CHECK(fog.end - fog.start == Approx(695.0f));
    }
    // A map with its end in front of its start still divides by something.
    const auto odd = renderer::distance_fog(50.0f, 10.0f, 100.0f, 1.01f);
    CHECK(odd.end > odd.start);
}

namespace {

struct Box {
    f32 low[2], high[2];
};

// The ground each of the four corner pieces covers.
std::array<Box, 4>
pieces_of(const std::array<renderer::BracketVertex, 24>& vertices) {
    std::array<Box, 4> out;
    for (size_t piece = 0; piece < 4; ++piece) {
        out[piece] = {{1e9f, 1e9f}, {-1e9f, -1e9f}};
        for (size_t i = 0; i < 6; ++i) {
            const auto& v = vertices[piece * 6 + i];
            const f32 at[2] = {v.x, v.z};
            for (int axis = 0; axis < 2; ++axis) {
                out[piece].low[axis] = std::min(out[piece].low[axis], at[axis]);
                out[piece].high[axis] =
                    std::max(out[piece].high[axis], at[axis]);
            }
        }
    }
    return out;
}

} // namespace

TEST_CASE("selection brackets take their size from the blueprint, "
          "else from the mesh",
          "[renderer][selection]") {
    const renderer::RenderTransform at{{100, 20, 50}, {0, 0, 0, 1}};
    const Vector3 none{0, 0, 0}, half{2, 1, 3};
    const auto reach = [](const std::array<Box, 4>& p) {
        // Middle of the piece at the +X,+Z corner, from the entity.
        return std::array{(p[2].low[0] + p[2].high[0]) / 2 - 100,
                          (p[2].low[1] + p[2].high[1]) / 2 - 50};
    };
    // From the mesh: outside its box on both axes, in the same proportion.
    const auto mesh = renderer::selection_brackets({}, none, half, at, 0.0001f);
    const auto by_mesh = reach(pieces_of(mesh));
    CHECK(by_mesh[0] > half.x);
    CHECK(by_mesh[1] / half.z == Approx(by_mesh[0] / half.x));
    // The blueprint outranks it, one axis at a time.
    renderer::SelectionShape shape;
    shape.size_x = 4;
    const auto by_shape = reach(pieces_of(
        renderer::selection_brackets(shape, none, half, at, 0.0001f)));
    shape.size_x = 8;
    const auto doubled = reach(pieces_of(
        renderer::selection_brackets(shape, none, half, at, 0.0001f)));
    CHECK(doubled[0] == Approx(2 * by_shape[0]));
    CHECK(by_shape[1] == Approx(by_mesh[1]));

    // Lying just over the entity's own height, whatever the box says.
    for (const auto& v : mesh) {
        CHECK(v.y > at.position.y);
        CHECK(v.y < at.position.y + 0.5f);
    }
}

TEST_CASE("brackets turn with the entity and never get too thin to see",
          "[renderer][selection]") {
    const Vector3 none{0, 0, 0}, half{2, 1, 3};
    const renderer::RenderTransform straight{{0, 0, 0}, {0, 0, 0, 1}};
    // A quarter turn swaps the two sides.
    const f32 s = std::sqrt(0.5f);
    const renderer::RenderTransform turned{{0, 0, 0}, {0, s, 0, s}};
    const auto extent = [&](const renderer::RenderTransform& at) {
        std::array<f32, 2> out{};
        for (const auto& v :
             renderer::selection_brackets({}, none, half, at, 0.0001f)) {
            out[0] = std::max(out[0], std::fabs(v.x));
            out[1] = std::max(out[1], std::fabs(v.z));
        }
        return out;
    };
    CHECK(extent(turned)[0] == Approx(extent(straight)[1]).margin(1e-3));
    CHECK(extent(turned)[1] == Approx(extent(straight)[0]).margin(1e-3));

    // Close by the size of a piece is a size in the world; from afar it is a
    // size on the screen.
    const auto width = [&](f32 ogrids_per_pixel) {
        const auto p = pieces_of(renderer::selection_brackets(
            {}, none, half, straight, ogrids_per_pixel));
        return p[0].high[0] - p[0].low[0];
    };
    CHECK(width(0.01f) == Approx(width(0.02f)));
    CHECK(width(4.0f) == Approx(2 * width(2.0f)));
    CHECK(width(4.0f) > width(0.01f));

    // The four pieces share out one picture.
    std::array<f32, 4> uv{1, 1, 0, 0};
    for (const auto& v :
         renderer::selection_brackets({}, none, half, straight, 0.01f)) {
        uv = {std::min(uv[0], v.u), std::min(uv[1], v.v),
              std::max(uv[2], v.u), std::max(uv[3], v.v)};
    }
    CHECK(uv == std::array<f32, 4>{0, 0, 1, 1});
}
