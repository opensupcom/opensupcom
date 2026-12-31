#include "sim/bone_cache.hpp"
#include "sim/scm_parser.hpp"
#include "blueprints/blueprint_store.hpp"
#include "blueprints/mesh_paths.hpp"
#include "core/maths.h"
#include "vfs/virtual_file_system.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

extern "C" {
#include "lua.h"
}

namespace osc::sim {

BoneCache::BoneCache(vfs::VirtualFileSystem* vfs,
                     blueprints::BlueprintStore* store)
    : vfs_(vfs), store_(store) {
    fallback_ = std::make_unique<BoneData>();
    BoneInfo root;
    root.name = "root";
    root.parent_index = -1;
    fallback_->bones.push_back(std::move(root));
    fallback_->name_to_index["root"] = 0;
}

const BoneData* BoneCache::get(const std::string& own_id, lua_State* L,
                                const std::string& mesh_override) {
    // No blueprint id has a blank in it.
    const std::string blueprint_id =
        mesh_override.empty() ? own_id : own_id + " " + mesh_override;

    auto it = cache_.find(blueprint_id);
    if (it != cache_.end()) return it->second.get();

    if (failed_.count(blueprint_id)) return fallback_.get();

    std::string mesh_path = resolve_mesh_path(
        mesh_override.empty() ? resolve_mesh_blueprint(own_id, L) : mesh_override, L);
    if (mesh_path.empty()) {
        spdlog::debug("BoneCache: no mesh path for '{}'", blueprint_id);
        failed_.insert(blueprint_id);
        return fallback_.get();
    }

    auto file_data = vfs_->read_file(mesh_path);
    if (!file_data) {
        spdlog::debug("BoneCache: VFS read failed for '{}'", mesh_path);
        failed_.insert(blueprint_id);
        return fallback_.get();
    }

    auto bone_data = parse_scm_bones(*file_data, mesh_path);
    if (!bone_data) {
        spdlog::debug("BoneCache: SCM parse failed for '{}'", mesh_path);
        failed_.insert(blueprint_id);
        return fallback_.get();
    }

    // Bones are in the model's units and have to be scaled as the mesh is.
    bone_data->model_scale = resolve_model_scale(own_id, L);

    if (const auto mesh = parse_scm_mesh(*file_data, mesh_path);
        mesh && !mesh->vertices.empty()) {
        const auto& first = mesh->vertices.front();
        bone_data->mesh_min = bone_data->mesh_max = {first.px, first.py, first.pz};
        for (const auto& v : mesh->vertices) {
            auto& lo = bone_data->mesh_min;
            auto& hi = bone_data->mesh_max;
            lo.x = std::min(lo.x, v.px); hi.x = std::max(hi.x, v.px);
            lo.y = std::min(lo.y, v.py); hi.y = std::max(hi.y, v.py);
            lo.z = std::min(lo.z, v.pz); hi.z = std::max(hi.z, v.pz);
        }
        bone_data->has_mesh_bounds = true;
        const auto &lo = bone_data->mesh_min, &hi = bone_data->mesh_max;
        largest_reach_ = std::max(
            largest_reach_,
            bone_data->model_scale * maths::length(std::max(-lo.x, hi.x), std::max(-lo.y, hi.y),
                                                std::max(-lo.z, hi.z)));
    }

    spdlog::debug("BoneCache: loaded {} bones for '{}' from '{}' (scale {:.3f})",
                   bone_data->bone_count(), blueprint_id, mesh_path,
                   bone_data->model_scale);

    auto ptr = std::make_unique<BoneData>(std::move(*bone_data));
    auto* raw = ptr.get();
    cache_[blueprint_id] = std::move(ptr);
    return raw;
}

f32 BoneCache::resolve_model_scale(const std::string& bp_id, lua_State* L) {
    if (!store_ || !L) return 1.0f;
    auto* entry = store_->find(bp_id);
    if (!entry) return 1.0f;

    store_->push_lua_table(*entry, L);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return 1.0f; }
    const int bp_table = lua_gettop(L);

    lua_pushstring(L, "Display");
    lua_rawget(L, bp_table);
    f32 scale = 1.0f;
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "UniformScale");
        lua_rawget(L, -2);
        // Nought is a size too, of what is not to be seen: MeshCache reads it so.
        if (lua_isnumber(L, -1)) scale = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
    }
    lua_pop(L, 2); // Display + bp_table
    return scale;
}

std::string BoneCache::resolve_mesh_blueprint(const std::string& bp_id,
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
    if (!lua_isstring(L, -1)) { lua_pop(L, 3); return {}; }
    std::string mesh_bp_id = lua_tostring(L, -1);
    lua_pop(L, 3); // MeshBlueprint + Display + bp_table
    return mesh_bp_id;
}

std::string BoneCache::resolve_mesh_path(std::string mesh_bp_id, lua_State* L) {
    if (!L || mesh_bp_id.empty()) return {};

    // The keys of __blueprints are in lower case.
    std::transform(mesh_bp_id.begin(), mesh_bp_id.end(), mesh_bp_id.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return {}; }
    int blueprints_table = lua_gettop(L);

    lua_pushstring(L, mesh_bp_id.c_str());
    lua_rawget(L, blueprints_table);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return {}; }
    int mesh_bp = lua_gettop(L);

    // A _mesh.bp of its own names the file in LODs[1].MeshName.
    std::string mesh_name;
    lua_pushstring(L, "LODs");
    lua_rawget(L, mesh_bp);
    if (lua_istable(L, -1)) {
        int lods_table = lua_gettop(L);
        lua_rawgeti(L, lods_table, 1); // LODs[1]
        if (lua_istable(L, -1)) {
            int lod1 = lua_gettop(L);
            lua_pushstring(L, "MeshName");
            lua_rawget(L, lod1);
            if (lua_isstring(L, -1)) {
                mesh_name = lua_tostring(L, -1);
            }
            lua_pop(L, 1); // MeshName
        }
        lua_pop(L, 1); // LODs[1]
    }
    lua_pop(L, 1); // LODs

    if (!mesh_name.empty()) {
        lua_pop(L, 2); // mesh_bp + __blueprints
        // MeshName may be relative (e.g. "uel0001_lod0.scm")
        if (mesh_name[0] != '/') {
            auto slash = mesh_bp_id.rfind('/');
            if (slash != std::string::npos) {
                mesh_name = mesh_bp_id.substr(0, slash + 1) + mesh_name;
            }
        }
        return mesh_name;
    }

    // Without a name it comes from Source, not from the id: Blueprints.lua makes the meshes of
    // wrecks by copying, which changes the id and keeps the Source.
    std::string source;
    lua_pushstring(L, "Source");
    lua_rawget(L, mesh_bp);
    if (lua_isstring(L, -1)) source = lua_tostring(L, -1);
    lua_pop(L, 1);

    std::string bp_path;
    lua_pushstring(L, "BlueprintId");
    lua_rawget(L, mesh_bp);
    if (lua_isstring(L, -1)) bp_path = lua_tostring(L, -1);
    lua_pop(L, 3); // BlueprintId + mesh_bp + __blueprints

    const std::string base =
        blueprints::derive_mesh_base_path(bp_path, source);
    return base.empty() ? std::string{} : base + "_lod0.scm";
}

} // namespace osc::sim
