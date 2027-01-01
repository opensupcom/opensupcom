// RangeOutline leaves out what cannot be seen of a group's rings and nothing else: place by
// place, what is left shows a line where all of the rings show one.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "renderer/range_outline.hpp"

#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

using namespace osc;
using renderer::RangeOutline;
using renderer::RangeRing;

namespace {

constexpr f64 TAU = 6.283185307179586;
constexpr u32 SLICES = RangeOutline::SLICES;
/// A place this near to a border is not asked: it is the rounding that decides there.
constexpr f64 UNSURE = 1e-3;

/// How far out a place is, in radii of a polygon with a corner at angle 0: less than `r` is
/// inside the one whose corners are `r` from its middle.
f64 polygon_radius(f64 x, f64 z) {
    const f64 step = TAU / SLICES;
    const f64 side = (std::floor(std::atan2(z, x) / step) + 0.5) * step;
    return (x * std::cos(side) + z * std::sin(side)) / std::cos(step / 2);
}

struct Place {
    bool line = false, enclosed = false, unsure = false;
    bool shows() const { return line && !enclosed; }
};

void note(bool& what, bool& unsure, f64 r, f64 from, f64 to) {
    unsure |= std::abs(r - from) < UNSURE || std::abs(r - to) < UNSURE;
    what |= r > from && r < to;
}

Place by_all(const std::vector<RangeRing>& rings, size_t count, const RangeOutline::Look& look,
             f64 x, f64 z) {
    Place p;
    for (size_t i = 0; i < count; ++i) {
        const auto& ring = rings[i];
        const f64 r = polygon_radius(x - ring.x, z - ring.z);
        note(p.enclosed, p.unsure, r, ring.inner > 0 ? ring.inner + look.inner_width : 0,
             ring.outer - look.outer_width);
        if (ring.inner > 0) note(p.line, p.unsure, r, ring.inner, ring.inner + look.inner_width);
        note(p.line, p.unsure, r, ring.outer - look.outer_width, ring.outer);
    }
    return p;
}

Place by_pieces(const RangeOutline::Parts& parts, const RangeOutline::Look& look, f64 x, f64 z) {
    Place p;
    const auto part = [&](const RangeOutline::Shape& of, bool& what, auto&& radii) {
        for (const auto& ring : of.whole.pieces) {
            const auto [from, to] = radii(ring);
            const f64 r = polygon_radius(x - ring.x, z - ring.z);
            what |= r > from && r < to;
        }
        for (const auto& piece : of.pieces.pieces) {
            const f64 dx = x - piece.x, dz = z - piece.z;
            if (piece.from[0] * dz - piece.from[1] * dx < 0 || piece.to[0] * dz - piece.to[1] * dx >= 0 ||
                piece.from[0] * dx + piece.from[1] * dz < 0)
                continue;
            const auto [from, to] = radii(piece);
            const f64 r = polygon_radius(dx, dz);
            what |= r > from && r < to;
        }
    };
    using Radii = std::pair<f64, f64>;
    part(parts.enclosed, p.enclosed, [&](const auto& r) {
        return Radii{r.inner, r.outer - look.outer_width};
    });
    part(parts.inner, p.line, [&](const auto& r) { return Radii{r.inner, r.inner + look.inner_width}; });
    part(parts.outer, p.line, [&](const auto& r) { return Radii{r.outer - look.outer_width, r.outer}; });
    return p;
}

/// Places near the lines and everywhere between them. Says how many of them show a line.
size_t compare(const std::vector<RangeRing>& rings, size_t count, RangeOutline::Look look, f32 small = 0) {
    look.small = small;
    RangeOutline outline;
    const auto& parts = outline.find(rings, count, look);
    std::mt19937 random(1);
    std::uniform_real_distribution<f64> share(0, 1);
    size_t wrong = 0, shown = 0, asked = 0;
    const auto ask = [&](f64 x, f64 z) {
        const Place all = by_all(rings, count, look, x, z);
        if (all.unsure) return;
        ++asked;
        shown += all.shows();
        wrong += all.shows() != by_pieces(parts, look, x, z).shows();
    };
    const size_t each = std::max<size_t>(8000 / count, 100);
    for (size_t i = 0; i < count; ++i)
        for (size_t n = 0; n < each; ++n) {
            const f64 a = share(random) * TAU, width = look.outer_width, inner = look.inner_width;
            const f64 out = rings[i].outer - width + (share(random) * 3 - 1) * width;
            const f64 in = rings[i].inner + (share(random) * 3 - 1) * inner;
            const f64 r = n % 4 == 0 ? share(random) * rings[i].outer : n % 4 == 1 ? in : out;
            ask(rings[i].x + std::cos(a) * r, rings[i].z + std::sin(a) * r);
        }
    CHECK(asked > count * each / 2);
    CHECK(wrong == 0);
    return shown;
}

/// Units in rows, `apart` squares from one another.
std::vector<RangeRing> crowd(u32 count, f32 apart, f32 inner, f32 outer) {
    const u32 row = static_cast<u32>(std::ceil(std::sqrt(static_cast<f32>(count))));
    std::vector<RangeRing> out;
    for (u32 i = 0; i < count; ++i)
        out.push_back({static_cast<f32>(i % row) * apart + 300, static_cast<f32>(i / row) * apart + 200, inner, outer});
    return out;
}

std::vector<RangeRing> scattered(u32 count, f32 over, f32 inner, f32 least, f32 most, u32 seed) {
    std::mt19937 random(seed);
    std::uniform_real_distribution<f32> share(0, 1);
    std::vector<RangeRing> out;
    for (u32 i = 0; i < count; ++i) {
        const f32 outer = least + (most - least) * share(random);
        out.push_back({share(random) * over, share(random) * over, share(random) < 0.5f ? 0 : inner * share(random) + 1,
                       outer});
    }
    return out;
}

} // namespace

