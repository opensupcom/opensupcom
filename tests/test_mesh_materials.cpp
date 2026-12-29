// What some programs of mesh.fx draw, asked of the real mesh program on the GPU.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "mesh_probe.hpp"
#include "renderer/renderer.hpp"

#include <cmath>
#include <string>
#include <string_view>

using Catch::Approx;
using osc::f32;
using osc::blueprints::MeshMaterial;
using osc::test::GpuProbe;
using osc::test::MeshShot;
using osc::test::Rgba;
using osc::test::mesh_pixel;

namespace {

f32 sum(const Rgba& c) { return c.r + c.g + c.b; }

MeshShot shot_of(MeshMaterial material, osc::u32 pass = 0) {
    MeshShot shot;
    shot.material = material;
    shot.pass = pass;
    return shot;
}

} // namespace

TEST_CASE("a personal Aeon shield reddens as it is hurt",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    MeshShot shot = shot_of(MeshMaterial::ShieldAeon);
    shot.albedo = {0, 0.1f, 0, 1};
    shot.spec_team = {0.6f, 0, 0, 0};
    shot.environment.fill({0.4f, 0.5f, 0.6f, 1});
    shot.instance.material_parameter = 1.0f;
    const Rgba whole = mesh_pixel(*gpu, shot);
    shot.instance.material_parameter = 0.0f;
    const Rgba hurt = mesh_pixel(*gpu, shot);
    CHECK(hurt.r - whole.r > hurt.g - whole.g);
    CHECK(hurt.r - whole.r > hurt.b - whole.b);
    // It is made of its reflection: no sky, no opacity.
    shot.environment.fill({0, 0, 0, 1});
    CHECK(mesh_pixel(*gpu, shot).a < whole.a);
}

TEST_CASE("the Seraphim shield is drawn from SpecularName alone",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    MeshShot shot = shot_of(MeshMaterial::ShieldSeraphim);
    shot.spec_team = {0.4f, 0.4f, 0.4f, 0};
    const Rgba dome = mesh_pixel(*gpu, shot);
    CHECK(dome.b > dome.g);
    CHECK(dome.g > dome.r);
    shot.albedo = {1, 0, 0, 1};
    shot.instance.material_parameter = 0.1f;
    CHECK(mesh_pixel(*gpu, shot).r == dome.r); // neither albedo nor health
    shot.spec_team = {0.8f, 0.8f, 0.8f, 0};
    CHECK(mesh_pixel(*gpu, shot).b == Approx(2 * dome.b).margin(0.02));
}

TEST_CASE("an Aeon site is solid at once and loses its overlay when done",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    // Pass 0: opaque body, alpha is only the glow. The team colour waits for
    // the last tenth.
    MeshShot body = shot_of(MeshMaterial::AeonBuild);
    body.albedo = {0, 0, 0, 1};
    body.spec_team = {0, 0, 0.25f, 1};
    body.instance.r = 1.0f;
    body.instance.g = body.instance.b = 0.0f;
    const auto at = [&](MeshShot shot, f32 fraction) {
        shot.instance.material_parameter = fraction;
        return mesh_pixel(*gpu, shot);
    };
    CHECK(at(body, 0.1f).a == Approx(0.26f).margin(0.01));
    CHECK(at(body, 0.5f).r == Approx(0.0f).margin(0.01));
    CHECK(at(body, 0.89f).r == Approx(0.0f).margin(0.01));
    CHECK(at(body, 1.0f).r > at(body, 0.95f).r);
    CHECK(at(body, 0.95f).r > 0.05f);

    // Pass 1: the overlay, from SecondaryName, gone at the end.
    MeshShot overlay = shot_of(MeshMaterial::AeonBuild, 1);
    overlay.secondary = {0.9f, 0.1f, 0.5f, 0.5f};
    CHECK(at(overlay, 0.5f).a > 0.2f);
    CHECK(at(overlay, 0.975f).a < at(overlay, 0.5f).a);
    CHECK(at(overlay, 1.0f).a == Approx(0.0f).margin(0.01));
}

