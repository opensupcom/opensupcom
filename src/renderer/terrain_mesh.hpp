#pragma once

#include "core/types.hpp"
#include "map/heightmap.hpp"
#include "renderer/buffer_patch.hpp"
#include "renderer/ground_detail.hpp"
#include "renderer/growing_buffer.hpp"
#include "renderer/vk_types.hpp"

#include <span>
#include <vector>

namespace osc::renderer {

/// The ground on the graphics card: every height of the map once, and the
/// slope of the ground at every second one. There are no vertices. A frame
/// names the pieces that GroundDetail chose, and the vertex programs that
/// begin with OSC_GROUND look their heights up. The ground, its shadow and the
/// marks on it are drawn from the same pieces and so are one surface.
class TerrainMesh {
public:
    /// A run in the list of this frame: of pieces, or for a mark of quarters.
    struct Pieces {
        u32 first = 0, count = 0;
    };

    /// What the pipelines need, before there is a map.
    void init(VkDevice device, VmaAllocator allocator);
    void build(const map::Heightmap& heightmap, VkDevice device,
               VmaAllocator allocator, VkCommandPool cmd_pool, VkQueue queue);
    /// The map goes, the pipelines stay.
    void clear(VmaAllocator allocator);
    void destroy(VkDevice device, VmaAllocator allocator);
    bool ready() const { return slopes_.buffer != VK_NULL_HANDLE; }

    /// The sim wrote heights in these blocks (Heightmap::changed_since);
    /// returns how many. upload() sends them with the next frame.
    u32 refresh(const map::Heightmap& heightmap,
                std::span<const map::GridRect> changed);
    /// Record the copy of what refresh() noted, before the first render pass
    /// of a frame whose fence has been waited on.
    void upload(VkCommandBuffer cmd, VmaAllocator allocator, u32 frame,
                const map::Heightmap& heightmap);

    /// The ground of this frame, then what of it lies under each mark, then
    /// all of it to the card.
    void choose(const GroundDetail::Look& look, const Frustum& camera,
                const Frustum* light);
    Pieces under(const map::DecalBounds& block);
    const GroundDetail& detail() const { return detail_; }
    void write(u32 frame);
    const Pieces& seen() const { return seen_; }
    const Pieces& lit() const { return lit_; }
    /// Quarters under all marks together.
    u32 under_marks() const {
        return static_cast<u32>(list_.size()) - seen_.count - lit_.count;
    }

    void bind(VkCommandBuffer cmd, VkPipelineLayout layout, u32 set, u32 frame) const;
    void draw(VkCommandBuffer cmd, const Pieces& pieces) const;
    void draw_mark(VkCommandBuffer cmd, const Pieces& quarters) const;

    /// The descriptor set and the vertex input of every pipeline that draws
    /// ground.
    VkDescriptorSetLayout set_layout() const { return set_layout_; }
    static const VkVertexInputBindingDescription& binding();
    static const VkVertexInputAttributeDescription& attribute();

    /// The slope at a height, as the card has it: the X and Z of the ground's
    /// normal in 16 bits each.
    static u32 slope(const map::Heightmap& heightmap, u32 x, u32 z);

private:
    /// How the card reads a piece: x | z << 16, and level | beside << 4, 8 ...
    /// | the quarter's first column / 4 << 20 and row / 4 << 21.
    struct Entry {
        u32 at, levels;
    };
    static Entry entry(const GroundDetail::Piece& piece);
    Pieces append(const std::vector<GroundDetail::Piece>& pieces);

    GroundDetail detail_;
    std::vector<GroundDetail::Quarter> found_;
    std::vector<Entry> list_;
    Pieces seen_, lit_;
    GrowingBuffer entries_;

    AllocatedBuffer heights_{}, slopes_{}, indices_{};
    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet set_ = VK_NULL_HANDLE;
    BufferPatch patch_;
    std::vector<map::GridRect> written_; ///< not yet uploaded
};

} // namespace osc::renderer
