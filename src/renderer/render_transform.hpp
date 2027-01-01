#pragma once

#include "core/types.hpp"
#include "picture/picture.hpp"

#include <array>
#include <map>
#include <memory>
#include <vector>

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
/// It goes by the pictures of the match.
class RenderTransformInterpolator {
public:
    /// The picture after every tick, also when several come in one frame, or the place before would
    /// be lost; and the same tick again when something has changed since.
    void take(const picture::Picture& picture);
    void begin_frame(f32 blend_fraction);
    void clear();
    /// The places as they are in this frame, for somebody who asks in a later one. Without poses.
    std::shared_ptr<const RenderTransformInterpolator> keep_places() const;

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

    /// Around both places, as in retail (Moho 0x103a73e0).
    std::array<Vector3, 2> spatial_bounds(const picture::Thing& thing, Vector3 lo, Vector3 hi, f32 model_scale) const {
        return spatial_bounds(thing.id, thing.place, thing.scale, lo, hi, model_scale);
    }

    // By its number, for whoever has the thing from elsewhere; `otherwise` is for one without a history.
    RenderTransform transform(u32 id, const RenderTransform& otherwise) const {
        const History* history = history_of(id);
        return history ? history->rendered : otherwise;
    }
    std::array<Vector3, 2> spatial_bounds(u32 id, const RenderTransform& otherwise, const std::array<f32, 3>& scale,
                                         Vector3 lo, Vector3 hi, f32 model_scale) const;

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

    /// The pose of a unit that is not among the histories, as it is.
    const PoseHistory& alone(const std::shared_ptr<const picture::Pose>& pose) const;
    mutable PoseHistory alone_;
};

/// The matrix for a mesh. The tests use it, too.
void build_render_model_matrix(f32* out, const RenderTransform& transform,
                               f32 sx, f32 sy, f32 sz);

} // namespace osc::renderer