TEST_CASE("a Seraphim personal shield is a solid unit under a shell",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    MeshShot body = shot_of(MeshMaterial::SeraphimPersonalShield);
    body.spec_team = {0, 0, 0.25f, 0};
    CHECK(mesh_pixel(*gpu, body).a == Approx(0.26f).margin(0.01));
    CHECK(mesh_pixel(*gpu, body).r > 0.05f); // its own albedo, lit

    MeshShot shell = shot_of(MeshMaterial::SeraphimPersonalShield, 1);
    shell.lookup = {{1, 1, 1, 1}};
    CHECK(sum(mesh_pixel(*gpu, shell)) == Approx(0.0f).margin(0.01));
    shell.secondary = {0.2f, 0.5f, 0.2f, 1};
    const Rgba lit = mesh_pixel(*gpu, shell);
    CHECK(sum(lit) > 0.5f);
    CHECK(lit.a > 0.2f);
}

TEST_CASE("the CZAR's inside glows through the holes in its hull",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    MeshShot shot = shot_of(MeshMaterial::AeonCZAR);
    shot.secondary = {0, 0.4f, 0.3f, 1};
    shot.albedo.a = 1;
    const Rgba hull = mesh_pixel(*gpu, shot);
    shot.albedo.a = 0;
    const Rgba hole = mesh_pixel(*gpu, shot);
    CHECK(hole.b - hull.b > hole.r - hull.r);
    CHECK(hole.b - hull.b > 0.3f);
    CHECK(hole.a - hull.a == Approx(0.7f).margin(0.02)); // 0.4 + 0.3
}

TEST_CASE("the glow map lights a cut-out as it lights a unit",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    // NormalMappedPS: albedo * 2 * specular.b, whatever the technique.
    const auto glow = [&](MeshMaterial material) {
        MeshShot shot = shot_of(material);
        shot.instance.material_parameter = 1.0f;
        shot.albedo = {0.5f, 0.5f, 0.5f, 1};
        const Rgba dark = mesh_pixel(*gpu, shot);
        shot.spec_team.b = 0.25f;
        return mesh_pixel(*gpu, shot).r - dark.r;
    };
    const f32 unit = glow(MeshMaterial::Unit);
    CHECK(unit > 0.2f);
    CHECK(glow(MeshMaterial::NormalMappedAlpha) == Approx(unit).margin(0.01));
    CHECK(glow(MeshMaterial::UndulatingNormalMappedAlpha) ==
          Approx(unit).margin(0.01));
    CHECK(glow(MeshMaterial::BlackenedNormalMappedAlpha) > 0.05f);
}

TEST_CASE("The highlight ramps end at their edge instead of repeating",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    // Sun and eye straight above: the highlight amount is exactly 1, the far
    // edge of the ramp. A repeating sampler reads the black first texel.
    for (const auto material : {MeshMaterial::Insect, MeshMaterial::CybranBuild,
                                MeshMaterial::Metal}) {
        INFO("material " << static_cast<int>(material));
        MeshShot shot = shot_of(material);
        shot.lookup.clear();
        for (int i = 0; i < 8; ++i) {
            const f32 value = static_cast<f32>(i) / 7.0f;
            shot.lookup.push_back({value, value, value, 1});
        }
        shot.to_sun = {0, 1, 0};
        shot.eye = {0, 50, 0};
        const f32 plain = sum(mesh_pixel(*gpu, shot));
        shot.spec_team.g = 0.3f;
        CHECK(sum(mesh_pixel(*gpu, shot)) - plain > 0.6f);
    }
}

TEST_CASE("Vanilla's view direction comes from the projected position",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    // The probe's pixel is in the middle of the screen, where vanilla's
    // direction is along the camera's own axis, wherever the eye is. It is
    // short there: the program interpolates it between the three corners of
    // this very large triangle and never normalizes it.
    const auto highlight = [&](MeshShot shot) {
        const f32 without = sum(mesh_pixel(*gpu, shot));
        shot.spec_team.g = 1.0f;
        return sum(mesh_pixel(*gpu, shot)) - without;
    };
    MeshShot shot = shot_of(MeshMaterial::Unit);
    shot.to_sun = {0, 1, 0};
    shot.eye = {50, 1, 0};
    const f32 exact = highlight(shot); // FAF: from the side, no mirror
    CHECK(exact < 0.005f);
    shot.vanilla_axes = {{{1, 0, 0}, {0, 0, 1}, {0, 1, 0}}};
    const f32 above = highlight(shot); // vanilla: the camera's axis is up
    CHECK(above > 0.02f);
    shot.eye = {0, 50, 0};
    CHECK(highlight(shot) == Approx(above).margin(0.002)); // eye unused
    shot.vanilla_axes = {{{0, 1, 0}, {0, 0, 1}, {1, 0, 0}}};
    CHECK(highlight(shot) < above / 4);
}

