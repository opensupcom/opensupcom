// From how many of its heights the ground is drawn. However the levels lie beside each other it
// is one surface without holes, it follows a levelling, and the card finds the same points as
// the CPU.
#include <catch2/catch_test_macros.hpp>

#include "mesh_probe.hpp"

#include "map/decal_geometry.hpp"
#include "map/heightmap.hpp"
#include "renderer/ground_detail.hpp"
#include "renderer/presentation_switches.hpp"
#include "renderer/shader_utils.hpp"
#include "renderer/terrain_mesh.hpp"
#include "ui/console_var.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <random>
#include <set>
#include <vector>

using namespace osc;
using map::Heightmap;
using renderer::Frustum;
using renderer::GroundDetail;
using Piece = GroundDetail::Piece;

namespace {

/// Hills, rough in one half and smooth in the other, with a level field.
Heightmap hills(u32 width, u32 height) {
    std::mt19937 dice(951);
    std::vector<u16> out;
    for (u32 z = 0; z <= height; ++z) {
        for (u32 x = 0; x <= width; ++x) {
            f32 h = 20.0f + 6.0f * std::sin(static_cast<f32>(x) * 0.05f) +
                    4.0f * std::cos(static_cast<f32>(z) * 0.09f);
            if (z > height / 2) h += static_cast<f32>(dice() % 200) / 128.0f;
            if (x > width / 2 && x < width / 2 + 40 && z > 20 && z < 60) h = 22;
            out.push_back(static_cast<u16>(h * 128.0f));
        }
    }
    return {width, height, 1.0f / 128, std::move(out)};
}

/// A plain that ends at rough ground.
Heightmap plain(u32 width, u32 height) {
    std::mt19937 dice(2);
    std::vector<u16> out;
    for (u32 z = 0; z <= height; ++z)
        for (u32 x = 0; x <= width; ++x)
            out.push_back(static_cast<u16>(x > width / 2 ? 2000 + dice() % 1500 : 2500));
    return {width, height, 1.0f / 128, std::move(out)};
}

const Frustum& everything() {
    static const Frustum all(Frustum::PlaneEquations{{{0, 0, 0, 1},
        {0, 0, 0, 1}, {0, 0, 0, 1}, {0, 0, 0, 1}, {0, 0, 0, 1}, {0, 0, 0, 1}}});
    return all;
}

/// A view that is narrow at one corner of the map and wide at the other.
GroundDetail::Look slanting(f32 nearest) {
    GroundDetail::Look look;
    look.width = {1.7f, -0.4f, 0.9f, nearest};
    return look;
}

struct Surface {
    Surface(const GroundDetail& detail, const Heightmap& hm,
            const std::vector<Piece>& pieces) {
        const auto list = GroundDetail::triangles();
        for (const auto& p : pieces) add(detail, hm, {p, 0, 0}, list);
    }
    Surface(const GroundDetail& detail, const Heightmap& hm,
            const std::vector<GroundDetail::Quarter>& quarters) {
        const auto list = GroundDetail::triangles(GroundDetail::HALF);
        for (const auto& q : quarters) add(detail, hm, q, list);
    }
    void add(const GroundDetail& detail, const Heightmap& hm,
             const GroundDetail::Quarter& q, const std::vector<u16>& list) {
        for (size_t t = 0; t < list.size(); t += 3) {
            std::array<std::array<f64, 3>, 3> corners{};
            for (u32 i = 0; i < 3; ++i) {
                const auto [x, z] = detail.point(
                    q.piece, q.column + list[t + i] % 9, q.row + list[t + i] / 9);
                corners[i] = {static_cast<f64>(x), hm.get_height_at_grid(x, z),
                              static_cast<f64>(z)};
            }
            const auto& [a, b, c] = corners;
            const f64 twice = (b[2] - a[2]) * (c[0] - a[0]) -
                              (b[0] - a[0]) * (c[2] - a[2]);
            smallest = std::min(smallest, twice);
            area += twice / 2;
            if (twice > 0) triangles.push_back(corners);
        }
    }
    /// The lowest and the highest of the triangles over a place, sides
    /// included; nothing where the sky shows through.
    std::optional<std::array<f64, 2>> at(f64 x, f64 z) const {
        std::optional<std::array<f64, 2>> out;
        for (const auto& [a, b, c] : triangles) {
            const f64 all = (b[2] - a[2]) * (c[0] - a[0]) - (b[0] - a[0]) * (c[2] - a[2]);
            const f64 u = ((z - a[2]) * (c[0] - a[0]) - (x - a[0]) * (c[2] - a[2])) / all;
            const f64 v = ((b[2] - a[2]) * (x - a[0]) - (b[0] - a[0]) * (z - a[2])) / all;
            if (u < -1e-9 || v < -1e-9 || u + v > 1 + 1e-9) continue;
            const f64 y = a[1] + u * (b[1] - a[1]) + v * (c[1] - a[1]);
            if (!out) out = {y, y};
            (*out)[0] = std::min((*out)[0], y);
            (*out)[1] = std::max((*out)[1], y);
        }
        return out;
    }
    std::vector<std::array<std::array<f64, 3>, 3>> triangles;
    f64 area = 0, smallest = 0;
};

u32 levels_in(const std::vector<Piece>& pieces) {
    std::set<u32> out;
    for (const auto& p : pieces) out.insert(p.level);
    return static_cast<u32>(out.size());
}

} // namespace

