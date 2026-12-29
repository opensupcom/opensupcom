#pragma once

#include "core/types.hpp"

#include <vulkan/vulkan.h>

namespace osc::renderer {

/// Every draw call of ours goes through these. They are Vulkan's own functions until the
/// performance overlay wants the calls counted, so a frame nobody measures pays nothing. The
/// first two draw lists of triangles, the last a strip.
inline PFN_vkCmdDraw cmd_draw = vkCmdDraw;
inline PFN_vkCmdDrawIndexed cmd_draw_indexed = vkCmdDrawIndexed;
inline PFN_vkCmdDraw cmd_draw_strip = vkCmdDraw;

struct DrawCount {
    u32 calls = 0;
    u64 triangles = 0;
};

/// Count from here on, or no more.
void count_draws(bool on);
/// What came since the last call.
DrawCount take_draw_count();

} // namespace osc::renderer
