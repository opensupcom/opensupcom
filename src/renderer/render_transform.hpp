#pragma once

#include "core/types.hpp"
#include "picture/picture.hpp"
#include "sim/entity.hpp"

#include <array>
#include <map>
#include <memory>
#include <vector>

namespace osc::sim {
class Unit;
}

namespace osc::renderer {

/// Where something is drawn. Only the renderer knows it; the simulation and the scripts have
/// their own.
using RenderTransform = picture::Place;

/// Where a bone is and which way its axes point, each of unit length.
struct BoneFrame {
    Vector3 position{};
    std::array<Vector3, 3> axes{};
};

/// What moves is drawn between its places of the last two ticks. New things, and those that
/// have jumped or missed a tick, are where they are.
///
/// It goes by the pictures of the match. Those of its functions that take an entity itself are for
/// what does not have the picture yet: orders on the map and the mouse.
class RenderTransformInterpolator {
public:
    /// The picture after every tick, also when several come in one frame, or the place before would
    /// be lost; and the same tick again when something has changed since.
    void take(const picture::Picture& picture);
    void begin_frame(f32 blend_fraction);
    void clear();

    RenderTransform transform(const picture::Thing& thing) const;
    Vector3 position(const picture::Thing& thing) const { return transform(thing).position; }
    /// A bone as it is posed and where the thing is drawn, both for the same moment. The axes are of
    /// length one: the thing's scale is not for offsets. Without `axes` the place alone.
    BoneFrame bone_frame(const picture::Thing& thing, i32 bone_index, bool axes = true) const;
    Vector3 bone_position(const picture::Thing& thing, i32 bone_index) const {
        return bone_frame(thing, bone_index, false).position;
    }
    /// As the graphics card wants them, between their poses of the last two ticks. Good until the next
    /// call.
    const std::vector<picture::Matrix>& bone_matrices(const picture::Unit& unit) const;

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

    f32 blend_fraction() const { return blend_fraction_; }
    size_t tracked_count() const { return histories_.size(); }

private:
    using Matrix = picture::Matrix;

    /// The two poses are the pictures'; what lies between them is worked out for those
    /// that somebody asks about in this frame: the ones on the screen, and the ones that carry
    /// an effect. A pose that does not change is worked out once.
    struct PoseHistory {
        std::shared_ptr<const picture::Pose> previous; ///< Not kept up to date while `still`.
        std::shared_ptr<const picture::Pose> current;  ///< Null where there is no pose to draw.
        bool still = false; ///< The previous pose is the current one.
        struct Rendered {
            std::vector<Matrix> bones;
            u64 frame = ~u64{0}; ///< Worked out for this frame, or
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
        u32 jumps = 0;
        u64 seen_capture = 0;
    };

    std::map<u32, History> histories_;
    /// The same by number: every emitter asks for its bone in every frame.
    std::vector<const History*> by_id_;
    const History* history_of(u32 id) const { return id < by_id_.size() ? by_id_[id] : nullptr; }
    picture::Picture::Match match_;
    u32 tick_ = 0; ///< of the last picture
    u64 capture_serial_ = 0;
    u64 frame_serial_ = 0;
    u32 last_frame_tick_ = 0;
    f32 last_blend_fraction_ = 0.0f;
    f32 blend_fraction_ = 0.0f;
    bool has_frame_ = false;

    void capture(const picture::Thing& thing, const std::shared_ptr<const picture::Pose>* pose,
                 std::map<u32, History>::iterator& place);
    /// Empty where there is no pose to draw.
    const std::vector<Matrix>& world_pose(const PoseHistory& pose) const;
    const std::vector<Matrix>& skin_pose(const PoseHistory& pose) const;

    /// What bone_frame has to know of a thing, whichever way it was given.
    struct Body {
        RenderTransform root;
        const sim::BoneData* bones = nullptr; ///< at rest
        const std::vector<Matrix>* posed = nullptr;
        Vector3 middle{};
    };
    static BoneFrame bone_frame(const Body& body, i32 bone_index, bool axes);

    /// The pose of a unit that is not among the histories, as it is.
    const PoseHistory& alone(const std::shared_ptr<const picture::Pose>& pose) const;
    mutable PoseHistory alone_;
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