TEST_CASE("the ground is one surface whatever is coarser beside what",
          "[renderer][ground]") {
    u32 steepest = 0;
    // 40 and 48 are no powers of two: the coarsest levels are left out.
    for (const auto& hm :
         {hills(256, 128), hills(48, 40), hills(64, 64), plain(512, 256)}) {
        const u32 width = hm.map_width(), height = hm.map_height();
        GroundDetail detail;
        detail.build(hm);
        for (const f32 nearest : {1.0f, 40.0f, 400.0f, 4000.0f}) {
            INFO(width << "x" << height << " nearest " << nearest);
            const auto look = slanting(nearest);
            detail.choose(look, everything(), nullptr);
            const auto& pieces = detail.seen();
            if (width == 256 && nearest == 40.0f) CHECK(levels_in(pieces) >= 4);
            const Surface ground(detail, hm, pieces);
            for (const auto& p : pieces)
                for (const u32 other : p.beside) {
                    REQUIRE(other >= p.level);
                    steepest = std::max(steepest, other - p.level);
                }
            // No triangle lies over another or face down, and none is missing.
            CHECK(ground.smallest >= 0);
            CHECK(ground.area == static_cast<f64>(width) * height);

            std::mt19937 dice(7);
            f64 gap = 0, miss = 0;
            for (int i = 0; i < 400; ++i) {
                const u32 x = static_cast<u32>(dice() % (width + 1));
                const u32 z = static_cast<u32>(dice() % (height + 1));
                const auto drawn = ground.at(x, z);
                REQUIRE(drawn);
                gap = std::max(gap, (*drawn)[1] - (*drawn)[0]);
                // Along the borders of the pieces too, between the heights.
                const auto border = ground.at(x / 8 * 8, z * 0.997);
                REQUIRE(border);
                gap = std::max(gap, (*border)[1] - (*border)[0]);
                // Within 0.3 % of the width of the view, as the original has
                // it, measured where the coarsest piece there ends.
                const f64 seen_width = nearest + 1.7 * (x + 128) + 0.9 * (z + 128);
                miss = std::max(miss, std::abs((*drawn)[0] -
                                               hm.get_height_at_grid(x, z)) /
                                          seen_width);
            }
            CHECK(gap < 1e-9);
            CHECK(miss < 0.003);
        }
    }
    // The plain is one piece of 256 ogrids by its own error, and is divided
    // towards the rough ground until a piece has a point at every corner of
    // what lies beside it.
    CHECK(steepest == 3);
}

