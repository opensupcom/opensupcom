#pragma once

#include "core/types.hpp"
#include "sim/entity.hpp"

#include <array>
#include <map>
#include <set>
#include <vector>

namespace osc::sim {
struct BoneData;
class SimState;
class Unit;
}

namespace osc::renderer {

/// Where something is drawn. Only the renderer knows it; the simulation and the scripts have
/// their own.
struct RenderTransform {
    Vector3 position{};
    sim::Quaternion orientation{};
};

/// Where a bone is and which way its axes point, each of unit length.
struct BoneFrame {
    Vector3 position{};
    std::array<Vector3, 3> axes{};
};

/// What moves is drawn between its places of the last two ticks. New things, and those that
/// have jumped or missed a tick, are where they are.
class RenderTransformInterpolator {
public:
    /// After every tick, also when several come in one frame, or the place before would be
    /// lost.
    void capture_sim_tick(const sim::SimState& sim);
    void begin_frame(const sim::SimState& sim, f32 blend_fraction);
    void clear();

    /// It has jumped.
    void mark_discontinuous(u32 entity_id);

    RenderTransform transform(const sim::Entity& entity) const;
    Vector3 position(const sim::Entity& entity) const;

    /// Around both places, as in retail (Moho 0x103a73e0).
    std::array<Vector3, 2> spatial_bounds(const sim::Entity& entity,
                                         Vector3 lo, Vector3 hi,
                                         f32 model_scale) const;

    /// A bone as it is posed and where the unit is drawn, both for the same moment.
    Vector3 bone_position(const sim::Entity& entity, i32 bone_index) const;
    /// The axis of a bone, of length one: the unit's scale is not for offsets.
    Vector3 bone_axis(const sim::Entity& entity, i32 bone_index, int axis) const;
    /// Both at once; without `axes` the place alone.
    BoneFrame bone_frame(const sim::Entity& entity, i32 bone_index, bool axes = true) const;

    /// The bones between their poses of the last two ticks. They belong to this class.
    const std::vector<std::array<f32, 16>>& bone_matrices(
        const sim::Unit& unit) const;

    f32 blend_fraction() const { return blend_fraction_; }
    size_t tracked_count() const { return histories_.size(); }

private:
    using Matrix = std::array<f32, 16>;

    /// The two poses are kept for every unit; what lies between them is worked out for those
    /// that somebody asks about in this frame: the ones on the screen, and the ones that carry
    /// an effect. A pose that does not change is worked out once.
    struct PoseHistory {
        const sim::BoneData* skeleton = nullptr;
        std::vector<Matrix> previous_local; ///< Not kept up to date while `still`.
        std::vector<Matrix> current_local;
        u32 revision = 0;   ///< Unit::pose_revision() that current_local is from.
        bool still = false; ///< The previous pose is the current one.
        struct Rendered {
            std::vector<Matrix> bones;
            u64 frame = 0; ///< Worked out for this frame, or
            bool still = false; ///< for a pose that has been still since.
        };
        mutable Rendered world, skin;
    };

    struct History {
        RenderTransform previous{};
        RenderTransform current{};
        RenderTransform rendered{};
        PoseHistory pose;
        u32 tick = 0;
        u64 seen_capture = 0;
    };

    std::map<u32, History> histories_;
    /// The same by number: every emitter asks for its bone in every frame.
    std::vector<const History*> by_id_;
    const History* history_of(const sim::Entity& entity) const {
        const u32 id = entity.entity_id();
        return id < by_id_.size() ? by_id_[id] : nullptr;
    }
    std::set<u32> pending_snaps_;
    u64 capture_serial_ = 0;
    u64 frame_serial_ = 0;
    u32 last_frame_tick_ = 0;
    f32 last_blend_fraction_ = 0.0f;
    f32 blend_fraction_ = 0.0f;
    bool has_frame_ = false;

    void capture(const sim::Entity& entity, u32 tick, std::map<u32, History>::iterator& place);
    /// Empty where there is no pose to draw.
    const std::vector<Matrix>& world_pose(const PoseHistory& pose) const;
    const std::vector<Matrix>& skin_pose(const PoseHistory& pose) const;
    /// The bone of a unit as it is posed now; null without a pose.
    const Matrix* posed_bone(const sim::Entity& entity, const History* history,
                             i32 bone_index) const;
};

/// Bone -1: the middle of the body (sim::entity_middle) where the entity is drawn. For real
/// bones ask RenderTransformInterpolator.
Vector3 presentation_bone_position(const sim::Entity& entity,
                                   i32 bone_index,
                                   const RenderTransform& root);

/// The matrix for a mesh. The tests use it, too.
void build_render_model_matrix(f32* out, const RenderTransform& transform,
                               f32 sx, f32 sy, f32 sz);

} // namespace osc::renderer