TEST_CASE("RND: the map's distance fog covers what a mesh draws, not its glow",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    // Opaque and blended programs alike. The surface is at view depth 1.
    for (const auto material : {MeshMaterial::Unit, MeshMaterial::Aeon,
                                MeshMaterial::ShieldSeraphim}) {
        INFO("material " << static_cast<int>(material));
        MeshShot shot = shot_of(material);
        shot.spec_team = {0.3f, 0.3f, 0.3f, 0};
        shot.fog_color = {0.9f, 0.1f, 0.4f, 0};
        const Rgba clear = mesh_pixel(*gpu, shot);
        const auto fogged = [&](f32 start, f32 end) {
            shot.fog_start = start;
            shot.fog_end = end;
            return mesh_pixel(*gpu, shot);
        };
        CHECK(fogged(1.5f, 9.0f).r == Approx(clear.r).margin(0.01));
        const Rgba half = fogged(0.0f, 2.0f);
        CHECK(half.r == Approx((clear.r + 0.9f) / 2).margin(0.01));
        CHECK(half.g == Approx((clear.g + 0.1f) / 2).margin(0.01));
        const Rgba gone = fogged(0.25f, 0.5f);
        CHECK(gone.r == Approx(0.9f).margin(0.01));
        CHECK(gone.b == Approx(0.4f).margin(0.01));
        CHECK(gone.a == Approx(clear.a).margin(0.01));
    }
}

TEST_CASE("the building in hand is drawn with mesh.fx's UnitPlace",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());

    // What the renderer asks for.
    osc::renderer::UnitRenderer units;
    units.build(gpu->device(), gpu->allocator(), gpu->command_pool(),
                gpu->queue());
    osc::renderer::GPUMesh mesh{};
    mesh.uniform_scale = 1.0f;
    const auto tint = osc::renderer::build_ghost_tint(true);
    REQUIRE(units.inject_ghost(&mesh, 1, 2, 3, tint.r, tint.g, tint.b, tint.a,
                               nullptr));
    REQUIRE(units.mesh_groups().size() == 1);
    const auto& group = units.mesh_groups().front();
    const auto* unit_place = osc::blueprints::find_technique("UnitPlace");
    REQUIRE(unit_place != nullptr);
    CHECK(group.passes.data() == unit_place->passes.data());
    CHECK(group.render_stage == unit_place->render_stage);
    CHECK(osc::blueprints::normal_offset(group.passes[0]) == Approx(0.05f));
    units.destroy(gpu->device(), gpu->allocator());

    // What comes out: the colour in the light, and an alpha of its own. The
    // textures of the building and its health have no part in it.
    MeshShot shot = shot_of(MeshMaterial::Generic);
    shot.instance.ghost = 1.0f;
    const auto draw = [&](bool valid) {
        const auto t = osc::renderer::build_ghost_tint(valid);
        shot.instance.r = t.r;
        shot.instance.g = t.g;
        shot.instance.b = t.b;
        shot.instance.a = 0.9f;
        return mesh_pixel(*gpu, shot);
    };
    const Rgba can = draw(true), cannot = draw(false);
    CHECK(can.a == Approx(0.2f).margin(0.001));
    CHECK(cannot.a == Approx(0.2f).margin(0.001));
    CHECK(can.r == Approx(0.0f).margin(1e-4));
    CHECK(can.b == Approx(0.0f).margin(1e-4));
    CHECK(can.g > 0.1f);
    CHECK(cannot.r == Approx(can.g));
    CHECK(cannot.g == Approx(0.0f).margin(1e-4));

    shot.albedo = {1, 0, 1, 0}; // not even its holes
    shot.spec_team = {1, 1, 1, 1};
    CHECK(draw(true).g == Approx(can.g));
    CHECK(draw(true).a == Approx(0.2f).margin(0.001));
    shot.to_sun = {0, -1, 0};
    CHECK(draw(true).g < can.g);
}