TEST_CASE("the heights said of a part of the ground hold the surface drawn there",
          "[renderer][ground]") {
    for (const auto& hm : {hills(256, 128), hills(48, 40), plain(512, 256)}) {
        GroundDetail detail;
        detail.build(hm);
        const f32 width = static_cast<f32>(hm.map_width()), height = static_cast<f32>(hm.map_height());
        for (const f32 nearest : {1.0f, 400.0f, 4000.0f}) {
            INFO(width << "x" << height << " nearest " << nearest);
            detail.choose(slanting(nearest), everything(), nullptr);
            const Surface ground(detail, hm, detail.seen());
            std::mt19937 dice(3);
            std::uniform_real_distribution<f32> share(0, 1);
            f64 outside = 0;
            for (int i = 0; i < 120; ++i) {
                const f32 x = share(dice) * width, z = share(dice) * height, side = 20 * share(dice) * share(dice);
                f32 low = 0, high = 0;
                // Reaches over the edge now and then.
                REQUIRE(detail.heights(hm, {x - side, z - side, x + side, z + side}, low, high));
                for (int n = 0; n < 12; ++n) {
                    const auto drawn = ground.at(std::clamp(x + side * (2 * share(dice) - 1), 0.0f, width),
                                                 std::clamp(z + side * (2 * share(dice) - 1), 0.0f, height));
                    REQUIRE(drawn);
                    outside = std::max({outside, low - (*drawn)[0], (*drawn)[1] - high});
                }
            }
            CHECK(outside < 1e-3);
        }
        // Near the eye it says no more than there is.
        detail.choose(slanting(1.0f), everything(), nullptr);
        f32 low = 0, high = 0;
        REQUIRE(detail.heights(hm, {2, 2, 4, 4}, low, high));
        f32 least = hm.get_height_at_grid(2, 2), most = least;
        for (u32 z = 2; z <= 4; ++z)
            for (u32 x = 2; x <= 4; ++x) {
                least = std::min(least, hm.get_height_at_grid(x, z));
                most = std::max(most, hm.get_height_at_grid(x, z));
            }
        CHECK(low == least);
        CHECK(high == most);
        // Beside the map, and where nobody looks, there is no ground.
        CHECK_FALSE(detail.heights(hm, {-9, 4, -5, 8}, low, high));
        CHECK_FALSE(detail.heights(hm, {4, height + 1, 8, height + 9}, low, high));
        detail.choose(slanting(1.0f), Frustum(Frustum::PlaneEquations{{{0, 0, 0, -1}, {0, 0, 0, 1}, {0, 0, 0, 1},
                                                                      {0, 0, 0, 1}, {0, 0, 0, 1}, {0, 0, 0, 1}}}),
                      nullptr);
        CHECK_FALSE(detail.heights(hm, {2, 2, 4, 4}, low, high));
    }
}

TEST_CASE("every height is drawn near the eye, and few of level ground",
          "[renderer][ground]") {
    const auto hm = hills(256, 128);
    GroundDetail detail;
    detail.build(hm);
    detail.choose(slanting(1.0f), everything(), nullptr);
    const auto near = detail.seen();
    // The rough half, all of it: the view is nowhere wide enough for less.
    for (const auto& p : near)
        if (p.z >= 72 && p.x < 40) CHECK(p.level == 0);
    detail.choose(slanting(50000.0f), everything(), nullptr);
    const auto far = detail.seen();
    CHECK(far.size() * 50 < near.size());

    // ren_ViewError: half of it wants more pieces, and none lets nothing off.
    auto exact = slanting(300.0f);
    detail.choose(exact, everything(), nullptr);
    const auto usual = detail.seen().size();
    exact.error *= 0.5f;
    detail.choose(exact, everything(), nullptr);
    CHECK(detail.seen().size() > usual);
    exact.error = 0.0f;
    detail.choose(exact, everything(), nullptr);
    CHECK(detail.seen().size() == 256 * 128 / 64);

    // A shore is drawn finer than the hills around it.
    auto look = slanting(300.0f);
    detail.choose(look, everything(), nullptr);
    const auto dry = detail.seen().size();
    look.water = 20.0f;
    detail.choose(look, everything(), nullptr);
    CHECK(detail.seen().size() > dry);

    const Heightmap level(256, 256, 1.0f / 128, std::vector<u16>(257 * 257, 900));
    detail.build(level);
    detail.choose(slanting(20.0f), everything(), nullptr);
    CHECK(detail.seen().size() == 1);
}

