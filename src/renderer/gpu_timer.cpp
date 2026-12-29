#include "renderer/gpu_timer.hpp"

#include "core/frame_meter.hpp"
#include "core/profiler.hpp"

#include <spdlog/spdlog.h>

namespace osc::renderer {

void GpuTimer::begin(VkPhysicalDevice physical_device, VkDevice device, u32 queue_family,
                     VkCommandBuffer cmd, u32 frame) {
    Frame& f = frames_[frame];
    f.open = false;
    if ((!Profiler::on() && !FrameMeter::on()) || unavailable_) return;
    if (us_per_step_ == 0) {
        VkPhysicalDeviceProperties device_properties{};
        vkGetPhysicalDeviceProperties(physical_device, &device_properties);
        u32 count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(physical_device, &count, families.data());
        us_per_step_ = device_properties.limits.timestampPeriod / 1000.0;
        if (queue_family >= count || families[queue_family].timestampValidBits == 0 ||
            us_per_step_ <= 0) {
            unavailable_ = true;
            spdlog::info("[profile] this GPU gives no times");
            return;
        }
    }
    if (!f.pool) {
        VkQueryPoolCreateInfo ci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        ci.queryType = VK_QUERY_TYPE_TIMESTAMP;
        ci.queryCount = MAX_MARKS + 1;
        if (vkCreateQueryPool(device, &ci, nullptr, &f.pool) != VK_SUCCESS) {
            f.pool = VK_NULL_HANDLE;
            unavailable_ = true;
            return;
        }
    } else {
        report(device, f);
    }
    f.names.clear();
    vkCmdResetQueryPool(cmd, f.pool, 0, MAX_MARKS + 1);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, f.pool, 0);
    f.open = true;
}

void GpuTimer::mark(VkCommandBuffer cmd, u32 frame, const char* name) {
    if (Profiler::on()) finish(cmd, frame, name);
}

void GpuTimer::finish(VkCommandBuffer cmd, u32 frame, const char* name) {
    Frame& f = frames_[frame];
    if (!f.open || f.names.size() >= MAX_MARKS) return;
    f.names.push_back(name);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, f.pool,
                        static_cast<u32>(f.names.size()));
}

void GpuTimer::report(VkDevice device, Frame& frame) {
    if (frame.names.empty()) return;
    std::array<u64, MAX_MARKS + 1> at{};
    const u32 count = static_cast<u32>(frame.names.size()) + 1;
    if (vkGetQueryPoolResults(device, frame.pool, 0, count, sizeof(at), at.data(),
                              sizeof(u64), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
        return;
    auto& profiler = Profiler::instance();
    for (u32 i = 1; i < count; ++i)
        if (at[i] >= at[i - 1])
            profiler.add_sample(frame.names[i - 1],
                                static_cast<f64>(at[i] - at[i - 1]) * us_per_step_);
    if (at[count - 1] < at[0]) return;
    const f64 all = static_cast<f64>(at[count - 1] - at[0]) * us_per_step_;
    profiler.add_sample("GPU::frame", all);
    if (FrameMeter::on()) FrameMeter::instance().chip(all);
}

void GpuTimer::destroy(VkDevice device) {
    for (Frame& f : frames_) {
        if (f.pool) vkDestroyQueryPool(device, f.pool, nullptr);
        f = {};
    }
}

} // namespace osc::renderer
