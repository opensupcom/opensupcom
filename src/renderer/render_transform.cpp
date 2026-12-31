#include "renderer/render_transform.hpp"

#include "sim/bone_data.hpp"
#include "sim/mat4.hpp"
#include "sim/projectile.hpp"
#include "sim/unit.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace osc::renderer {
namespace {

using picture::Matrix;

RenderTransform authoritative_transform(const sim::Entity& entity) {
    RenderTransform result{entity.position(), entity.orientation()};

    // A shot that is about to hit is drawn where it hits. Its own place is already at the end
    // of the tick, beyond that.
    if (entity.is_projectile()) {
        const auto& projectile = static_cast<const sim::Projectile&>(entity);
        if (projectile.impact_pending) result.position = projectile.pending_position;
    }
    return result;
}

sim::Quaternion nlerp_shortest(const sim::Quaternion& a,
                               const sim::Quaternion& b, f32 t) {
    const f32 dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    const f32 sign = dot < 0.0f ? -1.0f : 1.0f;
    sim::Quaternion result{
        a.x + t * (sign * b.x - a.x),
        a.y + t * (sign * b.y - a.y),
        a.z + t * (sign * b.z - a.z),
        a.w + t * (sign * b.w - a.w),
    };
    const f32 length = std::sqrt(result.x * result.x + result.y * result.y +
                                 result.z * result.z + result.w * result.w);
    if (length > 1.0e-8f) {
        const f32 inverse = 1.0f / length;
        result.x *= inverse;
        result.y *= inverse;
        result.z *= inverse;
        result.w *= inverse;
    } else {
        result = a;
    }
    return result;
}

struct LocalTransform {
    Vector3 position{};
    sim::Quaternion orientation{};
    Vector3 scale{1.0f, 1.0f, 1.0f};
};

LocalTransform decompose_local(const Matrix& matrix) {
    LocalTransform result;
    result.position = {matrix[12], matrix[13], matrix[14]};

    auto column_length = [&](size_t column) {
        const size_t i = column * 4;
        return std::sqrt(matrix[i] * matrix[i] +
                         matrix[i + 1] * matrix[i + 1] +
                         matrix[i + 2] * matrix[i + 2]);
    };
    result.scale = {column_length(0), column_length(1), column_length(2)};
    const f32 sx = result.scale.x > 1.0e-8f ? result.scale.x : 1.0f;
    const f32 sy = result.scale.y > 1.0e-8f ? result.scale.y : 1.0f;
    const f32 sz = result.scale.z > 1.0e-8f ? result.scale.z : 1.0f;

    // The turn alone, column by column.
    const f32 m00 = matrix[0] / sx, m10 = matrix[1] / sx,
              m20 = matrix[2] / sx;
    const f32 m01 = matrix[4] / sy, m11 = matrix[5] / sy,
              m21 = matrix[6] / sy;
    const f32 m02 = matrix[8] / sz, m12 = matrix[9] / sz,
              m22 = matrix[10] / sz;
    sim::Quaternion q{};
    const f32 trace = m00 + m11 + m22;
    if (trace > 0.0f) {
        const f32 s = std::sqrt(trace + 1.0f) * 2.0f;
        q.w = 0.25f * s;
        q.x = (m21 - m12) / s;
        q.y = (m02 - m20) / s;
        q.z = (m10 - m01) / s;
    } else if (m00 > m11 && m00 > m22) {
        const f32 s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        q.w = (m21 - m12) / s;
        q.x = 0.25f * s;
        q.y = (m01 + m10) / s;
        q.z = (m02 + m20) / s;
    } else if (m11 > m22) {
        const f32 s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        q.w = (m02 - m20) / s;
        q.x = (m01 + m10) / s;
        q.y = 0.25f * s;
        q.z = (m12 + m21) / s;
    } else {
        const f32 s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        q.w = (m10 - m01) / s;
        q.x = (m02 + m20) / s;
        q.y = (m12 + m21) / s;
        q.z = 0.25f * s;
    }
    const f32 qlen = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z +
                               q.w * q.w);
    result.orientation = qlen > 1.0e-8f
                             ? sim::Quaternion{q.x / qlen, q.y / qlen,
                                               q.z / qlen, q.w / qlen}
                             : sim::Quaternion{};
    return result;
}

