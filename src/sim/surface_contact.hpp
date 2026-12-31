#pragma once

#include "map/footprint.hpp"
#include "sim/entity.hpp"
#include "sim/surface_steering.hpp"
#include <array>
#include <vector>

namespace osc::sim {
class Unit;

struct ContactBox {
    Vector3 center;
    std::array<Vector3, 3> axis;
    std::array<f32, 3> extent;
};

struct SurfaceContact {
    bool intersects = false;
    Vector3 normal{};
    f32 depth = 0;
};

// The depth of the intersection, not the shortest way apart (Moho 0x10071330, FAF 0x00474830).
SurfaceContact box_surface_contact(const ContactBox &a, const ContactBox &b);
ContactBox world_collision_box(const Entity &entity);
// Does its body, a box or a ball, touch a box that stands upright and is high enough?
bool body_in_box(const Entity &entity, const ContactBox &upright);
// Does its world_collision_box touch one that stands upright? A ball has a box here, too.
bool collision_box_in(const Entity &entity, const ContactBox &upright);
// SizeX/2, SizeY, SizeZ/2 about the origin, whatever collision shape a script has set (Moho
// 0x102979e0).
ContactBox movement_query_box(const Unit &unit, const Vector3 &position);
f32 contact_box_bound(const ContactBox &box);
// Arrival compares the ogrids of the footprints, not distances (Moho 0x10216990). Rounds to the
// nearest, halves to even.
bool same_footprint_cell(const Vector3 &a, const Vector3 &b,
                         f32 footprint_x, f32 footprint_z);
// Moho 0x10218af0, mode 2. The callers add their own rules for layers and formations; this says
// nothing about overlap.
bool surface_prediction_pair_eligible(const Unit& self, const Unit& candidate);
// See surface_has_priority.
SurfacePriorityBody priority_body(const Unit& unit, const EntityRegistry& registry);
// A unit another one has to go round, as a path or a look ahead sees it.
struct Obstacle {
    ContactBox box;
    Vector3 half{};      // its axis-aligned half size
    bool round = false;  // a sphere, of radius half.x
    bool single = false; // its footprint is one ogrid
};
// Those in reach of `unit` round (x, z). `passing`: also units that moved in
// the last tick and units that would give way to it (filter mode 2 of DLL
// 0x10218af0; mode 1 leaves both out).
std::vector<Obstacle> obstacles_near(const Unit& unit, const EntityRegistry& registry,
                                     f32 x, f32 z, f32 reach, bool passing);
// Would a body whose footprint starts at `at` stand in it (DLL 0x102f4b40)?
bool obstacle_on(const map::Footprint& body, map::Ogrid at, const Obstacle& other);
// Is another unit where this one would stand (Moho 0x10214910)? Uses the body of the other,
// unlike formation_destination_clear. `standing_only` leaves out whoever moved in the last
// tick.
bool surface_footprint_occupied(const Unit& unit, const EntityRegistry& registry,
                                Vector3 point, bool passing = true);
// And on the straight way between two places (DLL 0x102f4ea0, FAF 0x007216d0)?
bool surface_way_occupied(const Unit& unit, const EntityRegistry& registry,
                          Vector3 from, Vector3 to, bool passing);
} // namespace osc::sim