TEST_CASE("the console says how exactly the ground is drawn",
          "[renderer][ground][console]") {
    ui::console_vars_reset();
    const GroundDetail::Look look;
    const auto before = renderer::PresentationSwitches::current();
    CHECK(before.ground_error == look.error);
    CHECK(before.ground_shore_error == look.shore_error);
    for (const char* name : {"ren_ViewError", "ren_ShoreErrorCoeff"}) {
        REQUIRE(ui::console_var_apply(*ui::find_console_var(name), "0.25") ==
                ui::ConsoleResult::Ran);
        CHECK(ui::console_var_has_consumer(name));
    }
    const auto after = renderer::PresentationSwitches::current();
    CHECK(after.ground_error == 0.25f);
    CHECK(after.ground_shore_error == 0.25f);
    ui::console_vars_reset();
}

TEST_CASE("the levels follow a levelling as if the map had been made so",
          "[renderer][ground]") {
    auto hm = hills(256, 128);
    GroundDetail live;
    live.build(hm);
    std::mt19937 dice(3);
    for (int i = 0; i < 30; ++i) {
        const u64 before = hm.revision();
        const i32 x = static_cast<i32>(dice() % 256);
        const i32 z = static_cast<i32>(dice() % 128);
        hm.flatten_rect(x, z, x + static_cast<i32>(dice() % 10),
                        z + static_cast<i32>(dice() % 10),
                        static_cast<f32>(dice() % 40));
        for (const auto& r : hm.changed_since(before)) live.update(hm, r);
    }
    GroundDetail fresh;
    fresh.build(hm);
    REQUIRE(live.levels() == fresh.levels());
    for (u32 level = 0; level < fresh.levels(); ++level)
        for (u32 z = 0; z < 128; z += 8u << level)
            for (u32 x = 0; x < 256; x += 8u << level)
                REQUIRE(live.error(level, x, z) == fresh.error(level, x, z));
    live.choose(slanting(30.0f), everything(), nullptr);
    fresh.choose(slanting(30.0f), everything(), nullptr);
    CHECK(live.seen() == fresh.seen());
}

