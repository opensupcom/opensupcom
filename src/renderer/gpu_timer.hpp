#pragma once

#include "core/types.hpp"

#include <array>
#include <vector>
#include <vulkan/vulkan.h>

namespace osc::renderer {

/// How long the GPU was at each part of a frame, for --profile, and at all of it, for the
/// performance overlay. The profiler gets the times as zones named GPU::..., one or two frames
/// late: they are read when the frame's fence says that it is done. Without either nothing is
/// made or recorded.
class GpuTimer {
public:
    /// First thing in a command buffer whose fence has been waited for.
    void begin(VkPhysicalDevice physical_device, VkDevice device, u32 queue_family,
               VkCommandBuffer cmd, u32 frame);
    /// Outside a render pass: what came since the last call was `name`, a literal.
    void mark(VkCommandBuffer cmd, u32 frame, const char* name);
    /// The same for the last part: what the overlay's time ends with.
    void finish(VkCommandBuffer cmd, u32 frame, const char* name);
    void destroy(VkDevice device);

private:
    static constexpr u32 FRAMES_IN_FLIGHT = 2;
    static constexpr u32 MAX_MARKS = 16;
    struct Frame {
        VkQueryPool pool = VK_NULL_HANDLE;
        std::vector<const char*> names; ///< names[i] is what lies between i and i + 1.
        bool open = false;
    };
    std::array<Frame, FRAMES_IN_FLIGHT> frames_;
    f64 us_per_step_ = 0;
    bool unavailable_ = false;

    void report(VkDevice device, Frame& frame);
};

} // namespace osc::renderer
