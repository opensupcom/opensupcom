#pragma once

#include "core/types.hpp"
#include "renderer/growing_buffer.hpp"

#include <vulkan/vulkan.h>

#include <vector>

namespace osc::map { class Terrain; }

namespace osc::renderer {

class Camera;
struct BuildSquare;

struct SquareVertex {
    f32 x, y, z;
    u32 colour; ///< ARGB, as B, G, R, A in memory
};

/// The four sides of a square in lines of `width` ogrids (exe 0x00455480). The corners of a
/// line lie half of that from the square's, inwards and outwards along the diagonals, so a side
/// is thinner than `width`: by the root of two where the square is one. On the ground they lie
/// a tenth of an ogrid over it, or over the water.
void add_square(std::vector<SquareVertex>& out, const BuildSquare& square, f32 width,
                const map::Terrain& terrain);

/// The squares round buildings, over everything in the world: primbatcher.fx
/// TAlphaBlendLinearSampleNoDepth with a white texture.
class SquareRenderer {
public:
    void init(VkDevice device, VmaAllocator allocator, VkRenderPass scene_pass,
              VkDescriptorSetLayout scene_ubo);
    void destroy();

    /// `view_width` in the pixels that `min_pixels` counts: those of the interface, as for the
    /// marks of the orders. `min_pixels` is ui_FootprintMinThickness.
    void update(const std::vector<BuildSquare>& squares, const map::Terrain& terrain,
                const Camera& camera, f32 view_width, f32 min_pixels, u32 frame);
    /// Inside the scene pass.
    void render(VkCommandBuffer cmd, VkDescriptorSet scene_ubo, u32 frame) const;

private:
    VkDevice device_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    GrowingBuffer buffer_;
    std::vector<SquareVertex> vertices_;
    u32 drawn_ = 0;
};

} // namespace osc::renderer
