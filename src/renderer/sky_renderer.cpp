#include "renderer/sky_renderer.hpp"

#include "renderer/draw_counter.hpp"
#include "renderer/pipeline_builder.hpp"
#include "renderer/shader_utils.hpp"
#include "renderer/texture_cache.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace osc::renderer {
namespace {

constexpr const char* CURVE = "/textures/environment/horizonLookup.dds"; // Moho 0x103df1e4
constexpr VkShaderStageFlags BOTH = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr VkColorComponentFlags COLOR =
    VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;

/// The programs in shader_utils.cpp have the same.
struct AirPush {
    f32 horizon[3], begin;
    f32 zenith[3], end;
};
struct CloudPush {
    f32 color[3], strength;
    f32 layers[4][4]; ///< frequency, and the direction as a unit
    f32 speeds[4];
};
constexpr u32 PUSH_SIZE = sizeof(CloudPush);
static_assert(PUSH_SIZE == 96 && sizeof(AirPush) < PUSH_SIZE);

} // namespace

void SkyRenderer::init(VkDevice device, VkRenderPass scene_pass, VkDescriptorSetLayout scene_ubo,
                       VkDescriptorSetLayout texture) {
    device_ = device;
    auto dome = compile_glsl(device, shaders::sky_dome_vert, "sky_dome.vert", true);
    auto air = compile_glsl(device, shaders::sky_air_frag, "sky_air.frag", false);
    auto drift = compile_glsl(device, shaders::sky_cloud_vert, "sky_cloud.vert", true);
    auto cloud = compile_glsl(device, shaders::sky_cloud_frag, "sky_cloud.frag", false);
    auto planet = compile_glsl(device, shaders::sky_planet_vert, "sky_planet.vert", true);
    auto face = compile_glsl(device, shaders::sky_planet_frag, "sky_planet.frag", false);
    auto glow = compile_glsl(device, shaders::sky_planet_glow_frag, "sky_planet_glow.frag", false);

    const VkVertexInputBindingDescription points{0, sizeof(SkyPoint), VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription point{0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0};
    using Planet = map::Sky::Planet;
    const VkVertexInputBindingDescription planets{0, sizeof(Planet), VK_VERTEX_INPUT_RATE_INSTANCE};
    const VkVertexInputAttributeDescription of_planet[] = {
        {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Planet, position)},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Planet, size)},
        {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Planet, part_at)}};

    // The states of sky.fx. The dome shows only its inside; and how much something glows, the
    // alpha, is the planets' alone.
    const auto builder = [&](VkShaderModule vert, VkShaderModule frag, bool on_dome) {
        PipelineBuilder b;
        b.set_shaders(vert, frag)
            .set_depth_test(false, false)
            .set_cull_mode(on_dome ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_color_write_mask(COLOR)
            .set_push_constant(PUSH_SIZE, BOTH)
            .add_descriptor_set_layout(scene_ubo)
            .add_descriptor_set_layout(texture);
        if (on_dome) b.set_vertex_input(&points, 1, &point, 1);
        else b.set_vertex_input(&planets, 1, of_planet, std::size(of_planet));
        return b;
    };
    const auto blended = [](PipelineBuilder b) {
        return b.set_blend_factors(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
    };
    if (dome && air && drift && cloud && planet && face && glow) {
        air_ = builder(dome, air, true).build(device, scene_pass, &layout_);
        if (layout_) {
            clouds_ = blended(builder(drift, cloud, true)).build_variant(device, scene_pass, layout_);
            planet_ = blended(builder(planet, face, false)).build_variant(device, scene_pass, layout_);
            planet_glow_ = builder(planet, glow, false)
                               .set_color_write_mask(VK_COLOR_COMPONENT_A_BIT)
                               .build_variant(device, scene_pass, layout_);
        }
    }
    for (auto module : {dome, air, drift, cloud, planet, face, glow})
        if (module) vkDestroyShaderModule(device, module, nullptr);
    if (!air_ || !clouds_ || !planet_ || !planet_glow_)
        spdlog::error("SkyRenderer: no pipelines; the sky stays black");
}

void SkyRenderer::destroy() {
    if (!device_) return;
    for (auto* p : {&air_, &planet_, &planet_glow_, &clouds_}) {
        if (*p) vkDestroyPipeline(device_, *p, nullptr);
        *p = VK_NULL_HANDLE;
    }
    if (layout_) vkDestroyPipelineLayout(device_, layout_, nullptr);
    layout_ = VK_NULL_HANDLE;
}

void SkyRenderer::set_map(const map::Sky& sky, f32 map_width, f32 map_height, VmaAllocator allocator,
                          VkCommandPool commands, VkQueue queue, TextureCache& textures, VkSampler nearest) {
    clear_map(allocator);
    sky_ = sky;
    map_width_ = map_width;
    map_height_ = map_height;
    dome_ = sky_dome(sky);
    if (dome_.empty()) return;
    dome_buffer_ = upload_buffer(device_, allocator, commands, queue, dome_.data(), dome_.size() * sizeof(SkyPoint),
                                 VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    if (!sky_.planets.empty())
        planet_buffer_ = upload_buffer(device_, allocator, commands, queue, sky_.planets.data(),
                                       sky_.planets.size() * sizeof(map::Sky::Planet),
                                       VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    if (const auto* curve = textures.get_blocking(CURVE))
        curve_ = textures.descriptor_with_sampler(curve, nearest);
    // On their way, for when they are first seen.
    for (const auto* path : {&sky_.planet_picture, &sky_.planet_glow_picture, &sky_.cloud_picture})
        if (!path->empty()) textures.get(*path);
    const auto& h = sky_.horizon;
    const auto& z = sky_.zenith;
    spdlog::info("[Sky] horizon ({:.4f} {:.4f} {:.4f}) at {:.2f}, zenith ({:.4f} {:.4f} {:.4f}) at {:.2f}, planets={} "
                 "clouds={:.2f} '{}'",
                 h[0], h[1], h[2], sky_.base, z[0], z[1], z[2], sky_.base + sky_.height, sky_.planets.size(),
                 sky_.cloud_strength, sky_.cloud_picture);
}

void SkyRenderer::clear_map(VmaAllocator allocator) {
    for (auto* b : {&dome_buffer_, &planet_buffer_}) {
        if (b->buffer) vmaDestroyBuffer(allocator, b->buffer, b->allocation);
        *b = {};
    }
    dome_.clear();
    sky_ = {};
    curve_ = VK_NULL_HANDLE;
    in_view_ = {};
}

void SkyRenderer::update(bool on, const Frustum& view, const std::array<f32, 3>& eye) {
    const SkyInView before = in_view_;
    in_view_ = on && !dome_.empty() ? sky_in_view(sky_, dome_, view, eye, map_width_, map_height_) : SkyInView{};
    if (in_view_.dome != before.dome || in_view_.planets != before.planets)
        spdlog::debug("[Sky] drawn from here on: dome={} planets={}", in_view_.dome, in_view_.planets);
}

void SkyRenderer::render(VkCommandBuffer cmd, VkDescriptorSet scene_ubo, TextureCache& textures) const {
    if ((!in_view_.dome && !in_view_.planets) || !air_ || !clouds_ || !planet_ || !planet_glow_) return;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &scene_ubo, 0, nullptr);
    const auto draw = [&](VkPipeline pipeline, const AllocatedBuffer& from, VkDescriptorSet picture, u32 vertices,
                          u32 instances) {
        const VkDeviceSize start = 0;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 1, 1, &picture, 0, nullptr);
        vkCmdBindVertexBuffers(cmd, 0, 1, &from.buffer, &start);
        cmd_draw(cmd, vertices, instances, 0, 0);
    };
    const u32 dome_points = static_cast<u32>(dome_.size());

    if (in_view_.dome && dome_buffer_.buffer && curve_) {
        AirPush air{{}, sky_.base, {}, sky_.base + sky_.height};
        std::copy(sky_.horizon.begin(), sky_.horizon.end(), air.horizon);
        std::copy(sky_.zenith.begin(), sky_.zenith.end(), air.zenith);
        vkCmdPushConstants(cmd, layout_, BOTH, 0, sizeof(air), &air);
        draw(air_, dome_buffer_, curve_, dome_points, 1);
    }

    if (in_view_.planets && planet_buffer_.buffer) {
        const auto count = static_cast<u32>(sky_.planets.size());
        vkCmdPushConstants(cmd, layout_, BOTH, 0, sizeof(f32), &sky_.planet_glow);
        const auto* face = sky_.planet_picture.empty() ? nullptr : textures.get(sky_.planet_picture);
        const auto* glow = sky_.planet_glow_picture.empty() ? nullptr : textures.get(sky_.planet_glow_picture);
        if (face) draw(planet_, planet_buffer_, textures.clamped_descriptor(*face), 6, count);
        if (glow) draw(planet_glow_, planet_buffer_, textures.clamped_descriptor(*glow), 6, count);
    }

    if (const auto* picture = in_view_.dome && !sky_.cloud_picture.empty() ? textures.get(sky_.cloud_picture) : nullptr;
        picture && dome_buffer_.buffer && sky_.cloud_strength > 0) {
        CloudPush clouds{};
        std::copy(sky_.cloud_color.begin(), sky_.cloud_color.end(), clouds.color);
        clouds.strength = sky_.cloud_strength;
        for (size_t i = 0; i < sky_.clouds.size(); ++i) {
            const auto& layer = sky_.clouds[i];
            const f32 length = std::hypot(layer.direction[0], layer.direction[1]);
            const f32 unit = length > 0 ? 1 / length : 0;
            const f32 of_layer[] = {layer.frequency[0], layer.frequency[1], layer.direction[0] * unit,
                                    layer.direction[1] * unit};
            std::copy(std::begin(of_layer), std::end(of_layer), clouds.layers[i]);
            clouds.speeds[i] = layer.speed;
        }
        vkCmdPushConstants(cmd, layout_, BOTH, 0, sizeof(clouds), &clouds);
        draw(clouds_, dome_buffer_, picture->descriptor_set, dome_points, 1);
    }
}

} // namespace osc::renderer
