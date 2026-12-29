#include "renderer/particle_renderer.hpp"
#include "renderer/draw_counter.hpp"
#include "renderer/pipeline_builder.hpp"
#include "renderer/pipeline_validation.hpp"

#include "renderer/shader_utils.hpp"
#include "renderer/texture_cache.hpp"

#include <algorithm>
#include <cstring>
#include <functional>
#include <spdlog/spdlog.h>

namespace osc::renderer {

void ParticleRenderer::init(VkDevice device, VmaAllocator allocator,
                            VkRenderPass render_pass,
                            VkDescriptorSetLayout texture_ds_layout,
                            VkDescriptorSetLayout scene_ubo_ds_layout,
                            VkSampler /*sampler*/) {
    device_ = device;

    instances_.init(allocator, "Particles", sizeof(ParticleInstance), 16384);
    trail_vertices_.init(allocator, "Trails", sizeof(TrailVertex), 32768);

    // Two textures, the picture and the ramp of its life, and the scene at set 2.
    VkDescriptorSetLayout set_layouts[3] = {
        texture_ds_layout, texture_ds_layout, scene_ubo_ds_layout};
    VkPipelineLayoutCreateInfo layout_ci{};
    layout_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layout_ci.setLayoutCount = 3;
    layout_ci.pSetLayouts = set_layouts;
    checked_pipeline_layout(device, &layout_ci, nullptr, &layout_);

    // The same for trails: RepeatTexture and RampTexture.
    VkDescriptorSetLayout trail_set_layouts[3] = {
        texture_ds_layout, texture_ds_layout, scene_ubo_ds_layout};
    layout_ci.setLayoutCount = 3;
    layout_ci.pSetLayouts = trail_set_layouts;
    checked_pipeline_layout(device, &layout_ci, nullptr, &trail_layout_);

    VkShaderModule vert_mod = compile_glsl(device, shaders::particle_vert,
                                           "particle_vert", true);
    VkShaderModule frag_mod = compile_glsl(device, shaders::particle_frag,
                                           "particle_frag", false);
    VkShaderModule trail_vert_mod =
        compile_glsl(device, shaders::particle_trail_vert,
                     "particle_trail_vert", true);
    VkShaderModule trail_frag_mod =
        compile_glsl(device, shaders::particle_trail_frag,
                     "particle_trail_frag", false);
    if (!vert_mod || !frag_mod) {
        spdlog::error("ParticleRenderer: shader compilation failed");
        if (vert_mod) vkDestroyShaderModule(device, vert_mod, nullptr);
        if (frag_mod) vkDestroyShaderModule(device, frag_mod, nullptr);
        if (trail_vert_mod) vkDestroyShaderModule(device, trail_vert_mod, nullptr);
        if (trail_frag_mod) vkDestroyShaderModule(device, trail_frag_mod, nullptr);
        return;
    }

    // Nothing for each corner, only for each particle.
    VkVertexInputBindingDescription bind{};
    bind.binding = 0;
    bind.stride = sizeof(ParticleInstance);
    bind.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

    VkVertexInputAttributeDescription attrs[9] = {};
    attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(ParticleInstance, pos_x)};
    attrs[1] = {1, 0, VK_FORMAT_R32_SFLOAT, offsetof(ParticleInstance, size)};
    attrs[2] = {2, 0, VK_FORMAT_R32_SFLOAT, offsetof(ParticleInstance, rotation)};
    attrs[3] = {3, 0, VK_FORMAT_R32_SFLOAT,
                offsetof(ParticleInstance, life_fraction)};
    attrs[4] = {4, 0, VK_FORMAT_R32_SFLOAT,
                offsetof(ParticleInstance, ramp_selection)};
    attrs[5] = {5, 0, VK_FORMAT_R32_SFLOAT, offsetof(ParticleInstance, facing)};
    attrs[6] = {6, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ParticleInstance, uv_x)};
    attrs[7] = {7, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ParticleInstance, uv_w)};
    attrs[8] = {8, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(ParticleInstance, axis_x)};

    for (u32 mode = 0; mode < BLEND_MODES; ++mode) {
        ramp_pipelines_[mode] =
            particle_fx_pipeline(ParticleFx::Ramp, mode)
                .set_shaders(vert_mod, frag_mod)
                .set_vertex_input(&bind, 1, attrs, 9)
                .build_variant(device, render_pass, layout_);
        if (!ramp_pipelines_[mode])
            spdlog::error("ParticleRenderer: TRamp pipeline {} creation failed",
                          mode);
    }
    light_additive_pipeline_ =
        particle_fx_pipeline(ParticleFx::Light, ParticleBlend_Add)
            .set_shaders(vert_mod, frag_mod)
            .set_vertex_input(&bind, 1, attrs, 9)
            .build_variant(device, render_pass, layout_);
    if (!light_additive_pipeline_)
        spdlog::error("ParticleRenderer: TLight pipeline creation failed");

    if (trail_vert_mod && trail_frag_mod && trail_layout_) {
        VkVertexInputBindingDescription trail_bind{};
        trail_bind.binding = 0;
        trail_bind.stride = sizeof(TrailVertex);
        trail_bind.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

        VkVertexInputAttributeDescription trail_attrs[6] = {};
        trail_attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT,
                          offsetof(TrailVertex, pos_x)};
        trail_attrs[1] = {1, 0, VK_FORMAT_R32G32B32_SFLOAT,
                          offsetof(TrailVertex, dir_x)};
        trail_attrs[2] = {2, 0, VK_FORMAT_R32_SFLOAT,
                          offsetof(TrailVertex, age_fraction)};
        trail_attrs[3] = {3, 0, VK_FORMAT_R32_SFLOAT,
                          offsetof(TrailVertex, repeat_v)};
        trail_attrs[4] = {4, 0, VK_FORMAT_R32_SFLOAT,
                          offsetof(TrailVertex, half_width)};
        trail_attrs[5] = {5, 0, VK_FORMAT_R32_SFLOAT,
                          offsetof(TrailVertex, side)};
        for (u32 mode = 0; mode < BLEND_MODES; ++mode) {
            trail_pipelines_[mode] =
                particle_fx_pipeline(ParticleFx::PolyTrail, mode)
                    .set_shaders(trail_vert_mod, trail_frag_mod)
                    .set_vertex_input(&trail_bind, 1, trail_attrs, 6)
                    .set_topology(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP)
                    .build_variant(device, render_pass, trail_layout_);
            if (!trail_pipelines_[mode])
                spdlog::error(
                    "ParticleRenderer: TPolyTrail pipeline {} creation failed",
                    mode);
        }
    } else {
        spdlog::error("ParticleRenderer: trail shader compilation failed");
    }

    vkDestroyShaderModule(device, vert_mod, nullptr);
    vkDestroyShaderModule(device, frag_mod, nullptr);
    if (trail_vert_mod) vkDestroyShaderModule(device, trail_vert_mod, nullptr);
    if (trail_frag_mod) vkDestroyShaderModule(device, trail_frag_mod, nullptr);

    spdlog::debug("ParticleRenderer: initialized");
}

