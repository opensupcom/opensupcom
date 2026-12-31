#pragma once

#include "renderer/vk_types.hpp"
#include "renderer/mesh_cache.hpp"
#include "renderer/frustum.hpp"
#include "core/types.hpp"

#include <string>
#include <unordered_map>
#include <set>
#include <unordered_set>
#include <vector>

struct lua_State;

namespace osc::sim {
class SimState;
class Unit;
}

namespace osc::picture {
struct Picture;
struct Place;
struct Prop;
struct Thing;
struct Unit;
}

namespace osc::map {
class VisibilityGrid;
}

namespace osc::renderer {

class Camera;       // forward
class TextureCache; // forward
class StrategicIconRenderer;
using RenderTransform = picture::Place;
class RenderTransformInterpolator;

/// Whether the player sees it. The one place for this rule:
///   without `vis` there is no fog, and all is drawn (--no-fow)
///   one's own and an ally's always
///   props once their place has been seen
///   all else only while the army detects it (picture::Thing::detected)
bool fow_should_draw(const map::VisibilityGrid* vis, u32 player_army,
                     f32 wx, f32 wz, bool own_or_ally, bool is_prop,
                     bool has_intel);

/// Whether what carries a unit stands for it, so that it has neither an icon nor a life bar of
/// its own: one's own on a CARRIER (exe 0x00861aff), others' aircraft on anything (0x00861b8f).
bool stowed(const picture::Unit& unit, bool own_or_ally);
bool stowed(const sim::SimState& sim, const sim::Unit& unit, bool own_or_ally);

/// How many were drawn in a frame, left out and lost. Left out (`culled_`) is on purpose: not
/// in the picture, in the fog, too far away. Lost (`dropped_`) means that there was no room;
/// for units and shots this has to be 0.
struct DrawStats {
    u32 units = 0;         // admitted this frame
    u32 props = 0;
    u32 projectiles = 0;
    u32 presentation_meshes = 0;  // shields and effects with a mesh
    u32 mesh_groups = 0;   // what is drawn with one call, once for each pass and shadow
    u64 triangles = 0;     // of all these meshes, counted once

    u32 dropped_units = 0; // passed every policy test, no slot left
    u32 dropped_props = 0;
    u32 dropped_projectiles = 0;

    u32 culled_frustum = 0; // off-screen
    u32 culled_fow = 0;     // hidden by fog of war
    u32 culled_lod = 0;     // farther than mesh_in_reach()

