#include "renderer/multisample.hpp"

#include <algorithm>

namespace osc::renderer {

std::vector<u32> sample_counts(VkPhysicalDevice device) {
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(device, &properties);
    const auto& limits = properties.limits;
    const VkSampleCountFlags all = limits.framebufferColorSampleCounts &
                                   limits.framebufferDepthSampleCounts &
                                   limits.framebufferStencilSampleCounts;
    std::vector<u32> counts;
    for (u32 count = 1; count <= 64; count *= 2)
        if (all & count) counts.push_back(count);
    return counts;
}

VkSampleCountFlagBits sample_count(VkPhysicalDevice device, u32 asked) {
    u32 most = 1;
    for (const u32 count : sample_counts(device))
        if (count <= asked) most = std::max(most, count);
    return static_cast<VkSampleCountFlagBits>(most);
}

bool SampledPictures::make(VkDevice device, VmaAllocator allocator, VkExtent2D size,
                           VkFormat color_format, VkFormat depth_format,
                           VkSampleCountFlagBits samples, bool kept) {
    const auto make_one = [&](AllocatedImage& out, VkFormat format, VkImageUsageFlags usage,
                              VkImageAspectFlags aspect) {
        VkImageCreateInfo image{};
        image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        image.imageType = VK_IMAGE_TYPE_2D;
        image.format = format;
        image.extent = {size.width, size.height, 1};
        image.mipLevels = 1;
        image.arrayLayers = 1;
        image.samples = samples;
        image.tiling = VK_IMAGE_TILING_OPTIMAL;
        image.usage = usage;
        if (!kept) image.usage |= VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
        VmaAllocationCreateInfo memory{};
        memory.usage = VMA_MEMORY_USAGE_GPU_ONLY;
        if (!kept) memory.preferredFlags = VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT;
        if (vmaCreateImage(allocator, &image, &memory, &out.image, &out.allocation, nullptr) !=
            VK_SUCCESS)
            return false;
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = out.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format;
        view.subresourceRange = {aspect, 0, 1, 0, 1};
        return vkCreateImageView(device, &view, nullptr, &out.view) == VK_SUCCESS;
    };
    return make_one(color, color_format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT) &&
           make_one(depth, depth_format, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                    VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
}

void SampledPictures::free(VkDevice device, VmaAllocator allocator) {
    for (AllocatedImage* one : {&color, &depth}) {
        if (one->view) vkDestroyImageView(device, one->view, nullptr);
        if (one->image) vmaDestroyImage(allocator, one->image, one->allocation);
        *one = {};
    }
}

} // namespace osc::renderer