Matrix interpolate_local(const Matrix& previous, const Matrix& current,
                         f32 fraction) {
    const LocalTransform a = decompose_local(previous);
    const LocalTransform b = decompose_local(current);
    const LocalTransform blended{
        {a.position.x + fraction * (b.position.x - a.position.x),
         a.position.y + fraction * (b.position.y - a.position.y),
         a.position.z + fraction * (b.position.z - a.position.z)},
        nlerp_shortest(a.orientation, b.orientation, fraction),
        {a.scale.x + fraction * (b.scale.x - a.scale.x),
         a.scale.y + fraction * (b.scale.y - a.scale.y),
         a.scale.z + fraction * (b.scale.z - a.scale.z)},
    };
    Matrix result{};
    sim::mat4_from_quat_pos(result.data(), blended.orientation,
                            blended.position);
    for (size_t row = 0; row < 3; ++row) {
        result[row] *= blended.scale.x;
        result[4 + row] *= blended.scale.y;
        result[8 + row] *= blended.scale.z;
    }
    return result;
}

RenderTransform interpolate(const RenderTransform& previous,
                            const RenderTransform& current, f32 fraction) {
    RenderTransform result;
    result.position = {
        previous.position.x + fraction * (current.position.x - previous.position.x),
        previous.position.y + fraction * (current.position.y - previous.position.y),
        previous.position.z + fraction * (current.position.z - previous.position.z),
    };
    result.orientation =
        nlerp_shortest(previous.orientation, current.orientation, fraction);
    return result;
}

bool moves_evenly(picture::Kind kind) {
    // A decoy too: a false contact that moved by the tick would give itself away.
    return kind == picture::Kind::Shot || kind == picture::Kind::Beam || kind == picture::Kind::Decoy;
}

} // namespace

void RenderTransformInterpolator::take(const picture::Picture& picture) {
    if (match_ != picture.match) clear(); // the same numbers are other things
    match_ = picture.match;
    tick_ = picture.tick;
    ++capture_serial_;

    // Trees and rocks are not interpolated, so they are not even looked at. Both lists go by
    // ascending id, as the histories do.
    auto place = histories_.begin();
    for (const auto& unit : picture.units)
        if (!unit.destroyed) capture(unit, &unit.pose, place);
    place = histories_.begin();
    for (const auto& thing : picture.others)
        if (!thing.destroyed && moves_evenly(thing.kind)) capture(thing, nullptr, place);

    for (auto it = histories_.begin(); it != histories_.end();) {
        if (it->second.seen_capture != capture_serial_) {
            by_id_[it->first] = nullptr;
            it = histories_.erase(it);
        } else {
            ++it;
        }
    }
}

void RenderTransformInterpolator::capture(const picture::Thing& thing,
                                          const std::shared_ptr<const picture::Pose>* new_pose,
                                          std::map<u32, History>::iterator& place) {
    const u32 id = thing.id, tick = tick_;
    while (place != histories_.end() && place->first < id) ++place;
    const bool inserted = place == histories_.end() || place->first != id;
    if (inserted) {
        place = histories_.emplace_hint(place, id, History{});
        if (by_id_.size() <= id) by_id_.resize(id + 1);
        by_id_[id] = &place->second;
    }
    auto& history = place->second;
    history.seen_capture = capture_serial_;

    const bool jumped = !inserted && history.jumps != thing.jumps;
    history.jumps = thing.jumps;
    const u32 previous_tick = history.tick;
    const bool adjacent_tick = !inserted && tick == previous_tick + 1;
    const bool broken_interval = !inserted &&
        (tick < previous_tick || tick > previous_tick + 1);
    if (inserted || jumped || broken_interval) {
        // It is new or has jumped, the match has gone back, or a tick was missed: there is nothing
        // to come from.
        history.previous = thing.place;
        history.current = thing.place;
        history.tick = tick;
        if (inserted) history.rendered = thing.place;
    } else if (adjacent_tick) {
        history.previous = history.current;
        history.current = thing.place;
        history.tick = tick;
    } else if (thing.place != history.current) {
        // Changed between two ticks, by a script: at once.
        history.previous = thing.place;
        history.current = thing.place;
    }

    // A jump of the whole unit does not matter to its bones. After a missed tick, with another
    // skeleton or if the pose has changed within a tick there is none before.
    if (!new_pose) return;
    auto& pose = history.pose;
    const auto hold = [&](bool still) {
        pose.still = still;
        pose.world.still = pose.skin.still = false;
    };
    const auto& now = *new_pose;
    if (!now || now->local.empty()) {
        pose = {};
    } else if (inserted || broken_interval || !pose.current || pose.current->skeleton != now->skeleton ||
               pose.current->local.size() != now->local.size()) {
        pose.current = now;
        hold(true);
    } else if (adjacent_tick) {
        if (now->revision != pose.current->revision) {
            pose.previous = std::move(pose.current);
            pose.current = now;
            hold(false);
        } else if (!pose.still) {
            hold(true);
        }
    } else if (now->revision != pose.current->revision) {
        if (now->local != pose.current->local) hold(true);
        pose.current = now;
    }
}

