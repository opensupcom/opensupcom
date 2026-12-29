#pragma once

#include "sim/bone_data.hpp"

#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>

struct lua_State;

namespace osc::vfs {
class VirtualFileSystem;
}

namespace osc::blueprints {
class BlueprintStore;
}

namespace osc::sim {

class BoneCache {
public:
    BoneCache(vfs::VirtualFileSystem* vfs, blueprints::BlueprintStore* store);

    /// One bone at the origin if there is no mesh. `mesh_override` is what a script gave it
    /// with SetMesh (every wreck has one); the scale stays that of its own blueprint.
    const BoneData* get(const std::string& blueprint_id, lua_State* L,
                        const std::string& mesh_override = {});

    /// One of the same files for another Lua state, whose own store this must be: a
    /// store knows its blueprints by their numbers in one state.
    std::unique_ptr<BoneCache> for_state_of(blueprints::BlueprintStore& store) const {
        return std::make_unique<BoneCache>(vfs_, &store);
    }

    /// How far from its origin any mesh asked for so far reaches, in ogrids.
    f32 largest_reach() const { return largest_reach_; }

private:
    /// The mesh blueprint a unit or prop blueprint names: Display.MeshBlueprint.
    std::string resolve_mesh_blueprint(const std::string& bp_id, lua_State* L);
    /// Its .scm: __blueprints[meshId].LODs[1].MeshName, or from its Source.
    std::string resolve_mesh_path(std::string mesh_bp_id, lua_State* L);

    /// Display.UniformScale, from model units to ogrids; 1.0 if absent.
    f32 resolve_model_scale(const std::string& bp_id, lua_State* L);

    vfs::VirtualFileSystem* vfs_;
    blueprints::BlueprintStore* store_;
    std::unordered_map<std::string, std::unique_ptr<BoneData>> cache_;
    std::unordered_set<std::string> failed_; // IDs that failed to load
    std::unique_ptr<BoneData> fallback_;     // single "root" bone at origin
    f32 largest_reach_ = 0;
};

} // namespace osc::sim
