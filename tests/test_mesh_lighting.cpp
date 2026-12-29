// Which way the sun highlight and the environment reflection face, asked of the real mesh
// program on the GPU.
#include <catch2/catch_test_macros.hpp>

#include "mesh_probe.hpp"

#include <cmath>
#include <string_view>

using osc::f32;
using osc::blueprints::MeshMaterial;
using osc::test::GpuProbe;
using osc::test::MeshShot;
using osc::test::Rgba;
using osc::test::mesh_pixel;

namespace {

struct Family {
    MeshMaterial material;
    const char* name;
};

// Every family whose mesh.fx program has a `phongAmount`/`anisoLookup` term.
constexpr Family kHighlight[] = {
    {MeshMaterial::Generic, "Generic"},
    {MeshMaterial::Unit, "Unit"},
    {MeshMaterial::NormalMappedAlpha, "NormalMappedAlpha"},
    {MeshMaterial::UndulatingNormalMappedAlpha, "UndulatingNormalMappedAlpha"},
    {MeshMaterial::Aeon, "Aeon"},
    {MeshMaterial::Insect, "Insect"},
    {MeshMaterial::Seraphim, "Seraphim"},
    {MeshMaterial::NormalMappedGlow, "NormalMappedGlow"},
    {MeshMaterial::BlackenedNormalMappedAlpha, "BlackenedNormalMappedAlpha"},
    {MeshMaterial::CybranBuild, "CybranBuild"},
    {MeshMaterial::UEFBuild, "UEFBuild"},
    {MeshMaterial::PhaseShield, "PhaseShield"},
};

// SeraphimBuildPS has an environment term but no sun term at all.
constexpr Family kEnvironmentOnly[] = {
    {MeshMaterial::SeraphimBuild, "SeraphimBuild"},
};

f32 sum(const Rgba& c) { return c.r + c.g + c.b; }

// What the gloss channel alone adds to the pixel.
f32 highlight(GpuProbe& gpu, MeshShot shot) {
    shot.spec_team.g = 0.0f;
    const f32 without = sum(mesh_pixel(gpu, shot));
    shot.spec_team.g = 1.0f;
    return sum(mesh_pixel(gpu, shot)) - without;
}

// What the reflectivity channel alone adds to the pixel.
Rgba reflection(GpuProbe& gpu, MeshShot shot) {
    shot.spec_team.r = 0.0f;
    const Rgba without = mesh_pixel(gpu, shot);
    shot.spec_team.r = 1.0f;
    const Rgba with = mesh_pixel(gpu, shot);
    return {with.r - without.r, with.g - without.g, with.b - without.b, 0};
}

} // namespace

TEST_CASE("the sun highlight peaks where the sun mirrors into the eye",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());

    // The sun stands on the -x side of an upward-facing surface. A mirror
    // sends it to the same elevation on the +x side; step the eye across the
    // sky, over the same surface, and that is where the highlight must peak.
    constexpr f32 kDegree = 0.017453292f;
    constexpr int kSunElevation = 60;
    constexpr int kEye[] = {30, 60, 90, 120, 150}; // 90 = overhead
    constexpr int kMirror = 60; // measured from +x, like the eye
    for (const auto& family : kHighlight) {
        INFO("material " << family.name);
        MeshShot shot;
        shot.material = family.material;
        shot.to_sun = {-std::cos(kSunElevation * kDegree),
                       std::sin(kSunElevation * kDegree), 0};
        // Insect and CybranBuild read the highlight out of a ramp whose
        // horizontal axis is the same amount: black at 0, white at 1.
        if (family.material == MeshMaterial::Insect ||
            family.material == MeshMaterial::CybranBuild) {
            shot.lookup.clear();
            for (int i = 0; i < 8; ++i) {
                const f32 value = static_cast<f32>(i) / 7.0f;
                shot.lookup.push_back({value, value, value, 1});
            }
        }
        f32 peak = 0;
        int where = 0;
        for (const int elevation : kEye) {
            // A degree off the exact mirror, so no ramp is read at u = 1.0.
            const f32 angle = (static_cast<f32>(elevation) + 1.0f) * kDegree;
            shot.eye = {50.0f * std::cos(angle), 50.0f * std::sin(angle), 0};
            const f32 value = highlight(*gpu, shot);
            if (value > peak) { peak = value; where = elevation; }
        }
        CHECK(peak > 0.05f);
        CHECK(where == kMirror);

        // Sun and eye both straight above: the plainest form of the same rule.
        shot.to_sun = {0, 1, 0};
        shot.eye = {0.5f, 50, 0};
        CHECK(highlight(*gpu, shot) > 0.05f);
    }
}

TEST_CASE("a mesh reflects the environment face a mirror would show",
          "[renderer][shader][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());

    std::vector<Family> families(std::begin(kHighlight), std::end(kHighlight));
    families.insert(families.end(), std::begin(kEnvironmentOnly),
                    std::end(kEnvironmentOnly));
    for (const auto& family : families) {
        INFO("material " << family.name);
        MeshShot shot;
        shot.material = family.material;
        // Red sky, green ground; blue on the -x horizon only.
        shot.environment = {Rgba{0, 0, 0, 0}, Rgba{0, 0, 1, 0},
                            Rgba{1, 0, 0, 0}, Rgba{0, 1, 0, 0},
                            Rgba{0, 0, 0, 0}, Rgba{0, 0, 0, 0}};

        // From above, an upward-facing panel mirrors the sky.
        shot.eye = {0, 50, 0};
        Rgba seen = reflection(*gpu, shot);
        CHECK(seen.r > 0.05f);
        CHECK(std::fabs(seen.g) < 0.001f);
        CHECK(std::fabs(seen.b) < 0.001f);

        // From low on the +x side it mirrors the opposite horizon.
        shot.eye = {50, 5, 0};
        seen = reflection(*gpu, shot);
        CHECK(seen.b > 0.05f);
        CHECK(std::fabs(seen.r) < 0.001f);
        CHECK(std::fabs(seen.g) < 0.001f);
    }
}

TEST_CASE("the mesh program spells each reflection exactly once",
          "[renderer][shader]") {
    // All of them go through the same two functions, or the two cases above would not know
    // about a new one.
    const std::string_view program = osc::renderer::shaders::mesh_frag;
    const auto count = [&](std::string_view needle) {
        size_t found = 0;
        for (size_t at = program.find(needle); at != std::string_view::npos;
             at = program.find(needle, at + 1))
            ++found;
        return found;
    };
    CHECK(count("dot(scene.sun.xyz, f.eye)") == 1);
    CHECK(count("texture(envCube") == 1);
    CHECK(count("reflect(") == 0);
}