const std::vector<Matrix>& RenderTransformInterpolator::world_pose(
    const PoseHistory& pose) const {
    auto& out = pose.world;
    if (out.frame == frame_serial_ || (out.still && pose.still)) return out.bones;
    out.frame = frame_serial_;
    out.still = pose.still;
    if (!pose.current) {
        out.bones.clear();
        return out.bones;
    }
    const auto& current = pose.current->local;
    const auto& previous = pose.still ? current : pose.previous->local;
    const size_t jumped_from = static_cast<size_t>(pose.current->jumped_from);
    const auto& bones = pose.current->skeleton->bones;
    out.bones.resize(current.size());
    for (size_t i = 0; i < current.size(); ++i) {
        const Matrix local =
            interpolate_local(i < jumped_from ? previous[i] : current[i], current[i], blend_fraction_);
        const i32 parent = bones[i].parent_index;
        if (parent >= 0 && static_cast<size_t>(parent) < i) {
            sim::mat4_mul(out.bones[i].data(),
                          out.bones[static_cast<size_t>(parent)].data(), local.data());
        } else {
            out.bones[i] = local;
        }
    }
    return out.bones;
}

const std::vector<Matrix>& RenderTransformInterpolator::skin_pose(
    const PoseHistory& pose) const {
    auto& out = pose.skin;
    if (out.frame == frame_serial_ || (out.still && pose.still)) return out.bones;
    const auto& world = world_pose(pose);
    out.frame = frame_serial_;
    out.still = pose.still;
    out.bones.resize(world.size());
    for (size_t i = 0; i < world.size(); ++i)
        sim::mat4_mul(out.bones[i].data(), world[i].data(),
                      pose.current->skeleton->bones[i].inverse_bind_pose.data());
    return out.bones;
}

void RenderTransformInterpolator::begin_frame(f32 blend_fraction) {
    blend_fraction_ = std::clamp(blend_fraction, 0.0f, 1.0f);
    const u32 tick = tick_;
    const bool fraction_rewound =
        has_frame_ && tick == last_frame_tick_ &&
        blend_fraction_ < last_blend_fraction_;
    if (fraction_rewound) {
        // The clock can go on without a tick while another player is waited for. Then
        // everything stays where it is, and does not go back.
        for (auto& [id, history] : histories_) {
            (void)id;
            history.previous = history.current;
            history.pose.still = true;
        }
    }
    for (auto& [id, history] : histories_)
        history.rendered =
            interpolate(history.previous, history.current, blend_fraction_);
    ++frame_serial_; // the poses of the last frame are out of date

    last_frame_tick_ = tick;
    last_blend_fraction_ = blend_fraction_;
    has_frame_ = true;
}

void RenderTransformInterpolator::clear() {
    histories_.clear();
    by_id_.clear();
    match_ = {};
    tick_ = 0;
    capture_serial_ = 0;
    frame_serial_ = 0;
    last_frame_tick_ = 0;
    last_blend_fraction_ = 0.0f;
    blend_fraction_ = 0.0f;
    has_frame_ = false;
}