VkPipeline ParticleRenderer::for_mode(const BlendPipelines& pipelines,
                                      u32 mode) {
    // _REFRACT is blended like _ALPHABLEND; its own shader is missing here.
    return pipelines[mode < BLEND_MODES
                         ? mode
                         : static_cast<u32>(ParticleBlend_AlphaBlend)];
}

std::span<ParticleInstance> ParticleRenderer::room(u32 fi, u32 count) {
    if (instances_.reserve(fi, count) < count) return {};
    return {static_cast<ParticleInstance*>(instances_.data(fi)), count};
}

void ParticleRenderer::update(std::span<const ParticleInstance> instances,
                              const ParticleSystem& psys,
                              TextureCache& tex_cache, u32 fi) {
    instance_count_ = instances.data() == instances_.data(fi)
                          ? static_cast<u32>(instances.size())
                          : instances_.write(fi, instances);

    // A draw for each group, with its two textures and the pipeline of its Blendmode. Nothing
    // is drawn until both textures are there, because the white stand-in would show as a bright
    // square. So a short effect may begin a frame late.
    groups_.clear();
    draw_count_ = 0;
    texture_stats_ = {};
    for (const auto& ig : psys.instance_groups()) {
        // Only a device without room for them all leaves some out.
        if (ig.instance_offset >= instance_count_) continue;

        ++texture_stats_.billboard_groups;
        DrawGroup group;
        group.instance_offset = ig.instance_offset;
        group.below_water = ig.below_water;
        group.instance_count =
            std::min(ig.instance_count, instance_count_ - ig.instance_offset);
        // Only TLight disables the depth test, and it is always _ADD.
        group.pipeline = ig.depth_test ? for_mode(ramp_pipelines_, ig.blendmode)
                                       : light_additive_pipeline_;

        const GPUTexture* tex = ig.texture_path.empty()
            ? nullptr : tex_cache.get(ig.texture_path);
        const GPUTexture* ramp = ig.ramp_texture_path.empty()
            ? nullptr : tex_cache.get(ig.ramp_texture_path);
        if (!tex || !ramp) {
            ++texture_stats_.billboard_waiting;
            texture_stats_.billboard_waiting_instances += group.instance_count;
            continue;
        }
        group.texture_ds = tex->descriptor_set;
        group.ramp_texture_ds = ramp->descriptor_set;

        draw_count_ += group.instance_count;
        groups_.push_back(group);
        ++texture_stats_.billboard_ready;
    }

    const auto& trail_vertices = psys.trail_vertices();
    trail_vertex_count_ =
        trail_vertices_.write(fi, std::span<const TrailVertex>(trail_vertices));

    trail_groups_.clear();
    for (const auto& source : psys.trail_groups()) {
        if (source.vertex_offset >= trail_vertex_count_) continue;
        ++texture_stats_.trail_groups;
        TrailDrawGroup group;
        group.vertex_offset = source.vertex_offset;
        group.below_water = source.below_water;
        group.vertex_count = std::min(
            source.vertex_count, trail_vertex_count_ - source.vertex_offset);
        group.pipeline = for_mode(trail_pipelines_, source.blendmode);

        const GPUTexture* repeat = source.repeat_texture_path.empty()
            ? nullptr : tex_cache.get(source.repeat_texture_path);
        const GPUTexture* ramp = source.ramp_texture_path.empty()
            ? nullptr : tex_cache.get(source.ramp_texture_path);
        if (!repeat || !ramp) {
            ++texture_stats_.trail_waiting;
            continue;
        }
        group.repeat_texture_ds = repeat->descriptor_set;
        group.ramp_texture_ds = ramp->descriptor_set;
        draw_count_ += group.vertex_count;
        trail_groups_.push_back(group);
        ++texture_stats_.trail_ready;
    }
}