    u32 total_dropped() const {
        return dropped_units + dropped_props + dropped_projectiles;
    }
};

/// Shields and effects are drawn as meshes when a script has set one, although they are neither
/// units, props nor shots.
bool is_world_mesh_presentation(const picture::Thing& thing);

/// Where a shield is drawn: at the middle of its unit (bone -1), where that is drawn, with the
/// offset that the script has given.
RenderTransform world_mesh_presentation_transform(const picture::Thing& thing, const picture::Picture& picture,
                                                  const RenderTransformInterpolator& transforms);

/// What was done about pictures that were still being read when their mesh was to be drawn,
/// since the scene was built.
struct TextureWaits {
    u32 held_back = 0;   ///< groups not drawn in a frame: projectiles, previews, effects
    u32 units = 0;       ///< of these, with units or their wrecks: never
    u32 props = 0;       ///< of these, with trees and rocks: those of the map never
    u32 waited = 0;      ///< groups of units, for which the frame waited
    u32 waits = 0;       ///< how many frames did
    f32 waited_ms = 0;
    u32 stand_ins = 0;   ///< pictures drawn as their stand-in all the same: never
};

/// For the test of the fog: how many units of a kind there are at all, and how many are drawn.
struct FowSubmissionCensus {
    std::string blueprint;
    u32 total = 0;
    u32 own_or_allied = 0;
    u32 enemies = 0;
    u32 enemies_with_intel = 0;
    u32 submitted = 0;
    u32 culled_fow = 0;
    u32 culled_other = 0;
};

/// What the card gets for a cube.
struct CubeInstance {
    f32 x, y, z;     // world position
    f32 scale;        // footprint-based scale
    f32 r, g, b, a;  // army color + alpha
};

/// And for a mesh.
struct MeshInstance {
    f32 model[16];    // column-major 4x4 model matrix
    f32 r, g, b, a;  // army color + alpha
    // 1.0: drawn as a building that is to be placed (UnitPlacePS), in this colour all over.
    f32 ghost = 0.0f;
    // For Seraphim: the row of the LookupName texture, by how far it is built.
    f32 color_lookup = 1.0f;
    // mesh.fx, MeshInstance.material: x is the tick in which it was made, and y the parameter
    // of the technique.
    f32 material_birth = 0.0f;
    f32 material_parameter = 1.0f;
    // mesh.fx material.z and .w: how far the two strips at the bottom of the texture have
    // scrolled.
    f32 scroll[2] = {0.0f, 0.0f};
};

/// Fills in what the shader is to know of the entity: the technique's parameter, the row, the
/// opacity. `health` is 0..1.
void set_instance_state(MeshInstance& instance, const GPUMesh& mesh,
                        f32 fraction_complete, f32 health);

/// What is drawn with one mesh.
struct MeshDrawGroup {
    const GPUMesh* mesh = nullptr;
    bool of_units = false;
    u32 instance_offset = 0;  // offset into shared instance buffer
    u32 instance_count = 0;
    VkDescriptorSet texture_ds = VK_NULL_HANDLE;  // albedo texture descriptor (set=0)
    VkDescriptorSet specteam_ds = VK_NULL_HANDLE; // SpecTeam texture descriptor (set=2)
    VkDescriptorSet normal_ds = VK_NULL_HANDLE;   // Normal map descriptor (set=3)
    // Two of them in one set (7) when they are drawn.
    VkDescriptorSet lookup_ds = VK_NULL_HANDLE;   // LookupName -> binding 0
    VkDescriptorSet secondary_ds = VK_NULL_HANDLE; // SecondaryName -> binding 1
    u32 bone_base_offset = 0; // index into bone SSBO (in mat4 units)
    u32 bones_per_instance = 0; // 0 = no skinning, else bone count
    // When it is drawn, and with which passes.
    blueprints::MeshBucket bucket = blueprints::MeshBucket::Opaque;
    blueprints::MeshMaterial material = blueprints::MeshMaterial::Generic;
    u8 render_stage = 0;
    std::span<const blueprints::TechniquePass> passes = FALLBACK_PASSES;
};

/// By MeshBlueprint.SortOrder; at equal order units come last, the rest as it was staged.
void sort_mesh_draw_groups_for_submission(std::vector<MeshDrawGroup>& groups);

/// Is it drawn for the reflection in the water? Only if its technique has STAGE_REFLECTION, as
/// units have (WRenViewport::RenderReflections). Public for the tests.
bool reflection_pass_admits(const MeshDrawGroup& group);

/// Does it throw a shadow? Not without STAGE_DEPTH, as the dome of a shield.
bool shadow_pass_admits(const MeshDrawGroup& group);

/// Units, props, shots and shields: their meshes, or cubes where one is missing.
class UnitRenderer {
public:
    /// Once.
    void build(VkDevice device, VmaAllocator allocator,
               VkCommandPool cmd_pool, VkQueue queue);

    /// Read the meshes of all blueprints that something in the match has, and their textures.
    void preload_meshes(const picture::Picture& picture, MeshCache& mesh_cache,
                        TextureCache& tex_cache, lua_State* L);

    /// Once a frame. `selected_ids` are drawn brighter. With `vis` the fog of the picture's viewer
    /// counts.
    void update(const picture::Picture& picture, MeshCache& mesh_cache,
                lua_State* L, TextureCache* tex_cache,
                const Camera* camera,
                const std::set<u32>* selected_ids,
                const Frustum* frustum,
                const map::VisibilityGrid* vis,
                const StrategicIconRenderer* strategic_icons,
                const RenderTransformInterpolator& transforms);

    /// How many the fog has hidden in the last update().
    u32 fow_culled_count() const { return fow_culled_count_; }

    /// All numbers of the last update().
    const DrawStats& draw_stats() const { return stats_; }
    const TextureWaits& texture_waits() const { return texture_waits_; }
    const FowSubmissionCensus& fow_submission_census() const {
        return fow_submission_census_;
    }

    void destroy(VkDevice device, VmaAllocator allocator);

