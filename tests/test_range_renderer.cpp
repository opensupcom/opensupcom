// What RangeRenderer draws, on a real device. Of rings that overlap only the common outline is
// left (range.fx and frame.fx), and one group does not cover the next.
#include <catch2/catch_test_macros.hpp>

#include "ground_probe.hpp"
#include "renderer/range_overlays.hpp"
#include "renderer/range_renderer.hpp"

#include <algorithm>
#include <array>
#include <random>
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
              bool whole_map = false, bool everything = false) {
        rings.update(groups, 0);
        probe.draw([&](VkCommandBuffer cmd, VkDescriptorSet scene) {
            renderer::RangeRenderer::View seen;
            seen.scene_ubo = scene;
            seen.ground = 1024;
            seen.whole_map = whole_map;
            seen.everything = everything;
            seen.picture = {probe.view_proj(), GroundProbe::SIZE, GroundProbe::SIZE};
            rings.render(cmd, seen);
        });
    }
    std::array<u8, 4> at(f32 x, f32 z) const { return probe.at(x, z); }
    void lean(f32 x) { probe.lean(x); }
    std::vector<std::array<u8, 4>> picture() const {
        std::vector<std::array<u8, 4>> out;
        for (u32 z = 0; z < GroundProbe::SIZE; ++z)
            for (u32 x = 0; x < GroundProbe::SIZE; ++x)
                out.push_back(probe.at(static_cast<f32>(x), static_cast<f32>(z)));
        return out;
    }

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

TEST_CASE("What is left out of a crowd's range rings changes no pixel", "[ranges][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    Ground ground(*gpu);
    const renderer::RangeThickness thin{0.7f, 0.7f}, thick{1.5f, 1.5f};
    std::mt19937 random(7);
    std::uniform_real_distribution<f32> share(0, 1);
    for (const f32 lean : {0.0f, 0.4f, -1.3f})
        for (u32 round = 0; round < 12; ++round) {
            CAPTURE(lean, round);
            ground.lean(lean);
            std::vector<renderer::RangeRingGroup> groups;
            // More than the stencil can count; a few with holes; some that reach over the edge.
            const u32 many[] = {200, 9, 30};
            for (u32 g = 0; g < 3; ++g) {
                renderer::RangeRingGroup group{{g == 0 ? 1.0f : 0.0f, g == 1 ? 1.0f : 0.0f, 1, 0.3f},
                                               g == 2 ? thick : thin, g == 1 ? thick : thin, {}, 0};
                const f32 least = 5 + 5 * share(random), over = 20 + 40 * share(random);
                for (u32 i = 0; i < many[g]; ++i)
                    group.rings.push_back({share(random) * over, 10 + share(random) * over,
                                           g == 0 || share(random) < 0.5f ? 0 : 1 + share(random) * 2,
                                           least + share(random) * 6});
                group.in_view = group.rings.size();
                groups.push_back(std::move(group));
            }
            ground.draw(groups, false, /*everything=*/true);
            const auto whole = ground.picture();
            ground.draw(groups);
            const auto left = ground.picture();
            size_t other = 0;
            for (size_t i = 0; i < whole.size(); ++i)
                if (left[i] != whole[i] && other++ < 5)
                    UNSCOPED_INFO("at " << i % GroundProbe::SIZE << ", " << i / GroundProbe::SIZE << ": "
                                        << +left[i][0] << ' ' << +left[i][1] << " instead of "
                                        << +whole[i][0] << ' ' << +whole[i][1]);
            CHECK(other == 0);
            CHECK(std::count(whole.begin(), whole.end(), NOTHING) < static_cast<i64>(whole.size()));
        }
}
