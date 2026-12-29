#pragma once

#include "core/types.hpp"
#include "renderer/vk_types.hpp"

#include <vulkan/vulkan.h>

namespace osc::sim { class SimState; }

namespace osc::renderer {

/// The fog as in retail: an upright cylinder for everything that sees is counted into the
/// stencil (vision.fx), and where the count is 0 the picture gets darker by 0.33 (frame.fx,
/// Vision). What is seen is for the simulation to say.
class VisionRenderer {
public:
    static constexpr u32 FRAMES_IN_FLIGHT = 2;
    static constexpr u32 MAX_CIRCLES = 8192;

    void init(VkDevice device, VmaAllocator allocator,
              VkCommandPool command_pool, VkQueue queue,
              VkRenderPass scene_render_pass,
              VkDescriptorSetLayout scene_ubo_layout);
    void update(const sim::SimState& sim, u32 army, u32 frame_index);
    void render(VkCommandBuffer cmd, VkDescriptorSet scene_ubo,
                u32 frame_index) const;
    void destroy(VkDevice device, VmaAllocator allocator);

    u32 circle_count() const { return circle_count_; }
    u32 source_count() const { return source_count_; }
    f32 min_radius() const { return min_radius_; }
    f32 max_radius() const { return max_radius_; }

private:
    struct Instance {
        f32 x;
        f32 z;
        f32 radius;
    };

    AllocatedBuffer vertices_{};
    AllocatedBuffer indices_{};
    AllocatedBuffer instances_[FRAMES_IN_FLIGHT]{};
    void* instance_mapped_[FRAMES_IN_FLIGHT]{};
    u32 index_count_ = 0;
    u32 circle_count_ = 0;
    u32 source_count_ = 0;
    f32 min_radius_ = 0.0f;
    f32 max_radius_ = 0.0f;

    VkPipeline cast_increment_pipeline_ = VK_NULL_HANDLE;
    VkPipeline cast_decrement_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout cast_layout_ = VK_NULL_HANDLE;
    VkPipeline overlay_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout overlay_layout_ = VK_NULL_HANDLE;
};

} // namespace osc::renderer
