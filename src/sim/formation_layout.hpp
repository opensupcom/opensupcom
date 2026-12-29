#pragma once

#include "sim/entity.hpp" // Quaternion and quaternion rotation
#include <cstddef>
#include <functional>
#include <optional>
#include <vector>

namespace osc::sim {

// The engine's half of /lua/formations.lua. Each slot says which members its category admits.
struct FormationSlot {
    Vector3 offset{};
    float row = 0;
    std::vector<size_t> eligible_members;
};

struct FormationPlacement {
    size_t member = 0;
    size_t slot = 0;
    Vector3 offset{};
    float row = 0;
};

// The order of equal keys shows in the result, so this is not std::sort (Moho 0x101603b0).
std::vector<size_t> formation_slot_order(const std::vector<float> &keys);

// Positions are already in the frame of the assignment (Moho 0x10155700). The offsets are not
// recentred.
std::vector<FormationPlacement>
assign_formation_slots(const std::vector<Vector3> &member_positions,
                       const std::vector<FormationSlot> &slots,
                       const Quaternion &orientation, float spacing,
                       float largest_footprint);

// The point itself, then square rings around it, x first; a ring is finished before the limit
// of 2000 counts.
std::optional<Vector3>
find_formation_destination(Vector3 requested,
                           const std::function<bool(Vector3)> &available);

// By the larger of the two, not the sum (Moho 0x1018a8e0).
bool formation_destinations_conflict(Vector3 a, float size_a, Vector3 b,
                                     float size_b);

} // namespace osc::sim
