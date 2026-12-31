#include "renderer/mesh_cache.hpp"
#include "core/game_profile.hpp"
#include "core/profiler.hpp"
#include "sim/scm_parser.hpp"
#include "blueprints/blueprint_store.hpp"
#include "blueprints/mesh_paths.hpp"
#include "vfs/virtual_file_system.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <limits>
#include <optional>

extern "C" {
#include "lua.h"
}

namespace osc::renderer {

/// The keys of __blueprints are in small letters.
static void to_lower(std::string& s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return std::tolower(c); });
}

void MeshCache::init(VkDevice device, VmaAllocator allocator,
                     VkCommandPool cmd_pool, VkQueue queue,
                     vfs::VirtualFileSystem* vfs,
                     blueprints::BlueprintStore* store) {
    device_ = device;
    allocator_ = allocator;
    cmd_pool_ = cmd_pool;
    queue_ = queue;
    vfs_ = vfs;
    store_ = store;
}

f32 mesh_dissolve(f32 last_cutoff, f32 width) {
    // One without a limit (0 or less) does not fade.
    if (last_cutoff <= 0.0f || width <= last_cutoff) return 1.0f;
    return std::max(0.0f, 1.0f - (width - last_cutoff) / MESH_DISSOLVE);
}

bool mesh_in_reach(f32 last_cutoff, f32 width) {
    // The first question also ends a mesh that has a cutoff of 0 or -1, at 20 or 19: so the
    // original does it, although every distance is right for its only level (exe 0x007e57c2).
    return width <= last_cutoff + MESH_DISSOLVE &&
           mesh_dissolve(last_cutoff, width) >= MESH_DISSOLVE_CUTOFF;
}

// -- For the others --

MeshCache::ProbeSource MeshCache::probe_source(const std::string& bp_id, lua_State* L) {
    const auto mesh_id = resolve_mesh_bp_id_or_self(bp_id, L);
    if (mesh_id.empty()) return {};
    auto path = resolve_mesh_path_for_lod(mesh_id, 1, L);
    if (path.empty()) path = resolve_mesh_path(bp_id, L);
    if (path.empty()) {
        const auto base = resolve_base_path(mesh_id, L);
        if (!base.empty()) path = base + "_lod0.scm";
    }
    return {path, blueprints::read_lod_shader_name(mesh_id, 1, L),
            resolve_uniform_scale(bp_id, L)};
}

const GPUMesh* MeshCache::get(const std::string& blueprint_id,
                               lua_State* L) {
    return get_lod(blueprint_id, 0.0f, L);
}

const GPUMesh* MeshCache::get_lod(const std::string& blueprint_id,
                                   f32 camera_distance, lua_State* L) {
    if (device_ == VK_NULL_HANDLE) return nullptr;

    auto it = lod_cache_.find(blueprint_id);
    if (it != lod_cache_.end()) {
        const auto& lods = it->second.lods;
        if (lods.empty()) return nullptr;

        // From the finest on.
        for (const auto& entry : lods) {
            if (entry.cutoff == 0.0f || entry.cutoff >= camera_distance) {
                return &entry.mesh;
            }
        }
        // Farther than all of them: the coarsest.
        return &lods.back().mesh;
    }

    if (failed_.count(blueprint_id)) return nullptr;

    // Loads all levels.
    if (!load_lod_set(blueprint_id, L)) {
        failed_.insert(blueprint_id);
        return nullptr;
    }

    return get_lod(blueprint_id, camera_distance, L);
}

namespace {

/// What the row of its shader says about how a mesh is drawn.
void apply_technique(GPUMesh& gpu, const blueprints::TechniqueRecord& tech) {
    gpu.bucket = tech.bucket();
    gpu.material = tech.material;
    gpu.parameter = tech.parameter;
    gpu.render_stage = tech.render_stage;
    gpu.shadow_alpha_clip = tech.shadow_alpha_clip();
    gpu.soft_at_medium = blueprints::soft_shadows_at_medium(tech.name, osc::faf_mesh_effect_file());
    if (!tech.casts_shadow())
        gpu.render_stage &= static_cast<u8>(~blueprints::STAGE_DEPTH);
    gpu.passes = {tech.passes.data(), tech.pass_count};
    gpu.environment_key = tech.environment;
}

} // namespace

const GPUMesh* MeshCache::get_parts(const std::string& mesh_path,
                                    const std::string& texture_path,
                                    const std::string& shader_name) {
    if (device_ == VK_NULL_HANDLE || mesh_path.empty()) return nullptr;
    const std::string key = mesh_path + "|" + texture_path + "|" + shader_name;
    if (const auto it = lod_cache_.find(key); it != lod_cache_.end())
        return &it->second.lods.front().mesh;
    if (failed_.count(key)) return nullptr;
    const auto* tech = blueprints::find_technique(shader_name);
    GPUMesh gpu = tech ? upload_scm_mesh(mesh_path) : GPUMesh{};
    if (!gpu.vertex_buf.buffer) {
        failed_.insert(key);
        spdlog::warn("World mesh '{}' is not drawn: {}", mesh_path,
                     tech ? "no such mesh" : "unknown technique " + shader_name);
        return nullptr;
    }
    gpu.texture_path = texture_path;
    gpu.shader_name = shader_name;
    gpu.uniform_scale = 1.0f;
    apply_technique(gpu, *tech);
    LODEntry entry;
    entry.mesh = std::move(gpu);
    LODSet set;
    set.lods.push_back(std::move(entry));
    return &(lod_cache_[key] = std::move(set)).lods.front().mesh;
}

