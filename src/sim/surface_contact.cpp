#include "sim/surface_contact.hpp"
#include "sim/unit.hpp"
#include "sim/entity_registry.hpp"
#include "core/maths.h"

#include <algorithm>
#include <cmath>

namespace osc::sim {
namespace {
const CategoryName kNaval{"NAVAL"}, kAir{"AIR"};
}

bool surface_prediction_pair_eligible(const Unit& unit, const Unit& other) {
    if (&unit == &other || other.destroyed() || other.is_killed() ||
        other.max_speed() <= 0 ||
        other.motion_type() == "RULEUMT_None" ||
        other.attached() || other.layer() != unit.layer())
        return false;
    if (unit.has_category(kNaval) && !other.has_category(kNaval)) return false;
    if (other.has_category(kAir) &&
        (other.layer() == "Air" || other.has_transport_controller())) return false;
    // The whole byte is tested, not a second bit.
    if ((unit.footprint_flags() & 1) && other.footprint_flags() == 0) return false;
    if (unit.waits_for_transport() && other.waits_for_transport() &&
        unit.focus_entity_id() == other.focus_entity_id()) return false;
    if (unit.upgrading() && other.creator_id() == unit.entity_id())
        return false;
    return true;
}

namespace {

/// Which units the way of one leads round. It keeps what it has found out about that one.
class Heeded {
public:
    Heeded(const Unit& unit, const EntityRegistry& registry, bool passing)
        : unit_(unit), registry_(registry), passing_(passing) {}

