#pragma once
#include "renderer/mesh_cache.hpp"
#include "sim/scm_parser.hpp"
#include <functional>
#include <map>
#include <optional>

namespace osc::sim { class Unit; }
namespace osc::diagnostics {
struct MeshExtentSample {
    u32 vertices = 0, hidden = 0, invalid_bones = 0, below = 0;
    f32 min_clearance = 0, root_clearance = 0;
    Vector3 lowest_point{};
    std::string path, shader;
};

// How large a unit is at the end of a tick, by the corners of its finest mesh, as the shader
// places them: bones, hidden ones, scale, turn and Seraphim's growing. It only reads.
MeshExtentSample measure_mesh_extent(const sim::Unit& unit, const sim::SCMMesh& mesh,
    f32 uniform_scale, f32 local_growth,
    const std::function<f32(f32, f32)>& terrain_height);

class MeshExtentProbe {
public:
    MeshExtentProbe(vfs::VirtualFileSystem& vfs, blueprints::BlueprintStore& store,
                    lua_State* L);
    std::optional<MeshExtentSample> sample(const sim::Unit& unit,
        const std::function<f32(f32, f32)>& terrain_height);
private:
    vfs::VirtualFileSystem& vfs_;
    lua_State* L_;
    renderer::MeshCache resolver_;
    std::map<std::string, renderer::MeshCache::ProbeSource> sources_;
    std::map<std::string, std::optional<sim::SCMMesh>> meshes_;
};
} // namespace osc::diagnostics