const GPUMesh* MeshCache::get_dressed(const std::string& blueprint_id, const std::string& texture_path,
                                      const std::string& shader_name, lua_State* L, f32& scale) {
    scale = resolve_uniform_scale(blueprint_id, L);
    return get_parts(resolve_mesh_path(blueprint_id, L), texture_path, shader_name);
}

const LODSet* MeshCache::get_lod_set(const std::string& blueprint_id) const {
    auto it = lod_cache_.find(blueprint_id);
    if (it != lod_cache_.end()) return &it->second;
    return nullptr;
}

std::optional<f32> MeshCache::last_cutoff(const std::string& blueprint_id, lua_State* L) {
    const auto it = last_cutoffs_.find(blueprint_id);
    if (it != last_cutoffs_.end()) return it->second;
    const std::string mesh = resolve_mesh_bp_id_or_self(blueprint_id, L);
    return last_cutoffs_[blueprint_id] =
               mesh.empty() ? std::nullopt : read_last_lod_cutoff(mesh, L);
}

// -- Loading --

GPUMesh MeshCache::upload_scm_mesh(const std::string& mesh_path) {
    GPUMesh result{};

    auto file_data = vfs_->read_file(mesh_path);
    if (!file_data) {
        spdlog::debug("MeshCache: VFS read failed for '{}'", mesh_path);
        return result;
    }

    auto mesh = sim::parse_scm_mesh(*file_data, mesh_path);
    if (!mesh || mesh->vertices.empty() || mesh->indices.empty()) {
        spdlog::debug("MeshCache: SCM parse failed for '{}'", mesh_path);
        return result;
    }

    auto vert_buf = upload_buffer(
        device_, allocator_, cmd_pool_, queue_,
        mesh->vertices.data(),
        mesh->vertices.size() * sizeof(sim::SCMMesh::Vertex),
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);

    if (!vert_buf.buffer) {
        spdlog::warn("MeshCache: vertex upload failed for '{}'", mesh_path);
        return result;
    }

    auto idx_buf = upload_buffer(
        device_, allocator_, cmd_pool_, queue_,
        mesh->indices.data(),
        mesh->indices.size() * sizeof(u32),
        VK_BUFFER_USAGE_INDEX_BUFFER_BIT);

    if (!idx_buf.buffer) {
        vmaDestroyBuffer(allocator_, vert_buf.buffer, vert_buf.allocation);
        spdlog::warn("MeshCache: index upload failed for '{}'", mesh_path);
        return result;
    }

    result.vertex_buf = vert_buf;
    result.index_buf = idx_buf;
    result.index_count = static_cast<u32>(mesh->indices.size());
    result.bounds_min.fill(std::numeric_limits<f32>::max());
    result.bounds_max.fill(std::numeric_limits<f32>::lowest());
    for (const auto& v : mesh->vertices) {
        const f32 at[3] = {v.px, v.py, v.pz};
        for (int axis = 0; axis < 3; ++axis) {
            result.bounds_min[axis] = std::min(result.bounds_min[axis], at[axis]);
            result.bounds_max[axis] = std::max(result.bounds_max[axis], at[axis]);
        }
    }

    spdlog::debug("MeshCache: uploaded '{}' ({} verts, {} indices)",
                   mesh_path, mesh->vertices.size(), mesh->indices.size());
    return result;
}

static std::string read_blueprint_string(const std::string& bp_id,
                                         const char* field, lua_State* L) {
    if (!L) return {};
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return {}; }
    int bps = lua_gettop(L);
    lua_pushstring(L, bp_id.c_str());
    lua_rawget(L, bps);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return {}; }
    int bp = lua_gettop(L);
    lua_pushstring(L, field);
    lua_rawget(L, bp);
    std::string result;
    if (lua_type(L, -1) == LUA_TSTRING) result = lua_tostring(L, -1);
    lua_pop(L, 3);
    return result;
}

