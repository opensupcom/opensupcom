#pragma once
#include "renderer/command_graph.hpp"
#include "renderer/vk_types.hpp"
#include <set>
#include <map>
#include <utility>

namespace osc::renderer {
class TextureCache;

/// What the lines of the orders are drawn from.
struct CommandGraphView {
    const CommandGraph* graph = nullptr; ///< none while Shift is not held (exe 0x008748e0)
    /// The size of the view, in the pixels of the interface: that is what retail's sizes in
    /// pixels are here, as for the icons.
    u32 width = 0, height = 0;
};

class CommandRenderer {
public:
    void init(VkDevice device, VmaAllocator allocator, VkRenderPass pass,
              VkDescriptorSetLayout textures);
    void update(lua_State* ui, const Camera& camera, const CommandGraphView& view,
                TextureCache& cache, f32 dt, u32 frame);
    void render(VkCommandBuffer cmd, const std::array<f32,16>& vp,
                u32 width, u32 height, u32 frame);
    void destroy(VkDevice device, VmaAllocator allocator);
    void reset_scene() {
        descriptors_.clear(); time_=0; warned_.clear();
        lines_.clear(); ribbons_.clear();
    }
    /// The match is over, and the device idle: ten thousand lines are 80 MB twice.
    void give_back();
    u32 segment_count() const { return segments_; }
private:
    /// `phase`: how far the texture of a line has moved along it.
    struct Batch { VkDescriptorSet base, glow; u32 first, count; f32 phase=0; bool waypoint=false; };
    /// A line as it was last built. It is built again when one of these is another, so what
    /// stands still costs nothing.
    struct Line {
        struct Shape {
            std::array<f32,3> from, to, leaves, arrives;
            f32 width, smoothness;
            unsigned divisions;
            CommandStyle style;
            bool operator==(const Shape&) const = default;
        } shape;
        u32 first=0, count=0;
        u64 built=0; ///< the frame
    };
    /// The lines first, then the marks. Larger when there are more.
    struct Buffer {
        AllocatedBuffer buffer{};
        void* mapped=nullptr;
        size_t capacity=0;
        u64 written=0; ///< the lines built up to then are in it
    };
    bool make_room(Buffer& buffer, size_t vertices);
    Buffer buffers_[2];
    VmaAllocator allocator_ = VK_NULL_HANDLE;
    VkPipeline base_ = VK_NULL_HANDLE, glow_ = VK_NULL_HANDLE;
    VkPipeline waypoint_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkSampler wrap_ = VK_NULL_HANDLE, clamp_ = VK_NULL_HANDLE;
    std::vector<Batch> batches_;
    std::vector<Line> lines_;
    std::vector<CommandVertex> ribbons_, marks_;
    u64 frames_ = 0;
    std::set<std::string> warned_;
    std::map<VkDescriptorSet,std::pair<VkDescriptorSet,VkDescriptorSet>> descriptors_;
    f32 time_ = 0;
    u32 segments_ = 0;
};
}
