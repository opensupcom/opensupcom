#pragma once

#include "renderer/vk_types.hpp"
#include "blueprints/technique_table.hpp"
#include "core/types.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct lua_State;

namespace osc::vfs {
class VirtualFileSystem;
}

namespace osc::blueprints {
class BlueprintStore;
}

namespace osc::renderer {

/// What a mesh is drawn with when its ShaderName has no technique row: blended by texture
/// alpha, no bloom.
inline constexpr blueprints::TechniquePass FALLBACK_PASSES[] = {
    {"", "", blueprints::PassBlend::Over,
     blueprints::WRITE_R | blueprints::WRITE_G | blueprints::WRITE_B,
     blueprints::PassDepth::ZOn, blueprints::PassCull::Cw}};

/// A mesh on the graphics card.
struct GPUMesh {
    AllocatedBuffer vertex_buf{};
    AllocatedBuffer index_buf{};
    u32 index_count = 0;
    f32 uniform_scale = 1.0f;
    f32 sort_order = 0.0f;     // MeshBlueprint.SortOrder; stable draw order
    std::string texture_path;   // VFS path to albedo DDS (empty = no texture)
    std::string specteam_path;  // VFS path to SpecTeam DDS (empty = no team color mask)
    std::string normal_path;    // VFS path to normal map DDS (empty = no normal map)
    std::string secondary_path; // mesh.fx SecondaryName (build/effect overlay)
    std::string lookup_path;    // family LUT (Insect global / Seraphim LookupName)
    std::string shader_name;    // requested retail name, retained for diagnostics
    std::string environment_key; // SCMAP cube key, e.g. <default>/<aeon>
    // By the level's ShaderName. These are for a mesh without one, or with one that nobody
    // knows.
    blueprints::MeshBucket bucket = blueprints::MeshBucket::Opaque;
    blueprints::MeshMaterial material = blueprints::MeshMaterial::Generic;
    blueprints::ParamRouting parameter = blueprints::ParamRouting::Default;
    u8 render_stage = 0;
    /// The passes of the technique's row, in order. A mesh without a row is drawn once with
    /// FALLBACK_PASSES.
    std::span<const blueprints::TechniquePass> passes = FALLBACK_PASSES;
    bool shadow_alpha_clip = false; // cut the shadow out by albedo alpha
    bool soft_at_medium = false; // blueprints::soft_shadows_at_medium
    bool scrolling = false; // the LOD says Scrolling and its program does it
    /// The rest-pose box of the vertices, in model units (Moho RMesh+0x30).
    std::array<f32, 3> bounds_min{}, bounds_max{};
};

/// A level of detail, and up to which distance it is for.
struct LODEntry {
    GPUMesh mesh;
    f32 cutoff = 0.0f;  // max camera distance for this LOD (0 = no limit)
};

/// All levels of a blueprint, the finest first.
struct LODSet {
    std::vector<LODEntry> lods;  // sorted by cutoff ascending (highest detail first)
};

/// How much there is left of a mesh beyond the LODCutoff of its last level: 1 up to there, 0
/// from MESH_DISSOLVE farther out on. Of the shaders only the small plants' takes it, and those
/// are on no map; everything else is whole until it is gone.
constexpr f32 MESH_DISSOLVE = 20.0f;       ///< ren_MeshDissolve, exe 0x00fb7dc4
constexpr f32 MESH_DISSOLVE_CUTOFF = 0.2f; ///< ren_MeshDissolveCutoff, exe 0x00fb7dc8
f32 mesh_dissolve(f32 last_cutoff, f32 width);

/// Is a mesh drawn where the view is `width` wide, by Camera::lod_plane()? The same for units,
/// buildings, wrecks, trees and shields (MeshRenderer::Batch, exe 0x007e56c0, FAF's 0x007dfb20).
/// An icon does not count: from IconFadeInZoom to here the original draws both.
bool mesh_in_reach(f32 last_cutoff, f32 width);

/// Meshes by their blueprint, loaded when they are needed.
class MeshCache {
public:
    void init(VkDevice device, VmaAllocator allocator,
              VkCommandPool cmd_pool, VkQueue queue,
              vfs::VirtualFileSystem* vfs,
              blueprints::BlueprintStore* store);

    /// The finest level. Null without a mesh; the caller then draws a cube.
    const GPUMesh* get(const std::string& blueprint_id, lua_State* L);

    /// The level for this distance. Null without a mesh.
    const GPUMesh* get_lod(const std::string& blueprint_id, f32 camera_distance,
                           lua_State* L);

    /// A mesh named by its files and a technique of mesh.fx, without a blueprint (what a UI
    /// script gives a WorldMesh). Null when a file is missing or the technique is not one we
    /// draw.
    const GPUMesh* get_parts(const std::string& mesh_path, const std::string& texture_path,
                             const std::string& shader_name);
    /// The same with the mesh of a blueprint, and `scale`, the size that gives it.
    const GPUMesh* get_dressed(const std::string& blueprint_id, const std::string& texture_path,
                               const std::string& shader_name, lua_State* L, f32& scale);

    /// All levels, for tests. Null if they are not loaded.
    const LODSet* get_lod_set(const std::string& blueprint_id) const;

    /// The LODCutoff of its last level, for mesh_in_reach(). get_lod() does not go by it and
    /// gives the coarsest one, so the caller has to ask. Kept, and nothing is loaded for it.
    /// None without a mesh.
    std::optional<f32> last_cutoff(const std::string& blueprint_id, lua_State* L);

