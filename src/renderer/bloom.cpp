#include "renderer/bloom.hpp"

#include "ui/console_var.hpp"

#include <algorithm>

namespace osc::renderer {

BloomSettings bloom_settings(const map::ScmapLighting& lighting) {
    BloomSettings out;
    if (lighting.present) out.glow_copy_add = lighting.bloom;
    out.glow_copy_scale = static_cast<f32>(
        ui::console_var_float("ren_BloomGlowCopyScale", out.glow_copy_scale));
    out.blur_scale = static_cast<f32>(
        ui::console_var_float("ren_BloomBlurKernelScale", out.blur_scale));
    // A player types this one; a typo must not cost a thousand passes.
    out.blur_count = std::clamp(
        static_cast<i32>(ui::console_var_float("ren_BloomBlurCount",
                                               out.blur_count)),
        0, 16);
    return out;
}

} // namespace osc::renderer
