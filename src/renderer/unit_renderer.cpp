#include "renderer/unit_renderer.hpp"
#include "renderer/army_colors.hpp"
#include "renderer/entity_presentation.hpp"
#include "renderer/camera.hpp"
#include "renderer/texture_cache.hpp"
#include "renderer/strategic_icon_renderer.hpp"
#include "renderer/render_transform.hpp"
#include "renderer/vk_types.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/entity.hpp"
#include "sim/bone_data.hpp"
#include "sim/prop.hpp"
#include "sim/shield.hpp"
#include "map/visibility_grid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdlib>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>
#include <set>
#include <unordered_set>

namespace osc::renderer {

void sort_mesh_draw_groups_for_submission(
    std::vector<MeshDrawGroup>& groups) {
    std::stable_sort(groups.begin(), groups.end(),
                     [](const MeshDrawGroup& lhs,
                        const MeshDrawGroup& rhs) {
        const f32 left = lhs.mesh ? lhs.mesh->sort_order : 0.0f;
        const f32 right = rhs.mesh ? rhs.mesh->sort_order : 0.0f;
        // The original's key (exe 0x007e0c10): what is no unit comes first, so the wireframe of
        // a building lies on the cube around it.
        return left != right ? left < right : lhs.of_units < rhs.of_units;
    });
}

bool is_world_mesh_presentation(const sim::Entity& entity) {
    // By the mesh that the scripts have set, and not by the shield's is_on, which shield.lua
    // does not use.
    return !entity.destroyed() && !entity.mesh_override().empty();
}

RenderTransform world_mesh_presentation_transform(
    const sim::Entity& entity, const sim::SimState& state,
    const RenderTransformInterpolator* transforms) {
    RenderTransform result = transforms
        ? transforms->transform(entity)
        : RenderTransform{entity.position(), entity.orientation()};
    if (entity.is_prop()) {
        // A wreck that got its unit's place with its pose is seen there, until it moves.
        const auto* pose = static_cast<const sim::Prop&>(entity).copied_pose();
        if (pose && pose->unit_place && entity.position() == pose->prop_place.position &&
            entity.orientation() == pose->prop_place.orientation)
            return {pose->unit_place->position, pose->unit_place->orientation};
    }
    if (entity.parent_entity_id() == 0) return result;

    const auto* parent = state.entity_registry().find(entity.parent_entity_id());
    if (!parent || parent->destroyed()) return result;
    // As the simulation has it (sim::attached_place), on the parent as it is drawn.
    if (!transforms) {
        const auto at = sim::attached_place(*parent, entity);
        return {at.position, at.orientation};
    }
    const BoneFrame bone = transforms->bone_frame(*parent, entity.parent_bone());
    const auto& [x, y, z] = bone.axes;
    const f32 rows[9] = {x.x, y.x, z.x, x.y, y.y, z.y, x.z, y.z, z.z};
    result.orientation = sim::rot_matrix_to_quat(rows);
    const Vector3 offset = sim::quat_rotate(result.orientation, entity.parent_offset());
    result.position = {bone.position.x + offset.x, bone.position.y + offset.y,
                       bone.position.z + offset.z};
    return result;
}

// A place and a normal
struct CubeVertex {
    f32 x, y, z;
    f32 nx, ny, nz;
};

/// OSC_RENDER_NO_PROP_POLICY=1, for comparing: props are then not chosen by their distance, and
/// their last LODCutoff does not count. Read once.
static bool prop_policy_disabled() {
    static const bool off = [] {
        const char* v = std::getenv("OSC_RENDER_NO_PROP_POLICY");
        return v && v[0] && v[0] != '0';
    }();
    return off;
}

/// What is no army's, a prop, keeps the colours of its texture.
constexpr f32 kNobodys = 1.0f;

static f32 army_alpha(f32 fraction_complete) { return fraction_complete < 1.0f ? 0.4f : 1.0f; }

void set_instance_state(MeshInstance& instance, const GPUMesh& mesh,
                        f32 fraction_complete, f32 health) {
    const f32 complete = std::clamp(fraction_complete, 0.0f, 1.0f);
    switch (mesh.parameter) {
    case blueprints::ParamRouting::FractionComplete:
        instance.material_parameter = complete;
        break;
    case blueprints::ParamRouting::Health:
        instance.material_parameter = std::clamp(health, 0.0f, 1.0f);
        break;
    default:
        // Only Lua's WorldMesh setters write the other three; the instance starts them at 0
        // (exe 0x007e3f01).
        instance.material_parameter = 0.0f;
        break;
    }
    // The shader gets it twice, in TEXCOORD7 as well.
    instance.color_lookup = instance.material_parameter;
    // The shaders of real materials know by the parameter how far a unit is built. Only the
    // general one gets a fixed 40%.
    instance.a = mesh.material == blueprints::MeshMaterial::Generic &&
                         complete < 1.0f
                     ? 0.4f
                     : 1.0f;
}

void UnitRenderer::build(VkDevice device, VmaAllocator allocator,
                         VkCommandPool cmd_pool, VkQueue queue) {
    // A cube of 1, in the middle over its foot
    static const CubeVertex cube_verts[] = {
        // -Z
        {-0.5f, 0, -0.5f,  0, 0, -1}, { 0.5f, 0, -0.5f,  0, 0, -1},
        { 0.5f, 1, -0.5f,  0, 0, -1}, {-0.5f, 1, -0.5f,  0, 0, -1},
        // +Z
        { 0.5f, 0,  0.5f,  0, 0,  1}, {-0.5f, 0,  0.5f,  0, 0,  1},
        {-0.5f, 1,  0.5f,  0, 0,  1}, { 0.5f, 1,  0.5f,  0, 0,  1},
        // -X
        {-0.5f, 0,  0.5f, -1, 0,  0}, {-0.5f, 0, -0.5f, -1, 0,  0},
        {-0.5f, 1, -0.5f, -1, 0,  0}, {-0.5f, 1,  0.5f, -1, 0,  0},
        // +X
        { 0.5f, 0, -0.5f,  1, 0,  0}, { 0.5f, 0,  0.5f,  1, 0,  0},
        { 0.5f, 1,  0.5f,  1, 0,  0}, { 0.5f, 1, -0.5f,  1, 0,  0},
        // +Y
        {-0.5f, 1, -0.5f,  0, 1,  0}, { 0.5f, 1, -0.5f,  0, 1,  0},
        { 0.5f, 1,  0.5f,  0, 1,  0}, {-0.5f, 1,  0.5f,  0, 1,  0},
        // -Y
        {-0.5f, 0,  0.5f,  0, -1, 0}, { 0.5f, 0,  0.5f,  0, -1, 0},
        { 0.5f, 0, -0.5f,  0, -1, 0}, {-0.5f, 0, -0.5f,  0, -1, 0},
    };

    static const u32 cube_indices[] = {
        0,1,2, 2,3,0,       // front
        4,5,6, 6,7,4,       // back
        8,9,10, 10,11,8,    // left
        12,13,14, 14,15,12, // right
        16,17,18, 18,19,16, // top
        20,21,22, 22,23,20, // bottom
    };

    cube_verts_ = upload_buffer(device, allocator, cmd_pool, queue,
                                cube_verts, sizeof(cube_verts),
                                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    cube_indices_ = upload_buffer(device, allocator, cmd_pool, queue,
                                  cube_indices, sizeof(cube_indices),
                                  VK_BUFFER_USAGE_INDEX_BUFFER_BIT);

    // The processor writes these directly.
    auto create_instance_buf = [&](AllocatedBuffer& buf, void*& mapped,
                                    VkDeviceSize elem_size, u32 capacity) {
        VkBufferCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        ci.size = static_cast<VkDeviceSize>(capacity) * elem_size;
        ci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;

        VmaAllocationCreateInfo alloc_ci{};
        alloc_ci.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
        alloc_ci.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT |
                         VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
        alloc_ci.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

        VmaAllocationInfo info{};
        vmaCreateBuffer(allocator, &ci, &alloc_ci,
                        &buf.buffer, &buf.allocation, &info);
        mapped = info.pMappedData;
    };

    for (u32 i = 0; i < FRAMES_IN_FLIGHT; i++) {
        create_instance_buf(cube_instance_buf_[i], cube_instance_mapped_[i],
                            sizeof(CubeInstance), MAX_INSTANCES);
        // Units and props together. Props have no bones, so this is larger than what follows.
        create_instance_buf(mesh_instance_buf_[i], mesh_instance_mapped_[i],
                            sizeof(MeshInstance), MAX_MESH_INSTANCES);
    }

    // The bones, for the shader
    {
        VkBufferCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        // 8192 * 64 * 64 bytes, 32 MB.
        ci.size = static_cast<VkDeviceSize>(MAX_INSTANCES) *
                  MAX_BONES_PER_UNIT * sizeof(f32) * 16;
        ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;

        VmaAllocationCreateInfo alloc_ci{};
        alloc_ci.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
        alloc_ci.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT |
                         VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
        alloc_ci.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

        for (u32 i = 0; i < FRAMES_IN_FLIGHT; i++) {
            VmaAllocationInfo info{};
            vmaCreateBuffer(allocator, &ci, &alloc_ci,
                            &bone_ssbo_[i].buffer, &bone_ssbo_[i].allocation,
                            &info);
            bone_ssbo_mapped_[i] = info.pMappedData;
        }
    }
}

namespace {
/// The files of the pictures a mesh is drawn with; one it has none for is empty.
std::array<const std::string*, 5> textures_of(const GPUMesh& mesh) {
    return {&mesh.texture_path, &mesh.specteam_path, &mesh.normal_path, &mesh.lookup_path,
            &mesh.secondary_path};
}
} // namespace

bool UnitRenderer::bind_textures(MeshDrawGroup& group, TextureCache* cache) {
    if (!cache) return true;
    const auto files = textures_of(*group.mesh);
    // What mesh.fx shows without the picture: white, no team colour, flat, white, white.
    const std::array<std::pair<VkDescriptorSet*, VkDescriptorSet>, 5> bound{{
        {&group.texture_ds, cache->fallback_descriptor()},
        {&group.specteam_ds, cache->specteam_fallback_descriptor()},
        {&group.normal_ds, cache->normal_fallback_descriptor()},
        {&group.lookup_ds, cache->fallback_descriptor()},
        {&group.secondary_ds, cache->fallback_descriptor()}}};
    bool all_here = true;
    for (size_t i = 0; i < files.size(); ++i) {
        const auto* texture = files[i]->empty() ? nullptr : cache->get(*files[i]);
        *bound[i].first = texture ? texture->descriptor_set : bound[i].second;
        all_here &= texture || !cache->on_its_way(*files[i]);
    }
    texture_waits_.held_back += !all_here;
    return all_here;
}

void UnitRenderer::push_group(const MeshDrawGroup& group, const TextureCache* cache) {
    if (cache)
        for (const auto* file : textures_of(*group.mesh))
            texture_waits_.stand_ins += cache->on_its_way(*file);
    mesh_groups_.push_back(group);
}

u32 UnitRenderer::instances_used() const {
    u32 end = 0; // a group that waits for its pictures leaves its instances behind
    for (const auto& group : mesh_groups_)
        end = std::max(end, group.instance_offset + group.instance_count);
    return end;
}

void UnitRenderer::preload_meshes(const sim::SimState& sim, MeshCache& mesh_cache,
                                  TextureCache& tex_cache, lua_State* L) {
    texture_waits_ = {};
    // A new match uses the same ids again.
    mesh_birth_ticks_.clear();

    std::set<std::string> bp_ids;
    sim.entity_registry().for_each([&](const sim::Entity& entity) {
        if ((entity.is_unit() || entity.is_prop() || entity.is_projectile()) && !entity.destroyed() &&
            !entity.blueprint_id().empty()) {
            bp_ids.insert(entity.blueprint_id());
        }
        if (is_world_mesh_presentation(entity))
            bp_ids.insert(entity.mesh_override());
    });

    const auto now = [] { return std::chrono::steady_clock::now(); };
    const auto ms = [](auto from, auto to) {
        return std::chrono::duration<f32, std::milli>(to - from).count();
    };
    const auto begun = now();
    u32 loaded = 0, failed = 0;
    for (auto& id : bp_ids) {
        if (mesh_cache.get(id, L))
            loaded++;
        else
            failed++;
    }

    // Every tree of the map with its pictures: whoever scrolls over it sees them all in the
    // first minute.
    constexpr size_t AT_ONCE = 32; // files read at a time, each by a thread of its own
    const auto meshes_read = now();
    const size_t textures_before = tex_cache.texture_count();
    size_t asked = 0;
    for (const auto& id : bp_ids) {
        const auto* set = mesh_cache.get_lod_set(id);
        if (!set) continue;
        for (const auto& lod : set->lods)
            for (const auto* file : textures_of(lod.mesh)) {
                if (file->empty() || tex_cache.get(*file) || !tex_cache.on_its_way(*file)) continue;
                if (++asked % AT_ONCE == 0) tex_cache.finish_loads();
            }
    }
    tex_cache.finish_loads();

    spdlog::info("MeshCache: preloaded {} unique blueprints ({} loaded, {} failed), "
                 "in {:.0f} ms, and their {} textures in {:.0f} ms",
                 bp_ids.size(), loaded, failed, ms(begun, meshes_read),
                 tex_cache.texture_count() - textures_before, ms(meshes_read, now()));
}

bool fow_should_draw(const map::VisibilityGrid* vis, u32 player_army,
                     f32 wx, f32 wz, bool own_or_ally, bool is_prop,
                     bool has_intel) {
    if (!vis) return true;          // fog of war off — draw everything
    if (own_or_ally) return true;   // never hide your own or an ally's units
    if (is_prop) return vis->ever_seen(wx, wz, player_army);
    return has_intel;
}

bool stowed(const sim::SimState& sim, const sim::Unit& unit, bool own_or_ally) {
    if (!unit.carried()) return false;
    if (!own_or_ally) return unit.is_air_unit();
    const auto* by = sim.entity_registry().find(
        unit.transport_id() ? unit.transport_id() : unit.parent_entity_id());
    return by && by->has_category("CARRIER");
}

void UnitRenderer::update(const sim::SimState& sim, MeshCache& mesh_cache,
                           lua_State* L, TextureCache* tex_cache,
                           const Camera* camera,
                           const std::set<u32>* selected_ids,
                           const Frustum* frustum,
                           const map::VisibilityGrid* vis,
                           i32 player_army,
                           const StrategicIconRenderer* strategic_icons,
                           const RenderTransformInterpolator* render_transforms) {
    vis = map::fog_of(vis, player_army);
    mesh_groups_.clear();
    fow_culled_count_ = 0;
    stats_ = DrawStats{};
    fow_submission_census_ = FowSubmissionCensus{};
    static const char* const bp = std::getenv("OSC_FOW_CENSUS_BP");
    if (bp)
        fow_submission_census_.blueprint = bp;
    deferred_props_.clear();

    if (!cube_instance_mapped_[fi_] || !mesh_instance_mapped_[fi_]) return;

    auto* cube_instances = static_cast<CubeInstance*>(cube_instance_mapped_[fi_]);
    auto* mesh_instances = static_cast<MeshInstance*>(mesh_instance_mapped_[fi_]);
    auto* bone_data = bone_ssbo_mapped_[fi_]
                          ? static_cast<f32*>(bone_ssbo_mapped_[fi_]) : nullptr;
    u32 cube_count = 0;
    u32 mesh_count = 0;

    // Only what is in the picture.

    struct InstanceBones {
        const sim::Unit* unit = nullptr;
        /// Of what does not move: a remembered building, a wreck.
        const std::vector<std::array<f32, 16>>* palette = nullptr;
        u32 bone_count = 0;  // 0 = no skinning
    };

    // By mesh.
    struct GroupData {
        std::vector<MeshInstance> instances;
        std::vector<InstanceBones> bones;
        bool of_units = false; ///< not of wrecks, which are props
        bool units = false; ///< of units, seen, remembered or in ruins
        bool props = false; ///< trees and rocks
    };
    // [0] is of other things, [1] of units. Groups of equal order are drawn as they came.
    std::array<std::unordered_map<const GPUMesh*, GroupData>, 2> mesh_groups;
    std::vector<std::pair<const GPUMesh*, GroupData*>> in_order;
    // Its pictures are asked for now, so that those of all the groups are read side by side
    // before they are waited for.
    std::vector<std::pair<const GPUMesh*, const GroupData*>> waiting;
    const auto group_of = [&](const GPUMesh* gpu, bool of_units) -> GroupData& {
        const auto [at, fresh] = mesh_groups[of_units].try_emplace(gpu);
        at->second.of_units = of_units;
        if (fresh) in_order.emplace_back(gpu, &at->second);
        if (fresh && tex_cache) {
            bool on_its_way = false;
            for (const auto* file : textures_of(*gpu))
                on_its_way |= !file->empty() && !tex_cache->get(*file) && tex_cache->on_its_way(*file);
            if (on_its_way) waiting.emplace_back(gpu, &at->second);
        }
        return at->second;
    };

    // Puts one entity into the buffers, for both passes below. False only when there is no more
    // room.
    auto admit = [&](const sim::Entity& entity, const RenderTransform& transform,
                     f32 cam_dist) -> bool {
        // Meshes and cubes have a buffer each, and each has its own limit.
        auto [r, g, b] = army_color(sim, entity.army(), kNobodys);
        const f32 a = army_alpha(entity.fraction_complete());

        // Its mesh, or another one that a script has set.
        const GPUMesh* gpu = nullptr;
        if (!entity.mesh_override().empty())
            gpu = mesh_cache.get_lod(entity.mesh_override(), cam_dist, L);
        if (!gpu && !entity.blueprint_id().empty())
            gpu = mesh_cache.get_lod(entity.blueprint_id(), cam_dist, L);

        if (gpu) {
            if (mesh_count >= MAX_MESH_INSTANCES) return false;
            MeshInstance inst{};
            // The scale is the entity's and not that of the mesh, see
            // MeshCache::render_uniform_scale.
            const f32 us = mesh_cache.render_uniform_scale(
                entity.blueprint_id(), entity.mesh_override(),
                gpu->uniform_scale, L);
            f32 sx = entity.scale_x() * us;
            f32 sy = entity.scale_y() * us;
            f32 sz = entity.scale_z() * us;
            if (sx == 0 && sy == 0 && sz == 0) return true; // no picture and no shadow
            build_render_model_matrix(inst.model, transform, sx, sy, sz);
            // What is selected is brighter.
            if (selected_ids && entity.is_unit() &&
                selected_ids->count(entity.entity_id())) {
                r = r * 0.5f + 0.5f;
                g = g * 0.5f + 0.5f;
                b = b * 0.5f + 0.5f;
            }
            inst.r = r; inst.g = g; inst.b = b;
            set_instance_state(inst, *gpu, entity.fraction_complete(),
                               entity.max_health() > 0.0f
                                   ? entity.health() / entity.max_health()
                                   : 1.0f);
            if (gpu->scrolling) {
                const auto moved = entity.scroll(
                    render_transforms ? render_transforms->blend_fraction()
                                      : 1.0f);
                inst.scroll[0] = moved[0];
                inst.scroll[1] = moved[1];
            }
            const auto [birth_it, inserted] = mesh_birth_ticks_.try_emplace(
                entity.entity_id(), sim.tick_count());
            (void)inserted;
            inst.material_birth = static_cast<f32>(birth_it->second);
            static std::unordered_set<std::string> logged_material_instances;
            if (gpu->material >= blueprints::MeshMaterial::Flat &&
                logged_material_instances.insert(gpu->shader_name).second) {
                spdlog::info(
                    "Mesh material instance '{}' family={} tick={} birth={} "
                    "parameter={:.3f} albedo='{}' specular='{}' normal='{}' "
                    "secondary='{}'",
                    gpu->shader_name,
                    blueprints::material_family_name(gpu->material),
                    sim.tick_count(), birth_it->second,
                    inst.material_parameter, gpu->texture_path,
                    gpu->specteam_path,
                    gpu->normal_path, gpu->secondary_path);
            }

            auto& gd = group_of(gpu, entity.is_unit());
            gd.instances.push_back(inst);

            const auto* wreck = entity.is_prop()
                ? static_cast<const sim::Prop&>(entity).copied_pose() : nullptr;
            gd.units |= entity.is_unit() || wreck;
            gd.props |= entity.is_prop() && !wreck;
            // Its bones. Props have none.
            if (entity.is_unit()) {
                auto* unit = static_cast<const sim::Unit*>(&entity);
                u32 bc = unit->animated_bone_count();
                if (bc > MAX_BONES_PER_UNIT) bc = MAX_BONES_PER_UNIT;
                gd.bones.push_back({unit, nullptr, bc});
            } else if (wreck) {
                gd.bones.push_back({nullptr, &wreck->palette,
                                    std::min<u32>(static_cast<u32>(wreck->palette.size()),
                                                  MAX_BONES_PER_UNIT)});
            } else {
                gd.bones.push_back({nullptr, nullptr, 0});
            }

            mesh_count++;
        } else if (entity.is_unit() || entity.is_prop()) {
            // A cube stands in for a unit or a prop without a mesh. Not for shots, shields and
            // effects, which rightly have none.
            if (cube_count >= MAX_INSTANCES) return false;
            auto& inst = cube_instances[cube_count];
            inst.x = transform.position.x;
            inst.y = transform.position.y;
            inst.z = transform.position.z;
            inst.scale = 2.0f;
            // Green for trees and rocks.
            if (entity.is_prop()) {
                inst.r = 0.28f; inst.g = 0.42f; inst.b = 0.18f; inst.a = a;
            } else {
                inst.r = r; inst.g = g; inst.b = b; inst.a = a;
            }
            cube_count++;
        }

        if (entity.is_unit())            stats_.units++;
        else if (entity.is_prop())       stats_.props++;
        else if (entity.is_projectile()) stats_.projectiles++;
        else                             stats_.presentation_meshes++;
        return true;
    };

    // A building in the fog as it was last seen. Never from the real one, whose health, place
    // or mesh may have changed since.
    auto admit_remembered = [&](const sim::BlipSnapshot& snap,
                                 f32 cam_dist) -> bool {
        auto [r, g, b] = army_color(sim, snap.entity_army, kNobodys);
        const f32 a = army_alpha(snap.fraction_complete);
        const GPUMesh* gpu = nullptr;
        if (!snap.mesh_override.empty())
            gpu = mesh_cache.get_lod(snap.mesh_override, cam_dist, L);
        if (!gpu && !snap.blueprint_id.empty())
            gpu = mesh_cache.get_lod(snap.blueprint_id, cam_dist, L);

        const RenderTransform transform{snap.last_known_position,
                                        snap.last_known_orientation};
        if (gpu) {
            if (mesh_count >= MAX_MESH_INSTANCES) return false;
            MeshInstance inst{};
            const f32 us = mesh_cache.render_uniform_scale(
                snap.blueprint_id, snap.mesh_override, gpu->uniform_scale, L);
            if (us == 0) return true;
            build_render_model_matrix(inst.model, transform,
                                      snap.scale_x * us,
                                      snap.scale_y * us,
                                      snap.scale_z * us);
            if (selected_ids && selected_ids->contains(snap.entity_id)) {
                r = r * 0.5f + 0.5f;
                g = g * 0.5f + 0.5f;
                b = b * 0.5f + 0.5f;
            }
            inst.r = r; inst.g = g; inst.b = b;
            set_instance_state(inst, *gpu, snap.fraction_complete,
                               snap.max_health > 0.0f
                                   ? snap.health / snap.max_health
                                   : 1.0f);
            const auto [birth_it, inserted] = mesh_birth_ticks_.try_emplace(
                snap.entity_id, sim.tick_count());
            (void)inserted;
            inst.material_birth = static_cast<f32>(birth_it->second);
            auto& gd = group_of(gpu, true);
            gd.instances.push_back(inst);
            gd.units = true;
            const u32 bc = std::min<u32>(
                static_cast<u32>(snap.bone_matrices.size()),
                MAX_BONES_PER_UNIT);
            gd.bones.push_back({nullptr, &snap.bone_matrices, bc});
            mesh_count++;
        } else {
            if (cube_count >= MAX_INSTANCES) return false;
            auto& inst = cube_instances[cube_count++];
            inst.x = transform.position.x;
            inst.y = transform.position.y;
            inst.z = transform.position.z;
            inst.scale = 2.0f;
            inst.r = r; inst.g = g; inst.b = b; inst.a = a;
        }
        stats_.units++;
        return true;
    };

    // Whether it is to be drawn at all, the cheapest question first. It counts why not.
    auto passes_culls = [&](const sim::Entity& entity, const Vector3& pos,
                            f32 cam_dist) -> bool {
        // Also without fog, and for the shadow and the reflection.
        if (entity_presentation_hidden(entity)) return false;
        // Is it in the picture?
        if (frustum) {
            f32 bound_radius = 5.0f; // default for projectiles
            if (entity.is_unit()) {
                auto* unit = static_cast<const sim::Unit*>(&entity);
                f32 fp = unit->footprint_size_x();
                bound_radius = std::max(fp * 1.5f, 5.0f);
            } else if (entity.is_prop()) {
                // By its largest side: trees are higher than wide.
                const f32 s = std::max({entity.scale_x(), entity.scale_y(),
                                        entity.scale_z()});
                bound_radius = std::max(s * 2.0f, 2.0f);
                // It may have fallen over any side of its foot.
                if (const auto* wreck = static_cast<const sim::Prop&>(entity).copied_pose())
                    bound_radius = std::max(bound_radius, 2.0f * wreck->reach);
            } else if (entity.is_shield()) {
                bound_radius = static_cast<const sim::Shield&>(entity).radius();
            } else if (is_world_mesh_presentation(entity)) {
                bound_radius = 0.5f * std::max({entity.scale_x(),
                                                entity.scale_y(),
                                                entity.scale_z()});
            }
            if (!frustum->is_sphere_visible(pos.x, pos.y, pos.z, bound_radius)) {
                stats_.culled_frustum++;
                return false;
            }
        }

        // The fog, after the question above because it takes longer. `vis` is null without fog.
        if (vis) {
            const sim::Entity* visibility_source = &entity;
            if (!entity.is_unit() && !entity.is_prop() &&
                !entity.is_projectile() && entity.parent_entity_id() != 0) {
                if (const auto* parent = sim.entity_registry().find(
                        entity.parent_entity_id()))
                    visibility_source = parent;
            }
            const bool own_or_ally =
                visibility_source->army() == player_army ||
                (visibility_source->army() >= 0 &&
                 sim.is_ally(visibility_source->army(), player_army));
            const bool is_prop = entity.is_prop();
            // Asked only for what can be hidden at all.
            const bool has_intel =
                (!own_or_ally && !is_prop)
                    ? sim.has_any_intel(visibility_source,
                                        static_cast<u32>(player_army))
                    : false;
            // An enemy's unit that is not in sight is drawn as it was last seen, further below.
            if (entity.is_unit() &&
                sim.recon_presentation_for(entity.entity_id(), player_army)) {
                fow_culled_count_++;
                stats_.culled_fow++;
                return false;
            }
            if (!fow_should_draw(vis, static_cast<u32>(player_army),
                                 pos.x, pos.z, own_or_ally, is_prop,
                                 has_intel)) {
                fow_culled_count_++;
                stats_.culled_fow++;
                if (entity.is_unit() && entity.blueprint_id() ==
                                            fow_submission_census_.blueprint)
                    fow_submission_census_.culled_fow++;
                return false;
            }
        }

        // What stands outside the part of the map that a scenario plays on is hidden when that
        // part is named (exe 0x0089c740). Retail does it to units as well, whose sight decides
        // again soon after; a tree stays hidden.
        if (entity.is_prop() && camera &&
            !camera->plays_on(entity.position().x, entity.position().z))
            return false;

        // From the last LODCutoff on a prop is not drawn, as in retail: that is why trees
        // vanish from far away. Not for units, which have an icon there.
        if (entity.is_prop() && cam_dist > 0.0f && !prop_policy_disabled()) {
            const std::string& key = entity.mesh_override().empty()
                                         ? entity.blueprint_id()
                                         : entity.mesh_override();
            const f32 cull = mesh_cache.lod_cull_distance(key);
            if (cull > 0.0f && cam_dist > cull) {
                stats_.culled_lod++;
                return false;
            }
        }
        return true;
    };

    const f32 camera_max_zoom = camera ? camera->max_zoom() : 0.0f;
    // Once: it does not move within a frame, and a map has 47,000 props.
    const auto lod_plane = camera ? camera->lod_plane() : std::array<f32, 4>{};

    // What a mesh's LODCutoff is compared to (Mesh::ComputeLOD, Moho 0x103a7ed2).
    auto camera_distance = [&](const Vector3& pos) -> f32 {
        return camera ? lod_metric(lod_plane, pos.x, pos.y, pos.z) : 0.0f;
    };

    // -- 1. Units and shots --
    // They come first, because some maps have more props than there is room for. Props get what
    // is left.
    const auto consider = [&](const sim::Entity& entity) {
        if ((!entity.is_unit() && !entity.is_prop() && !entity.is_projectile() &&
             !is_world_mesh_presentation(entity)) || entity.destroyed())
            return;

        const bool census_match = entity.is_unit() &&
            !fow_submission_census_.blueprint.empty() &&
            entity.blueprint_id() == fow_submission_census_.blueprint;
        if (census_match) {
            fow_submission_census_.total++;
            const bool own_or_ally = entity.army() == player_army ||
                (entity.army() >= 0 && sim.is_ally(entity.army(), player_army));
            if (own_or_ally) {
                fow_submission_census_.own_or_allied++;
            } else {
                fow_submission_census_.enemies++;
                if (vis && sim.has_any_intel(
                               &entity, static_cast<u32>(player_army)))
                    fow_submission_census_.enemies_with_intel++;
            }
        }

        const RenderTransform transform = world_mesh_presentation_transform(
            entity, sim, render_transforms);
        const f32 cam_dist = camera_distance(transform.position);
        const u32 census_fow_before = fow_submission_census_.culled_fow;
        if (!passes_culls(entity, transform.position, cam_dist)) {
            if (census_match &&
                fow_submission_census_.culled_fow == census_fow_before)
                fow_submission_census_.culled_other++;
            return;
        }

        // The same question as for the icons, at the place where it is drawn, or a unit could
        // be neither for a frame.
        const auto handoff_pos = render_transforms
                                     ? render_transforms->position(entity)
                                     : entity.position();
        if (entity.is_unit() && strategic_icons &&
            strategic_icons->should_draw_icon(
                entity.blueprint_id(),
                lod_metric(lod_plane, handoff_pos.x, handoff_pos.y, handoff_pos.z),
                camera_max_zoom)) {
            stats_.culled_icon++;
            if (census_match) fow_submission_census_.culled_other++;
            return;
        }

        if (entity.is_prop() && !prop_policy_disabled()) {
            deferred_props_.push_back({&entity, cam_dist});
            return;
        }
        if (!admit(entity, transform, cam_dist)) {
            if (entity.is_unit())      stats_.dropped_units++;
            else if (entity.is_prop()) stats_.dropped_props++;  // A/B mode only
            else                       stats_.dropped_projectiles++;
        } else if (census_match) {
            fow_submission_census_.submitted++;
        }
    };
    const auto& registry = sim.entity_registry();
    registry.for_each_unit(consider);
    registry.for_each_other(consider);
    // Trees and rocks by the cell: most of them are nowhere near the view. The margin is more
    // than the bound of any prop above.
    registry.for_each_prop(
        [&](const sim::EntityRegistry::PropBox& box) {
            constexpr f32 kMargin = 32.0f;
            if (!frustum ||
                frustum->is_box_visible(box.lo[0] - kMargin, box.lo[1] - kMargin,
                                        box.lo[2] - kMargin, box.hi[0] + kMargin,
                                        box.hi[1] + kMargin, box.hi[2] + kMargin))
                return true;
            stats_.culled_frustum += static_cast<u32>(box.count);
            return false;
        },
        consider);

    // Enemy buildings that were seen once, also those that are gone by now, until somebody
    // looks there again.
    if (vis) {
        for (const sim::BlipSnapshot* snap :
             sim.recon_presentations(static_cast<u32>(player_army))) {
            if (!snap) continue;
            if (snap->presentation() !=
                sim::BlipSnapshot::Presentation::FrozenStructure)
                continue;
            const auto* live = sim.entity_registry().find(snap->entity_id);
            if (live && !live->destroyed() &&
                sim.has_visual_intel(live, static_cast<u32>(player_army)))
                continue;
            const auto& pos = snap->last_known_position;
            if (frustum && !frustum->is_sphere_visible(
                               pos.x, pos.y, pos.z,
                               std::max(snap->footprint_x * 1.5f, 5.0f))) {
                stats_.culled_frustum++;
                continue;
            }
            const f32 cam_dist = lod_metric(lod_plane, pos.x, pos.y, pos.z);
            if (strategic_icons &&
                strategic_icons->should_draw_icon(snap->blueprint_id, cam_dist, camera_max_zoom)) {
                stats_.culled_icon++;
                continue;
            }
            if (!admit_remembered(*snap, cam_dist)) stats_.dropped_units++;
        }
    }

    // -- 2. Props, in the room that is left, the nearest first --
    if (!deferred_props_.empty()) {
        // Of the meshes. A prop without a mesh becomes a cube, which has its own limit.
        const u32 remaining = mesh_count >= MAX_MESH_INSTANCES
                                  ? 0u
                                  : MAX_MESH_INSTANCES - mesh_count;
        if (deferred_props_.size() > remaining) {
            // The nearest, which is also always the same choice. nth_element is enough, and
            // quicker than sorting 40,000.
            std::nth_element(deferred_props_.begin(),
                             deferred_props_.begin() + remaining,
                             deferred_props_.end(),
                             [](const DeferredProp& x, const DeferredProp& y) {
                                 return x.cam_dist < y.cam_dist;
                             });
            stats_.dropped_props +=
                static_cast<u32>(deferred_props_.size()) - remaining;
            deferred_props_.resize(remaining);
        }
        for (const auto& d : deferred_props_) {
            if (!admit(*d.entity, world_mesh_presentation_transform(*d.entity, sim,
                                                                    render_transforms),
                       d.cam_dist))
                stats_.dropped_props++;
        }
    }

    // -- What had no room --
    // In the log, units and props apart.
    if (stats_.total_dropped() > 0) {
        if (overflow_log_countdown_ == 0) {
            overflow_log_countdown_ = OVERFLOW_LOG_PERIOD;
            overflow_warned_ = true;
            spdlog::warn(
                "UnitRenderer: instance budget {} exhausted — DROPPED {} "
                "(units {}, props {}, projectiles {}); drawn units {}, props "
                "{}, projectiles {}; culled frustum {}, fow {}, lod {}, icon {}",
                MAX_MESH_INSTANCES, stats_.total_dropped(), stats_.dropped_units,
                stats_.dropped_props, stats_.dropped_projectiles, stats_.units,
                stats_.props, stats_.projectiles, stats_.culled_frustum,
                stats_.culled_fow, stats_.culled_lod, stats_.culled_icon);
        } else {
            overflow_log_countdown_--;
        }
    } else if (overflow_warned_) {
        overflow_warned_ = false;
        overflow_log_countdown_ = 0;
        spdlog::info("UnitRenderer: instance budget recovered — drawn units {}, "
                     "props {}, projectiles {}", stats_.units, stats_.props,
                     stats_.projectiles);
    }

    // Now and then all numbers, at the level debug, also when nothing was lost.
    if ((stats_frame_++ % STATS_LOG_PERIOD) == 0) {
        spdlog::debug(
            "UnitRenderer census: drawn units {}, props {}, projectiles {} "
            "({}/{} slots); dropped units {}, props {}, projectiles {}; "
            "culled frustum {}, fow {}, lod {}, icon {}",
            stats_.units, stats_.props, stats_.projectiles,
            mesh_count, MAX_MESH_INSTANCES, stats_.dropped_units,
            stats_.dropped_props, stats_.dropped_projectiles,
            stats_.culled_frustum, stats_.culled_fow, stats_.culled_lod,
            stats_.culled_icon);
    }

    cube_instance_count_ = cube_count;

    // A tree one frame late is better than a white one; a unit is never missing, nor its wreck,
    // which takes its place. All of them are waited for at once: what has come goes to the
    // queue together, and that has room for few such batches.
    std::vector<const std::string*> needed;
    for (const auto& [gpu, gd] : waiting) {
        if (!gd->units) continue;
        for (const auto* file : textures_of(*gpu))
            if (tex_cache->on_its_way(*file)) needed.push_back(file);
        ++texture_waits_.waited;
    }
    if (!needed.empty()) {
        const auto begun = std::chrono::steady_clock::now();
        tex_cache->finish_loads(needed);
        const std::chrono::duration<f32, std::milli> took = std::chrono::steady_clock::now() - begun;
        ++texture_waits_.waits;
        texture_waits_.waited_ms += took.count();
    }

    // One group after the other into the buffer.
    u32 offset = 0;
    u32 bone_offset = 0; // in mat4 units (each mat4 = 16 floats)
    static constexpr f32 IDENTITY[16] = {
        1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    u32 max_bone_entries = MAX_INSTANCES * MAX_BONES_PER_UNIT;

    mesh_groups_.clear();
    for (auto& [gpu, members] : in_order) {
        auto& gd = *members;
        u32 count = static_cast<u32>(gd.instances.size());
        // Cannot happen, because it was counted above. If it does the log says so.
        if (offset + count > MAX_MESH_INSTANCES) {
            count = MAX_MESH_INSTANCES - offset;
            if (!flatten_truncate_warned_) {
                flatten_truncate_warned_ = true;
                spdlog::warn("UnitRenderer: MAX_MESH_INSTANCES ({}) exceeded "
                             "— mesh instances truncated", MAX_MESH_INSTANCES);
            }
        }
        std::memcpy(mesh_instances + offset, gd.instances.data(),
                     count * sizeof(MeshInstance));

        MeshDrawGroup group;
        group.mesh = gpu;
        group.of_units = gd.of_units;
        group.instance_offset = offset;
        group.instance_count = count;
        group.bucket = gpu->bucket;
        group.material = gpu->material;
        group.render_stage = gpu->render_stage;
        group.passes = gpu->passes;

        // As many bones as the mesh has, for each.
        u32 group_bones = 0;
        for (u32 i = 0; i < count; i++) {
            if (gd.bones[i].bone_count > group_bones)
                group_bones = gd.bones[i].bone_count;
        }

        // Into the buffer
        group.bone_base_offset = bone_offset;
        group.bones_per_instance = group_bones;

        if (bone_data && group_bones > 0 && bone_offset < max_bone_entries) {
            u32 max_for_bones = (max_bone_entries - bone_offset) / group_bones;
            u32 safe_count = std::min(count, max_for_bones);
            for (u32 i = 0; i < safe_count; i++) {
                u32 base = bone_offset + i * group_bones;

                auto* unit = gd.bones[i].unit;
                const auto* palette = gd.bones[i].palette;
                u32 bc = 0;
                if (unit) {
                    const auto& mats = render_transforms
                                           ? render_transforms->bone_matrices(*unit)
                                           : unit->animated_bone_matrices();
                    bc = static_cast<u32>(mats.size());
                    if (bc > group_bones) bc = group_bones;

                    // A bone that a script has hidden gets a scale of 0.
                    for (u32 b = 0; b < bc; b++) {
                        const f32* src =
                            unit->is_bone_hidden(static_cast<i32>(b))
                                ? sim::kHiddenBone.data()
                                : mats[b].data();
                        std::memcpy(bone_data + (base + b) * 16, src,
                                    sizeof(f32) * 16);
                    }
                } else if (palette) {
                    bc = std::min<u32>(static_cast<u32>(palette->size()), group_bones);
                    std::memcpy(bone_data + base * 16, palette->data(),
                                bc * sizeof(palette->front()));
                }
                // The rest changes nothing.
                for (u32 b = bc; b < group_bones; b++) {
                    std::memcpy(bone_data + (base + b) * 16,
                                IDENTITY, sizeof(f32) * 16);
                }
            }
            bone_offset += safe_count * group_bones;
        }

        if (bind_textures(group, tex_cache)) {
            push_group(group, tex_cache);
        } else {
            texture_waits_.units += gd.units;
            texture_waits_.props += gd.props;
        }

        offset += count;
    }
}

bool UnitRenderer::inject_ghost(const GPUMesh* mesh, f32 x, f32 y, f32 z,
                                 f32 r, f32 g, f32 b, f32 a,
                                 TextureCache* tex_cache, f32 heading_degrees,
                                 bool formation_preview) {
    if (!mesh || !mesh_instance_mapped_[fi_]) return false;

    const u32 total = instances_used();
    if (total >= MAX_MESH_INSTANCES) return false;

    auto* instances = static_cast<MeshInstance*>(mesh_instance_mapped_[fi_]);
    auto& inst = instances[total];

    // Not turned, and with the mesh's own scale.
    f32 s = mesh->uniform_scale;
    std::memset(inst.model, 0, sizeof(inst.model));
    inst.model[0] = s;  inst.model[5] = s;  inst.model[10] = s;  inst.model[15] = 1.0f;
    inst.model[12] = x; inst.model[13] = y;  inst.model[14] = z;
    const float angle = heading_degrees * .017453292519943295f;
    inst.model[0] = s * std::cos(angle); inst.model[2] = -s * std::sin(angle);
    inst.model[8] = s * std::sin(angle); inst.model[10] = s * std::cos(angle);
    inst.r = r; inst.g = g; inst.b = b; inst.a = a;
    inst.ghost = 1.0f;
    inst.color_lookup = 1.0f;
    inst.material_birth = 0.0f;
    inst.material_parameter = 1.0f;

    // In a group of its own, because it can be seen through and a real unit cannot.
    {
        MeshDrawGroup grp;
        grp.mesh = mesh;
        grp.of_units = true;
        grp.instance_offset = total;
        grp.instance_count = 1;
        grp.bone_base_offset = 0;
        grp.bones_per_instance = 0;
        const auto* row = blueprints::find_technique(
            formation_preview ? "UnitFormationPreview" : "UnitPlace");
        grp.bucket = row->bucket();
        grp.render_stage = row->render_stage;
        grp.passes = {row->passes.data(), row->pass_count};
        grp.material = blueprints::MeshMaterial::Generic;

        if (bind_textures(grp, tex_cache)) push_group(grp, tex_cache);
    }

    return true;
}

bool UnitRenderer::inject_world_mesh(const GPUMesh* mesh,
                                     const MeshInstance& instance,
                                     TextureCache* tex_cache) {
    if (!mesh || !mesh_instance_mapped_[fi_]) return false;

    const u32 total = instances_used();
    if (total >= MAX_MESH_INSTANCES) return false;

    auto* instances = static_cast<MeshInstance*>(mesh_instance_mapped_[fi_]);
    instances[total] = instance;

    MeshDrawGroup group;
    group.mesh = mesh;
    group.instance_offset = total;
    group.instance_count = 1;
    group.bone_base_offset = 0;
    group.bones_per_instance = 0;
    group.bucket = mesh->bucket;
    group.material = mesh->material;
    group.render_stage = mesh->render_stage;
    group.passes = mesh->passes;

    if (bind_textures(group, tex_cache)) push_group(group, tex_cache);
    return true;
}

void UnitRenderer::destroy(VkDevice device, VmaAllocator allocator) {
    auto safe_destroy = [&](AllocatedBuffer& buf) {
        if (buf.buffer)
            vmaDestroyBuffer(allocator, buf.buffer, buf.allocation);
        buf = {};
    };

    safe_destroy(cube_verts_);
    safe_destroy(cube_indices_);
    for (u32 i = 0; i < FRAMES_IN_FLIGHT; i++) {
        safe_destroy(cube_instance_buf_[i]);
        safe_destroy(mesh_instance_buf_[i]);
        safe_destroy(bone_ssbo_[i]);
        cube_instance_mapped_[i] = nullptr;
        mesh_instance_mapped_[i] = nullptr;
        bone_ssbo_mapped_[i] = nullptr;
    }
    cube_instance_count_ = 0;
    mesh_groups_.clear();
    mesh_birth_ticks_.clear();
}

bool reflection_pass_admits(const MeshDrawGroup& group) {
    // By the technique's STAGE_REFLECTION, as in retail.
    return group.mesh != nullptr && group.instance_count > 0 &&
           (group.render_stage & blueprints::STAGE_REFLECTION);
}

bool shadow_pass_admits(const MeshDrawGroup& group) {
    return group.mesh != nullptr && group.instance_count > 0 &&
           (group.render_stage & blueprints::STAGE_DEPTH);
}

} // namespace osc::renderer