    /// The cheap questions come first; most units near by are on the move.
    bool operator()(const Entity& e) {
        if (&e == &unit_ || e.is_killed()) return false;
        // Mode 1 leaves out whoever moved: its two last positions differ
        // (10218b34..4d).
        if (!passing_ && e.has_moved()) return false;
        const auto& other = static_cast<const Unit&>(e);
        // Moho 0x102f4c88, before the filter for pairs, which judges land units otherwise.
        if (other.layer() == "Air" || other.layer() == "Sub" ||
            (other.layer() == "Land" && (unit_.footprint_flags() & 1) &&
             !(other.footprint_flags() & 1)) ||
            !surface_prediction_pair_eligible(unit_, other))
            return false;
        const auto& a = unit_.command_queue();
        const auto& b = other.command_queue();
        if (!a.empty() && !b.empty() && a.front().type != CommandType::Attack &&
            b.front().type != CommandType::Attack && a.front().formation &&
            a.front().formation == b.front().formation &&
            unit_.is_air_unit() == other.is_air_unit())
            return false;
        // Nor does mode 1 heed who has to give way to this one: it is walked up to and pushed
        // (exe 0x00635aa9). Who waits for a transport is gone round by everybody else
        // (0x00635ad4). Ours: so is who is not finished, since it cannot be pushed until it is.
        if (!passing_ && !other.is_being_built()) {
            if (other.has_category(kAir) && other.army() == unit_.army()) return false;
            if (unit_.waits_for_transport() || !other.waits_for_transport()) {
                if (!own_) own_ = priority_body(unit_, registry_);
                if (surface_has_priority(*own_, priority_body(other, registry_))) return false;
            }
        }
        return true;
    }

private:
    const Unit& unit_;
    const EntityRegistry& registry_;
    const bool passing_;
    std::optional<SurfacePriorityBody> own_;
};

Obstacle obstacle_of(const Unit& other) {
    const auto& shape = other.collision_shape();
    Obstacle o;
    o.box = world_collision_box(other);
    o.round = shape.type != CollisionShapeType::BOX;
    if (o.round) {
        o.half = {shape.sx, shape.sx, shape.sx};
    } else {
        for (int axis = 0; axis < 3; ++axis) {
            o.half.x += std::abs(o.box.axis[axis].x) * o.box.extent[axis];
            o.half.y += std::abs(o.box.axis[axis].y) * o.box.extent[axis];
            o.half.z += std::abs(o.box.axis[axis].z) * o.box.extent[axis];
        }
    }
    o.single = std::max(other.footprint_size_x(), other.footprint_size_z()) <= 1;
    return o;
}

} // namespace

std::vector<Obstacle> obstacles_near(const Unit& unit, const EntityRegistry& registry,
                                     f32 x, f32 z, f32 reach, bool passing) {
    std::vector<Obstacle> found;
    Heeded heeded(unit, registry, passing);
    for (const Entity* e : registry.units_touching(x, z, reach))
        if (heeded(*e)) found.push_back(obstacle_of(static_cast<const Unit&>(*e)));
    return found;
}

bool obstacle_on(const map::Footprint& body, map::Ogrid at, const Obstacle& o) {
    const f32 x0 = static_cast<f32>(at.x), z0 = static_cast<f32>(at.z);
    const f32 size = std::max(body.size_x, body.size_z);
    if (o.box.center.x + o.half.x < x0 || o.box.center.x - o.half.x > x0 + size ||
        o.box.center.z + o.half.z < z0 || o.box.center.z - o.half.z > z0 + size ||
        o.box.center.y + o.half.y < -1000 || o.box.center.y - o.half.y > 1000)
        return false;
    if (o.single) return true; // native accepts the broad-phase result for 1-cell bodies
    // Around the middle of the broad square, but with the footprint's own sides (Moho
    // 0x102f4d99).
    const ContactBox query{{x0 + size * .5f, 0, z0 + size * .5f},
                           {{{1,0,0},{0,1,0},{0,0,1}}},
                           {body.size_x * .5f, 1000.f, body.size_z * .5f}};
    if (o.round) {
        const f32 dx = std::max(std::abs(o.box.center.x - query.center.x) - query.extent[0], 0.f);
        const f32 dz = std::max(std::abs(o.box.center.z - query.center.z) - query.extent[2], 0.f);
        return dx * dx + dz * dz <= o.half.x * o.half.x;
    }
    // The same test as for contacts (Moho 0x100eb1c6).
    return box_surface_contact(o.box, query).intersects;
}

bool surface_footprint_occupied(const Unit& unit, const EntityRegistry& registry,
                                Vector3 point, bool passing) {
    const map::Footprint body = unit.footprint();
    const map::Ogrid at = body.origin(point.x, point.z);
    const f32 half = std::max(body.size_x, body.size_z) * .5f;
    Heeded heeded(unit, registry, passing);
    const f32 x = at.x + half, z = at.z + half;
    return registry.any_unit_touching(x, z, half * 1.41421356f, [&](const Entity& e) {
        const f32 near = half + e.collision_reach() + .5f; // more than all rounding here
        return std::abs(e.position().x - x) <= near && std::abs(e.position().z - z) <= near &&
               heeded(e) && obstacle_on(body, at, obstacle_of(static_cast<const Unit&>(e)));
    });
}

static bool ball_touches(const Vector3& center, f32 radius, const ContactBox& upright) {
    const f32 x = center.x - upright.center.x, z = center.z - upright.center.z;
    const auto beyond = [&](int i) {
        const auto& axis = upright.axis[i];
        return std::max(std::abs(x * axis.x + z * axis.z) - upright.extent[i], 0.f);
    };
    return beyond(0) * beyond(0) + beyond(2) * beyond(2) <= radius * radius;
}

bool surface_way_occupied(const Unit& unit, const EntityRegistry& registry,
                          Vector3 from, Vector3 to, bool passing) {
    const f32 dx = to.x - from.x, dz = to.z - from.z;
    const f32 length = std::sqrt(dx * dx + dz * dz);
    if (length <= 0) return false;
    // 102f4f4d..5045: as wide as 0.5556 of the body's SizeX to either side.
    const Vector3 along{dx / length, 0, dz / length};
    const ContactBox way{{(from.x + to.x) * .5f, 0, (from.z + to.z) * .5f},
                         {{{along.z, 0, -along.x}, {0, 1, 0}, along}},
                         {unit.blueprint_size().x * 0.555555582f, 1000.f, length * .5f}};
    Heeded heeded(unit, registry, passing);
    return registry.any_unit_on_way(from, to, way.extent[0], [&](const Entity& e) {
        return heeded(e) && body_in_box(e, way);
    });
}

bool body_in_box(const Entity& entity, const ContactBox& upright) {
    const auto& shape = entity.collision_shape();
    if (shape.type == CollisionShapeType::NONE) return false;
    const ContactBox body = world_collision_box(entity);
    return shape.type == CollisionShapeType::BOX ? box_surface_contact(body, upright).intersects
                                                 : ball_touches(body.center, shape.sx, upright);
}

bool collision_box_in(const Entity& entity, const ContactBox& upright) {
    // Who is well inside or well outside need not be measured on all fifteen axes: his box is
    // within `reach` of where he is, with an ogrid to spare for the rounding.
    const auto& s = entity.collision_shape();
    const f32 reach = maths::length(s.cx, s.cy, s.cz) + maths::length(s.sx, s.sy, s.sz) + 1.f;
    const Vector3 at{entity.position().x - upright.center.x, entity.position().y - upright.center.y,
                     entity.position().z - upright.center.z};
    const f32 across = std::abs(at.x * upright.axis[0].x + at.z * upright.axis[0].z),
              along = std::abs(at.x * upright.axis[2].x + at.z * upright.axis[2].z);
    if (across > upright.extent[0] + reach || along > upright.extent[2] + reach) return false;
    if (across < upright.extent[0] - reach && along < upright.extent[2] - reach &&
        std::abs(at.y) < upright.extent[1] - reach)
        return true;
    return box_surface_contact(world_collision_box(entity), upright).intersects;
}

bool same_footprint_cell(const Vector3 &a, const Vector3 &b,
                         f32 footprint_x, f32 footprint_z) {
    // To the nearest, halves to even.
    return std::nearbyint(a.x - footprint_x * .5f) ==
               std::nearbyint(b.x - footprint_x * .5f) &&
           std::nearbyint(a.z - footprint_z * .5f) ==
               std::nearbyint(b.z - footprint_z * .5f);
}
namespace {
f32 dot(const Vector3 &a, const Vector3 &b) {
    return (a.x * b.x + a.y * b.y) + a.z * b.z;
}
Vector3 cross(const Vector3 &a, const Vector3 &b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z,
            a.x * b.y - a.y * b.x};
}
std::array<Vector3, 3> axes(const Quaternion &q) {
    return {quat_rotate(q, {1, 0, 0}), quat_rotate(q, {0, 1, 0}),
            quat_rotate(q, {0, 0, 1})};
}
std::array<f32, 2> projection(const ContactBox &b, const Vector3 &axis) {
    // DLL 0x10072050: project centre and sum the three absolute projections.
    const f32 center =
        (b.center.y * axis.y + b.center.z * axis.z) + b.center.x * axis.x;
    // Double precision until the radius is complete, as on the x87. Rounding earlier can change
    // which of two parallel axes wins.
    const auto projected_axis = [&](int i) {
        return (double(b.axis[i].y) * axis.y + double(b.axis[i].z) * axis.z) +
               double(b.axis[i].x) * axis.x;
    };
    const f32 radius =
        static_cast<f32>((std::abs(projected_axis(2)) * b.extent[2] +
                          std::abs(projected_axis(1)) * b.extent[1]) +
                         std::abs(projected_axis(0)) * b.extent[0]);
    return {center - radius, center + radius};
}
} // namespace

