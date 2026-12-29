#pragma once

#include "core/types.hpp"

#include <vulkan/vulkan.h>

#include <algorithm>

namespace osc::renderer {

/// How the interface lies in the window: laid out in points, or in pixels, and enlarged by
/// pixel_scale when it is drawn. pixel_scale has no default on purpose: without it nothing is
/// drawn, and that is noticed at once, while a wrong 1.0 would only cut things off on a Retina
/// screen.
struct UIViewport {
    u32 layout_w;      // logical layout width  (points/pixels)
    u32 layout_h;      // logical layout height
    f32 pixel_scale;   // logical -> framebuffer-pixel multiplier
    // The framebuffer pixel it begins at: 0,0 but for the minimap, whose Vulkan viewport begins
    // there too.
    i32 pixel_x = 0;
    i32 pixel_y = 0;

    /// The size of the layout, by which the vertex program divides.
    f32 push_w() const { return static_cast<f32>(layout_w); }
    f32 push_h() const { return static_cast<f32>(layout_h); }

    /// The whole window, in pixels.
    VkRect2D full_scissor() const {
        VkRect2D s{};
        s.offset = {pixel_x, pixel_y};
        s.extent = {static_cast<u32>(layout_w * pixel_scale),
                    static_cast<u32>(layout_h * pixel_scale)};
        // A scissor may not begin outside the window.
        if (pixel_x < 0) {
            s.extent.width -= std::min(s.extent.width, static_cast<u32>(-pixel_x));
            s.offset.x = 0;
        }
        if (pixel_y < 0) {
            s.extent.height -= std::min(s.extent.height, static_cast<u32>(-pixel_y));
            s.offset.y = 0;
        }
        return s;
    }
};

} // namespace osc::renderer
