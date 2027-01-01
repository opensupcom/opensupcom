#pragma once

#include "core/types.hpp"
#include "renderer/range_outline.hpp"
#include "renderer/range_overlays.hpp"
#include "renderer/range_places.hpp"
#include "renderer/vk_types.hpp"

#include <vulkan/vulkan.h>

#include <array>
#include <functional>
#include <vector>

namespace osc::renderer {

class Camera;

/// Range rings on the ground (exe 0x007f5140; range.fx Cast and frame.fx RangeMask, RangeFill
/// and RangeBurn). A ring is a closed tube through the ground, counted into the stencil by
/// depth fail. First everything the rings of a group enclose is marked, then their lines are
/// counted wherever nothing is marked: what is left is the outline of all of them together.
/// Only what RangeOutline leaves of them is drawn, and only where RangePlaces says that it is.
class RangeRenderer {
public:
    static constexpr u32 FRAMES_IN_FLIGHT = 2;

    void init(VkDevice device, VmaAllocator allocator, VkCommandPool pool,
              VkQueue queue, VkRenderPass scene_pass,
              VkDescriptorSetLayout scene_ubo);
    void destroy();

    /// The rings of this frame, for every view of it.
    void update(const std::vector<RangeRingGroup>& groups, u32 frame_index);

    struct View {
        /// How a view with this camera draws them.
        static View of(const Camera& camera, VkDescriptorSet scene_ubo);
        f32 inner_width(const RangeThickness& line) const {
            return line.at(zoom_share, ground, inner_coeff);
        }
        f32 outer_width(const RangeThickness& line) const {
            return line.at(zoom_share, ground, outer_coeff);
        }

        VkDescriptorSet scene_ubo = VK_NULL_HANDLE;
        f32 zoom_share = 0;  ///< the camera's zoom as a part of its largest
        f32 ground = 0;      ///< the longer side of the ground in play, in squares
        f32 inner_coeff = 1.0f / 1024, outer_coeff = 1.0f / 1024; ///< range_*ThicknessCoeff
        bool whole_map = false;
        bool fill = false; ///< range_Fill
        /// The matrix in `scene_ubo`, and the size in pixels. Without a size nothing is drawn.
        RangePlaces::Picture picture;
        /// How RangeOutline looks at it.
        f32 margin = 0.05f, small = 0;
        bool everything = false;
        std::function<bool(const std::array<f32, 4>& box, f32& low, f32& high)> ground_at;
    };
    /// Inside the scene pass, over the ground and under everything else. Finds the stencil at
    /// zero and leaves it there.
    void render(VkCommandBuffer cmd, const View& view);

    bool empty() const { return groups_.empty(); }

private:
    /// A ring or a piece of one, and the pipeline that counts it.
    struct Body {
        AllocatedBuffer vertices{}, indices{};
        u32 index_count = 0;
        VkPipeline cast = VK_NULL_HANDLE;
    };
    /// What one frame draws from: as many buffers as it takes, and in the next one.
    struct Room {
        AllocatedBuffer buffer{};
        void* mapped = nullptr;
        u32 pieces = 0;
    };
    struct Batch {
        const Body* body;
        u32 part, from, to; ///< of places_
    };
    bool arrange(const RangeOutline::Parts& parts, const RangeOutline::Look& look, const View& view);
    /// The pieces into the buffer that is bound afterwards, and where they begin in it.
    bool put(VkCommandBuffer cmd, const std::vector<RangeOutline::Piece>& pieces, u32& first);
    /// The oldest first, until so many are left.
    void free_rooms(u32 frame, size_t keep);

    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = VK_NULL_HANDLE;
    Body tube_, piece_;
    std::vector<Room> rooms_[FRAMES_IN_FLIGHT];
    u32 used_ = 0; ///< of the last room
    u32 frame_ = 0;
    std::vector<RangeRingGroup> groups_;

    RangeOutline outline_;
    RangePlaces sorter_;
    std::vector<RangeOutline::Piece> sorted_;
    std::vector<RangePlace> places_;
    std::vector<Batch> batches_;

    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline mask_ = VK_NULL_HANDLE, fill_ = VK_NULL_HANDLE,
               burn_ = VK_NULL_HANDLE, wipe_ = VK_NULL_HANDLE;
};

} // namespace osc::renderer