TEST_CASE("Of a group's rings only what shows is drawn", "[ranges]") {
    // Lines as near and as far as the camera goes.
    for (const f32 width : {0.05f, 0.3f, 1.5f}) {
        CAPTURE(width);
        RangeOutline::Look look;
        look.inner_width = width / 2, look.outer_width = width;
        const auto check = [&](const std::vector<RangeRing>& rings) {
            CHECK(compare(rings, rings.size(), look) > 0);
            // And with the smaller ones in one go.
            CHECK(compare(rings, rings.size(), look, 21) > 0);
        };
        SECTION("one") { check({{10, 20, 0, 26}}), check({{10, 20, 5, 26}}); }
        SECTION("beside, over and in each other") {
            check({{0, 0, 0, 20}, {100, 0, 0, 20}, {110, 0, 0, 20}, {111, 3, 0, 10}, {0, 1, 0, 20}});
        }
        SECTION("the same twice") { check({{5, 5, 0, 20}, {5, 5, 0, 20}, {9, 5, 3, 20}, {9, 5, 3, 20}}); }
        SECTION("a hole between three") {
            const std::vector<RangeRing> three = {{0, 0, 0, 20}, {36, 0, 0, 20}, {18, 31, 0, 20}};
            check(three);
            const auto middle = by_all(three, 3, look, 18, 10.4);
            CHECK_FALSE(middle.enclosed);
        }
        SECTION("a crowd") { check(crowd(200, 3, 0, 26)), check(crowd(200, 3, 5, 30)); }
        SECTION("a crowd wider than its ranges") { check(crowd(400, 4, 0, 11)), check(crowd(400, 4, 8, 14)); }
        SECTION("apart") { check(crowd(60, 60, 0, 26)), check(crowd(60, 60, 8, 26)); }
        SECTION("any") {
            for (const u32 seed : {1u, 2u, 3u, 4u, 5u, 6u}) {
                CAPTURE(seed);
                check(scattered(150, 200, 8, 15, 40, seed));
                check(scattered(300, 60, 8, 12, 90, seed));
                check(scattered(40, 300, 20, 25, 30, seed));
            }
        }
        SECTION("lines wider than some of the rings") {
            check({{0, 0, 0, 20}, {12, 0, 0, width + 0.01f}, {30, 0, 4, 4 + width}, {50, 0, 0, 30}});
        }
    }
}

TEST_CASE("Only the rings that a view shows count", "[ranges]") {
    RangeOutline::Look look;
    look.inner_width = look.outer_width = 0.5f;
    // The second would cover all of the first.
    const std::vector<RangeRing> two = {{0, 0, 0, 10}, {3, 0, 0, 30}};
    CHECK(compare(two, 1, look) > 0);
    CHECK(compare(two, 2, look) > 0);
    RangeOutline outline;
    const auto pieces = [&](size_t count) { return outline.find(two, count, look).outer.pieces.pieces; };
    CHECK(pieces(1).size() == SLICES);
    for (const auto& piece : pieces(2)) CHECK(piece.outer == 30);
    CHECK(pieces(0).empty());
    // A small one in one go, and then also what it encloses.
    look.small = 20;
    CHECK(pieces(1).empty());
    CHECK(outline.find(two, 1, look).outer.whole.pieces.size() == 1);
    CHECK(outline.find(two, 1, look).enclosed.whole.pieces.size() == 1);
    CHECK(pieces(2).size() == SLICES);
}

TEST_CASE("A crowd's ranges cost little more than its outline", "[ranges]") {
    RangeOutline outline;
    RangeOutline::Look look;
    look.inner_width = look.outer_width = 0.06f;
    const auto pieces = [&](u32 units) {
        const auto& parts = outline.find(crowd(units, 3, 0, 26), units, look);
        return parts.enclosed.pieces.pieces.size() + parts.inner.pieces.pieces.size() +
               parts.outer.pieces.pieces.size();
    };
    CHECK(pieces(1) == 2 * SLICES); // the line, and what lies behind it
    // Four times as many units stand twice as long a side.
    const auto few = pieces(256), many = pieces(1024);
    CHECK(few < 256 * SLICES / 10);
    CHECK(many < 3 * few);
}

TEST_CASE("The stencil is never asked to count further than it can", "[ranges]") {
    RangeOutline outline;
    RangeOutline::Look look;
    look.inner_width = look.outer_width = 0.1f;
    look.everything = true;
    const auto rings = crowd(300, 1, 2, 90);
    const auto& parts = outline.find(rings, rings.size(), look);
    for (const auto* shape : {&parts.enclosed, &parts.inner, &parts.outer}) {
        const auto& whole = shape->whole;
        CHECK(shape->pieces.pieces.empty());
        CHECK(whole.pieces.size() == rings.size());
        REQUIRE_FALSE(whole.batches.empty());
        CHECK(whole.batches.back() == whole.pieces.size());
        u32 from = 0;
        for (const u32 to : whole.batches) {
            CHECK(to - from <= RangeOutline::MOST);
            from = to;
        }
    }
}