bool MeshCache::load_lod_set(const std::string& bp_id, lua_State* L) {
    PROFILE_ZONE("Render::mesh_load");
    // A unit, or a mesh of its own (SetMesh).
    std::string mesh_bp_id = resolve_mesh_bp_id_or_self(bp_id, L);
    if (mesh_bp_id.empty()) {
        if (failed_.size() < 5)
            spdlog::info("MeshCache: no mesh blueprint for '{}' — unresolved", bp_id);
        else
            spdlog::debug("MeshCache: no mesh blueprint for '{}'", bp_id);
        return false;
    }

    // Every blueprint names a mesh, because Blueprints.lua fills the name in. Where none of that
    // name is registered, or one without LODs, nothing is drawn, also if the folder has a model
    // (Moho 0x10118110, 0x103a7880). The shell of the Aeon's flak is such a one.
    if (!has_lods(mesh_bp_id, L)) {
        spdlog::debug("MeshCache: '{}' has no model, '{}' is no mesh with LODs", bp_id, mesh_bp_id);
        return false;
    }

    f32 scale = resolve_uniform_scale(bp_id, L);
    const f32 sort_order =
        blueprints::read_mesh_sort_order(mesh_bp_id, L);
    LODSet lod_set;

    auto apply_material = [&](GPUMesh& gpu, i32 lod_index) {
        gpu.shader_name =
            blueprints::read_lod_shader_name(mesh_bp_id, lod_index, L);
        if (const auto* tech = blueprints::find_technique(gpu.shader_name)) {
            apply_technique(gpu, *tech);
            gpu.scrolling = blueprints::scrolls_texture(tech->passes[0]) &&
                            read_lod_flag(mesh_bp_id, lod_index, "Scrolling", L);
        }

        // `insectTexture` is the engine's own and in no blueprint.
        if (gpu.material == blueprints::MeshMaterial::Insect ||
            gpu.material == blueprints::MeshMaterial::CybranBuild) {
            gpu.lookup_path = "/textures/engine/insectlookup.dds";
        }
        // Two more engine textures of the same kind (Moho 0x103a9968, 0x103a9878).
        if (gpu.material == blueprints::MeshMaterial::Metal)
            gpu.lookup_path = "/textures/engine/anisotropiclookup.dds";
        if (gpu.material == blueprints::MeshMaterial::Clutter ||
            gpu.material == blueprints::MeshMaterial::UndulatingClutter)
            gpu.secondary_path = "/textures/environment/dissolve.dds";

        // Seraphim, SeraphimBuild and PhaseShield read a texture that the level names in
        // LookupName. The shader looks it up by the angle, and by FractionComplete while it is
        // built.
        if (gpu.material == blueprints::MeshMaterial::Seraphim ||
            gpu.material == blueprints::MeshMaterial::SeraphimBuild ||
            gpu.material == blueprints::MeshMaterial::SeraphimPersonalShield ||
            gpu.material == blueprints::MeshMaterial::AeonPhaseShield ||
            gpu.material == blueprints::MeshMaterial::PhaseShield) {
            gpu.lookup_path = blueprints::read_lod_lookup_name(
                mesh_bp_id, lod_index, L);
            if (gpu.lookup_path.empty() &&
                warned_missing_lookup_materials_.insert(mesh_bp_id).second) {
                spdlog::warn("Mesh '{}' material {} has no LookupName; "
                             "retaining the material with the texture fallback",
                             mesh_bp_id,
                             blueprints::material_family_name(gpu.material));
            }
        }

        if (!gpu.shader_name.empty() &&
            !blueprints::material_family_is_implemented(gpu.material) &&
            warned_unimplemented_materials_.insert(gpu.shader_name).second) {
            spdlog::warn("Mesh material '{}' is not implemented; retaining "
                         "the generic normal-mapped fallback",
                         gpu.shader_name);
        }
    };

    // The levels of the blueprint.
    for (i32 lod_index = 1; lod_index <= 4; ++lod_index) {
        std::string mesh_path = resolve_mesh_path_for_lod(mesh_bp_id, lod_index, L);
        if (mesh_path.empty()) continue;

        GPUMesh gpu = upload_scm_mesh(mesh_path);
        if (!gpu.vertex_buf.buffer) continue;

        gpu.uniform_scale = scale;
        gpu.sort_order = sort_order;

        // Its textures, or those of the first level.
        gpu.texture_path = resolve_albedo_path_for_lod(mesh_bp_id, lod_index, L);
        gpu.specteam_path = resolve_specteam_path_for_lod(mesh_bp_id, lod_index, L);
        gpu.normal_path = resolve_normal_path_for_lod(mesh_bp_id, lod_index, L);
        gpu.secondary_path =
            resolve_secondary_path_for_lod(mesh_bp_id, lod_index, L);

        apply_material(gpu, lod_index);

        f32 cutoff = read_lod_cutoff(mesh_bp_id, lod_index, L);

        LODEntry entry;
        entry.mesh = std::move(gpu);
        entry.cutoff = cutoff;
        lod_set.lods.push_back(std::move(entry));
    }

    // Without any MeshName there is one level, found by name.
    if (lod_set.lods.empty()) {
        std::string mesh_path = resolve_mesh_path(bp_id, L);
        if (mesh_path.empty()) {
            // "/units/uel0001/uel0001_mesh" -> "/units/uel0001/uel0001_lod0.scm"
            std::string base = resolve_base_path(mesh_bp_id, L);
            if (!base.empty() && vfs_) {
                std::string candidate = base + "_lod0.scm";
                if (vfs_->read_file(candidate)) mesh_path = candidate;
            }
        }
        if (mesh_path.empty()) {
            // Both names, because they tell whether the path is wrong or the file is missing.
            // Some 20 units have none in the game's files.
            const std::string base = resolve_base_path(mesh_bp_id, L);
            // Only the first five; unresolved_count() has them all.
            if (failed_.size() < 5)
                spdlog::info("MeshCache: no mesh path for '{}' (mesh bp '{}', "
                             "base '{}') — unresolved",
                             bp_id, mesh_bp_id, base);
            else
                spdlog::debug("MeshCache: no mesh path for '{}' (mesh bp '{}', "
                              "base '{}')", bp_id, mesh_bp_id, base);
            return false;
        }

        GPUMesh gpu = upload_scm_mesh(mesh_path);
        if (!gpu.vertex_buf.buffer) {
            if (failed_.size() < 5)
                spdlog::info("MeshCache: upload failed for '{}' — unresolved", mesh_path);
            else
                spdlog::debug("MeshCache: upload failed for '{}'", mesh_path);
            return false;
        }

        gpu.uniform_scale = scale;
        gpu.sort_order = sort_order;
        gpu.texture_path = resolve_albedo_path(bp_id, L);
        gpu.specteam_path = resolve_specteam_path(bp_id, L);
        gpu.normal_path = resolve_normal_path(bp_id, L);
        gpu.secondary_path = resolve_secondary_path_for_lod(mesh_bp_id, 1, L);
        // The shader of the first level counts here as well.
        apply_material(gpu, 1);

        LODEntry entry;
        entry.mesh = std::move(gpu);
        entry.cutoff = 0.0f; // no limit — single LOD
        lod_set.lods.push_back(std::move(entry));
    }

    // The finest first. A cutoff of 0 means no limit and comes last.
    std::sort(lod_set.lods.begin(), lod_set.lods.end(),
              [](const LODEntry& a, const LODEntry& b) {
                  if (a.cutoff == 0.0f && b.cutoff == 0.0f) return false;
                  if (a.cutoff == 0.0f) return false;
                  if (b.cutoff == 0.0f) return true;
                  return a.cutoff < b.cutoff;
              });

    spdlog::debug("MeshCache: loaded '{}' with {} LOD level(s), scale={:.2f}, "
                  "last cutoff {:.0f}",
                  bp_id, lod_set.lods.size(), scale, last_cutoff(bp_id, L).value_or(0.0f));

    lod_cache_[bp_id] = std::move(lod_set);
    return true;
}

