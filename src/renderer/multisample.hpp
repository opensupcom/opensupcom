#pragma once

#include "core/types.hpp"
#include "renderer/vk_types.hpp"

#include <vector>

namespace osc::renderer {

/// How many samples a pixel can have in a picture with depth and stencil: 1 and, on Apple's
/// chips, 2 and 4.
std::vector<u32> sample_counts(VkPhysicalDevice device);

/// The largest of them that is no more than what is asked for.
VkSampleCountFlagBits sample_count(VkPhysicalDevice device, u32 asked);

/// What a pass draws into if a pixel has several samples. The pass ends by writing their mean
/// into the picture that is read.
struct SampledPictures {
    AllocatedImage color{}, depth{};

    /// `kept` if a pass leaves its samples for another one to go on with. If not they never leave
    /// the memory of the tiles, on a chip that has one.
    bool make(VkDevice device, VmaAllocator allocator, VkExtent2D size, VkFormat color_format,
              VkFormat depth_format, VkSampleCountFlagBits samples, bool kept);
    void free(VkDevice device, VmaAllocator allocator);
};

} // namespace osc::renderer
