// The map beyond the ground in play is black (Moho::BoundaryRenderer, exe 0x007d5d60), what
// lies beyond the map is not touched, and a map that is played on all over looks as it did.
#include <catch2/catch_test_macros.hpp>

#include "ground_probe.hpp"
#include "renderer/boundary_renderer.hpp"
#include "renderer/camera.hpp"
#include "renderer/presentation_switches.hpp"
#include "ui/console_var.hpp"

#include <array>
#include <vector>

using namespace osc;
using test::GpuProbe;
using test::GroundProbe;

namespace {

/// A map of 48 by 48 of which this is in play, in a picture of 64 by 64.
renderer::Camera camera(std::array<f32, 4> play) {
    renderer::Camera c;
    c.init(48, 48);
    REQUIRE(c.set_playable_rect(play[0], play[1], play[2], play[3]));
    return c;
}

constexpr std::array<u8, 4> GRASS{0, 255, 0, 51}, BLACK{0, 0, 0, 51};

} // namespace

TEST_CASE("The map beyond the ground in play is black", "[boundary][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    GroundProbe ground(*gpu);
    renderer::BoundaryRenderer boundary;
    boundary.init(gpu->device(), ground.render_pass(), ground.scene_layout());
    const auto draw = [&](const std::vector<renderer::Camera>& cameras) {
        ground.draw(
            [&](VkCommandBuffer cmd, VkDescriptorSet scene) {
                for (const auto& c : cameras) boundary.render(cmd, scene, c);
            },
            {0, 1, 0, 0.2f});
    };
    const auto wrong = [&](const auto& black_at) {
        int count = 0;
        for (u32 z = 0; z < GroundProbe::SIZE; ++z)
            for (u32 x = 0; x < GroundProbe::SIZE; ++x)
                count += ground.at(x + 0.5f, z + 0.5f) != (black_at(x, z) ? BLACK : GRASS);
        return count;
    };
    const auto beyond = [](u32 x, u32 z, std::array<f32, 4> play) {
        const bool on_map = x < 48 && z < 48;
        return on_map && !(x >= play[0] && x < play[2] && z >= play[1] && z < play[3]);
    };

    // Two strips, and a side in common with the map on the other two.
    const std::array<f32, 4> strips{0, 10, 48, 30};
    draw({camera(strips)});
    CHECK(wrong([&](u32 x, u32 z) { return beyond(x, z, strips); }) == 0);
    // All round.
    const std::array<f32, 4> middle{5, 20, 40, 44};
    draw({camera(middle)});
    CHECK(wrong([&](u32 x, u32 z) { return beyond(x, z, middle); }) == 0);
    // It leaves nothing behind in the stencil that the next one would count on.
    draw({camera(strips), camera(middle)});
    CHECK(wrong([&](u32 x, u32 z) { return beyond(x, z, strips) || beyond(x, z, middle); }) == 0);
    // All of the map in play: nothing is drawn.
    draw({camera({0, 0, 48, 48})});
    CHECK(wrong([](u32, u32) { return false; }) == 0);

    // The last pixel of the map lies on its wall: black as the rest of the strip, and ground
    // where that is in play (vision.fx's bias, exe 0x00e4d8e0), from either side.
    renderer::Camera half;
    half.init(47.5f, 48);
    REQUIRE(half.set_playable_rect(0, 10, 47.5f, 30));
    for (const f32 lean : {1.0f, -1.0f}) {
        ground.lean(lean);
        draw({half});
        INFO("lean " << lean);
        CHECK(ground.at(47, 5) == BLACK);
        CHECK(ground.at(47, 20) == GRASS);
        CHECK(ground.at(47, 40) == BLACK);
        CHECK(ground.at(48, 5) == GRASS);
    }

    vkDeviceWaitIdle(gpu->device());
    boundary.destroy();
}

TEST_CASE("ren_PlayableBoundary is on until it is switched off", "[boundary][console]") {
    ui::console_vars_reset();
    CHECK(renderer::PresentationSwitches::current().playable_boundary);
    const auto* var = ui::find_console_var("ren_PlayableBoundary");
    REQUIRE(var);
    REQUIRE(ui::console_var_apply(*var, "false") == ui::ConsoleResult::Ran);
    CHECK_FALSE(renderer::PresentationSwitches::current().playable_boundary);
    CHECK(ui::console_var_has_consumer("ren_PlayableBoundary"));
    ui::console_vars_reset();
}