// -- Reading fields of a level --

std::string MeshCache::read_lod_string_field(const std::string& mesh_bp_id,
                                              i32 lod_index,
                                              const char* field_name,
                                              lua_State* L) {
    if (!L) return {};

    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return {}; }
    int bps = lua_gettop(L);

    lua_pushstring(L, mesh_bp_id.c_str());
    lua_rawget(L, bps);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return {}; }
    int mbp = lua_gettop(L);

    lua_pushstring(L, "LODs");
    lua_rawget(L, mbp);
    if (!lua_istable(L, -1)) { lua_pop(L, 3); return {}; }
    int lods = lua_gettop(L);

    lua_rawgeti(L, lods, lod_index);
    if (!lua_istable(L, -1)) { lua_pop(L, 4); return {}; }
    int lod_table = lua_gettop(L);

    lua_pushstring(L, field_name);
    lua_rawget(L, lod_table);
    std::string result;
    if (lua_type(L, -1) == LUA_TSTRING) {
        result = lua_tostring(L, -1);
    }
    lua_pop(L, 5); // field + lod_table + lods + mbp + bps

    return result;
}

bool MeshCache::read_lod_flag(const std::string& mesh_bp_id, i32 lod_index,
                              const char* field_name, lua_State* L) {
    if (!L) return false;
    const int top = lua_gettop(L);
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    for (const char* key : {mesh_bp_id.c_str(), "LODs"}) {
        if (!lua_istable(L, -1)) break;
        lua_pushstring(L, key);
        lua_rawget(L, -2);
    }
    bool result = false;
    if (lua_gettop(L) == top + 3 && lua_istable(L, -1)) {
        lua_rawgeti(L, -1, lod_index);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, field_name);
            lua_rawget(L, -2);
            result = lua_toboolean(L, -1) != 0;
        }
    }
    lua_settop(L, top);
    return result;
}

std::optional<f32> MeshCache::read_last_lod_cutoff(const std::string& mesh_bp_id,
                                                   lua_State* L) {
    if (!L) return std::nullopt;
    // What a level without one has (RMeshBlueprintLOD, exe 0x0051eed0).
    constexpr f32 UNSTATED = 1000.0f;

    const int base = lua_gettop(L);
    const auto field = [&](const char* name) {
        lua_pushstring(L, name);
        lua_rawget(L, -2);
        return lua_istable(L, -1);
    };
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    std::optional<f32> last;
    if (lua_istable(L, -1) && field(mesh_bp_id.c_str())) {
        // The levels of a MeshBlueprint are at its top, and those of a prop under Mesh. Both
        // are tried.
        const int bp = lua_gettop(L);
        bool found = field("LODs");
        if (!found) {
            lua_settop(L, bp);
            found = field("Mesh") && field("LODs");
        }
        for (i32 i = 1; found; ++i) {
            lua_rawgeti(L, -1, i);
            if (!lua_istable(L, -1)) break;
            lua_pushstring(L, "LODCutoff");
            lua_rawget(L, -2);
            last = lua_isnumber(L, -1) ? static_cast<f32>(lua_tonumber(L, -1)) : UNSTATED;
            lua_pop(L, 2);
        }
    }
    lua_settop(L, base);
    return last;
}

