// What a tree or a rock looks like while it is being reclaimed. Entity state goes through the
// renderer's own instance setup and the real mesh and shadow programs.
#include <catch2/catch_test_macros.hpp>

#include "mesh_probe.hpp"

#include <cmath>
#include <optional>
#include <string>

using namespace osc;
using blueprints::MeshMaterial;
using osc::test::GpuProbe;
using osc::test::MeshShot;
using osc::test::Rgba;

namespace {

struct Prop {
    const char* technique; ///< ShaderName in the prop's blueprint
    f32 alpha_ref;         ///< AlphaRef of that technique, AlphaFunc = Greater
};
constexpr Prop kProps[] = {
    {"VertexNormal", 0x23 / 255.0f},                // rocks
    {"NormalMappedAlpha", 0x80 / 255.0f},           // felled trees, bushes
    {"UndulatingNormalMappedAlpha", 0x80 / 255.0f}, // standing trees
};

renderer::GPUMesh mesh_of(const char* technique) {
    INFO(technique);
    const auto* record = blueprints::find_technique(technique);
    REQUIRE(record != nullptr);
    renderer::GPUMesh mesh;
    mesh.material = record->material;
    mesh.parameter = record->parameter;
    mesh.shadow_alpha_clip = record->shadow_alpha_clip();
    return mesh;
}

/// Alpha of the drawn pixel; nullopt when the program discarded it.
std::optional<f32> opacity(GpuProbe& gpu, const renderer::GPUMesh& mesh,
                           f32 fraction, f32 texel_alpha) {
    MeshShot shot;
    shot.material = mesh.material;
    shot.albedo.a = texel_alpha;
    shot.destination = {-1, -1, -1, -1};
    renderer::set_instance_state(shot.instance, mesh, fraction, 1.0f);
    const Rgba seen = mesh_pixel(gpu, shot);
    if (seen.a < 0) return std::nullopt;
    return seen.a;
}

/// Whether the shadow program marks the texel as an occluder.
bool casts(GpuProbe& gpu, const renderer::GPUMesh& mesh, f32 fraction,
           f32 texel_alpha) {
    using Kind = GpuProbe::Resource::Kind;
    using Vertex = sim::SCMMesh::Vertex;
    using renderer::MeshInstance;
    std::array<Vertex, 3> triangle{};
    const f32 corner[3][2] = {{-3, -3}, {3, -3}, {0, 5}};
    for (int i = 0; i < 3; ++i) {
        triangle[i].px = corner[i][0];
        triangle[i].pz = corner[i][1];
    }
    MeshInstance instance = MeshShot{}.instance;
    renderer::set_instance_state(instance, mesh, fraction, 1.0f);
    struct Push {
        f32 light_view_proj[16];
        u32 bone_base, bones_per_instance, family;
        f32 time;
        u32 depth_clip;
    } push{};
    push.light_view_proj[0] = push.light_view_proj[9] = 1.0f;
    push.light_view_proj[14] = 0.5f;
    push.light_view_proj[15] = 1.0f;
    push.family = static_cast<u32>(mesh.material);
    push.depth_clip = mesh.shadow_alpha_clip ? 1 : 0;
    const f32 identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

    constexpr VkFormat F3 = VK_FORMAT_R32G32B32_SFLOAT;
    constexpr VkFormat F4 = VK_FORMAT_R32G32B32A32_SFLOAT;
    GpuProbe::Draw draw;
    draw.vertex_glsl = renderer::shaders::shadow_mesh_vert;
    draw.fragment_glsl = renderer::shaders::shadow_mesh_frag;
    draw.state.set_depth_test(false, false)
        .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    draw.bindings = {{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX},
                     {1, sizeof(MeshInstance), VK_VERTEX_INPUT_RATE_INSTANCE}};
    draw.attributes = {
        {0, 0, F3, offsetof(Vertex, px)},
        {1, 0, F3, offsetof(Vertex, nx)},
        {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, u)},
        {3, 1, F4, offsetof(MeshInstance, model)},
        {4, 1, F4, offsetof(MeshInstance, model) + 16},
        {5, 1, F4, offsetof(MeshInstance, model) + 32},
        {6, 1, F4, offsetof(MeshInstance, model) + 48},
        {7, 1, F4, offsetof(MeshInstance, r)},
        {8, 0, VK_FORMAT_R8G8B8A8_UINT, offsetof(Vertex, bone_indices)},
        {9, 0, F3, offsetof(Vertex, bx)},
        {10, 0, F3, offsetof(Vertex, tx)},
        {14, 1, VK_FORMAT_R32_SFLOAT,
         offsetof(MeshInstance, material_parameter)}};
    draw.vertex_buffers = {osc::test::bytes_of(triangle.data(), 3),
                           osc::test::bytes_of(&instance, 1)};
    draw.vertex_count = 3;
    draw.sets = {
        {{0, Kind::Storage, {}, osc::test::bytes_of(identity, 16)}},
        {{0, Kind::Texture, {{0.5f, 0.5f, 0.5f, texel_alpha}}, {}}}};
    draw.push = osc::test::bytes_of(&push, 1);
    draw.destination = {1, 1, 1, 1}; // the mask's "lit"
    return gpu.pixel(draw).r < 0.5f;
}

} // namespace

