#pragma once

#include "core/types.hpp"
#include "renderer/render_transform.hpp"
#include "renderer/vk_types.hpp"

#include <array>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

struct lua_State;

namespace osc::sim {
class SimState;
}

namespace osc::renderer {

class Camera;
class MeshCache;
class TextureCache;

/// What a blueprint says about its selection brackets. Zero is "not said".
struct SelectionShape {
    f32 size_x = 0, size_z = 0; ///< SelectionSizeX, SelectionSizeZ
    f32 thickness = 0;          ///< SelectionThickness
    Vector3 offset{};           ///< SelectionCenterOffsetX, Y, Z
};
SelectionShape read_selection_shape(const std::string& blueprint_id,
                                    lua_State* L);

struct BracketVertex {
    f32 x, y, z, u, v;
};

/// The four corner pieces around one entity, two triangles each (exe 0x008023c0). `box_centre`
/// and `box_half` are its mesh's box in the entity's own space, in ogrids. `ogrids_per_pixel`
/// is measured at the entity: from afar the brackets keep a least size on the screen.
std::array<BracketVertex, 24> selection_brackets(const SelectionShape& shape,
                                                 Vector3 box_centre,
                                                 Vector3 box_half,
                                                 const RenderTransform& at,
                                                 f32 ogrids_per_pixel);

/// What the brackets of a unit go round, as `army` is shown it. A building out of sight is
/// where and as it was last seen, whatever has become of it since. A contact that nobody has
/// looked at has none: their size would tell what it is.
struct Marked {
    std::string blueprint, mesh; ///< the mesh a script gave it, or nothing
    std::array<f32, 3> scale;
    RenderTransform at;
    i32 army;
};
std::optional<Marked> marked(const sim::SimState& sim, i32 army, u32 id,
                             const RenderTransformInterpolator& at);

/// The brackets around the selected units and the one under the mouse, drawn in the world after
/// the water (exe 0x00803030).
class SelectionRenderer {
public:
    void init(VkDevice device, VmaAllocator allocator, VkRenderPass pass,
              VkDescriptorSetLayout texture, VkDescriptorSetLayout scene,
              VkSampler clamp);
    void update(const sim::SimState& sim, const std::set<u32>* selected,
                u32 hovered, i32 army, const RenderTransformInterpolator& at,
                MeshCache& meshes, TextureCache& textures, const Camera& camera,
                f32 aspect, f32 screen_width, lua_State* L, u32 frame);
    void render(VkCommandBuffer cmd, VkDescriptorSet scene, u32 frame) const;
    void destroy(VkDevice device, VmaAllocator allocator);
    void forget_blueprints() { shapes_.clear(); }

    /// Entities with brackets in the last frame.
    u32 drawn() const;

private:
    static constexpr u32 MAX_ENTITIES = 4096, FRAMES = 2, VERTICES = 24;
    struct Draw {
        VkDescriptorSet texture;
        u32 first, count;
    };
    VkDescriptorSet texture(TextureCache& textures, const char* path);

    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkSampler clamp_ = VK_NULL_HANDLE;
    AllocatedBuffer buffers_[FRAMES]{};
    void* mapped_[FRAMES]{};
    std::vector<Draw> draws_;
    std::unordered_map<std::string, VkDescriptorSet> textures_;
    std::unordered_map<std::string, SelectionShape> shapes_;
};

} // namespace osc::renderer