f32 MeshCache::read_lod_cutoff(const std::string& mesh_bp_id, i32 lod_index,
                                lua_State* L) {
    if (!L) return 0.0f;

    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return 0.0f; }
    int bps = lua_gettop(L);

    lua_pushstring(L, mesh_bp_id.c_str());
    lua_rawget(L, bps);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return 0.0f; }
    int mbp = lua_gettop(L);

    lua_pushstring(L, "LODs");
    lua_rawget(L, mbp);
    if (!lua_istable(L, -1)) { lua_pop(L, 3); return 0.0f; }
    int lods_tbl = lua_gettop(L);

    lua_rawgeti(L, lods_tbl, lod_index);
    if (!lua_istable(L, -1)) { lua_pop(L, 4); return 0.0f; }
    int lod_table = lua_gettop(L);

    lua_pushstring(L, "LODCutoff");
    lua_rawget(L, lod_table);
    f32 cutoff = 0.0f;
    if (lua_isnumber(L, -1)) {
        cutoff = static_cast<f32>(lua_tonumber(L, -1));
    }
    lua_pop(L, 5); // cutoff + lod_table + lods_tbl + mbp + bps

    return cutoff;
}

std::string MeshCache::resolve_mesh_path_for_lod(const std::string& mesh_bp_id,
                                                  i32 lod_index, lua_State* L) {
    std::string mesh_name = read_lod_string_field(mesh_bp_id, lod_index, "MeshName", L);
    if (mesh_name.empty()) return {};

    // From the folder of the blueprint on.
    if (mesh_name[0] != '/') {
        auto slash = mesh_bp_id.rfind('/');
        if (slash != std::string::npos) {
            mesh_name = mesh_bp_id.substr(0, slash + 1) + mesh_name;
        }
    }
    return mesh_name;
}

std::string MeshCache::resolve_albedo_path_for_lod(const std::string& mesh_bp_id,
                                                    i32 lod_index, lua_State* L) {
    // The level's own.
    std::string name = read_lod_string_field(mesh_bp_id, lod_index, "AlbedoName", L);

    // The first level's, because many share them.
    if (name.empty() && lod_index != 1) {
        name = read_lod_string_field(mesh_bp_id, 1, "AlbedoName", L);
    }

    if (!name.empty()) {
        if (name[0] != '/') {
            auto slash = mesh_bp_id.rfind('/');
            if (slash != std::string::npos)
                name = mesh_bp_id.substr(0, slash + 1) + name;
        }
        return name;
    }

    // By name.
    std::string base = resolve_base_path(mesh_bp_id, L);
    if (!base.empty() && vfs_) {
        std::string path = base + "_Albedo.dds";
        if (vfs_->read_file(path)) return path;
    }
    return {};
}

std::string MeshCache::resolve_specteam_path_for_lod(const std::string& mesh_bp_id,
                                                      i32 lod_index, lua_State* L) {
    std::string name = read_lod_string_field(mesh_bp_id, lod_index, "SpecularName", L);

    if (name.empty() && lod_index != 1) {
        name = read_lod_string_field(mesh_bp_id, 1, "SpecularName", L);
    }

    if (!name.empty()) {
        if (name[0] != '/') {
            auto slash = mesh_bp_id.rfind('/');
            if (slash != std::string::npos)
                name = mesh_bp_id.substr(0, slash + 1) + name;
        }
        return name;
    }

    std::string base = resolve_base_path(mesh_bp_id, L);
    if (!base.empty() && vfs_) {
        std::string path = base + "_SpecTeam.dds";
        if (vfs_->read_file(path)) return path;
    }
    return {};
}

std::string MeshCache::resolve_normal_path_for_lod(const std::string& mesh_bp_id,
                                                    i32 lod_index, lua_State* L) {
    std::string name = read_lod_string_field(mesh_bp_id, lod_index, "NormalsName", L);

    if (name.empty() && lod_index != 1) {
        name = read_lod_string_field(mesh_bp_id, 1, "NormalsName", L);
    }

    if (!name.empty()) {
        if (name[0] != '/') {
            auto slash = mesh_bp_id.rfind('/');
            if (slash != std::string::npos)
                name = mesh_bp_id.substr(0, slash + 1) + name;
        }
        return name;
    }

    std::string base = resolve_base_path(mesh_bp_id, L);
    if (!base.empty() && vfs_) {
        std::string path = base + "_normalsTS.dds";
        if (vfs_->read_file(path)) return path;
        path = base + "_NormalsTS.dds";
        if (vfs_->read_file(path)) return path;
    }
    return {};
}

std::string MeshCache::resolve_secondary_path_for_lod(
    const std::string& mesh_bp_id, i32 lod_index, lua_State* L) {
    std::string name =
        read_lod_string_field(mesh_bp_id, lod_index, "SecondaryName", L);
    if (name.empty() && lod_index != 1)
        name = read_lod_string_field(mesh_bp_id, 1, "SecondaryName", L);
    if (name.empty()) return {};
    if (name[0] != '/') {
        const auto slash = mesh_bp_id.rfind('/');
        if (slash != std::string::npos)
            name = mesh_bp_id.substr(0, slash + 1) + name;
    }
    return name;
}

// -- With one level --