TEST_CASE("a prop's opacity follows its FractionComplete, not a flag",
          "[renderer][shader][reclaim][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    for (const auto& prop : kProps) {
        const auto mesh = mesh_of(prop.technique);
        for (const f32 texel : {1.0f, 0.75f}) {
            // The first tick of a reclaim must not be visible as a jump.
            REQUIRE(opacity(*gpu, mesh, 1.0f, texel).has_value());
            f32 previous = 2.0f;
            for (int percent = 100; percent >= 0; percent -= 7) {
                const f32 fraction = static_cast<f32>(percent) / 100.0f;
                INFO(prop.technique << " texel alpha " << texel
                                    << " complete " << fraction);
                const auto seen = opacity(*gpu, mesh, fraction, texel);
                CHECK(seen.has_value() == (fraction * texel > prop.alpha_ref));
                if (!seen) continue;
                CHECK(std::fabs(*seen - fraction * texel) < 0.002f);
                CHECK(*seen < previous);
                previous = *seen;
            }
        }
    }
}

TEST_CASE("a prop's shadow is cut out by its texture alone",
          "[renderer][shader][reclaim][shadow][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    for (const auto& prop : kProps) {
        const auto mesh = mesh_of(prop.technique);
        for (const f32 fraction : {1.0f, 0.9f, 0.3f}) {
            INFO(prop.technique << " complete " << fraction);
            CHECK(casts(*gpu, mesh, fraction, 1.0f));
            CHECK(casts(*gpu, mesh, fraction, 0.55f));
            CHECK_FALSE(casts(*gpu, mesh, fraction, 0.45f));
            CHECK_FALSE(casts(*gpu, mesh, fraction, 0.0f));
        }
    }
}

TEST_CASE("only the generic fallback still marks construction with a "
          "fixed opacity",
          "[renderer][reclaim]") {
    renderer::MeshInstance instance{};
    for (const char* technique :
         {"Unit", "Aeon", "VertexNormal", "UEFBuild", "AeonBuild"}) {
        INFO(technique);
        renderer::set_instance_state(instance, mesh_of(technique), 0.5f, 1.0f);
        CHECK(instance.a == 1.0f);
        CHECK(instance.material_parameter == 0.5f);
    }
    // A mesh whose ShaderName we cannot draw keeps the old mark.
    renderer::GPUMesh pending;
    REQUIRE(pending.material == MeshMaterial::Generic);
    renderer::set_instance_state(instance, pending, 0.5f, 1.0f);
    CHECK(instance.a < 1.0f);
    renderer::set_instance_state(instance, pending, 1.0f, 1.0f);
    CHECK(instance.a == 1.0f);
}

TEST_CASE("A shadow is cut out only where the depth technique clips",
          "[renderer][shader][shadow][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    int clipped = 0, solid = 0;
    for (const auto* row : blueprints::technique_rows(true)) {
        if (!row->casts_shadow()) continue;
        INFO(row->name << " " << row->depth_technique);
        const bool clips = std::string(row->depth_technique).ends_with("DepthClip");
        (clips ? clipped : solid)++;
        const auto mesh = mesh_of(row->name);
        CHECK(casts(*gpu, mesh, 1.0f, 1.0f));
        CHECK(casts(*gpu, mesh, 1.0f, 0.4f) == !clips);
    }
    CHECK(clipped > 3);
    CHECK(solid > 3);
}
