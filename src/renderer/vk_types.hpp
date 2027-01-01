#pragma once

#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>

#include <deque>
#include <functional>

namespace osc::renderer {

struct AllocatedBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
};

struct AllocatedImage {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
};

/// The first dependency of a pass: what was drawn before, in this frame or the one before it, is
/// written, and nobody reads any more what is drawn over now.
inline VkSubpassDependency after_earlier_passes() {
    VkSubpassDependency wait{};
    wait.srcSubpass = VK_SUBPASS_EXTERNAL;
    wait.srcStageMask = wait.dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    wait.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                         VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    wait.dstAccessMask = wait.srcAccessMask | VK_ACCESS_SHADER_READ_BIT |
                         VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                         VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    return wait;
}

/// A buffer on the graphics card with this in it. A null buffer if it did not work.
AllocatedBuffer upload_buffer(VkDevice device, VmaAllocator allocator,
                              VkCommandPool cmd_pool, VkQueue queue,
                              const void* data, VkDeviceSize size,
                              VkBufferUsageFlags usage);

/// What has to be destroyed at the end, the last one first.
class DeletionQueue {
public:
    void push(std::function<void()>&& fn) { deletors_.push_back(std::move(fn)); }

    void flush() {
        for (auto it = deletors_.rbegin(); it != deletors_.rend(); ++it)
            (*it)();
        deletors_.clear();
    }

private:
    std::deque<std::function<void()>> deletors_;
};

} // namespace osc::renderer