TEST_CASE("The mark of an order is its picture, unlit, and fades", "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    MeshShot shot = shot_of(MeshMaterial::CommandFeedback);
    shot.albedo = {0.6f, 0.3f, 0.1f, 0.8f};
    const Rgba whole = mesh_pixel(*gpu, shot);
    CHECK(whole.r == Approx(0.6).margin(0.01));
    CHECK(whole.g == Approx(0.3).margin(0.01));
    CHECK(whole.a == Approx(0.8).margin(0.01));
    shot.instance.a = 0.5f;
    const Rgba half = mesh_pixel(*gpu, shot);
    CHECK(half.r == Approx(whole.r).margin(0.01));
    CHECK(half.a == Approx(whole.a / 2).margin(0.01));
}

TEST_CASE("A wreck is dark by its noise picture, not without one",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    // WreckagePS on a surface that faces the sun. Its light is the shot's.
    const auto wreck = [&](Rgba albedo, Rgba noise) {
        MeshShot shot = shot_of(MeshMaterial::Wreckage);
        shot.albedo = albedo;
        shot.spec_team = noise;
        return mesh_pixel(*gpu, shot);
    };
    const f32 light = 0.7f; // sun and ambience of a MeshShot
    const Rgba steel{0.4f, 0.3f, 0.2f, 1};
    const Rgba soot{0.3f, 0.1f, 0.2f, 0.25f}, rust{0.3f, 0.5f, 0.3f, 0.25f};
    const Rgba dark = wreck(steel, soot), bare = wreck(steel, rust);
    CHECK(dark.r == Approx(steel.r * light * (steel.r + soot.r + soot.a) * soot.b * 2.5f).margin(0.005));
    CHECK(dark.b == Approx(steel.b * light * (steel.b + soot.r + soot.a) * soot.b * 2.5f).margin(0.005));
    CHECK(bare.r == Approx(steel.r * light * rust.b * 2.0f).margin(0.005));
    CHECK(bare.b == Approx(steel.b * light * rust.b * 2.0f).margin(0.005));
}

TEST_CASE("A wreck is crumpled along all three axes by the x of its place",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    // One edge of the probe's triangle from (ax, z) to (bx, z) on the ground, its third
    // corner so far off that the phase is near 1. Is the origin under it? At this height
    // each end moves along z by 0.15 * sin(phase) times the sign of its x, and what is
    // longer decides where the edge passes the origin.
    const auto covers = [&](f32 ax, f32 bx, f32 z) {
        const std::array<f32, 2> a{ax, z}, b{bx, z}, c{0, -260};
        MeshShot shot = shot_of(MeshMaterial::Wreckage);
        shot.spec_team = {0.5f, 0.5f, 0.5f, 0.5f};
        auto& m = shot.instance.model; // from the corners (-3, -3), (3, -3) and (0, 5)
        for (int axis = 0; axis < 2; ++axis) {
            const size_t row = axis ? 2 : 0;
            m[0 + row] = (b[axis] - a[axis]) / 6;
            m[8 + row] = (c[axis] - (a[axis] + b[axis]) / 2) / 8;
            m[12 + row] = c[axis] - 5 * m[8 + row];
        }
        return sum(mesh_pixel(*gpu, shot)) > 0;
    };
    CHECK(covers(-1, 3, 0.1f));
    CHECK_FALSE(covers(-1, 3, 0.03f));
    CHECK(covers(-3, 1, -0.03f));
    CHECK_FALSE(covers(-3, 1, -0.1f));
}

TEST_CASE("The UEF build cube is as opaque as its picture is where it has its colour",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    // The picture slides by 0.012 along u in a tick, and is read at 0.025 of that.
    // Its edges are red and opaque, its middle green and clear.
    const Rgba edge{1, 0, 0, 0.9f}, middle{0, 1, 0, 0.1f};
    MeshShot shot = shot_of(MeshMaterial::UEFBuildCube);
    shot.albedo_row = {edge, middle, middle, edge};
    shot.instance.material_parameter = 1.0f; // built: the picture alone
    shot.tick = 0.5f / 0.012f; // at its own size this would be the middle
    const Rgba early = mesh_pixel(*gpu, shot);
    CHECK(early.r == Approx(edge.r).margin(0.01));
    CHECK(early.a == Approx(edge.a).margin(0.01));
    shot.tick = 0.5f / 0.012f / 0.025f; // and here it is
    const Rgba late = mesh_pixel(*gpu, shot);
    CHECK(late.g == Approx(middle.g).margin(0.01));
    CHECK(late.a == Approx(middle.a).margin(0.01));
}

