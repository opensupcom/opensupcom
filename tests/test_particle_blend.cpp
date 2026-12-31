// What each authored blend mode does to the scene behind it, through the real ParticleSystem
// and ParticleRenderer on the GPU.
#include <catch2/catch_test_macros.hpp>

#include "particle_stage.hpp"

#include "lua/lua_state.hpp"
#include "renderer/emitter_blueprint.hpp"
#include "renderer/frustum.hpp"
#include "renderer/pipeline_builder.hpp"
#include "ui/console_var.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <vector>

using namespace osc;
using namespace osc::renderer;
using osc::test::GpuProbe;
using osc::test::ParticleStage;
using osc::test::Rgba;

namespace {

enum class Kind { Billboard, Ribbon };

/// A shipped-shape .bp with this mode, one live quad over the target pixel.
Rgba draw(ParticleStage& stage, Kind kind, u32 mode, const Rgba& scene) {
    lua::LuaState lua(lua::StandardLibraries::OsIo);
    EmitterBlueprintCache cache;
    const auto path =
        (std::filesystem::temp_directory_path() / "osc_blend.bp").string();
    FILE* file = std::fopen(path.c_str(), "w");
    REQUIRE(file != nullptr);
    if (kind == Kind::Billboard)
        std::fprintf(file,
                     "EmitterBlueprint { Lifetime = 1, Texture = '/t.dds', "
                     "RampTexture = '/ramp.dds', Blendmode = %u, "
                     "EmitRateCurve = { Keys = { { x=0, y=1 } } }, "
                     "LifetimeCurve = { Keys = { { x=0, y=100 } } }, "
                     "StartSizeCurve = { Keys = { { x=0, y=9 } } }, "
                     "EndSizeCurve = { Keys = { { x=0, y=9 } } } }", mode);
    else
        std::fprintf(file,
                     "TrailEmitterBlueprint { Lifetime = -1, "
                     "RepeatTexture = '/t.dds', RampTexture = '/ramp.dds', "
                     "BlendMode = %u, TrailLength = 100, Size = 9, "
                     "TextureRepeatRate = 1 }", mode);
    std::fclose(file);
    const auto* blueprint = cache.get(path, lua.raw());
    REQUIRE(blueprint != nullptr);
    REQUIRE(blueprint->blendmode == mode);

    ParticleSystem system;
    if (kind == Kind::Billboard) {
        system.seed_emitter_for_test(blueprint, 0, 0, 0);
        // The seam's own probe particle dies at tick 20, ours at tick 100.
        for (int tick = 0; tick < 25; ++tick) system.update(0.1f);
        REQUIRE(system.particle_count() == 1);
    } else {
        system.seed_emitter_for_test(blueprint, -5, 0, 0, 7);
        system.sample_trail_for_test(7, 5, 0, 0, 1.0f);
    }
    return stage.over(system, scene);
}

bool near(f32 a, f32 b) { return std::fabs(a - b) < 0.01f; }

} // namespace