TEST_CASE("the shadow and the marks are made of the pieces the eye sees",
          "[renderer][ground]") {
    const auto hm = hills(256, 128);
    GroundDetail detail;
    detail.build(hm);
    // The eye sees x < 100, the light x > 60.
    const Frustum eye(Frustum::PlaneEquations{{{-1, 0, 0, 100}, {0, 0, 0, 1},
        {0, 0, 0, 1}, {0, 0, 0, 1}, {0, 0, 0, 1}, {0, 0, 0, 1}}});
    const Frustum light(Frustum::PlaneEquations{{{1, 0, 0, -60}, {0, 0, 0, 1},
        {0, 0, 0, 1}, {0, 0, 0, 1}, {0, 0, 0, 1}, {0, 0, 0, 1}}});
    auto look = slanting(5.0f);
    look.least_width = 80.0f;
    detail.choose(look, eye, &light);
    const auto seen = detail.seen(), lit = detail.lit();
    u32 both = 0;
    for (const auto& p : seen) {
        const bool also = std::find(lit.begin(), lit.end(), p) != lit.end();
        both += also;
        CHECK(also == (p.x + (8u << p.level) > 60));
    }
    CHECK(both > 0);
    CHECK(both < seen.size());
    // Together they cover the map once.
    auto all = lit;
    for (const auto& p : seen)
        if (std::find(lit.begin(), lit.end(), p) == lit.end()) all.push_back(p);
    const Surface ground(detail, hm, all);
    CHECK(ground.area == 256.0 * 128.0);

    // A mark is the pieces under it: nothing of it hangs free, nothing twice.
    for (const auto& [x, z, size, turned] :
         {std::array<f32, 4>{12, 10, 9, 0}, {13, 11, 20, 0.7f}, {30.4f, 70, 3, 0},
          {-5, -5, 40, 0}, {20, 64, 60, 1.1f}}) {
        map::DecalInfo d;
        d.position_x = x;
        d.position_z = z;
        d.scale_x = d.scale_z = size;
        d.rotation_y = turned;
        const auto place = map::decal_place(hm, d);
        REQUIRE_FALSE(place.empty());
        std::vector<GroundDetail::Quarter> under;
        detail.under(place.bounds, under);
        std::set<std::array<u32, 4>> once;
        for (const auto& q : under) {
            CHECK(once.insert({q.piece.x, q.piece.z, q.column, q.row}).second);
            CHECK(std::find(seen.begin(), seen.end(), q.piece) != seen.end());
        }
        const Surface mark(detail, hm, under);
        std::mt19937 dice(5);
        for (int i = 0; i < 200; ++i) {
            const f32 u = static_cast<f32>(dice() % 1000) / 1000.0f;
            const f32 v = static_cast<f32>(dice() % 1000) / 1000.0f;
            const f32 c = std::cos(turned), s = std::sin(turned);
            const f32 px = x + size * (u * c - v * s);
            const f32 pz = z + size * (u * s + v * c);
            if (px < 0 || pz < 0 || px > 90 || pz > 128) continue;
            const auto drawn = ground.at(px, pz), painted = mark.at(px, pz);
            REQUIRE(painted);
            CHECK(std::abs((*painted)[0] - (*drawn)[0]) < 1e-9);
            const auto uv = place.at(px, pz);
            CHECK(std::abs(uv[0] - u) < 1e-4f);
            CHECK(std::abs(uv[1] - v) < 1e-4f);
        }
    }
    // Outside of what is drawn there is nothing to lie on.
    detail.choose(look, eye, nullptr);
    std::vector<GroundDetail::Quarter> none;
    detail.under({200, 220, 10, 30}, none);
    CHECK(none.empty());
}

TEST_CASE("a mark misses nothing where the steps are steepest",
          "[renderer][ground]") {
    const auto hm = plain(512, 256);
    GroundDetail detail;
    detail.build(hm);
    detail.choose(slanting(20.0f), everything(), nullptr);
    const Surface ground(detail, hm, detail.seen());
    u32 quarters = 0, looked = 0;
    for (i32 x = 240; x < 272; ++x) {
        for (i32 z = 60; z < 70; ++z) {
            const map::DecalBounds block{x, x + 2, z, z + 2};
            std::vector<GroundDetail::Quarter> under;
            detail.under(block, under);
            quarters += static_cast<u32>(under.size());
            const Surface mark(detail, hm, under);
            for (const f64 u : {0.1, 1.0, 1.9})
                for (const f64 v : {0.1, 1.0, 1.9}) {
                    INFO("at " << x + u << "," << z + v);
                    const auto drawn = ground.at(x + u, z + v);
                    const auto painted = mark.at(x + u, z + v);
                    REQUIRE(painted);
                    CHECK(std::abs((*painted)[0] - (*drawn)[0]) < 1e-9);
                    ++looked;
                }
        }
    }
    // Whole pieces only along the edge of the plain.
    CHECK(quarters < looked / 9 * 4);
}

