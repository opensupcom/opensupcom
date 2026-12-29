#pragma once

#include "core/types.hpp"
#include "sim/entity.hpp" // Vector3, Quaternion

#include <array>
#include <string>
#include <unordered_map>
#include <vector>

namespace osc::sim {

struct BoneInfo {
    std::string name;
    Vector3 local_position;    // relative to parent
    Quaternion local_rotation; // relative to parent
    i32 parent_index = -1;     // -1 = root
    Vector3 world_position;    // pre-computed: accumulated from root
    Quaternion world_rotation; // pre-computed: accumulated from root
    std::array<f32, 16> inverse_bind_pose = {
        1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; // column-major
};

/// The skinning matrix of a bone that is hidden: every vertex on it goes to the origin of
/// the model, and what has no size is not seen.
inline constexpr std::array<f32, 16> kHiddenBone = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};

struct BoneData {
    std::vector<BoneInfo> bones;
    std::unordered_map<std::string, i32> name_to_index; // lowercase → index

    // The bounds of the mesh in model units, for the interface only.
    bool has_mesh_bounds = false;
    Vector3 mesh_min{}, mesh_max{};

    /// Display.UniformScale. Bone positions are in model units, so every world position needs
    /// this factor.
    f32 model_scale = 1.0f;

    /// In ogrids, before the entity's orientation is applied. BoneInfo's world_position lacks
    /// the scale.
    Vector3 bone_offset(i32 index) const {
        if (!is_valid(index)) return Vector3{0, 0, 0};
        const auto& p = bones[static_cast<size_t>(index)].world_position;
        return Vector3{p.x * model_scale, p.y * model_scale,
                       p.z * model_scale};
    }

    /// The same bones, hung on each other and resting in the same way?
    bool same_skeleton(const BoneData& other) const;

    i32 find_bone(const std::string& name) const;

    bool is_valid(i32 index) const {
        return index >= 0 && index < static_cast<i32>(bones.size());
    }

    i32 bone_count() const { return static_cast<i32>(bones.size()); }
};

class Entity;

/// The posed position if the entity has one, else the bind pose. The only place where this is
/// worked out.
Vector3 entity_bone_world_position(const Entity& e, i32 bone_idx);

/// A bone's own axis in the world (0=X, 1=Y, 2=Z), or the entity's if it has no pose.
/// Projectiles start along the muzzle bone.
Vector3 entity_bone_world_axis(const Entity& e, i32 bone_idx, int axis);
/// The three axes as one rotation.
Quaternion entity_bone_world_orientation(const Entity& e, i32 bone_idx);

/// The middle of the body in its own frame, which is what a script means by bone -1: half
/// of SizeY up for a unit (exe 0x006b1101), for anything else the middle of the body that
/// its blueprint gives it (0x006807cb).
Vector3 entity_middle(const Entity& e);

struct Place {
    Vector3 position;
    Quaternion orientation;
};

/// Where `child` is when it hangs on `parent`: the whole transform of the bone, and its
/// offset in that frame (Entity::CalculateAttachedTransform, exe 0x00680ab0). Bone -1 is
/// the middle of the body and any other that is not there its origin, and both face the way
/// the body does (GetBoneWorldTransform, exe 0x00680770, of a unit 0x006b1050).
Place attached_place(const Entity& parent, const Entity& child);

} // namespace osc::sim
