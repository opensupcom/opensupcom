#pragma once
#include <vulkan/vulkan.h>
#include <array>

namespace osc::renderer {
// 26 pictures and only three samplers, because a device need not allow more than 16 in a
// shader.
inline std::array<VkDescriptorSetLayoutBinding, 29> terrain_texture_bindings() {
    std::array<VkDescriptorSetLayoutBinding, 29> result{};
    for (uint32_t i = 0; i < result.size(); ++i) {
        result[i].binding = i;
        result[i].descriptorType = i < 26 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                                        : VK_DESCRIPTOR_TYPE_SAMPLER;
        result[i].descriptorCount = 1;
        result[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    return result;
}
inline std::array<VkDescriptorImageInfo, 3> terrain_sampler_infos(
    VkSampler repeat, VkSampler clamp, VkSampler point) {
    return {{{repeat, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED},
             {clamp, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED},
             {point, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED}}};
}
} // namespace osc::renderer