RenderTransform RenderTransformInterpolator::transform(const picture::Thing& thing) const {
    const History* history = thing.is_prop() ? nullptr : history_of(thing.id);
    return history ? history->rendered : thing.place;
}

RenderTransform RenderTransformInterpolator::transform(
    const sim::Entity& entity) const {
    if (entity.is_prop()) return authoritative_transform(entity); // it has no history
    const History* history = history_of(entity.entity_id());
    return history ? history->rendered : authoritative_transform(entity);
}

Vector3 RenderTransformInterpolator::position(const sim::Entity& entity) const {
    return transform(entity).position;
}

BoneFrame RenderTransformInterpolator::bone_frame(const Body& body, i32 bone_index, bool axes) {
    const auto& root = body.root;
    const auto* bone = body.bones && body.bones->is_valid(bone_index)
                           ? &body.bones->bones[static_cast<size_t>(bone_index)] : nullptr;
    const Matrix* posed = bone && body.posed && static_cast<size_t>(bone_index) < body.posed->size()
                              ? &(*body.posed)[static_cast<size_t>(bone_index)] : nullptr;

    BoneFrame frame;
    // -1 is the middle of the body and -2 its origin (Moho 0x1025e7ff, 0x10289bde).
    Vector3 local{};
    if (bone_index == -1) {
        // Turned with what is drawn: a dome follows its turning owner between two ticks too.
        local = body.middle;
    } else if (bone) {
        local = bone->world_position;
        if (posed) local = {(*posed)[12], (*posed)[13], (*posed)[14]};
        local.x *= body.bones->model_scale;
        local.y *= body.bones->model_scale;
        local.z *= body.bones->model_scale;
    }
    frame.position = root.position;
    if (bone || bone_index == -1) {
        const auto offset = sim::quat_rotate(root.orientation, local);
        frame.position = {root.position.x + offset.x, root.position.y + offset.y,
                          root.position.z + offset.z};
    }
    for (int axis = 0; axes && axis < 3; ++axis) {
        Vector3 direction{axis == 0 ? 1.0f : 0.0f, axis == 1 ? 1.0f : 0.0f,
                          axis == 2 ? 1.0f : 0.0f};
        if (bone) direction = sim::quat_rotate(bone->world_rotation, direction);
        if (posed) {
            const auto& m = *posed;
            const Vector3 col{m[axis * 4], m[axis * 4 + 1], m[axis * 4 + 2]};
            const f32 length = std::sqrt(col.x * col.x + col.y * col.y + col.z * col.z);
            if (length > 1e-6f) direction = {col.x / length, col.y / length, col.z / length};
        }
        frame.axes[static_cast<size_t>(axis)] = sim::quat_rotate(root.orientation, direction);
    }
    return frame;
}

BoneFrame RenderTransformInterpolator::bone_frame(const picture::Thing& thing, i32 bone_index,
                                                  bool axes) const {
    const History* history = thing.is_prop() ? nullptr : history_of(thing.id);
    Body body{history ? history->rendered : thing.place, thing.bones, nullptr, thing.middle};
    if (thing.is_unit() && bone_index >= 0) {
        const auto& pose = static_cast<const picture::Unit&>(thing).pose;
        if (history && !world_pose(history->pose).empty()) {
            body.posed = &world_pose(history->pose);
        } else if (pose && !pose->local.empty()) {
            body.posed = &world_pose(alone(pose));
        } else if (pose) {
            body.posed = &pose->world;
        }
    }
    return bone_frame(body, bone_index, axes);
}

BoneFrame RenderTransformInterpolator::bone_frame(const sim::Entity& entity,
                                                  i32 bone_index, bool axes) const {
    const History* history = entity.is_prop() ? nullptr : history_of(entity.entity_id());
    Body body{history ? history->rendered : authoritative_transform(entity), entity.bone_data(), nullptr,
              bone_index == -1 ? sim::entity_middle(entity) : Vector3{}};
    if (entity.is_unit() && bone_index >= 0) {
        const auto* drawn = history ? &world_pose(history->pose) : nullptr;
        body.posed = drawn && !drawn->empty() ? drawn : &static_cast<const sim::Unit&>(entity).world_pose();
    }
    return bone_frame(body, bone_index, axes);
}

