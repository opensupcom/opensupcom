#include "renderer/growing_buffer.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cassert>
#include <cstring>
#include <limits>

namespace osc::renderer {

void GrowingBuffer::init(VmaAllocator allocator, const char* name,
                         u32 element_bytes, u32 first) {
    allocator_ = allocator;
    name_ = name;
    element_bytes_ = element_bytes;
    for (u32 fi = 0; fi < FRAMES_IN_FLIGHT; ++fi) reserve(fi, first);
}

bool GrowingBuffer::allocate(u32 capacity, Frame& out) const {
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = VkDeviceSize{capacity} * element_bytes_;
    info.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;

    VmaAllocationCreateInfo allocation{};
    allocation.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
    allocation.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
    allocation.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

    VmaAllocationInfo result{};
    if (vmaCreateBuffer(allocator_, &info, &allocation, &out.buffer.buffer,
                        &out.buffer.allocation, &result) != VK_SUCCESS) {
        out = {};
        return false;
    }
    out.mapped = result.pMappedData;
    out.capacity = capacity;
    return true;
}

u32 GrowingBuffer::reserve(u32 fi, u32 count) {
    Frame& frame = frames_[fi];
    if (count <= frame.capacity) return count;
    if (!allocator_) return 0; // no device: there is nothing to draw with

    constexpr u32 most = std::numeric_limits<u32>::max();
    const u32 doubled =
        frame.capacity > most / 2 ? most : frame.capacity * 2;
    Frame larger;
    if (!allocate(std::max(count, doubled), larger) &&
        !allocate(count, larger)) {
        if (!refused_) {
            refused_ = true;
            spdlog::error("{}: the device has no room for {} elements of {} "
                          "bytes; what does not fit in {} is not drawn",
                          name_, count, element_bytes_, frame.capacity);
        }
        return frame.capacity;
    }
    if (frame.buffer.buffer) {
        std::memcpy(larger.mapped, frame.mapped,
                    size_t{frame.capacity} * element_bytes_);
        vmaDestroyBuffer(allocator_, frame.buffer.buffer,
                         frame.buffer.allocation);
        spdlog::debug("{}: {} elements a frame", name_, larger.capacity);
    }
    frame = larger;
    return count;
}

u32 GrowingBuffer::write_bytes(u32 fi, const void* data, u32 count,
                               size_t element_bytes) {
    assert(!allocator_ || element_bytes == element_bytes_);
    const u32 room = reserve(fi, count);
    if (room) std::memcpy(frames_[fi].mapped, data, room * element_bytes);
    return room;
}

void GrowingBuffer::destroy() {
    for (Frame& frame : frames_) {
        if (frame.buffer.buffer)
            vmaDestroyBuffer(allocator_, frame.buffer.buffer,
                             frame.buffer.allocation);
        frame = {};
    }
    allocator_ = VK_NULL_HANDLE;
}

void say_limit_once(bool& said, const char* what, u32 limit) {
    if (said) return;
    said = true;
    spdlog::warn("{}: more than {} in a frame; the rest is not drawn", what,
                 limit);
}

} // namespace osc::renderer
