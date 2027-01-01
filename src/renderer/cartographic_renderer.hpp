#pragma once

#include "core/types.hpp"
#include "renderer/multisample.hpp"
#include "renderer/vk_types.hpp"

#include <vulkan/vulkan.h>

#include <array>
#include <functional>
#include <vector>

namespace osc::map {
class Terrain;
}

namespace osc::renderer {

class TextureCache;
class VisionRenderer;

/// The world drawn as a map (Moho 0x1039a980): the colours of the heights into a picture of its
/// own, the fog of war over them, and from there to the screen with the contour lines, which
/// are the edges between the steps in its alpha channel (cartographic.fx). The ground is one
/// flat quad, so a view costs the same whatever the size of the map.
class CartographicRenderer {
public:
    static constexpr u32 FRAMES_IN_FLIGHT = 2;
    static constexpr u32 NO_VIEW = ~0u;

    /// `frame_pass` is the one the 3D scene is drawn in, so that the fog of war can be drawn
    /// here with the scene's own pipelines, and has as many `samples` a pixel; `screen_pass` the
    /// one that ends on the screen.
    void init(VkDevice device, VmaAllocator allocator, VkRenderPass frame_pass,
              VkSampleCountFlagBits samples,
              VkRenderPass screen_pass, VkDescriptorSetLayout texture,
              VkDescriptorSetLayout scene_ubo, VkFormat color, VkFormat depth,
              VkSampler sampler);
    void destroy();

    /// Make the map's textures, for as long as its scene.
    void set_map(const map::Terrain& terrain, TextureCache& textures);
    void forget_map() { elevation_ = lookup_ = VK_NULL_HANDLE; }
    bool ready() const { return elevation_ && lookup_ && map_pipeline_; }

    /// Start a frame with no views in it.
    void begin_frame(u32 frame_index);
    /// Add a view that covers `pixels` of the screen, or NO_VIEW. `ubo` is the scene's
    /// constants (`ubo_size` bytes) as its camera sees them, `view_proj` that camera's matrix.
    u32 add_view(const VkRect2D& pixels, const std::array<f32, 16>& view_proj,
                 const void* ubo, size_t ubo_size);
    VkDescriptorSet scene_ubo(u32 view) const;
    /// Where the flat ground of these views lies.
    f32 height() const { return map_[2]; }

    /// Outside a render pass: the picture of every view. `ranges` draws a view's range rings
    /// over the map; `vision` may be null.
    void render_frames(VkCommandBuffer cmd,
                       const std::function<void(u32 view)>& ranges,
                       const VisionRenderer* vision) const;
    /// In the screen's pass: a view's picture, with its contour lines. Leaves viewport and
    /// scissor on the view.
    void draw(VkCommandBuffer cmd, u32 view) const;
    /// A line between two points of a view, in 0..1 from its upper left corner.
    void draw_line(VkCommandBuffer cmd, u32 view, std::array<f32, 2> from,
                   std::array<f32, 2> to, std::array<f32, 4> rgba,
                   f32 width_px) const;

private:
    /// What one view needs to keep. They are reused by position, and grow.
    struct Target {
        AllocatedImage color{}, depth{}; ///< no depth here if a pixel has several samples
        SampledPictures sampled{};
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        VkDescriptorSet picture = VK_NULL_HANDLE;
        u32 width = 0, height = 0;
        AllocatedBuffer ubo[FRAMES_IN_FLIGHT]{};
        void* ubo_mapped[FRAMES_IN_FLIGHT]{};
        VkDescriptorSet ubo_set[FRAMES_IN_FLIGHT]{};
    };
    struct View {
        VkRect2D pixels{};
        std::array<f32, 16> view_proj{};
    };
    static constexpr u32 MAX_VIEWS = 4;

    bool make_target(Target& target, u32 width, u32 height);
    void free_picture(Target& target);

    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = VK_NULL_HANDLE;
    VkRenderPass frame_pass_ = VK_NULL_HANDLE;
    VkSampleCountFlagBits samples_ = VK_SAMPLE_COUNT_1_BIT;
    VkDescriptorSetLayout texture_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout ubo_layout_ = VK_NULL_HANDLE;
    VkFormat color_format_{}, depth_format_{};
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;

    VkPipeline map_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout map_layout_ = VK_NULL_HANDLE;
    VkPipeline edge_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout edge_layout_ = VK_NULL_HANDLE;
    VkPipeline line_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout line_layout_ = VK_NULL_HANDLE;

    VkDescriptorSet elevation_ = VK_NULL_HANDLE, lookup_ = VK_NULL_HANDLE;
    std::array<f32, 3> map_{}; ///< width, depth, height of the quad

    std::vector<Target> targets_;
    std::vector<View> views_;
    u32 frame_ = 0;
};

} // namespace osc::renderer
