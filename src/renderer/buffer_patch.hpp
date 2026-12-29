#pragma once

#include "core/types.hpp"
#include "renderer/vk_types.hpp"

#include <cstddef>
#include <vector>

namespace osc::renderer {

/// New contents for pieces of storage buffers that the frame before may still be drawing from,
/// copied on the card before the first render pass of this one. Pieces that overlap have to
/// agree.
class BufferPatch {
public:
    void add(VkBuffer target, VkDeviceSize at, const void* data,
             VkDeviceSize size);
    /// Record the copies into a frame whose fence has been waited on, and begin anew. False
    /// when they could not be staged: nothing is copied then.
    bool record(VkCommandBuffer cmd, VmaAllocator allocator, u32 frame);
    void destroy(VmaAllocator allocator);

private:
    struct Piece {
        VkBuffer target;
        VkBufferCopy copy;
    };
    struct Staging {
        AllocatedBuffer buffer{};
        VkDeviceSize size = 0;
    };
    bool stage(VmaAllocator allocator, Staging& staging);
    std::vector<std::byte> bytes_;
    std::vector<Piece> pieces_;
    std::vector<Staging> staging_; ///< one for each frame in flight
};

} // namespace osc::renderer
