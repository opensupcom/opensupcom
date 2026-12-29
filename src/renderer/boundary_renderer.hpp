#pragma once

#include <vulkan/vulkan.h>

namespace osc::renderer {

class Camera;

/// The map beyond the ground in play is black (exe 0x007d5d60; vision.fx CastBoundaryCW and
/// CastBoundaryCCW, frame.fx Boundary). Two boxes, the whole map and the part of it that is
/// played on, are counted into the stencil by depth fail, one against the other, and what is
/// seen in the first alone is painted. So the cut follows the ground.
class BoundaryRenderer {
public:
    void init(VkDevice device, VkRenderPass scene_pass, VkDescriptorSetLayout scene_ubo);
    void destroy();

    /// Inside the scene pass. Nothing where all of the map is played on. Finds the stencil at
    /// zero and leaves it there.
    void render(VkCommandBuffer cmd, VkDescriptorSet scene_ubo, const Camera& camera) const;

private:
    VkDevice device_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline add_ = VK_NULL_HANDLE, take_ = VK_NULL_HANDLE, paint_ = VK_NULL_HANDLE;
};

} // namespace osc::renderer