TEST_CASE("each particle blend mode acts as its particle.fx technique",
          "[renderer][particles][blend][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());

    const Rgba scene{0.6f, 0.4f, 0.2f, 0.25f};
    const std::array<f32, 3> s{scene.r, scene.g, scene.b};
    const std::array<f32, 3> c{128 / 255.0f, 64 / 255.0f, 192 / 255.0f};
    for (const int alpha : {0, 102, 255}) {
        // One stage per texel: making one compiles the whole particle family.
        ParticleStage stage(*gpu, static_cast<u8>(alpha));
        for (const Kind kind : {Kind::Billboard, Kind::Ribbon}) {
            const f32 a = static_cast<f32>(alpha) / 255.0f;
            const auto seen = [&](u32 mode) {
                const Rgba out = draw(stage, kind, mode, scene);
                // No TRamp or TPolyTrail technique writes the bloom channel.
                CHECK(near(out.a, scene.a));
                return std::array<f32, 3>{out.r, out.g, out.b};
            };
            const auto blended = seen(0);  // _ALPHABLEND
            const auto darkened = seen(1); // _MODULATEINVERSE
            const auto screened = seen(2); // _MODULATE2XINVERSE
            const auto added = seen(3);    // _ADD
            const auto premultiplied = seen(4); // _PREMODALPHA
            for (int i = 0; i < 3; ++i) {
                INFO((kind == Kind::Billboard ? "TRamp" : "TPolyTrail")
                     << " texel alpha " << alpha << " channel " << i);
                CHECK(near(blended[i], c[i] * a + s[i] * (1 - a)));
                CHECK(near(added[i], std::min(1.0f, c[i] * a + s[i])));
                CHECK(near(premultiplied[i],
                           std::min(1.0f, c[i] + s[i] * (1 - a))));
                // The last two ignore the texel's alpha altogether.
                CHECK(near(darkened[i], s[i] * (1 - c[i])));
                CHECK(near(screened[i], c[i] * (1 - s[i]) + s[i] * (1 - c[i])));
                // Mode 1 is the one that can only take light away.
                CHECK(darkened[i] < s[i]);
            }
        }
    }
}

TEST_CASE("shimmering air shows the scene beside it and no colour of its own",
          "[renderer][particles][blend][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());

    // Behind it stands a column whose texels say in red and green which one they are.
    constexpr u32 ROWS = 4096;
    std::vector<u8> column;
    for (u32 row = 0; row < ROWS; ++row)
        column.insert(column.end(), {static_cast<u8>(row & 255), static_cast<u8>(row >> 8), 0, 255});
    const Rgba scene{0.6f, 0.4f, 0.2f, 0.25f};
    for (const int alpha : {0, 102, 255}) {
        INFO("texel alpha " << alpha);
        ParticleStage stage(*gpu, static_cast<u8>(alpha));
        EmitterBlueprintData blueprint;
        blueprint.texture_path = "/t.dds";
        blueprint.ramp_texture_path = "/ramp.dds";
        blueprint.blendmode = ParticleBlend_Refract;
        REQUIRE(stage.textures().upload_rgba("/behind.dds", column.data(), 1, ROWS));
        stage.textures().flush_uploads();
        ParticleSystem system;
        system.seed_emitter_for_test(&blueprint, 0, 0, 0);

        // Among the other effects it is not drawn, not even as a plain picture.
        const Rgba among_others = stage.over(system, scene);
        CHECK(near(among_others.r, scene.r));
        CHECK(near(among_others.b, scene.b));

        const Rgba out = stage.bent_over(system, scene, "/behind.dds");
        CHECK(near(out.a, scene.a)); // it does not glow
        const f32 a = static_cast<f32>(alpha) / 255.0f;
        CHECK(near(out.b, scene.b * (1 - a))); // the column has no blue, and the texel has much
        if (alpha != 255) continue;
        // The texel's green, 64 of 255, is a quarter of the way from the lowest to the highest,
        // which are half a hundredth of the picture up and down.
        const f32 seen = std::round(out.r * 255) + 256 * std::round(out.g * 255);
        const f32 middle = ROWS * 0.5f;
        CHECK(std::fabs(seen - (middle + ROWS * 0.005f * (2 * 64 / 255.0f - 1))) <= 1.0f);
        CHECK(seen < middle);
    }
}