TEST_CASE("The mesh programs number their families as the engine does", "[renderer][shader]") {
    const std::string_view fragment = osc::renderer::shaders::mesh_frag;
    for (osc::u32 number = 1; number <= static_cast<osc::u32>(MeshMaterial::CommandFeedback); ++number) {
        const std::string entry =
            std::string(osc::blueprints::material_family_name(static_cast<MeshMaterial>(number))) + " = " +
            std::to_string(number) + "u";
        INFO(entry);
        CHECK(fragment.find(" " + entry) != std::string_view::npos);
    }
}

TEST_CASE("A normal map leans along the authored basis, mirrored where that is",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    MeshShot shot = shot_of(MeshMaterial::Unit);
    const auto light = [&](Rgba texel) {
        shot.normal_map = texel;
        return sum(mesh_pixel(*gpu, shot));
    };
    const Rgba more_g{0.5f, 0.8f, 0.5f, 0.5f}, less_g{0.5f, 0.2f, 0.5f, 0.5f};
    const Rgba more_a{0.5f, 0.5f, 0.5f, 0.8f}, less_a{0.5f, 0.5f, 0.5f, 0.2f};
    shot.to_sun = {0, 0.6f, 0.8f}; // low over the binormal
    CHECK(light(more_g) > light(less_g) + 0.1f);
    CHECK(light(more_a) == Approx(light(less_a)).margin(0.01));
    shot.binormal = {0, 0, -1};
    CHECK(light(more_g) < light(less_g) - 0.1f);
    shot.to_sun = {0.8f, 0.6f, 0}; // and over the tangent
    CHECK(light(more_a) > light(less_a) + 0.1f);
}

TEST_CASE("In the picture for the water a unit is one half opaque, and cut off at the surface",
          "[renderer][shader][gpu][water]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    for (const auto material : {MeshMaterial::Unit, MeshMaterial::Aeon, MeshMaterial::Insect,
                                MeshMaterial::Seraphim}) {
        INFO("material " << static_cast<int>(material));
        MeshShot shot = shot_of(material);
        shot.spec_team.b = 0.25f;
        CHECK(mesh_pixel(*gpu, shot).a == Approx(0.26).margin(0.001));
        shot.for_water = true;
        CHECK(mesh_pixel(*gpu, shot).a == Approx(0.5).margin(0.001));
        shot.water_surface = 1.0f;
        shot.destination = {-1, -1, -1, -1};
        CHECK(mesh_pixel(*gpu, shot).a == -1.0f);
    }
}

TEST_CASE("The UEF shield takes a negative root as Direct3D 9 does",
          "[renderer][shader][gpu][shield]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    // The alpha of its noise is 1, which alone is a whole unit vector. What x adds to it makes
    // the radicand negative, and the root is that of its size: |x| and not zero.
    MeshShot shot = shot_of(MeshMaterial::ShieldUEF);
    shot.albedo = {0.4f, 0.2f, 0, 1};
    shot.instance.material_parameter = 1; // unhurt
    for (const f32 g : {0.1f, 0.5f, 0.75f, 0.9f}) {
        const f32 x = 2 * g - 1;
        shot.secondary = {0, g, 0, 1};
        INFO("x " << x);
        const f32 body = shot.albedo.r * x + shot.albedo.g + shot.albedo.r * std::fabs(x);
        const Rgba seen = mesh_pixel(*gpu, shot);
        CHECK(seen.r == Approx(body).margin(0.002));
        CHECK(seen.b == Approx(body + 0.4f).margin(0.002));
    }
}

TEST_CASE("The program of one family draws what the general one draws", "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    for (osc::u32 number = 1; number <= static_cast<osc::u32>(MeshMaterial::CommandFeedback); ++number) {
        MeshShot shot = shot_of(static_cast<MeshMaterial>(number));
        INFO("material " << number);
        shot.albedo = {0.5f, 0.3f, 0.2f, 0.9f};
        shot.spec_team = {0.3f, 0.4f, 0.1f, 0.2f};
        shot.environment.fill({0.4f, 0.5f, 0.6f, 1});
        shot.instance.g = 0.2f;
        const Rgba general = mesh_pixel(*gpu, shot);
        shot.own_program = true;
        const Rgba own = mesh_pixel(*gpu, shot);
        CHECK(own.r == Approx(general.r).margin(0.001));
        CHECK(own.g == Approx(general.g).margin(0.001));
        CHECK(own.b == Approx(general.b).margin(0.001));
        CHECK(own.a == Approx(general.a).margin(0.001));
    }
}
