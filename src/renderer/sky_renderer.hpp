#pragma once

#include "map/sky.hpp"
#include "renderer/sky_dome.hpp"
#include "renderer/vk_types.hpp"

#include <vulkan/vulkan.h>

#include <vector>

namespace osc::renderer {

class TextureCache;

/// The sky behind everything (effects/sky.fx; exe 0x007fdc60): the dome from the colour of the
/// horizon to that of the zenith, the planets on it and their glow, and the clouds. It is the
/// first thing after the clearing and knows no depth, so whatever comes later covers it. The
/// map's fog does not reach it.
class SkyRenderer {
public:
    void init(VkDevice device, VkRenderPass scene_pass, VkDescriptorSetLayout scene_ubo,
              VkDescriptorSetLayout texture);
    void destroy();

    /// `nearest`: for the curve between the two colours, which is a picture without filtering.
    void set_map(const map::Sky& sky, f32 map_width, f32 map_height, VmaAllocator allocator,
                 VkCommandPool commands, VkQueue queue, TextureCache& textures, VkSampler nearest);
    void clear_map(VmaAllocator allocator);

    /// Once a frame, before render(). `on` is ren_SkyDome, the option Render Sky.
    void update(bool on, const Frustum& view, const std::array<f32, 3>& eye);
    /// Inside the scene pass. Nothing if update() has found none of it in the picture.
    void render(VkCommandBuffer cmd, VkDescriptorSet scene_ubo, TextureCache& textures) const;

    const SkyInView& in_view() const { return in_view_; }

private:
    VkDevice device_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline air_ = VK_NULL_HANDLE, planet_ = VK_NULL_HANDLE, planet_glow_ = VK_NULL_HANDLE,
               clouds_ = VK_NULL_HANDLE;

    map::Sky sky_;
    f32 map_width_ = 0, map_height_ = 0;
    std::vector<SkyPoint> dome_;
    AllocatedBuffer dome_buffer_, planet_buffer_;
    VkDescriptorSet curve_ = VK_NULL_HANDLE;
    SkyInView in_view_;
};

} // namespace osc::renderer