void ParticleRenderer::render(VkCommandBuffer cmd,
                              VkDescriptorSet scene_ubo_ds, u32 fi,
                              bool below_water) {
    if (instance_count_ > 0 && !groups_.empty()) {
        VkBuffer vbufs[] = {instances_.buffer(fi)};
        VkDeviceSize offsets[] = {0};
        if (scene_ubo_ds) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    layout_, 2, 1, &scene_ubo_ds, 0, nullptr);
        }
        for (const auto& group : groups_) {
            if (!group.pipeline || group.below_water != below_water) continue;
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              group.pipeline);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    layout_, 0, 1, &group.texture_ds,
                                    0, nullptr);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    layout_, 1, 1, &group.ramp_texture_ds,
                                    0, nullptr);
            vkCmdBindVertexBuffers(cmd, 0, 1, vbufs, offsets);
            cmd_draw(cmd, 6, group.instance_count, 0, group.instance_offset);
        }
    }

    if (trail_vertex_count_ > 0 && !trail_groups_.empty()) {
        VkBuffer trail_buffers[] = {trail_vertices_.buffer(fi)};
        VkDeviceSize offsets[] = {0};
        vkCmdBindVertexBuffers(cmd, 0, 1, trail_buffers, offsets);
        if (scene_ubo_ds) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    trail_layout_, 2, 1, &scene_ubo_ds,
                                    0, nullptr);
        }
        for (const auto& group : trail_groups_) {
            if (!group.pipeline || group.below_water != below_water) continue;
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              group.pipeline);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    trail_layout_, 0, 1,
                                    &group.repeat_texture_ds, 0, nullptr);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    trail_layout_, 1, 1,
                                    &group.ramp_texture_ds, 0, nullptr);
            cmd_draw_strip(cmd, group.vertex_count, 1, group.vertex_offset, 0);
        }
    }
}

void ParticleRenderer::destroy(VkDevice device, VmaAllocator /*allocator*/) {
    instances_.destroy();
    trail_vertices_.destroy();

    for (auto& pipelines : {std::ref(ramp_pipelines_), std::ref(trail_pipelines_)})
        for (VkPipeline& pipeline : pipelines.get()) {
            if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
            pipeline = VK_NULL_HANDLE;
        }
    if (light_additive_pipeline_)
        vkDestroyPipeline(device, light_additive_pipeline_, nullptr);
    if (layout_) vkDestroyPipelineLayout(device, layout_, nullptr);
    if (trail_layout_) vkDestroyPipelineLayout(device, trail_layout_, nullptr);
}

} // namespace osc::renderer