std::string MeshCache::resolve_mesh_path(const std::string& bp_id,
                                          lua_State* L) {
    // As BoneCache::resolve_mesh_path does it.
    if (!store_ || !L) return {};

    auto* entry = store_->find(bp_id);
    if (!entry) return {};

    store_->push_lua_table(*entry, L);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return {}; }
    int bp_table = lua_gettop(L);

    lua_pushstring(L, "Display");
    lua_rawget(L, bp_table);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return {}; }
    int display_table = lua_gettop(L);

    lua_pushstring(L, "MeshBlueprint");
    lua_rawget(L, display_table);
    if (!lua_isstring(L, -1)) { lua_pop(L, 3); return {}; }
    std::string mesh_bp_id = lua_tostring(L, -1);
    lua_pop(L, 3);

    if (mesh_bp_id.empty()) return {};

    // The keys are in small letters.
    to_lower(mesh_bp_id);

    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return {}; }
    int blueprints_table = lua_gettop(L);

    lua_pushstring(L, mesh_bp_id.c_str());
    lua_rawget(L, blueprints_table);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return {}; }
    int mesh_bp = lua_gettop(L);

    // 1. LODs[1].MeshName
    std::string mesh_name;
    lua_pushstring(L, "LODs");
    lua_rawget(L, mesh_bp);
    if (lua_istable(L, -1)) {
        int lods_table = lua_gettop(L);
        lua_rawgeti(L, lods_table, 1);
        if (lua_istable(L, -1)) {
            int lod1 = lua_gettop(L);
            lua_pushstring(L, "MeshName");
            lua_rawget(L, lod1);
            if (lua_isstring(L, -1)) {
                mesh_name = lua_tostring(L, -1);
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    if (!mesh_name.empty()) {
        lua_pop(L, 2);
        if (mesh_name[0] != '/') {
            auto slash = mesh_bp_id.rfind('/');
            if (slash != std::string::npos) {
                mesh_name = mesh_bp_id.substr(0, slash + 1) + mesh_name;
            }
        }
        return mesh_name;
    }

    // 2. by the BlueprintId
    lua_pushstring(L, "BlueprintId");
    lua_rawget(L, mesh_bp);
    std::string result;
    if (lua_isstring(L, -1)) {
        std::string bp_path = lua_tostring(L, -1);
        const std::string suffix = "_mesh";
        if (bp_path.size() > suffix.size() &&
            bp_path.compare(bp_path.size() - suffix.size(), suffix.size(),
                            suffix) == 0) {
            result = bp_path.substr(0, bp_path.size() - suffix.size()) +
                     "_lod0.scm";
        }
    }
    lua_pop(L, 3);
    return result;
}

std::string MeshCache::resolve_mesh_bp_id(const std::string& bp_id,
                                            lua_State* L) {
    if (!store_ || !L) return {};
    auto* entry = store_->find(bp_id);
    if (!entry) return {};
    store_->push_lua_table(*entry, L);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return {}; }
    int bp_table = lua_gettop(L);
    lua_pushstring(L, "Display");
    lua_rawget(L, bp_table);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return {}; }
    int display_table = lua_gettop(L);
    lua_pushstring(L, "MeshBlueprint");
    lua_rawget(L, display_table);
    std::string result;
    if (lua_type(L, -1) == LUA_TSTRING) {
        result = lua_tostring(L, -1);
        to_lower(result); // __blueprints keys are lowercased
    }
    lua_pop(L, 3);
    return result;
}

bool MeshCache::is_mesh_blueprint_id(const std::string& bp_id, lua_State* L) {
    if (!L) return false;

    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return false; }
    int bps = lua_gettop(L);

    lua_pushstring(L, bp_id.c_str());
    lua_rawget(L, bps);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return false; }
    int mbp = lua_gettop(L);

    bool result = false;

    // A mesh blueprint has LODs at its top.
    lua_pushstring(L, "LODs");
    lua_rawget(L, mbp);
    if (lua_istable(L, -1)) result = true;
    lua_pop(L, 1);

    // A projectile has them in Mesh.
    if (!result) {
        lua_pushstring(L, "Mesh");
        lua_rawget(L, mbp);
        if (lua_istable(L, -1)) {
            int mesh_tbl = lua_gettop(L);
            lua_pushstring(L, "LODs");
            lua_rawget(L, mesh_tbl);
            if (lua_istable(L, -1)) result = true;
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }

    // Or at least an id that ends in _mesh.
    if (!result) {
        lua_pushstring(L, "BlueprintId");
        lua_rawget(L, mbp);
        if (lua_isstring(L, -1)) {
            std::string id = lua_tostring(L, -1);
            const std::string suffix = "_mesh";
            if (id.size() > suffix.size() &&
                id.compare(id.size() - suffix.size(), suffix.size(), suffix) == 0) {
                result = true;
            }
        }
        lua_pop(L, 1);
    }

    lua_pop(L, 2); // mbp + bps
    return result;
}

bool MeshCache::has_lods(const std::string& mesh_bp_id, lua_State* L) {
    if (!L) return false;
    const int top = lua_gettop(L);
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    for (const char* key : {mesh_bp_id.c_str(), "LODs"}) {
        if (!lua_istable(L, -1)) break;
        lua_pushstring(L, key);
        lua_rawget(L, -2);
    }
    bool result = false;
    if (lua_gettop(L) == top + 3 && lua_istable(L, -1)) {
        lua_rawgeti(L, -1, 1);
        result = lua_istable(L, -1);
    }
    lua_settop(L, top);
    return result;
}

std::string MeshCache::resolve_mesh_bp_id_or_self(const std::string& bp_id,
                                                   lua_State* L) {
    // The mesh of a unit is its Display.MeshBlueprint, and a mesh's own id stays. In small
    // letters, because scripts give it as the file does.
    std::string normalized = bp_id;
    to_lower(normalized);
    std::string id = resolve_mesh_bp_id(normalized, L);
    if (id.empty() && is_mesh_blueprint_id(normalized, L)) id = normalized;
    return id;
}