TEST_CASE("The card draws the points of the ground that the CPU names",
          "[renderer][ground][shader][gpu]") {
    using test::GpuProbe;
    using Kind = GpuProbe::Resource::Kind;
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    const auto hm = hills(48, 40);
    GroundDetail detail;
    detail.build(hm);
    std::vector<u8> heights(16 + hm.samples().size() * 2);
    heights.resize((heights.size() + 3) / 4 * 4);
    const u32 header[4] = {hm.grid_width(), hm.grid_height(), 0, 0};
    const f32 unit = hm.scale();
    std::memcpy(heights.data(), header, 16);
    std::memcpy(heights.data() + 8, &unit, 4);
    std::memcpy(heights.data() + 16, hm.samples().data(), hm.samples().size() * 2);
    constexpr const char* HEIGHT_FRAG = R"glsl(
        #version 450
        layout(location = 1) in vec2 fragWorldXZ;
        layout(location = 2) in float fragWorldY;
        layout(location = 0) out vec4 outColor;
        void main() { outColor = vec4(fragWorldXZ.x, fragWorldY, fragWorldXZ.y, 1.0); }
    )glsl";
    // By itself, beside coarser ground on each side, and over the map's edge.
    const std::vector<Piece> pieces{
        {8, 8, 0, {0, 0, 0, 0}}, {8, 24, 0, {2, 0, 0, 0}},
        {8, 24, 0, {0, 1, 0, 3}}, {0, 0, 2, {2, 2, 2, 3}},
        {16, 16, 1, {1, 3, 1, 1}}, {32, 32, 1, {1, 1, 2, 1}}};
    for (size_t i = 0; i < pieces.size() * 3; ++i) {
        // Whole, and two of its quarters, as marks are drawn.
        const auto& piece = pieces[i / 3];
        const u32 part = static_cast<u32>(i % 3);
        const GroundDetail::Quarter quarter{piece, part == 2 ? 4u : 0u, 4};
        const Surface drawn =
            part ? Surface(detail, hm, std::vector<GroundDetail::Quarter>{quarter})
                 : Surface(detail, hm, std::vector<Piece>{piece});
        const f32 side = static_cast<f32>(8u << piece.level);
        for (const auto& [u, v] : {std::array<f32, 2>{0.04f, 0.31f},
                                   {0.93f, 0.57f}, {0.36f, 0.05f},
                                   {0.61f, 0.96f}, {0.45f, 0.52f}}) {
            const f32 x = static_cast<f32>(piece.x) + u * side;
            const f32 z = static_cast<f32>(piece.z) + v * side;
            const auto want = drawn.at(x, z);
            std::array<f32, 64> scene{};
            // x -> clip x, z -> clip y, and an ogrid is eight pixels wide.
            scene[0] = scene[9] = 16.0f;
            scene[12] = -16.0f * x;
            scene[13] = -16.0f * z;
            scene[14] = 0.5f;
            scene[15] = 1.0f;
            const u32 entry[2] = {
                piece.x | piece.z << 16,
                piece.level | piece.beside[0] << 4 | piece.beside[1] << 8 |
                    piece.beside[2] << 12 | piece.beside[3] << 16 |
                    (part ? quarter.column / 4 << 20 | 1u << 21 : 0u)};
            GpuProbe::Draw draw;
            draw.vertex_glsl = renderer::shaders::terrain_vert;
            draw.fragment_glsl = HEIGHT_FRAG;
            draw.state.set_depth_test(false, false)
                .set_cull_mode(VK_CULL_MODE_NONE,
                               VK_FRONT_FACE_COUNTER_CLOCKWISE);
            draw.bindings = {renderer::TerrainMesh::binding()};
            draw.attributes = {renderer::TerrainMesh::attribute()};
            draw.vertex_buffers = {test::bytes_of(entry, 2)};
            draw.sets = {{}, {},
                         {{0, Kind::Uniform, {}, test::bytes_of(scene.data(), 64)}},
                         {{0, Kind::Storage, {}, heights}}};
            draw.indices = GroundDetail::triangles(part ? 4 : 8);
            draw.destination = {-1, -1, -1, -1};
            const auto got = gpu->pixel(draw);
            INFO("piece " << piece.x << "," << piece.z << " level " << piece.level
                          << " part " << part
                          << " at " << x << "," << z);
            if (!want) { CHECK(got.g == -1.0f); continue; }
            // The card knows a place in a triangle to about a thousandth.
            CHECK(std::abs(got.r - x) < 0.002f * side);
            CHECK(std::abs(got.b - z) < 0.002f * side);
            CHECK(std::abs(got.g - (*want)[0]) < 0.002 * side);
        }
    }
}
