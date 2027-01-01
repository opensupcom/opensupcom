#pragma once
/// core's words for places and turns, as the simulation's own.

#include "core/math_types.hpp"
#include "core/quaternion.hpp"

namespace osc::sim {

using Vector3 = osc::Vector3;
using osc::Quaternion;
using osc::euler_to_quat;
using osc::quat_multiply;
using osc::quat_nlerp;
using osc::quat_rotate;
using osc::rot_matrix_to_quat;

} // namespace osc::sim