Vector3 RenderTransformInterpolator::bone_position(
    const sim::Entity& entity, i32 bone_index) const {
    return bone_frame(entity, bone_index, false).position;
}

Vector3 RenderTransformInterpolator::bone_axis(
    const sim::Entity& entity, i32 bone_index, int axis) const {
    return bone_frame(entity, bone_index).axes[static_cast<size_t>(axis)];
}

std::array<Vector3, 2> RenderTransformInterpolator::spatial_bounds(
    const sim::Entity& entity, Vector3 lo, Vector3 hi, f32 scale) const {
    const RenderTransform fallback{entity.position(), entity.orientation()};
    const History* history = history_of(entity.entity_id());
    const auto& previous = history ? history->previous : fallback;
    const auto& current = history ? history->current : fallback;
    std::array<Vector3, 2> result{};
    bool first = true;
    for (const auto* root : {&previous, &current}) {
        for (int corner = 0; corner < 8; ++corner) {
            const Vector3 local{
                ((corner & 1) ? hi.x : lo.x) * scale * entity.scale_x(),
                ((corner & 2) ? hi.y : lo.y) * scale * entity.scale_y(),
                ((corner & 4) ? hi.z : lo.z) * scale * entity.scale_z()};
            auto p = sim::quat_rotate(root->orientation, local);
            p.x += root->position.x; p.y += root->position.y; p.z += root->position.z;
            if (first) { result = {p,p}; first = false; }
            else {
                result[0].x = std::min(result[0].x,p.x); result[1].x = std::max(result[1].x,p.x);
                result[0].y = std::min(result[0].y,p.y); result[1].y = std::max(result[1].y,p.y);
                result[0].z = std::min(result[0].z,p.z); result[1].z = std::max(result[1].z,p.z);
            }
        }
    }
    return result;
}

Vector3 presentation_bone_position(const sim::Entity& entity,
                                   i32 bone_index,
                                   const RenderTransform& root) {
    // -1 is the middle of the body and -2 its origin (Moho 0x1025e7ff, 0x10289bde).
    if (bone_index != -1) return root.position;

    // Turned with what is drawn: a dome follows its turning owner between two ticks too.
    const Vector3 local = sim::entity_middle(entity);
    const auto offset = sim::quat_rotate(root.orientation, local);
    return {root.position.x + offset.x, root.position.y + offset.y,
            root.position.z + offset.z};
}

const std::vector<Matrix>& RenderTransformInterpolator::bone_matrices(const picture::Unit& unit) const {
    static const std::vector<Matrix> none;
    const History* history = history_of(unit.id);
    if (history && !skin_pose(history->pose).empty()) return skin_pose(history->pose);
    if (!unit.pose) return none;
    if (unit.pose->local.empty()) return unit.pose->palette;
    return skin_pose(alone(unit.pose));
}

const RenderTransformInterpolator::PoseHistory& RenderTransformInterpolator::alone(
    const std::shared_ptr<const picture::Pose>& pose) const {
    alone_ = {};
    alone_.current = pose;
    alone_.still = true;
    return alone_;
}

void build_render_model_matrix(f32* out, const RenderTransform& transform,
                               f32 sx, f32 sy, f32 sz) {
    const auto& q = transform.orientation;
    const f32 xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    const f32 xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    const f32 wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;

    out[0] = (1.0f - 2.0f * (yy + zz)) * sx;
    out[1] = (2.0f * (xy + wz)) * sx;
    out[2] = (2.0f * (xz - wy)) * sx;
    out[3] = 0.0f;
    out[4] = (2.0f * (xy - wz)) * sy;
    out[5] = (1.0f - 2.0f * (xx + zz)) * sy;
    out[6] = (2.0f * (yz + wx)) * sy;
    out[7] = 0.0f;
    out[8] = (2.0f * (xz + wy)) * sz;
    out[9] = (2.0f * (yz - wx)) * sz;
    out[10] = (1.0f - 2.0f * (xx + yy)) * sz;
    out[11] = 0.0f;
    out[12] = transform.position.x;
    out[13] = transform.position.y;
    out[14] = transform.position.z;
    out[15] = 1.0f;
}

} // namespace osc::renderer
