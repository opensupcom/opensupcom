#pragma once

// 4x4 matrices as 16 floats, column-major: m[col * 4 + row].

#include "core/maths.h"
#include "core/types.hpp"
#include "sim/entity.hpp" // Vector3, Quaternion

#include <cmath>

namespace osc::sim {

inline void mat4_mul(f32* C, const f32* A, const f32* B) {
    for (int col = 0; col < 4; col++) {
        for (int row = 0; row < 4; row++) {
            C[col * 4 + row] =
                A[0 * 4 + row] * B[col * 4 + 0] +
                A[1 * 4 + row] * B[col * 4 + 1] +
                A[2 * 4 + row] * B[col * 4 + 2] +
                A[3 * 4 + row] * B[col * 4 + 3];
        }
    }
}

inline void mat4_from_quat_pos(f32* out, const Quaternion& q, const Vector3& p) {
    f32 xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    f32 xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    f32 wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    out[0]  = 1.0f - 2.0f * (yy + zz);
    out[1]  = 2.0f * (xy + wz);
    out[2]  = 2.0f * (xz - wy);
    out[3]  = 0.0f;
    out[4]  = 2.0f * (xy - wz);
    out[5]  = 1.0f - 2.0f * (xx + zz);
    out[6]  = 2.0f * (yz + wx);
    out[7]  = 0.0f;
    out[8]  = 2.0f * (xz + wy);
    out[9]  = 2.0f * (yz - wx);
    out[10] = 1.0f - 2.0f * (xx + yy);
    out[11] = 0.0f;
    out[12] = p.x;
    out[13] = p.y;
    out[14] = p.z;
    out[15] = 1.0f;
}

/// About 'x', 'y' or 'z', in radians.
inline void mat4_axis_angle(f32* out, char axis, f32 rad) {
    const auto [s, c] = maths::sincos(rad);
    for (int i = 0; i < 16; i++) out[i] = (i % 5 == 0) ? 1.0f : 0.0f;
    switch (axis) {
    case 'x': case 'X':
        out[5] = c;  out[6] = s;   out[9] = -s; out[10] = c; break;
    case 'z': case 'Z':
        out[0] = c;  out[1] = s;   out[4] = -s; out[5] = c;  break;
    default: // 'y'
        out[0] = c;  out[2] = -s;  out[8] = s;  out[10] = c; break;
    }
}

inline void mat4_translation(f32* out, f32 x, f32 y, f32 z) {
    for (int i = 0; i < 16; i++) out[i] = (i % 5 == 0) ? 1.0f : 0.0f;
    out[12] = x; out[13] = y; out[14] = z;
}

/// For affine matrices, scale included. The identity if there is no inverse.
inline void mat4_affine_inverse(f32* out, const f32* m) {
    f32 a00 = m[0], a10 = m[1], a20 = m[2];
    f32 a01 = m[4], a11 = m[5], a21 = m[6];
    f32 a02 = m[8], a12 = m[9], a22 = m[10];
    f32 c00 = a11 * a22 - a12 * a21;
    f32 c01 = a12 * a20 - a10 * a22;
    f32 c02 = a10 * a21 - a11 * a20;
    f32 det = a00 * c00 + a01 * c01 + a02 * c02;
    if (std::abs(det) < 1e-12f) {
        for (int i = 0; i < 16; i++) out[i] = (i % 5 == 0) ? 1.0f : 0.0f;
        return;
    }
    f32 inv_det = 1.0f / det;
    f32 r00 = c00 * inv_det;
    f32 r01 = (a02 * a21 - a01 * a22) * inv_det;
    f32 r02 = (a01 * a12 - a02 * a11) * inv_det;
    f32 r10 = c01 * inv_det;
    f32 r11 = (a00 * a22 - a02 * a20) * inv_det;
    f32 r12 = (a02 * a10 - a00 * a12) * inv_det;
    f32 r20 = c02 * inv_det;
    f32 r21 = (a01 * a20 - a00 * a21) * inv_det;
    f32 r22 = (a00 * a11 - a01 * a10) * inv_det;
    out[0] = r00; out[1] = r10; out[2] = r20; out[3] = 0.0f;
    out[4] = r01; out[5] = r11; out[6] = r21; out[7] = 0.0f;
    out[8] = r02; out[9] = r12; out[10] = r22; out[11] = 0.0f;
    f32 tx = m[12], ty = m[13], tz = m[14];
    out[12] = -(r00 * tx + r01 * ty + r02 * tz);
    out[13] = -(r10 * tx + r11 * ty + r12 * tz);
    out[14] = -(r20 * tx + r21 * ty + r22 * tz);
    out[15] = 1.0f;
}

} // namespace osc::sim