std::string MeshCache::derive_base_path(const std::string& mesh_bp_id,
                                         const std::string& source) {
    // In osc::blueprints, because the simulation needs it, too.
    return blueprints::derive_mesh_base_path(mesh_bp_id, source);
}

std::string MeshCache::resolve_base_path(const std::string& mesh_bp_id,
                                          lua_State* L) {
    return derive_base_path(mesh_bp_id,
                            read_blueprint_string(mesh_bp_id, "Source", L));
}

std::string MeshCache::resolve_albedo_path(const std::string& bp_id,
                                            lua_State* L) {
    std::string mesh_bp_id = resolve_mesh_bp_id_or_self(bp_id, L);
    if (mesh_bp_id.empty()) return {};

    // 1. LODs[1].AlbedoName
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        int bps = lua_gettop(L);
        lua_pushstring(L, mesh_bp_id.c_str());
        lua_rawget(L, bps);
        if (lua_istable(L, -1)) {
            int mbp = lua_gettop(L);
            lua_pushstring(L, "LODs");
            lua_rawget(L, mbp);
            if (lua_istable(L, -1)) {
                int lods = lua_gettop(L);
                lua_rawgeti(L, lods, 1);
                if (lua_istable(L, -1)) {
                    int lod1 = lua_gettop(L);
                    lua_pushstring(L, "AlbedoName");
                    lua_rawget(L, lod1);
                    if (lua_type(L, -1) == LUA_TSTRING) {
                        std::string name = lua_tostring(L, -1);
                        lua_pop(L, 5); // AlbedoName+lod1+lods+mbp+bps
                        if (!name.empty()) {
                            if (name[0] != '/') {
                                auto slash = mesh_bp_id.rfind('/');
                                if (slash != std::string::npos)
                                    name = mesh_bp_id.substr(0, slash + 1) + name;
                            }
                            return name;
                        }
                    } else {
                        lua_pop(L, 1);
                    }
                }
                lua_pop(L, 1); // lod1 or rawgeti result
            }
            lua_pop(L, 1); // LODs
        }
        lua_pop(L, 1); // mbp
    }
    lua_pop(L, 1); // bps

    // 2. "/units/uel0001/uel0001_mesh" -> "/units/uel0001/uel0001_Albedo.dds"
    std::string base = resolve_base_path(mesh_bp_id, L);
    if (!base.empty()) {
        std::string path = base + "_Albedo.dds";
        if (vfs_ && vfs_->read_file(path)) return path;
    }

    return {};
}