TEST_CASE("the scene is only copied for shimmering air that is in the picture",
          "[renderer][particles][blend]") {
    // The emitter is in sight. What it throws flies along z, out of the picture.
    const auto always = [](f32 value) { return EmitterCurve{100.0f, {{0.0f, value, 0.0f}}}; };
    EmitterBlueprintData blueprint;
    blueprint.lifetime = blueprint.repeattime = 100.0f;
    blueprint.texture_path = "/t.dds";
    blueprint.ramp_texture_path = "/ramp.dds";
    blueprint.emit_rate = blueprint.velocity = blueprint.start_size = blueprint.end_size = always(1);
    blueprint.lifetime_curve = always(90);
    blueprint.z_direction = always(0.5f);
    // Looks along x and sees what is within one ogrid of it.
    const Frustum frustum(Frustum::PlaneEquations{{{0, 1, 0, 1}, {0, -1, 0, 1}, {0, 0, 1, 1},
                                                   {0, 0, -1, 1}, {1, 0, 0, 0}, {-1, 0, 0, 100}}});
    const auto drawn = [&](u32 mode) {
        blueprint.blendmode = mode;
        ParticleSystem system;
        system.seed_emitter_for_test(&blueprint, 50, 0, 0);
        for (int tick = 0; tick < 40; ++tick) system.update(0.1f);
        const auto instances = system.build_instances(0, 0, 0, &frustum);
        return std::vector<ParticleInstance>(instances.begin(), instances.end());
    };
    const auto plain = drawn(ParticleBlend_AlphaBlend), bending = drawn(ParticleBlend_Refract);
    CHECK_FALSE(bending.empty());
    CHECK(plain.size() > 2 * bending.size());
    for (const auto& particle : bending) CHECK(particle.pos_z < 1 + 2 * particle.size);

    // At Fidelity Normal nothing bends, and the other effects are as they were.
    const auto* fidelity = ui::find_console_var("graphics_Fidelity");
    REQUIRE(fidelity);
    ui::console_var_apply(*fidelity, "1");
    CHECK(drawn(ParticleBlend_Refract).empty());
    CHECK(drawn(ParticleBlend_AlphaBlend).size() == plain.size());
    ui::console_vars_reset();
}

TEST_CASE("the four particle.fx families share one blend table except "
          "for TBeam's _ADD",
          "[renderer][particles][blend]") {
    constexpr VkColorComponentFlags kAlpha = VK_COLOR_COMPONENT_A_BIT;
    for (u32 mode = 0; mode < 5; ++mode) {
        INFO("mode " << mode);
        const auto state = [&](ParticleFx family) {
            return particle_fx_pipeline(family, mode).color_blend_attachment();
        };
        const auto ramp = state(ParticleFx::Ramp);
        for (const auto family :
             {ParticleFx::PolyTrail, ParticleFx::Light, ParticleFx::Beam}) {
            const auto other = state(family);
            const bool beam_add = family == ParticleFx::Beam &&
                                  mode == ParticleBlend_Add;
            CHECK((other.srcColorBlendFactor == ramp.srcColorBlendFactor) !=
                  beam_add);
            CHECK(other.dstColorBlendFactor == ramp.dstColorBlendFactor);
        }
        // Who may write the bloom channel, by family.
        CHECK((ramp.colorWriteMask & kAlpha) == 0);
        CHECK((state(ParticleFx::PolyTrail).colorWriteMask & kAlpha) == 0);
        CHECK((state(ParticleFx::Light).colorWriteMask & kAlpha) != 0);
        CHECK(((state(ParticleFx::Beam).colorWriteMask & kAlpha) == 0) ==
              (mode == ParticleBlend_ModulateInverse ||
               mode == ParticleBlend_Modulate2xInv));
    }
}

TEST_CASE("A battle's last explosion is drawn too",
          "[particles][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    ParticleStage stage(*gpu, 255);
    EmitterBlueprintData blueprint;
    blueprint.texture_path = "/t.dds";
    blueprint.ramp_texture_path = "/ramp.dds";
    // Far beside the target pixel, more of them than one buffer begins with.
    ParticleSystem system;
    for (int i = 0; i < 40000; ++i)
        system.seed_emitter_for_test(&blueprint, 1000, 0, 0);
    CHECK(stage.over(system, {0, 0, 0, 0}).r == 0);
    system.seed_emitter_for_test(&blueprint, 0, 0, 0);
    CHECK(stage.over(system, {0, 0, 0, 0}).r > 0.4f); // the texel's 128
}
