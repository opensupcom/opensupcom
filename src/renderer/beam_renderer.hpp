#pragma once

#include "core/types.hpp"
#include "core/math_types.hpp"
#include "renderer/emitter_blueprint.hpp"
#include "renderer/emitter_view.hpp"
#include "renderer/pipeline_builder.hpp"
#include "renderer/vk_types.hpp"
#include <array>
#include <vector>

namespace osc::sim { class SimState; }
namespace osc::map { class VisibilityGrid; }
namespace osc::renderer {
class RenderTransformInterpolator;
class TextureCache;

// TBeam's vertex, 60 bytes.
struct BeamVertex {
    Vector3 position, direction;
    f32 half_width;
    std::array<f32, 4> color;
    std::array<f32, 4> uv_scroll;
};
static_assert(sizeof(BeamVertex) == 60);
std::array<BeamVertex, 6> beam_vertices(Vector3 start, Vector3 end,
                                      const EmitterBlueprintData& bp, f32 width);
PipelineBuilder beam_pipeline(u32 mode);

struct BeamDraw {
    std::array<BeamVertex, 6> vertices;
    std::string texture;
    u32 mode;
};
struct BeamStats {
    u32 matched=0, hidden=0, orphaned=0, unimplemented=0, invalid=0;
    u32 submitted=0, waiting=0, overflow=0;
    u32 culled=0; // off screen, or the view is wider than LODCutoff
    u32 weapon=0; // drawn between the ends of a CollisionBeam
};
// What there is to draw. Public for the tests.
std::vector<BeamDraw> collect_beams(const sim::SimState& sim,
    EmitterBlueprintCache& cache, lua_State* L,
    const RenderTransformInterpolator* transforms,
    const map::VisibilityGrid* vis, i32 army, BeamStats& stats,
    const EmitterView* view=nullptr);

class BeamRenderer {
public:
    void init(VkDevice device, VmaAllocator allocator, VkRenderPass pass,
              VkDescriptorSetLayout texture, VkDescriptorSetLayout scene);
    void update(const sim::SimState& sim, EmitterBlueprintCache& cache,
                lua_State* L, TextureCache& textures, u32 fi,
                const RenderTransformInterpolator* transforms,
                const map::VisibilityGrid* vis, i32 army,
                const EmitterView* view=nullptr);
    void render(VkCommandBuffer cmd, VkDescriptorSet scene, u32 fi);
    void destroy(VkDevice device, VmaAllocator allocator);
    const BeamStats& stats() const { return stats_; }
private:
    static constexpr u32 MAX_BEAMS=8192, FRAMES=2;
    VkPipeline pipelines_[5]{};
    VkPipelineLayout layout_{};
    AllocatedBuffer buffers_[FRAMES]{};
    void* mapped_[FRAMES]{};
    struct Draw { VkDescriptorSet texture; u32 mode, first; };
    std::vector<Draw> draws_;
    BeamStats stats_{};
};
} // namespace osc::renderer
