// RangePlaces sorts pieces of rings by where the ground under them is seen. No pixel of that ground
// may lie outside of the rectangle that a piece is drawn in.
#include <catch2/catch_test_macros.hpp>

#include "renderer/camera.hpp"
#include "renderer/range_places.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <random>
#include <vector>

using namespace osc;
using renderer::RangePlaces;
using Piece = renderer::RangeOutline::Piece;

TEST_CASE("A piece of a range ring is drawn wherever its ground is seen", "[ranges]") {
    renderer::Camera camera;
    camera.init(512, 512);
    camera.set_viewport(1600, 900);
    camera.set_target(256, 256);
    std::mt19937 random(5);
    std::uniform_real_distribution<f32> share(0, 1);
    for (const f32 zoom : {12.0f, 80.0f, 400.0f})
        for (const f32 pitch : {0.3f, 0.9f, 1.57f}) {
            CAPTURE(zoom, pitch);
            camera.set_distance(zoom);
            camera.set_pitch(pitch);
            const RangePlaces::Picture picture{camera.view_constants(1600.0f / 900).view_proj, 1600, 900};
            std::vector<Piece> pieces;
            for (u32 i = 0; i < 400; ++i) {
                const f32 a = 6.28f * share(random), low = zoom * share(random) / 8;
                Piece piece{256 + zoom * (2 * share(random) - 1), 256 + zoom * (2 * share(random) - 1), 0,
                            zoom * share(random) / 4, {}, {}, low, low + zoom * share(random) / 8};
                piece.inner = piece.outer * share(random);
                // Now and then a whole ring.
                if (i % 5) piece.from = {std::cos(a), std::sin(a)}, piece.to = {std::cos(a + 0.14f), std::sin(a + 0.14f)};
                pieces.push_back(piece);
            }
            RangePlaces sorter;
            std::vector<Piece> sorted{pieces[0]}; // it appends
            const u32 from = 7;
            const auto places = sorter.sort(pieces, from, 400, picture, sorted,
                                            [](const Piece& p) { return std::array{p.inner, p.outer}; });
            std::vector<const renderer::RangePlace*> place_of(pieces.size());
            u32 next = 1;
            for (const auto& place : places) {
                CHECK(place.first == next);
                next += place.count;
                CHECK(place.x >= 0);
                CHECK(place.y >= 0);
                CHECK(static_cast<u32>(place.x) + place.width <= 1600);
                CHECK(static_cast<u32>(place.y) + place.height <= 900);
                for (u32 i = place.first; i < place.first + place.count; ++i) {
                    const auto piece = std::find_if(pieces.begin(), pieces.end(), [&](const Piece& p) {
                        return p.x == sorted[i].x && p.z == sorted[i].z;
                    });
                    REQUIRE(piece != pieces.end());
                    auto& own = place_of[static_cast<size_t>(piece - pieces.begin())];
                    CHECK(own == nullptr); // each once
                    own = &place;
                }
            }
            CHECK(next == sorted.size());
            CHECK(std::all_of(place_of.begin(), place_of.begin() + from, [](const auto* p) { return !p; }));

            size_t asked = 0, missed = 0;
            const auto& m = picture.view_proj;
            for (u32 i = from; i < pieces.size(); ++i)
                for (u32 n = 0; n < 40; ++n) {
                    const Piece& p = pieces[i];
                    const f32 r = p.inner + (p.outer - p.inner) * share(random), t = share(random), a = 6.28f * t;
                    const bool whole = p.from == p.to;
                    const f32 dx = whole ? std::cos(a) : p.from[0] * (1 - t) + p.to[0] * t;
                    const f32 dz = whole ? std::sin(a) : p.from[1] * (1 - t) + p.to[1] * t;
                    const f32 x = p.x + dx * r, z = p.z + dz * r, y = p.low + (p.high - p.low) * share(random);
                    const f32 w = m[3] * x + m[7] * y + m[11] * z + m[15];
                    if (w <= 0) continue;
                    const f32 px = ((m[0] * x + m[4] * y + m[8] * z + m[12]) / w + 1) * 800;
                    const f32 py = ((m[1] * x + m[5] * y + m[9] * z + m[13]) / w + 1) * 450;
                    if (px < 0 || py < 0 || px >= 1600 || py >= 900) continue;
                    ++asked;
                    const auto* place = place_of[i];
                    missed += !place || px < static_cast<f32>(place->x) || py < static_cast<f32>(place->y) ||
                              px > static_cast<f32>(place->x) + static_cast<f32>(place->width) ||
                              py > static_cast<f32>(place->y) + static_cast<f32>(place->height);
                }
            CHECK(asked > 500);
            CHECK(missed == 0);
        }
}
