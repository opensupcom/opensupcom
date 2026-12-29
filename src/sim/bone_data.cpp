#include "sim/bone_data.hpp"

#include "sim/projectile.hpp"
#include "sim/unit.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace osc::sim {

Vector3 entity_bone_world_position(const Entity& e, i32 bone_idx) {
    const auto* bd = e.bone_data();
    if (!bd || !bd->is_valid(bone_idx)) return e.position();

    Vector3 local = bd->bones[static_cast<size_t>(bone_idx)].world_position;
    if (e.is_unit()) {
        const auto& wp = static_cast<const Unit&>(e).world_pose();
        if (static_cast<size_t>(bone_idx) < wp.size()) {
            const auto& m = wp[static_cast<size_t>(bone_idx)];
            local = {m[12], m[13], m[14]};
        }
    }
    local.x *= bd->model_scale;
    local.y *= bd->model_scale;
    local.z *= bd->model_scale;

    auto rotated = quat_rotate(e.orientation(), local);
    return {e.position().x + rotated.x, e.position().y + rotated.y,
            e.position().z + rotated.z};
}

Vector3 entity_bone_world_axis(const Entity& e, i32 bone_idx, int axis) {
    // For a bone without a posed transform: the entity's own frame.
    Vector3 a{axis == 0 ? 1.0f : 0.0f, axis == 1 ? 1.0f : 0.0f,
              axis == 2 ? 1.0f : 0.0f};
    const auto* bd = e.bone_data();
    if (bd && bd->is_valid(bone_idx)) {
        // Without an animated pose the bind rotation of the bone counts.
        a = quat_rotate(bd->bones[static_cast<size_t>(bone_idx)].world_rotation, a);
        if (e.is_unit()) {
            const auto& wp = static_cast<const Unit&>(e).world_pose();
            if (static_cast<size_t>(bone_idx) < wp.size()) {
                const auto& m = wp[static_cast<size_t>(bone_idx)];
                const Vector3 col{m[axis * 4 + 0], m[axis * 4 + 1],
                                  m[axis * 4 + 2]};
                const f32 len = std::sqrt(col.x * col.x + col.y * col.y +
                                          col.z * col.z);
                if (len > 1e-6f) a = Vector3{col.x / len, col.y / len, col.z / len};
            }
        }
    }
    return quat_rotate(e.orientation(), a);
}

Quaternion entity_bone_world_orientation(const Entity& e, i32 bone_idx) {
    const Vector3 x = entity_bone_world_axis(e, bone_idx, 0), y = entity_bone_world_axis(e, bone_idx, 1),
                  z = entity_bone_world_axis(e, bone_idx, 2);
    const f32 rows[9] = {x.x, y.x, z.x, x.y, y.y, z.y, x.z, y.z, z.z};
    return rot_matrix_to_quat(rows);
}

Vector3 entity_middle(const Entity& e) {
    if (e.is_unit()) return {0, static_cast<const Unit&>(e).blueprint_size().y * 0.5f, 0};
    const auto centre = entity_collide_box(e).centre;
    return {centre.x - e.position().x, centre.y - e.position().y, centre.z - e.position().z};
}

Place attached_place(const Entity& parent, const Entity& child) {
    const i32 bone = child.parent_bone();
    const auto* bones = parent.bone_data();
    const bool there = bones && bones->is_valid(bone);
    const Quaternion turn = there ? entity_bone_world_orientation(parent, bone) : parent.orientation();
    const Vector3 from = there ? entity_bone_world_position(parent, bone) : parent.position();
    Vector3 off = child.parent_offset();
    if (bone == -1) {
        const Vector3 middle = entity_middle(parent);
        off = {off.x + middle.x, off.y + middle.y, off.z + middle.z};
    }
    off = quat_rotate(turn, off);
    return {{from.x + off.x, from.y + off.y, from.z + off.z}, turn};
}

bool BoneData::same_skeleton(const BoneData& other) const {
    return std::equal(bones.begin(), bones.end(), other.bones.begin(), other.bones.end(),
                      [](const BoneInfo& a, const BoneInfo& b) {
                          return a.parent_index == b.parent_index && a.name == b.name &&
                                 a.inverse_bind_pose == b.inverse_bind_pose;
                      });
}

i32 BoneData::find_bone(const std::string& name) const {
    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    auto it = name_to_index.find(lower);
    return (it != name_to_index.end()) ? it->second : -1;
}

} // namespace osc::sim
