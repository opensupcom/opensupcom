#pragma once

#include "core/types.hpp"
#include "map/lighting.hpp"

#include <vulkan/vulkan.h>

namespace osc::renderer {

/// Every colour target of a frame, A8R8G8B8 in retail (Moho 0x103bf720). So a value stays
/// between 0 and 1 at every step: effects that add up do not grow without end, and a shader's
/// negative colour is black.
inline constexpr VkFormat kSceneColorFormat = VK_FORMAT_B8G8R8A8_UNORM;

/// The glow of frame.fx, as CBloomRenderer::DoBloom does it (Moho 0x103bfb50):
///   A = CopyGlowingStuff(scene), half the size
///   ren_BloomBlurCount times: B = BlurHorizontal(A), A = BlurVertical(B)
///   frame += A
struct BloomSettings {
    f32 glow_copy_scale = 2.0f; ///< ren_BloomGlowCopyScale
    f32 glow_copy_add = 0.08f;  ///< the map's own Bloom, see below
    f32 blur_scale = 1.5f;      ///< ren_BloomBlurKernelScale
    i32 blur_count = 2;         ///< ren_BloomBlurCount
};

/// The map says how much everything glows (the float after SpecularColor, Moho 0x104635b2). The
/// rest are console variables, read each frame, with the exe's values at first (0x00fb7d2c,
/// 0x00fb7d30, 0x00fb7d40).
BloomSettings bloom_settings(const map::ScmapLighting& lighting);

} // namespace osc::renderer
