// How wide a control is drawn. A layout may set Left, Right and Width so that they do not
// agree, and then the edges count, as in retail. FAF does that with the background of the
// construction panel: 728 to 1564, and a width of 8.

#include <catch2/catch_test_macros.hpp>

#include "ui/control_layout.hpp"

using osc::f32;
using osc::ui::resolve_extent;

TEST_CASE("Over-determined axis is bounded by its edges, not its extent",
          "[ui][layout]") {
    // As there.
    const f32 w = resolve_extent(728.0f, 1564.0f, true, true, 8.0f);
    REQUIRE(w == 836.0f);
}

TEST_CASE("Consistent edges and extent agree either way", "[ui][layout]") {
    // When they agree nothing changes.
    const f32 w = resolve_extent(100.0f, 184.0f, true, true, 84.0f);
    REQUIRE(w == 84.0f);
}

TEST_CASE("A raised edge is not a bound", "[ui][layout]") {
    // An edge that could not be worked out comes as 0, and then the width counts.
    SECTION("high edge failed") {
        const f32 w =
            resolve_extent(728.0f, 0.0f, true, false, 8.0f);
        REQUIRE(w == 8.0f);
    }
    SECTION("low edge failed") {
        const f32 w =
            resolve_extent(0.0f, 1564.0f, false, true, 8.0f);
        REQUIRE(w == 8.0f);
    }
}

TEST_CASE("Edges still rescue a control with no usable extent",
          "[ui][layout]") {
    // Without a width the edges count in any case.
    const f32 w = resolve_extent(728.0f, 1564.0f, false, true, 0.0f);
    REQUIRE(w == 836.0f);
}

TEST_CASE("A degenerate axis stays degenerate", "[ui][layout]") {
    // No width and no room between the edges: nothing.
    REQUIRE(resolve_extent(500.0f, 500.0f, true, true, 0.0f) ==
            0.0f);
    REQUIRE(resolve_extent(900.0f, 500.0f, true, true, 0.0f) ==
            0.0f);

    // Edges in the wrong order are nothing as well, whatever the width says, as with the sides
    // of a border round a low panel.
    REQUIRE(resolve_extent(649.0f, 585.0f, true, true, 80.0f) ==
            0.0f);
}
