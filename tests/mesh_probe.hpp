#pragma once
// One pixel of the real mesh program (mesh_vert + mesh_frag) over a flat,
// upward-facing surface at the world origin. See gpu_probe.hpp.

#include "gpu_probe.hpp"

#include "blueprints/technique_table.hpp"
#include "renderer/shader_utils.hpp"
#include "renderer/unit_renderer.hpp"
#include "sim/scm_parser.hpp"

#include <array>
#include <cstddef>
#include <cstring>

namespace osc::test {

struct MeshShot {
    blueprints::MeshMaterial material = blueprints::MeshMaterial::Generic;
    u32 pass = 0;
    std::array<f32, 3> to_sun{0, 1, 0}; ///< unit, toward the sun
    std::array<f32, 3> eye{0, 10, 0};   ///< world position
    f32 tick = 0;
    Rgba sun_color{0.5f, 0.5f, 0.5f, 0};
    Rgba ambience{0.2f, 0.2f, 0.2f, 0};
    Rgba albedo{0.5f, 0.5f, 0.5f, 1};
    std::vector<Rgba> albedo_row; ///< instead of albedo: a picture that changes along u
    Rgba spec_team{0, 0, 0, 0}; ///< r environment, g gloss, b glow, a team
    std::vector<Rgba> lookup{{0, 0, 0, 1}};
    Rgba secondary{0, 0, 0, 0};
    Rgba normal_map{0.5f, 0.5f, 0.5f, 0.5f}; ///< x in g, y in a; this is flat
    std::array<f32, 3> binormal{0, 0, 1};    ///< the tangent is +x
    /// Drawn for the picture that the water mirrors, cut off below its surface.
    bool for_water = false;
    f32 water_surface = -1000;
    /// Depths the light saw, five by five with the surface in the middle; none is light.
    std::vector<Rgba> shadow_map;
    f32 shadow_depth = 0.5f; ///< of the surface
    f32 shadow_bias = 0;
    bool soft_shadow = true;
    bool hard_shadows = false; ///< for this draw, whatever soft_shadow says
    /// Drawn by the program made for its family alone, not by the general one.
    bool own_program = false;
    std::array<Rgba, 6> environment{}; ///< +X -X +Y -Y +Z -Z
    renderer::MeshInstance instance = [] {
        renderer::MeshInstance value{};
        for (int i = 0; i < 4; ++i) value.model[i * 5] = 1.0f;
        value.r = value.g = value.b = value.a = 1.0f;
        return value;
    }();
    f32 normal_offset = 0; ///< see blueprints::normal_offset
    /// The camera's axes in the world; {} for FAF's exact view direction.
    std::array<std::array<f32, 3>, 3> vanilla_axes{};
    /// The surface is at view depth 1.
    Rgba fog_color{0, 0, 0, 0};
    f32 fog_start = 0, fog_end = 0; ///< no fog when equal
    Rgba destination{0, 0, 0, 0};
};

template <typename T>
std::vector<u8> bytes_of(const T* data, size_t count) {
    std::vector<u8> out(sizeof(T) * count);
    if (!out.empty()) std::memcpy(out.data(), data, out.size());
    return out;
}

inline Rgba mesh_pixel(GpuProbe& gpu, const MeshShot& shot) {
    using Kind = GpuProbe::Resource::Kind;
    using Vertex = sim::SCMMesh::Vertex;
    using renderer::MeshInstance;

    // OSC_SCENE_UBO. World XZ maps straight onto the target, so its one pixel
    // sees the origin.
    std::array<f32, 64> scene{};
    scene[0] = scene[9] = 1.0f;           // x -> clip x, z -> clip y
    scene[14] = 0.5f;                     // constant depth
    scene[15] = 1.0f;
    const auto vec4 = [&](size_t at, f32 x, f32 y, f32 z, f32 w) {
        scene[at] = x; scene[at + 1] = y; scene[at + 2] = z; scene[at + 3] = w;
    };
    vec4(16, shot.eye[0], shot.eye[1], shot.eye[2], shot.tick);
    vec4(20, shot.to_sun[0], shot.to_sun[1], shot.to_sun[2], 1.0f);
    vec4(24, shot.sun_color.r, shot.sun_color.g, shot.sun_color.b, 0);
    vec4(28, shot.ambience.r, shot.ambience.g, shot.ambience.b, 0);
    vec4(36, shot.fog_color.r, shot.fog_color.g, shot.fog_color.b, 0);
    vec4(40, shot.water_surface, -1000.0f, 0, 1.0f); // environment on
    const auto& axes = shot.vanilla_axes;
    const bool vanilla = axes != std::array<std::array<f32, 3>, 3>{};
    vec4(44, axes[0][0], axes[0][1], axes[0][2], shot.for_water ? 1.0f : 0.0f);
    vec4(48, axes[1][0], axes[1][1], axes[1][2], 0);
    vec4(56, axes[2][0], axes[2][1], axes[2][2], vanilla ? 1.0f : 0.0f);
    vec4(60, shot.fog_start, shot.fog_end,
         shot.fog_start != shot.fog_end ? 1.0f : 0.0f, 0);

    // Without a shadow map it is looked up outside its edge, which reads as lit. With one,
    // the steps are a little short of a texel, so that a half one stays in its texel.
    std::array<f32, 20> light{};
    if (shot.shadow_map.empty()) light[12] = light[13] = 5.0f;
    light[14] = shot.shadow_depth;
    light[15] = 1.0f;
    light[16] = 0.19f;
    light[18] = shot.shadow_bias;
    light[19] = shot.soft_shadow ? 1.0f : 0.0f;
    const f32 identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

    std::array<Vertex, 3> triangle{};
    const f32 corner[3][2] = {{-3, -3}, {3, -3}, {0, 5}};
    for (int i = 0; i < 3; ++i) {
        auto& v = triangle[i];
        v.px = corner[i][0];
        v.pz = corner[i][1];
        v.ny = 1.0f;
        v.tx = 1.0f;
        v.bx = shot.binormal[0];
        v.by = shot.binormal[1];
        v.bz = shot.binormal[2];
    }

    GpuProbe::Draw draw;
    draw.vertex_glsl = renderer::shaders::mesh_vert;
    draw.fragment_glsl = renderer::shaders::mesh_frag;
    draw.state.set_depth_test(false, false)
        .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    if (shot.own_program)
        draw.state.set_fragment_constant(static_cast<u32>(shot.material));
    draw.bindings = {
        {0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX},
        {1, sizeof(MeshInstance), VK_VERTEX_INPUT_RATE_INSTANCE}};
    constexpr VkFormat F1 = VK_FORMAT_R32_SFLOAT;
    constexpr VkFormat F2 = VK_FORMAT_R32G32_SFLOAT;
    constexpr VkFormat F3 = VK_FORMAT_R32G32B32_SFLOAT;
    constexpr VkFormat F4 = VK_FORMAT_R32G32B32A32_SFLOAT;
    draw.attributes = {
        {0, 0, F3, offsetof(Vertex, px)},
        {1, 0, F3, offsetof(Vertex, nx)},
        {2, 0, F2, offsetof(Vertex, u)},
        {3, 1, F4, offsetof(MeshInstance, model)},
        {4, 1, F4, offsetof(MeshInstance, model) + 16},
        {5, 1, F4, offsetof(MeshInstance, model) + 32},
        {6, 1, F4, offsetof(MeshInstance, model) + 48},
        {7, 1, F4, offsetof(MeshInstance, r)},
        {8, 0, VK_FORMAT_R8G8B8A8_UINT, offsetof(Vertex, bone_indices)},
        {9, 0, F3, offsetof(Vertex, bx)},
        {10, 0, F3, offsetof(Vertex, tx)},
        {11, 1, F2, offsetof(MeshInstance, ghost)},
        {12, 1, F2, offsetof(MeshInstance, scroll)},
        {13, 1, F1, offsetof(MeshInstance, material_birth)},
        {14, 1, F1, offsetof(MeshInstance, material_parameter)},
        {15, 0, F2, offsetof(Vertex, u2)}};
    draw.vertex_buffers = {bytes_of(triangle.data(), triangle.size()),
                           bytes_of(&shot.instance, 1)};
    draw.vertex_count = 3;

    const auto texture = [](u32 binding, std::vector<Rgba> texels) {
        return GpuProbe::Resource{binding, Kind::Texture, std::move(texels), {}};
    };
    const std::vector<Rgba> none{{0, 0, 0, 0}};
    draw.sets = {
        {texture(0, shot.albedo_row.empty() ? std::vector<Rgba>{shot.albedo}
                                            : shot.albedo_row)},
        {{0, Kind::Storage, {}, bytes_of(identity, 16)}},
        {texture(0, {shot.spec_team})},
        {texture(0, {shot.normal_map})},
        {{0, Kind::Texture, shot.shadow_map.empty() ? none : shot.shadow_map, {},
          shot.shadow_map.empty() ? 1u : 5u}, {1, Kind::Uniform, {}, bytes_of(light.data(), 20)},
         texture(2, none), texture(3, none)},
        {{0, Kind::Cube,
          {shot.environment.begin(), shot.environment.end()}, {}}},
        {{0, Kind::Uniform, {}, bytes_of(scene.data(), scene.size())}},
        {texture(0, shot.lookup), texture(1, {shot.secondary})}};
    const struct {
        u32 bone_base, bones_per_instance, material, pass;
        f32 normal_offset;
        u32 hard_shadows;
    } push{0, 0, static_cast<u32>(shot.material), shot.pass,
           shot.normal_offset, shot.hard_shadows};
    draw.push = bytes_of(&push, 1);
    draw.destination = shot.destination;
    return gpu.pixel(draw);
}

} // namespace osc::test