std::string MeshCache::resolve_specteam_path(const std::string& bp_id,
                                              lua_State* L) {
    std::string mesh_bp_id = resolve_mesh_bp_id_or_self(bp_id, L);
    if (mesh_bp_id.empty()) return {};

    // 1. LODs[1].SpecularName
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        int bps = lua_gettop(L);
        lua_pushstring(L, mesh_bp_id.c_str());
        lua_rawget(L, bps);
        if (lua_istable(L, -1)) {
            int mbp = lua_gettop(L);
            lua_pushstring(L, "LODs");
            lua_rawget(L, mbp);
            if (lua_istable(L, -1)) {
                int lods = lua_gettop(L);
                lua_rawgeti(L, lods, 1);
                if (lua_istable(L, -1)) {
                    int lod1 = lua_gettop(L);
                    lua_pushstring(L, "SpecularName");
                    lua_rawget(L, lod1);
                    if (lua_type(L, -1) == LUA_TSTRING) {
                        std::string name = lua_tostring(L, -1);
                        lua_pop(L, 5);
                        if (!name.empty()) {
                            if (name[0] != '/') {
                                auto slash = mesh_bp_id.rfind('/');
                                if (slash != std::string::npos)
                                    name = mesh_bp_id.substr(0, slash + 1) + name;
                            }
                            return name;
                        }
                    } else {
                        lua_pop(L, 1);
                    }
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    // 2. "/units/uel0001/uel0001_mesh" -> "/units/uel0001/uel0001_SpecTeam.dds"
    std::string base = resolve_base_path(mesh_bp_id, L);
    if (!base.empty() && vfs_) {
        std::string path = base + "_SpecTeam.dds";
        if (vfs_->read_file(path)) return path;
    }

    return {};
}

std::string MeshCache::resolve_normal_path(const std::string& bp_id,
                                            lua_State* L) {
    std::string mesh_bp_id = resolve_mesh_bp_id_or_self(bp_id, L);
    if (mesh_bp_id.empty()) return {};

    // 1. LODs[1].NormalsName
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        int bps = lua_gettop(L);
        lua_pushstring(L, mesh_bp_id.c_str());
        lua_rawget(L, bps);
        if (lua_istable(L, -1)) {
            int mbp = lua_gettop(L);
            lua_pushstring(L, "LODs");
            lua_rawget(L, mbp);
            if (lua_istable(L, -1)) {
                int lods = lua_gettop(L);
                lua_rawgeti(L, lods, 1);
                if (lua_istable(L, -1)) {
                    int lod1 = lua_gettop(L);
                    lua_pushstring(L, "NormalsName");
                    lua_rawget(L, lod1);
                    if (lua_type(L, -1) == LUA_TSTRING) {
                        std::string name = lua_tostring(L, -1);
                        lua_pop(L, 5);
                        if (!name.empty()) {
                            if (name[0] != '/') {
                                auto slash = mesh_bp_id.rfind('/');
                                if (slash != std::string::npos)
                                    name = mesh_bp_id.substr(0, slash + 1) + name;
                            }
                            return name;
                        }
                    } else {
                        lua_pop(L, 1);
                    }
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    // 2. by name, mostly _normalsTS.dds
    std::string base = resolve_base_path(mesh_bp_id, L);
    if (!base.empty() && vfs_) {
        std::string path = base + "_normalsTS.dds";
        if (vfs_->read_file(path)) return path;
        // Or with a capital.
        path = base + "_NormalsTS.dds";
        if (vfs_->read_file(path)) return path;
    }

    return {};
}

f32 MeshCache::resolve_uniform_scale(const std::string& bp_id,
                                      lua_State* L) {
    if (!store_ || !L) return 1.0f;

    // Display.UniformScale of a unit, or the UniformScale of a mesh blueprint itself, which the
    // frame around the map needs. A 0 that is written there is a size (exe 0x007008bf,
    // 0x006a2400): what stands on a map only to blow sand or snow has a stand-in for a mesh,
    // which nobody is to see.
    auto read_scale = [&](const blueprints::BlueprintEntry* entry) -> std::optional<f32> {
        if (!entry) return {};
        store_->push_lua_table(*entry, L);
        if (!lua_istable(L, -1)) { lua_pop(L, 1); return {}; }
        int bp_table = lua_gettop(L);
        lua_pushstring(L, "Display");
        lua_rawget(L, bp_table);
        std::optional<f32> scale;
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "UniformScale");
            lua_rawget(L, -2);
            if (lua_isnumber(L, -1))
                scale = static_cast<f32>(lua_tonumber(L, -1));
            lua_pop(L, 1);
        }
        lua_pop(L, 1); // Display or nil
        if (!scale) {
            lua_pushstring(L, "UniformScale");
            lua_rawget(L, bp_table);
            if (lua_isnumber(L, -1))
                scale = static_cast<f32>(lua_tonumber(L, -1));
            lua_pop(L, 1);
        }
        lua_pop(L, 1); // blueprint
        return scale;
    };

    auto scale = read_scale(store_->find(bp_id));
    if (!scale) {
        // A mesh has no Display, so the unit that it belongs to is found by name, "<unit>_mesh"
        // and "<unit>_mesh_build", and anything else is 1.0. Not "<unit>_mesh_wreck": the
        // script has set the scale of a wreck already, and it would count twice. For an entity
        // ask render_uniform_scale().
        std::string base = derive_base_path(bp_id, /*source=*/{});
        if (!base.empty()) {
            auto slash = base.rfind('/');
            std::string unit_id = (slash != std::string::npos)
                                      ? base.substr(slash + 1) : base;
            scale = read_scale(store_->find(unit_id));
        }
    }

    return scale.value_or(1.0f);
}

f32 MeshCache::entity_uniform_scale(const std::string& entity_bp_id,
                                     lua_State* L) {
    if (!store_ || !L || entity_bp_id.empty()) return 1.0f;

    auto it = entity_scale_cache_.find(entity_bp_id);
    if (it != entity_scale_cache_.end()) return it->second;

    // From the entity's own blueprint, as in retail. Without one it is 1.0.
    f32 scale = 1.0f;
    if (const auto* entry = store_->find(entity_bp_id)) {
        store_->push_lua_table(*entry, L);
        if (lua_istable(L, -1)) {
            int bp_table = lua_gettop(L);
            lua_pushstring(L, "Display");
            lua_rawget(L, bp_table);
            if (lua_istable(L, -1)) {
                int display_table = lua_gettop(L);
                lua_pushstring(L, "UniformScale");
                lua_rawget(L, display_table);
                if (lua_isnumber(L, -1))
                    scale = static_cast<f32>(lua_tonumber(L, -1));
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }

    entity_scale_cache_.emplace(entity_bp_id, scale);
    return scale;
}

f32 MeshCache::render_uniform_scale(const std::string& entity_bp_id,
                                     const std::string& mesh_override_id,
                                     f32 mesh_scale, lua_State* L) {
    // Its own mesh, and the scale was read when that was loaded. Nearly always so.
    if (mesh_override_id.empty()) return mesh_scale;

    // Another mesh (SetMesh) does not change the scale.
    return entity_uniform_scale(entity_bp_id, L);
}

// -- The end --

void MeshCache::destroy(VkDevice device, VmaAllocator allocator) {
    for (auto& [id, lod_set] : lod_cache_) {
        for (auto& entry : lod_set.lods) {
            if (entry.mesh.vertex_buf.buffer)
                vmaDestroyBuffer(allocator, entry.mesh.vertex_buf.buffer,
                                 entry.mesh.vertex_buf.allocation);
            if (entry.mesh.index_buf.buffer)
                vmaDestroyBuffer(allocator, entry.mesh.index_buf.buffer,
                                 entry.mesh.index_buf.allocation);
        }
    }
    lod_cache_.clear();
    last_cutoffs_.clear();
    failed_.clear();
}

} // namespace osc::renderer
