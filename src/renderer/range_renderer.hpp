#pragma once

#include "core/types.hpp"
#include "renderer/range_overlays.hpp"
#include "renderer/vk_types.hpp"

#include <vulkan/vulkan.h>

#include <array>
#include <vector>

namespace osc::renderer {

class Camera;

/// Range rings on the ground (exe 0x007f5140; range.fx Cast and frame.fx RangeMask, RangeFill
/// and RangeBurn). A ring is a closed tube through the ground, counted into the stencil by
/// depth fail. First everything the rings of a group enclose is marked, then their lines are
/// counted wherever nothing is marked: what is left is the outline of all of them together.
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
    };
    /// Inside the scene pass, over the ground and under everything else. Finds the stencil at
    /// zero and leaves it there.
    void render(VkCommandBuffer cmd, const View& view) const;

    bool empty() const { return groups_.empty(); }

private:
    struct Instance {
        f32 x, z, inner, outer;
    };
    struct Group {
        std::array<f32, 4> color;
        RangeThickness inner, outer;
        u32 first, in_view, count;
    };

    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = VK_NULL_HANDLE;
    AllocatedBuffer vertices_{}, indices_{};
    u32 index_count_ = 0;
    AllocatedBuffer instances_[FRAMES_IN_FLIGHT]{};
    void* mapped_[FRAMES_IN_FLIGHT]{};
    u32 capacity_[FRAMES_IN_FLIGHT]{};
    std::vector<Group> groups_;
    u32 frame_ = 0;

    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline cast_front_ = VK_NULL_HANDLE, cast_back_ = VK_NULL_HANDLE;
    VkPipeline mask_ = VK_NULL_HANDLE, fill_ = VK_NULL_HANDLE,
               burn_ = VK_NULL_HANDLE, wipe_ = VK_NULL_HANDLE;
};

} // namespace osc::renderer
