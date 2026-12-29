// A texture made from bytes under a literal key belongs to the scene that supplied the bytes.
// For two maps in one run see tools/check_second_match_capture.py.
#include <catch2/catch_test_macros.hpp>

#include "one_texel.hpp"
#include "particle_stage.hpp"

#include <cmath>
#include <string>
#include <vector>

using namespace osc;
using namespace osc::renderer;
using osc::test::dds;
using osc::test::GpuProbe;
using osc::test::ParticleStage;
using osc::test::Rgba;

namespace {

/// What a one-quad emitter textured with `key` puts on the target.
Rgba show(ParticleStage& stage, const std::string& key) {
    EmitterBlueprintData blueprint;
    blueprint.texture_path = key;
    blueprint.ramp_texture_path = "/ramp.dds";
    ParticleSystem system;
    system.seed_emitter_for_test(&blueprint, 0, 0, 0);
    return stage.over(system, {0, 0, 0, 0});
}

} // namespace

TEST_CASE("a new scene's bytes replace the old ones under one key",
          "[renderer][texture][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    ParticleStage stage(*gpu, 255);
    TextureCache& textures = stage.textures();
    const u8 red[4] = {255, 0, 0, 255}, green[4] = {0, 255, 0, 255};

    // As build_scene does it: blend masks through get_raw, icons as RGBA.
    REQUIRE(textures.get_raw("mask", dds(255, 0, 0), TextureLife::Scene));
    REQUIRE(textures.upload_rgba("atlas", red, 1, 1, VK_NULL_HANDLE,
                                 TextureLife::Scene));
    REQUIRE(textures.upload_rgba("ui", red, 1, 1));
    // A map whose mask does not decode must not blind the next one either.
    CHECK(textures.get_raw("broken", {'x'}, TextureLife::Scene) == nullptr);
    CHECK(show(stage, "mask").r > 0.9f);
    CHECK(show(stage, "atlas").r > 0.9f);

    vkDeviceWaitIdle(gpu->device());
    textures.release_scene_textures();
    REQUIRE(textures.get_raw("mask", dds(0, 255, 0), TextureLife::Scene));
    CHECK(textures.get_raw("broken", dds(0, 255, 0), TextureLife::Scene));
    REQUIRE(textures.upload_rgba("atlas", green, 1, 1, VK_NULL_HANDLE,
                                 TextureLife::Scene));
    REQUIRE(textures.upload_rgba("ui", green, 1, 1));
    for (const char* key : {"mask", "broken", "atlas"}) {
        INFO(key);
        const Rgba seen = show(stage, key);
        CHECK(seen.g > 0.9f);
        CHECK(seen.r < 0.1f);
    }
    // A process-lifetime key still answers with what it was first given.
    CHECK(show(stage, "ui").r > 0.9f);
}

TEST_CASE("resizing a texture keeps the sampler it was made with",
          "[renderer][texture][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    ParticleStage stage(*gpu, 255);
    VkSamplerCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.magFilter = info.minFilter = VK_FILTER_LINEAR;
    VkSampler linear = VK_NULL_HANDLE;
    REQUIRE(vkCreateSampler(gpu->device(), &info, nullptr, &linear) ==
            VK_SUCCESS);
    // The stage's own sampler is a point sampler. The target pixel sits on the
    // border of two texels, where only a filtering sampler reads their mean.
    const u8 grey[4] = {128, 128, 128, 255};
    const u8 pair[8] = {0, 0, 0, 255, 255, 255, 255, 255};
    REQUIRE(stage.textures().upload_rgba("icon", grey, 1, 1, linear));
    REQUIRE(stage.textures().upload_rgba("icon", pair, 2, 1, linear));
    CHECK(std::fabs(show(stage, "icon").r - 0.5f) < 0.05f);
    vkDeviceWaitIdle(gpu->device());
    vkDestroySampler(gpu->device(), linear, nullptr);
}

TEST_CASE("Textures that another program's fault swept away on their way are sent again",
          "[renderer][texture][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    ParticleStage stage(*gpu, 255);
    TextureCache& textures = stage.textures();
    const u8 green[4] = {0, 255, 0, 255};
    // Waited for at once, as the ground's are, and in a frame's own time, as a tree's.
    textures.lose_next_upload();
    REQUIRE(textures.get_raw("ground", dds(0, 255, 0)));
    CHECK(show(stage, "ground").g > 0.9f);

    REQUIRE(textures.upload_rgba("before", green, 1, 1));
    textures.flush_uploads();
    REQUIRE(textures.upload_rgba("tree", green, 1, 1));
    textures.lose_next_upload();
    textures.flush_uploads();
    vkDeviceWaitIdle(gpu->device());
    textures.flush_uploads(); // the next frame
    CHECK(show(stage, "before").g > 0.9f);
    CHECK(show(stage, "tree").g > 0.9f);
}
