#include "diagnostics/mesh_extent_probe.hpp"
#include "renderer/render_transform.hpp"
#include "sim/unit.hpp"
#include "vfs/virtual_file_system.hpp"
#include <algorithm>
#include <limits>

namespace osc::diagnostics {
namespace {
Vector3 point(const f32* m, Vector3 p) {
    return {m[0]*p.x+m[4]*p.y+m[8]*p.z+m[12],
            m[1]*p.x+m[5]*p.y+m[9]*p.z+m[13],
            m[2]*p.x+m[6]*p.y+m[10]*p.z+m[14]};
}
}
MeshExtentSample measure_mesh_extent(const sim::Unit& unit, const sim::SCMMesh& mesh,
    f32 uniform_scale, f32 local_growth,
    const std::function<f32(f32, f32)>& height) {
    MeshExtentSample result;
    const auto root = unit.position();
    result.root_clearance = root.y - height(root.x, root.z);
    result.min_clearance = std::numeric_limits<f32>::infinity();
    f32 model[16];
    renderer::build_render_model_matrix(model, {root, unit.orientation()},
        unit.scale_x()*uniform_scale, unit.scale_y()*uniform_scale, unit.scale_z()*uniform_scale);
    const auto& palette = unit.animated_bone_matrices();
    for (const auto& vertex : mesh.vertices) {
        const auto bone = vertex.bone_indices[0]; // NOT an equal four-slot blend
        if (!palette.empty() && unit.is_bone_hidden(bone)) { ++result.hidden; continue; }
        if (!palette.empty() && bone >= palette.size()) { ++result.invalid_bones; continue; }
        Vector3 p{vertex.px*local_growth, vertex.py*local_growth, vertex.pz*local_growth};
        if (!palette.empty()) p = point(palette[bone].data(), p);
        p = point(model, p);
        const float clearance = p.y - height(p.x, p.z);
        if (clearance < result.min_clearance) {
            result.min_clearance = clearance;
            result.lowest_point = p;
        }
        ++result.vertices;
        if (clearance < -0.05f) ++result.below;
    }
    return result;
}

MeshExtentProbe::MeshExtentProbe(vfs::VirtualFileSystem& vfs,
    blueprints::BlueprintStore& store, lua_State* L) : vfs_(vfs), L_(L) {
    resolver_.init(VK_NULL_HANDLE, nullptr, VK_NULL_HANDLE, VK_NULL_HANDLE, &vfs, &store);
}

std::optional<MeshExtentSample> MeshExtentProbe::sample(const sim::Unit& unit,
    const std::function<f32(f32, f32)>& height) {
    const auto load = [&](const std::string& id) -> std::pair<const sim::SCMMesh*, renderer::MeshCache::ProbeSource> {
        if (!sources_.contains(id)) sources_[id] = resolver_.probe_source(id, L_);
        const auto source = sources_.at(id);
        if (!meshes_.contains(source.path)) {
            const auto bytes = vfs_.read_file(source.path);
            meshes_[source.path] = bytes ? sim::parse_scm_mesh(*bytes) : std::nullopt;
        }
        const auto& mesh = meshes_.at(source.path);
        return {mesh ? &*mesh : nullptr, source};
    };
    auto [mesh, source] = load(unit.mesh_override().empty() ? unit.blueprint_id() : unit.mesh_override());
    if (!mesh && !unit.mesh_override().empty()) {
        auto fallback = load(unit.blueprint_id());
        mesh = fallback.first; source = fallback.second;
    }
    if (!mesh) return std::nullopt;
    const auto scale = resolver_.render_uniform_scale(unit.blueprint_id(), unit.mesh_override(),
                                                     source.uniform_scale, L_);
    const auto* technique = blueprints::find_technique(source.shader);
    const f32 growth = technique && technique->material == blueprints::MeshMaterial::SeraphimBuild
        ? .25f + std::clamp(unit.fraction_complete(), 0.f, 1.f)*.75f : 1.f;
    auto result = measure_mesh_extent(unit, *mesh, scale, growth, height);
    result.path = source.path; result.shader = source.shader;
    return result;
}
} // namespace osc::diagnostics
