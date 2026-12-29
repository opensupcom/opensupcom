// What RangeRenderer draws, on a real device. Of rings that overlap only the common outline is
// left (range.fx and frame.fx), and one group does not cover the next.
#include <catch2/catch_test_macros.hpp>

#include "ground_probe.hpp"
#include "renderer/range_overlays.hpp"
#include "renderer/range_renderer.hpp"

#include <array>
#include <vector>

using namespace osc;
using test::GpuProbe;

namespace {

using test::GroundProbe;

/// What a frame's rings look like on it.
class Ground {
public:
    explicit Ground(GpuProbe& gpu) : probe(gpu), device(gpu.device()) {
        rings.init(gpu.device(), gpu.allocator(), gpu.command_pool(), gpu.queue(),
                   probe.render_pass(), probe.scene_layout());
    }
    ~Ground() {
        vkDeviceWaitIdle(device);
        rings.destroy();
    }

    void draw(const std::vector<renderer::RangeRingGroup>& groups,
              bool whole_map = false) {
        rings.update(groups, 0);
        probe.draw([&](VkCommandBuffer cmd, VkDescriptorSet scene) {
            renderer::RangeRenderer::View seen;
            seen.scene_ubo = scene;
            seen.ground = 1024;
            seen.whole_map = whole_map;
            rings.render(cmd, seen);
        });
    }
    std::array<u8, 4> at(f32 x, f32 z) const { return probe.at(x, z); }

private:
    GroundProbe probe;
    VkDevice device;
    renderer::RangeRenderer rings;
};

constexpr std::array<u8, 4> NOTHING{0, 0, 0, 255};
constexpr std::array<u8, 4> RED{255, 0, 0, 51}, GREEN{0, 255, 0, 0},
    BLUE{0, 0, 255, 0};

} // namespace

TEST_CASE("Range rings are drawn as the outline of all of a group",
          "[ranges][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    Ground ground(*gpu);

    const renderer::RangeThickness two{2, 2};
    // Two that overlap; one that lies inside the first; one out of view.
    const std::vector<renderer::RangeRingGroup> groups = {
        {{1, 0, 0, 0.2f}, two, two, {{24, 32, 0, 14}, {40, 32, 0, 14}}, 2},
        {{0, 1, 0, 0}, two, two, {{24, 32, 2, 8}}, 1},
        {{0, 0, 1, 0}, two, two, {{8, 8, 0, 6}}, 0},
    };
    ground.draw(groups);
    // The line is what lies between radius 12 and 14, and its alpha the glow.
    CHECK(ground.at(11, 32) == RED);
    CHECK(ground.at(24, 19) == RED);
    CHECK(ground.at(52, 32) == RED);
    CHECK(ground.at(8, 32) == NOTHING);
    CHECK(ground.at(14, 32) == NOTHING);
    // The second circle's line inside the first circle is gone: 12.7 from its
    // own centre, 10.7 from the other.
    CHECK(ground.at(30.5f, 40.5f) == NOTHING);
    // The next group shows where the last one had enclosed the ground: its line
    // of the largest range and the one of the smallest.
    CHECK(ground.at(17, 32) == GREEN);
    CHECK(ground.at(27, 32) == GREEN);
    CHECK(ground.at(24, 32) == NOTHING);
    CHECK(ground.at(3, 8) == NOTHING);

    ground.draw(groups, /*whole_map=*/true);
    CHECK(ground.at(3, 8) == BLUE);
    CHECK(ground.at(11, 32) == RED);
}
