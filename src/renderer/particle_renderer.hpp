#pragma once

#include "renderer/growing_buffer.hpp"
#include "renderer/particle_system.hpp"
#include "renderer/vk_types.hpp"
#include "core/types.hpp"

#include <vulkan/vulkan.h>

#include <array>
#include <span>
#include <vector>

namespace osc::renderer {

class TextureCache;
class EmitterBlueprintCache;

/// How many had to wait for their textures in this frame.
struct ParticleTextureStats {
    u32 billboard_groups = 0;
    u32 billboard_ready = 0;
    u32 billboard_waiting = 0;
    u32 billboard_waiting_instances = 0;
    u32 trail_groups = 0;
    u32 trail_ready = 0;
    u32 trail_waiting = 0;
};

/// Draws particles and trails, by their textures and the way they are blended.
/// Those that bend what is behind them (_REFRACT) come apart from the others: they need a copy
/// of the scene, so the renderer asks bends() first and calls render_bends() when it has one.
class ParticleRenderer {
public:
    void init(VkDevice device, VmaAllocator allocator,
              VkRenderPass render_pass,
              VkDescriptorSetLayout texture_ds_layout,
              VkDescriptorSetLayout scene_ubo_ds_layout,
              VkSampler sampler);

    /// The buffer of frame `fi`, for build_instances() to fill; empty when the device has no
    /// room for `count`. The fence of `fi` has been waited on.
    std::span<ParticleInstance> room(u32 fi, u32 count);

    void update(std::span<const ParticleInstance> instances,
                const ParticleSystem& psys,
                TextureCache& tex_cache, u32 fi);

    /// Binds its own pipelines. Called twice a frame, as retail's RenderEffects(bool): before
    /// the water surface for what lies under it, after it for the rest.
    void render(VkCommandBuffer cmd, VkDescriptorSet scene_ubo_ds, u32 fi,
                bool below_water = false);

    /// Is there one that bends the scene?
    bool bends() const { return !bend_groups_.empty(); }
    u32 bending() const; ///< how many
    /// `scene_behind` is a texture as large as the picture, with all that is drawn so far.
    void render_bends(VkCommandBuffer cmd, VkDescriptorSet scene_ubo_ds,
                      VkDescriptorSet scene_behind, u32 fi);

    void destroy(VkDevice device, VmaAllocator allocator);

    u32 draw_count() const { return draw_count_; }
    const ParticleTextureStats& texture_stats() const { return texture_stats_; }

private:
    struct DrawGroup {
        VkDescriptorSet texture_ds = VK_NULL_HANDLE;
        VkDescriptorSet ramp_texture_ds = VK_NULL_HANDLE;
        u32 instance_offset = 0;
        u32 instance_count = 0;
        VkPipeline pipeline = VK_NULL_HANDLE;
        bool below_water = false;
    };

    struct TrailDrawGroup {
        VkDescriptorSet repeat_texture_ds = VK_NULL_HANDLE;
        VkDescriptorSet ramp_texture_ds = VK_NULL_HANDLE;
        u32 vertex_offset = 0;
        u32 vertex_count = 0;
        VkPipeline pipeline = VK_NULL_HANDLE;
        bool below_water = false;
    };

    // One pipeline per ParticleBlendMode that has a blend state of its own.
    static constexpr u32 BLEND_MODES = ParticleBlend_PremodAlpha + 1;
    using BlendPipelines = std::array<VkPipeline, BLEND_MODES>;
    static VkPipeline for_mode(const BlendPipelines& pipelines, u32 mode);
    void draw(VkCommandBuffer cmd, VkPipelineLayout layout, const DrawGroup& group, u32 fi);

    BlendPipelines ramp_pipelines_{};
    VkPipeline light_additive_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline bend_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout bend_layout_ = VK_NULL_HANDLE;
    BlendPipelines trail_pipelines_{};
    VkPipelineLayout trail_layout_ = VK_NULL_HANDLE;

    GrowingBuffer instances_;
    GrowingBuffer trail_vertices_;

    std::vector<DrawGroup> groups_;
    std::vector<DrawGroup> bend_groups_;
    std::vector<TrailDrawGroup> trail_groups_;
    u32 draw_count_ = 0;
    u32 instance_count_ = 0;
    u32 trail_vertex_count_ = 0;
    ParticleTextureStats texture_stats_{};

    VkDevice device_ = VK_NULL_HANDLE;
};

} // namespace osc::renderer
