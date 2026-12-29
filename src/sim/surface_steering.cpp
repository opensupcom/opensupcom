#include "sim/surface_steering.hpp"
#include <algorithm>
#include <cmath>

namespace osc::sim {
bool surface_has_priority(const SurfacePriorityBody& a,
                          const SurfacePriorityBody& b) {
    if (a.immobile || a.upgrading) return true;
    if (b.immobile || b.upgrading) return false;
    if (a.naval != b.naval) return a.naval;
    if ((a.footprint_flags & 1) != (b.footprint_flags & 1))
        return (a.footprint_flags & 1) != 0;
    if (a.can_fly && !a.air_layer) return true;
    if (b.can_fly && !b.air_layer) return false;
    if (a.waiting && !b.waiting) return true;
    if (a.guarded_unit == b.id) return false;
    if (b.guarded_unit == a.id) return true;
    const bool same = a.formation != 0 && a.formation == b.formation;
    if (same && a.leader != 0) {
        if (a.leader == a.id) return true;
        if (a.leader == b.id) return false;
    }
    if (a.moving != b.moving) return !a.moving;
    if (same) {
        if (a.formation_row != b.formation_row) return a.formation_row < b.formation_row;
        return a.formation_distance < b.formation_distance;
    }
    if (a.footprint != b.footprint) return a.footprint > b.footprint;
    const auto normalized = [](Vector3 v) {
        const float length = std::sqrt((v.z*v.z+v.y*v.y)+v.x*v.x);
        if (length <= 0) return Vector3{};
        const float factor = 1.f/length;
        return Vector3{v.x*factor,v.y*factor,v.z*factor};
    };
    const auto af = normalized({a.forward.x,0,a.forward.z});
    const auto bf = normalized({b.forward.x,0,b.forward.z});
    const auto d = normalized({b.position.x-a.position.x,
                               b.position.y-a.position.y,b.position.z-a.position.z});
    const float ad = (d.y*af.y+d.z*af.z)+d.x*af.x;
    const float bd = ((-d.z)*bf.z+(-d.y)*bf.y)+(-d.x)*bf.x;
    if (ad <= 0 && bd <= 0) return a.id < b.id;
    return ad <= bd;
}

Vector3 surface_turn_vector(Vector3 from, Vector3 toward, float radians) {
    const float a = static_cast<float>(std::sqrt(
        static_cast<double>(from.x) * from.x + static_cast<double>(from.z) * from.z));
    const float b = static_cast<float>(std::sqrt(
        static_cast<double>(toward.x) * toward.x + static_cast<double>(toward.z) * toward.z));
    const float product = a * b;
    const float cosine = static_cast<float>(std::cos(static_cast<double>(radians)));
    if (product == 0) return {from.x, 0, from.z};
    if (from.z * toward.z + from.x * toward.x >= cosine * product) {
        const float scale = a / b;
        return {toward.x * scale, 0, toward.z * scale};
    }
    const float square = radians * radians;
    float sine = ((square * .00761000020429492f - .1660500019788742f) * square + 1.f) * radians;
    // Retail's plane is (x, -z), which turns the sign. Exactly opposite counts as this side.
    if (from.x * toward.z - from.z * toward.x <= 0) sine = -sine;
    return {from.x * cosine - sine * from.z, 0,
             sine * from.x + from.z * cosine};
}

Vector3 surface_step_velocity(Vector3 velocity, Vector3 direction,
                              float target_step, float maximum_step,
                              float acceleration_step, float brake_step,
                              float steer_step, bool stop_blend) {
    const auto limit = [](Vector3 v, float maximum) {
        const float length2 = v.x * v.x + v.z * v.z;
        if (length2 > maximum * maximum) {
            const double factor = static_cast<double>(maximum) /
                                  std::sqrt(static_cast<double>(length2));
            v.x = static_cast<float>(v.x * factor);
            v.z = static_cast<float>(v.z * factor);
        }
        return v;
    };
    velocity.y = 0;
    direction.y = 0;
    const float d2 = direction.x * direction.x + direction.z * direction.z;
    const float projection =
        d2 > 0 ? (velocity.x * direction.x + velocity.z * direction.z) / d2 : 0;
    const Vector3 lateral = limit({velocity.x - projection * direction.x, 0,
                                   velocity.z - projection * direction.z},
                                  steer_step);
    velocity.x -= lateral.x;
    velocity.z -= lateral.z;
    if (stop_blend || target_step < .0010000000474974513f) {
        const double scale =
            d2 > 0 ? std::sqrt(static_cast<double>(velocity.x) * velocity.x +
                               static_cast<double>(velocity.z) * velocity.z) /
                         std::sqrt(static_cast<double>(d2))
                   : 1.;
        const float aligned_x = static_cast<float>(direction.x * scale);
        const float aligned_z = static_cast<float>(direction.z * scale);
        velocity.x = aligned_x * .2f + velocity.x * .8f;
        velocity.z = aligned_z * .2f + velocity.z * .8f;
    }
    Vector3 delta{direction.x * target_step - velocity.x, 0,
                  direction.z * target_step - velocity.z};
    const float rate = delta.x * velocity.x + delta.z * velocity.z > 0
                           ? acceleration_step
                           : brake_step;
    delta = limit(delta, rate);
    velocity.x += delta.x;
    velocity.z += delta.z;
    return limit(velocity, maximum_step);
}

namespace {
float dot3(Vector3 a, Vector3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float response_dot(Vector3 a, Vector3 b) {
    return (a.y * b.y + a.z * b.z) + a.x * b.x;
}
Vector3 response_normalize(Vector3 v) {
    // The length is rounded first (Moho 0x1004bf20).
    const float length = std::sqrt(dot3(v, v));
    if (length <= 0) return {};
    const float scale = 1.f / length;
    return {v.x * scale, v.y * scale, v.z * scale};
}
float dot2(Vector3 a, Vector3 b) { return a.x * b.x + a.z * b.z; }
struct PredictionBox {
    Vector3 centre;
    Vector3 axis[2];
    float extent[2];
    float reach;
};
PredictionBox prediction_box(const SurfacePredictionBody &body, bool omit) {
    float stopping = 0;
    if (!omit && body.acceleration > 0) {
        const float speed =
            std::sqrt(dot3(body.tick_velocity, body.tick_velocity)) * 10.f;
        stopping = (speed * speed) / (body.acceleration * 2.f);
    }
    // By all of it, not by half.
    return {
        {body.position.x + body.forward.x * stopping, 0,
         body.position.z + body.forward.z * stopping},
        {body.right, body.forward},
        {(body.size_x + body.size_z) * .25f, (body.size_z + stopping) * .5f},
        body.size_z + stopping};
}
} // namespace

SurfaceYieldResponse surface_yield_response(
    const SurfacePredictionBody &receiver, const SurfacePredictionBody &partner,
    bool same, bool partner_has_steering, bool receiver_naval, bool partner_naval,
    unsigned receiver_flags, unsigned partner_flags) {
    SurfaceYieldResponse result{0, receiver.position, false};
    if (dot3(partner.tick_velocity, partner.tick_velocity) <= 0) return result;
    const Vector3 separation{receiver.position.x - partner.position.x,
                             receiver.position.y - partner.position.y,
                             receiver.position.z - partner.position.z};
    const auto direction = response_normalize(separation);
    const auto travel = response_normalize(partner.tick_velocity);
    if (response_dot(direction, travel) <= .7070000171661377f) {
        result.event = 4;
        return result;
    }
    result.stop_partner = partner_has_steering && !same &&
        (partner_naval ? receiver_naval : (!(partner_flags & 1) || (receiver_flags & 1)));
    Vector3 base = receiver.position, side;
    if (dot3(receiver.tick_velocity, receiver.tick_velocity) > 0 &&
        response_dot(direction, receiver.forward) < 0) {
        const auto own_travel = response_normalize(receiver.tick_velocity);
        const float alignment = response_dot(own_travel, travel);
        side = partner.right;
        if (response_dot(side, direction) <= 0) side = {-side.x, -side.y, -side.z};
        if (alignment > .7070000171661377f) {
            side = response_normalize({direction.x + side.x,
                                       direction.y + side.y,
                                       direction.z + side.z});
        } else if (alignment < -.7070000171661377f) {
            // Head-on traffic clears relative to the OTHER body's position.
            base = partner.position;
        } else {
            side = response_normalize({own_travel.x + direction.x,
                                       own_travel.y + direction.y,
                                       own_travel.z + direction.z});
        }
    } else {
        // 90 or 45 degrees either way (Moho 0x105a0030). The cosine of 90 is not quite zero in
        // retail, and that is kept.
        const float w = same ? .9238795042037964f : .7071067690849304f;
        float y = same ? .3826834559440613f : .7071067690849304f;
        if (separation.z * travel.x - travel.z * separation.x > 0) y = -y;
        const float cosine = 1.f - (y * y) * 2.f;
        const float sine = (w * y) * 2.f;
        side = {cosine * travel.x + sine * travel.z, travel.y,
                -sine * travel.x + cosine * travel.z};
    }
    const float clearance = std::max(receiver.size_x, receiver.size_z) +
                            std::max(partner.size_x, partner.size_z) + .5f;
    result.event = 2;
    result.target = {base.x + side.x * clearance, base.y + side.y * clearance,
                     base.z + side.z * clearance};
    return result;
}

void consider_surface_prediction(
    SurfacePredictionState &state, u32 now, u32 partner_id,
    SurfacePredictionBody receiver, SurfacePredictionBody partner,
    SurfaceTrajectoryView own_path, SurfaceTrajectoryView other_path,
    bool same, bool previous_partner_alive) {
    if (!own_path.points && !other_path.points) return;
    if (state.partner == partner_id) {
        state = {};
        previous_partner_alive = false;
    }
    const Vector3 own_velocity = receiver.tick_velocity;
    const Vector3 other_velocity = partner.tick_velocity;
    receiver.tick_velocity = partner.tick_velocity = {};
    Vector3 previous_own = receiver.position, previous_other = partner.position;
    const auto difference = [](Vector3 a, Vector3 b) {
        return Vector3{a.x-b.x,a.y-b.y,a.z-b.z};
    };
    const auto squared = [](Vector3 v) {
        return (v.z*v.z+v.y*v.y)+v.x*v.x;
    };
    for (size_t offset = 0;; offset += 3) {
        const u32 tick = now + static_cast<u32>(offset);
        if (state.pending && state.due_tick < tick) return;
        if (own_path.points) {
            if (own_path.index >= own_path.count ||
                offset >= own_path.count-own_path.index) return;
            receiver.position = own_path.points[own_path.index+offset].position;
            receiver.tick_velocity = offset == 0 ? own_velocity
                : difference(receiver.position,previous_own);
            previous_own = receiver.position;
        }
        if (other_path.points) {
            if (other_path.index >= other_path.count ||
                offset >= other_path.count-other_path.index) return;
            partner.position = other_path.points[other_path.index+offset].position;
            partner.tick_velocity = offset == 0 ? other_velocity
                : difference(partner.position,previous_other);
            previous_other = partner.position;
        }
        if (!surface_prediction_overlap(receiver,partner,same)) continue;
        const float previous_distance = previous_partner_alive
            ? squared(difference(receiver.position,state.partner_position))
            : 3.4028234663852886e38f;
        if (squared(difference(receiver.position,partner.position)) < previous_distance) {
            state = {partner_id,tick,partner.position,true};
            return;
        }
    }
}

bool surface_prediction_overlap(const SurfacePredictionBody &a,
                                const SurfacePredictionBody &b, bool omit) {
    const auto ba = prediction_box(a, omit), bb = prediction_box(b, omit);
    const Vector3 separation{a.position.x - b.position.x,
                             a.position.y - b.position.y,
                             a.position.z - b.position.z};
    const float reach = ba.reach + bb.reach;
    if (dot3(separation, separation) > reach * reach)
        return false;
    const Vector3 delta{bb.centre.x - ba.centre.x, 0,
                        bb.centre.z - ba.centre.z};
    // Wm3::IntrBox2Box2::Test uses the four projected rectangle axes.
    for (const Vector3 axis :
         {ba.axis[0], ba.axis[1], bb.axis[0], bb.axis[1]}) {
        const float ra = std::abs(dot2(axis, ba.axis[0])) * ba.extent[0] +
                         std::abs(dot2(axis, ba.axis[1])) * ba.extent[1];
        const float rb = std::abs(dot2(axis, bb.axis[0])) * bb.extent[0] +
                         std::abs(dot2(axis, bb.axis[1])) * bb.extent[1];
        if (std::abs(dot2(delta, axis)) > ra + rb)
            return false;
    }
    return true;
}

bool surface_prediction_closing(const SurfacePredictionBody &a,
                                const SurfacePredictionBody &b, bool omit) {
    if (!surface_prediction_overlap(a, b, omit))
        return false;
    const Vector3 relative{a.tick_velocity.x - b.tick_velocity.x,
                           a.tick_velocity.y - b.tick_velocity.y,
                           a.tick_velocity.z - b.tick_velocity.z};
    const Vector3 separation{a.position.x - b.position.x,
                             a.position.y - b.position.y,
                             a.position.z - b.position.z};
    return dot3(relative, relative) > 1e-6f && dot3(separation, relative) < 0.f;
}

float surface_turn_speed(float max_step, float turn_step, float turn_radius,
                         Vector3 to_goal, Vector3 forward, bool rotate_on_spot,
                         float rotate_threshold, float speed_fraction) {
    const float distance2 = to_goal.x * to_goal.x + to_goal.z * to_goal.z;
    if (rotate_on_spot && speed_fraction < rotate_threshold) {
        const float inv = 1.f / std::sqrt(distance2);
        const float alignment =
            forward.x * (to_goal.x * inv) + forward.z * (to_goal.z * inv);
        return alignment < .98f ? 0.f : max_step;
    }
    // The native plane is (x,-z); the absolute radius removes that sign here.
    const float cross = to_goal.x * forward.z - to_goal.z * forward.x;
    const float radius =
        cross == 0.f ? 0.f : std::abs((distance2 * .5f) / cross);
    if (radius < turn_radius) {
        if (radius == 0.f)
            return max_step;
        return (turn_step * radius) * .5f;
    }
    return std::max(0.f, std::min(radius, turn_radius));
}
} // namespace osc::sim