    // Cubes
    VkBuffer cube_vertex_buffer() const { return cube_verts_.buffer; }
    VkBuffer cube_index_buffer() const { return cube_indices_.buffer; }
    VkBuffer cube_instance_buffer() const { return cube_instance_buf_[fi_].buffer; }
    u32 cube_index_count() const { return 36; }
    u32 cube_instance_count() const { return cube_instance_count_; }

    // Meshes
    const std::vector<MeshDrawGroup>& mesh_groups() const {
        return mesh_groups_;
    }

    void sort_mesh_groups_for_submission() {
        sort_mesh_draw_groups_for_submission(mesh_groups_);
    }
    VkBuffer mesh_instance_buffer() const { return mesh_instance_buf_[fi_].buffer; }
    VkBuffer bone_ssbo_buffer(u32 fi) const { return bone_ssbo_[fi].buffer; }
    VkBuffer bone_ssbo_buffer() const { return bone_ssbo_[fi_].buffer; }

    /// A building that is to be placed, or a unit of a formation. After update(). True if it
    /// was added.
    bool inject_ghost(const GPUMesh* mesh, f32 x, f32 y, f32 z,
                      f32 r, f32 g, f32 b, f32 a,
                      TextureCache* tex_cache, f32 heading_degrees = 0,
                      bool formation_preview = false);

    /// One mesh without bones, for the frame around the map.
    bool inject_world_mesh(const GPUMesh* mesh, const MeshInstance& instance,
                           TextureCache* tex_cache);

    void set_frame_index(u32 fi) { fi_ = fi; }

    /// How many can have bones, and how many cubes there are. It costs 32 MB for each frame in
    /// flight.
    static constexpr u32 MAX_INSTANCES = 8192;

    /// How many meshes. Props have no bones, so this may be much larger and costs only 2.75 MB.
    /// On the map with the most props some 14,000 are seen at once.
    static constexpr u32 MAX_MESH_INSTANCES = 32768;

    static constexpr u32 MAX_BONES_PER_UNIT = 64;
    static constexpr u32 FRAMES_IN_FLIGHT = 2;

private:
    u32 fi_ = 0; // current frame index for double-buffering

    // The cube
    AllocatedBuffer cube_verts_{};
    AllocatedBuffer cube_indices_{};
    AllocatedBuffer cube_instance_buf_[FRAMES_IN_FLIGHT] = {};
    void* cube_instance_mapped_[FRAMES_IN_FLIGHT] = {};
    u32 cube_instance_count_ = 0;
    u32 fow_culled_count_ = 0;

    // Bind the pictures of the group's mesh. False when one is still being read and the group
    // is not to be drawn: the stand-in of a texture is white.
    bool bind_textures(MeshDrawGroup& group, TextureCache* cache);
    void push_group(const MeshDrawGroup& group, const TextureCache* cache);
    u32 instances_used() const;

    TextureWaits texture_waits_;
    DrawStats stats_{};
    FowSubmissionCensus fow_submission_census_{};
    bool overflow_warned_ = false;
    bool flatten_truncate_warned_ = false;
    u32 overflow_log_countdown_ = 0;
    static constexpr u32 OVERFLOW_LOG_PERIOD = 300; // frames between repeats
    u32 stats_frame_ = 0;
    static constexpr u32 STATS_LOG_PERIOD = 60;     // debug census cadence

    // Props wait here until the units have their places.
    struct DeferredProp {
        const picture::Prop* prop = nullptr;
        f32 cam_dist = 0.0f;
    };
    std::vector<DeferredProp> deferred_props_;

    // For all meshes
    AllocatedBuffer mesh_instance_buf_[FRAMES_IN_FLIGHT] = {};
    void* mesh_instance_mapped_[FRAMES_IN_FLIGHT] = {};

    // The bones of all of them
    AllocatedBuffer bone_ssbo_[FRAMES_IN_FLIGHT] = {};
    void* bone_ssbo_mapped_[FRAMES_IN_FLIGHT] = {};

    // Of this frame
    std::vector<MeshDrawGroup> mesh_groups_;

    // The tick in which each of them was first drawn.
    std::unordered_map<u32, u32> mesh_birth_ticks_;
};

} // namespace osc::renderer
