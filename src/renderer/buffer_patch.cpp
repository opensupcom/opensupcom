#include "renderer/buffer_patch.hpp"

#include <spdlog/spdlog.h>

#include <cstring>

namespace osc::renderer {

void BufferPatch::add(VkBuffer target, VkDeviceSize at, const void* data,
                      VkDeviceSize size) {
    if (!target || !size) return;
    pieces_.push_back({target, {bytes_.size(), at, size}});
    const auto* from = static_cast<const std::byte*>(data);
    bytes_.insert(bytes_.end(), from, from + size);
}

bool BufferPatch::stage(VmaAllocator allocator, Staging& staging) {
    if (staging.size < bytes_.size()) {
        if (staging.buffer.buffer)
            vmaDestroyBuffer(allocator, staging.buffer.buffer,
                             staging.buffer.allocation);
        staging = {};
        VkBufferCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        ci.size = bytes_.size();
        ci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        VmaAllocationCreateInfo alloc{};
        alloc.usage = VMA_MEMORY_USAGE_CPU_ONLY;
        if (vmaCreateBuffer(allocator, &ci, &alloc, &staging.buffer.buffer,
                            &staging.buffer.allocation,
                            nullptr) != VK_SUCCESS) {
            spdlog::error("BufferPatch: staging allocation failed");
            staging = {};
            return false;
        }
        staging.size = ci.size;
    }
    void* mapped = nullptr;
    if (vmaMapMemory(allocator, staging.buffer.allocation, &mapped) !=
        VK_SUCCESS) {
        spdlog::error("BufferPatch: staging map failed");
        return false;
    }
    std::memcpy(mapped, bytes_.data(), bytes_.size());
    vmaUnmapMemory(allocator, staging.buffer.allocation);
    vmaFlushAllocation(allocator, staging.buffer.allocation, 0, bytes_.size());
    return true;
}

bool BufferPatch::record(VkCommandBuffer cmd, VmaAllocator allocator,
                         u32 frame) {
    if (pieces_.empty()) return true;
    if (staging_.size() <= frame) staging_.resize(frame + 1);
    auto& staging = staging_[frame];
    if (!stage(allocator, staging)) {
        bytes_.clear();
        pieces_.clear();
        return false;
    }

    // The previous frame may still be reading these buffers on this queue, and this one reads
    // them next.
    const auto barrier = [&](VkPipelineStageFlags from, VkAccessFlags written,
                             VkPipelineStageFlags to, VkAccessFlags read) {
        VkMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        b.srcAccessMask = written;
        b.dstAccessMask = read;
        vkCmdPipelineBarrier(cmd, from, to, 0, 1, &b, 0, nullptr, 0, nullptr);
    };
    constexpr VkAccessFlags reads = VK_ACCESS_SHADER_READ_BIT;
    constexpr VkPipelineStageFlags readers =
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    barrier(readers, reads,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    std::vector<VkBufferCopy> copies;
    for (size_t i = 0; i < pieces_.size(); ++i) {
        copies.push_back(pieces_[i].copy);
        if (i + 1 < pieces_.size() && pieces_[i + 1].target == pieces_[i].target)
            continue;
        vkCmdCopyBuffer(cmd, staging.buffer.buffer, pieces_[i].target,
                        static_cast<u32>(copies.size()), copies.data());
        copies.clear();
    }
    barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
            readers, reads);
    bytes_.clear();
    pieces_.clear();
    return true;
}

void BufferPatch::destroy(VmaAllocator allocator) {
    for (auto& staging : staging_)
        if (staging.buffer.buffer)
            vmaDestroyBuffer(allocator, staging.buffer.buffer,
                             staging.buffer.allocation);
    staging_.clear();
    bytes_.clear();
    pieces_.clear();
}

} // namespace osc::renderer