SurfaceContact box_surface_contact(const ContactBox &a, const ContactBox &b) {
    std::array<Vector3, 15> candidate;
    std::copy(a.axis.begin(), a.axis.end(), candidate.begin());
    std::copy(b.axis.begin(), b.axis.end(), candidate.begin() + 3);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            candidate[6 + 3 * i + j] = cross(a.axis[i], b.axis[j]);
    std::array<f32, 15> overlaps;
    for (int i = 0; i < 15; ++i) {
        const auto pa = projection(a, candidate[i]);
        const auto pb = projection(b, candidate[i]);
        if (pa[0] > pb[1] || pb[0] > pa[1])
            return {};
        overlaps[i] = std::min(pa[1], pb[1]) - std::max(pa[0], pb[0]);
    }
    f32 minimum = 1e9f; // DLL 0x1076c718
    int selected = -1;
    for (int i = 0; i < 15; ++i) {
        const f32 length2 = dot(candidate[i], candidate[i]);
        if (length2 < 1e-6f)
            continue; // DLL 0x1071d82c, squared length
        const double inv_length = 1.0 / std::sqrt(double(length2));
        overlaps[i] *= static_cast<f32>(inv_length);
        candidate[i].x = static_cast<f32>(candidate[i].x * inv_length);
        candidate[i].y = static_cast<f32>(candidate[i].y * inv_length);
        candidate[i].z = static_cast<f32>(candidate[i].z * inv_length);
        if (overlaps[i] < minimum) {
            minimum = overlaps[i];
            selected = i;
        }
    }
    if (selected < 0)
        return {};
    Vector3 normal = candidate[selected];
    const Vector3 delta{b.center.x - a.center.x, b.center.y - a.center.y,
                        b.center.z - a.center.z};
    if (dot(delta, normal) > 0) {
        normal.x = -normal.x;
        normal.y = -normal.y;
        normal.z = -normal.z;
    }
    if (selected >= 6) {
        // Where two edges meet, retail finds the points but leaves normal and depth at zero,
        // and so nothing is pushed (Moho 0x10071bec).
        const int i = (selected - 6) / 3, j = (selected - 6) % 3;
        if (std::abs(dot(a.axis[i], cross(b.axis[j], normal))) < 1e-6f)
            return {};
        return {true, {}, 0};
    }
    return {true, normal, minimum};
}

ContactBox world_collision_box(const Entity &e) {
    const auto &s = e.collision_shape();
    const auto offset = quat_rotate(e.orientation(), {s.cx, s.cy, s.cz});
    const auto p = e.position();
    return {{p.x + offset.x, p.y + offset.y, p.z + offset.z},
            axes(e.orientation()),
            {s.sx, s.sy, s.sz}};
}

ContactBox movement_query_box(const Unit &u, const Vector3 &p) {
    const auto s = u.blueprint_size();
    return {p, axes(u.orientation()), {s.x * .5f, s.y, s.z * .5f}};
}

f32 contact_box_bound(const ContactBox &b) {
    return std::sqrt(b.extent[0] * b.extent[0] + b.extent[1] * b.extent[1] +
                     b.extent[2] * b.extent[2]);
}
} // namespace osc::sim
