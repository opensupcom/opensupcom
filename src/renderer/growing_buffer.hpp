#pragma once

#include "core/types.hpp"
#include "renderer/vk_types.hpp"

#include <algorithm>
#include <span>

namespace osc::renderer {

/// The instances one renderer draws in a frame: a mapped vertex buffer for each frame in
/// flight, as large as its fullest frame so far. It has no limit of its own. What can stop it
/// is the device refusing a larger buffer; then the frame draws what fits and the log says so
/// once.
class GrowingBuffer {
public:
    static constexpr u32 FRAMES_IN_FLIGHT = 2;

    /// `name` is for the log; `first` is the room to begin with, in elements.
    void init(VmaAllocator allocator, const char* name, u32 element_bytes,
              u32 first);
    void destroy();

    /// Room for `count` elements in frame `fi`, keeping what is there. Returns how many there
    /// is room for: `count`, unless the device refused. Call it only once the fence of `fi` has
    /// been waited on, because growing destroys the buffer that frame drew from.
    u32 reserve(u32 fi, u32 count);

    /// reserve() and fill from the start. Returns how many elements are there.
    template <typename T> u32 write(u32 fi, std::span<const T> elements) {
        return write_bytes(fi, elements.data(),
                           static_cast<u32>(elements.size()), sizeof(T));
    }

    /// How many of the `count` elements from `first` on can be drawn.
    u32 fitting(u32 fi, u32 first, u32 count) const {
        const u32 room = frames_[fi].capacity;
        return first >= room ? 0 : std::min(count, room - first);
    }

    void* data(u32 fi) const { return frames_[fi].mapped; }
    VkBuffer buffer(u32 fi) const { return frames_[fi].buffer.buffer; }

private:
    struct Frame {
        AllocatedBuffer buffer{};
        void* mapped = nullptr;
        u32 capacity = 0;
    };
    bool allocate(u32 capacity, Frame& out) const;
    u32 write_bytes(u32 fi, const void* data, u32 count, size_t element_bytes);

    VmaAllocator allocator_ = VK_NULL_HANDLE;
    const char* name_ = "";
    u32 element_bytes_ = 0;
    bool refused_ = false;
    Frame frames_[FRAMES_IN_FLIGHT];
};

/// For the few renderers whose number of things is fixed: `said` is the caller's own flag, so
/// each limit is in the log once and not once a frame.
void say_limit_once(bool& said, const char* what, u32 limit);

} // namespace osc::renderer