    /// For how many blueprints no mesh was found. Only the first five are in the log. Whether a
    /// cube is drawn for one is for the unit renderer to say.
    size_t unresolved_count() const { return failed_.size(); }

    /// Which those are. /props/DefaultWreckage/DefaultWreckage_prop.bp is rightly among them:
    /// it has no Display, and the scripts give it a mesh later.
    const std::unordered_set<std::string>& unresolved_ids() const {
        return failed_;
    }

    void destroy(VkDevice device, VmaAllocator allocator);

    /// The beginning of all names of files that a level leaves out, by the blueprint's
    /// `Source`, the file that it was read from (Moho 0x10106870): what is before the last "_",
    /// and then "_lod%d.scm" (from 0), "_albedo.dds", "_normalsTS.dds", "_SpecTeam.dds" or
    /// "_lookup.dds".
    /// Not by its id: Blueprints.lua makes the meshes of wrecks and buildings under
    /// construction by copying one and giving it another id, and `Source` stays. Without a
    /// Source the id is used, less "_mesh" or "_build".
    static std::string derive_base_path(const std::string& mesh_bp_id,
                                        const std::string& source);

    /// The scale with which an entity is drawn in this frame. Everything that draws has to ask
    /// here.
    /// It belongs to the entity, by its own blueprint, and another mesh (SetMesh) does not
    /// change it, as in retail. A burnt tree, a building under construction and FAF's cloaked
    /// units have such a mesh, whose own blueprint says nothing of a scale. For the wreck of a
    /// unit the scripts call SetScale themselves.
    /// `mesh_scale` is that of the mesh it is drawn with. If that is its own the number is the
    /// same and nothing is looked up.
    f32 render_uniform_scale(const std::string& entity_bp_id,
                             const std::string& mesh_override_id,
                             f32 mesh_scale, lua_State* L);

    /// Display.UniformScale of the entity's own blueprint, or 1.0. Kept, because it is asked
    /// for in every frame.
    f32 entity_uniform_scale(const std::string& entity_bp_id, lua_State* L);

    /// The scale that a mesh is kept with. Public for the tests.
    f32 resolve_uniform_scale(const std::string& bp_id, lua_State* L);

    // The file of the finest level, for tests. Nothing is put on the graphics card.
    struct ProbeSource { std::string path, shader; f32 uniform_scale = 1; };
    ProbeSource probe_source(const std::string& bp_id, lua_State* L);

private:
    /// derive_base_path() with the Source of this blueprint.
    std::string resolve_base_path(const std::string& mesh_bp_id, lua_State* L);

    std::string resolve_mesh_path(const std::string& bp_id, lua_State* L);
    std::string resolve_albedo_path(const std::string& bp_id, lua_State* L);
    std::string resolve_specteam_path(const std::string& bp_id, lua_State* L);
    std::string resolve_normal_path(const std::string& bp_id, lua_State* L);
    /// Display.MeshBlueprint of a unit.
    std::string resolve_mesh_bp_id(const std::string& bp_id, lua_State* L);
    /// Is this a mesh blueprint itself? Scripts give those to SetMesh.
    bool is_mesh_blueprint_id(const std::string& bp_id, lua_State* L);

    /// Is this a registered mesh with at least one level?
    bool has_lods(const std::string& mesh_bp_id, lua_State* L);
    /// The two together.
    std::string resolve_mesh_bp_id_or_self(const std::string& bp_id, lua_State* L);

    /// True if at least one level was loaded.
    bool load_lod_set(const std::string& bp_id, lua_State* L);

    /// A field of one level: LODCutoff,
    f32 read_lod_cutoff(const std::string& mesh_bp_id, i32 lod_index, lua_State* L);

    /// that of the last level, at the top or under Mesh as with props,
    std::optional<f32> read_last_lod_cutoff(const std::string& mesh_bp_id, lua_State* L);

    /// MeshName,
    std::string resolve_mesh_path_for_lod(const std::string& mesh_bp_id, i32 lod_index,
                                          lua_State* L);

    /// the textures, or those of the first level,
    std::string resolve_albedo_path_for_lod(const std::string& mesh_bp_id, i32 lod_index,
                                            lua_State* L);
    std::string resolve_specteam_path_for_lod(const std::string& mesh_bp_id, i32 lod_index,
                                              lua_State* L);
    std::string resolve_normal_path_for_lod(const std::string& mesh_bp_id, i32 lod_index,
                                            lua_State* L);
    std::string resolve_secondary_path_for_lod(const std::string& mesh_bp_id,
                                               i32 lod_index, lua_State* L);
    /// or any other, empty if it is not there.
    bool read_lod_flag(const std::string& mesh_bp_id, i32 lod_index,
                       const char* field_name, lua_State* L);
    std::string read_lod_string_field(const std::string& mesh_bp_id, i32 lod_index,
                                      const char* field_name, lua_State* L);

    /// An empty one if it did not work.
    GPUMesh upload_scm_mesh(const std::string& mesh_path);

    std::unordered_map<std::string, LODSet> lod_cache_;
    /// For entity_uniform_scale().
    std::unordered_map<std::string, f32> entity_scale_cache_;
    /// For last_cutoff().
    std::unordered_map<std::string, std::optional<f32>> last_cutoffs_;
    std::unordered_set<std::string> failed_;
    std::unordered_set<std::string> warned_unimplemented_materials_;
    std::unordered_set<std::string> warned_missing_lookup_materials_;

    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = VK_NULL_HANDLE;
    VkCommandPool cmd_pool_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    vfs::VirtualFileSystem* vfs_ = nullptr;
    blueprints::BlueprintStore* store_ = nullptr;
};

} // namespace osc::renderer
