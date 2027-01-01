#pragma once
/// How something is turned, for all parts of the program. In `osc::sim` it has the same names.
#include "core/math_types.hpp"
#include "core/maths.h"
#include "core/types.hpp"

#include <cmath>

namespace osc {

struct Quaternion {
    f32 x = 0, y = 0, z = 0, w = 1;
    bool operator==(const Quaternion&) const = default;
};

inline Vector3 quat_rotate(const Quaternion& q, const Vector3& v) {
    f32 t2  =  q.w * q.x;
    f32 t3  =  q.w * q.y;
    f32 t4  =  q.w * q.z;
    f32 t5  = -q.x * q.x;
    f32 t6  =  q.x * q.y;
    f32 t7  =  q.x * q.z;
    f32 t8  = -q.y * q.y;
    f32 t9  =  q.y * q.z;
    f32 t10 = -q.z * q.z;
    return {
        2.0f * ((t8 + t10) * v.x + (t6 -  t4) * v.y + (t3 + t7) * v.z) + v.x,
        2.0f * ((t4 +  t6) * v.x + (t5 + t10) * v.y + (t9 - t2) * v.z) + v.y,
        2.0f * ((t7 -  t3) * v.x + (t2 +  t9) * v.y + (t5 + t8) * v.z) + v.z
    };
}

/// Normalized linear interpolation the shorter way round, as the original's (exe 0x004f2580).
inline Quaternion quat_nlerp(const Quaternion& a, const Quaternion& b, f32 t) {
    f32 dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    f32 sign = dot < 0 ? -1.0f : 1.0f;
    Quaternion r = {
        a.x + t * (sign * b.x - a.x),
        a.y + t * (sign * b.y - a.y),
        a.z + t * (sign * b.z - a.z),
        a.w + t * (sign * b.w - a.w)
    };
    f32 len = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w);
    if (len > 1e-8f) {
        f32 inv = 1.0f / len;
        r.x *= inv; r.y *= inv; r.z *= inv; r.w *= inv;
    } else {
        r = a; // Degenerate case (near-antipodal): return start quaternion
    }
    return r;
}

inline Quaternion quat_multiply(const Quaternion& a, const Quaternion& b) {
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z
    };
}

/// Heading about Y, pitch about X, roll about Z, applied in that order (YXZ).
inline Quaternion euler_to_quat(f32 heading, f32 pitch, f32 roll) {
    const auto [sh, ch] = maths::sincos(heading * 0.5f);
    const auto [sp, cp] = maths::sincos(pitch * 0.5f);
    const auto [sr, cr] = maths::sincos(roll * 0.5f);
    return {
        ch * sp * cr + sh * cp * sr,  // x
        sh * cp * cr - ch * sp * sr,  // y
        ch * cp * sr - sh * sp * cr,  // z
        ch * cp * cr + sh * sp * sr   // w
    };
}

/// Row-major, by Shepperd's method.
inline Quaternion rot_matrix_to_quat(const f32 m[9]) {
    f32 m00 = m[0], m01 = m[1], m02 = m[2];
    f32 m10 = m[3], m11 = m[4], m12 = m[5];
    f32 m20 = m[6], m21 = m[7], m22 = m[8];

    f32 trace = m00 + m11 + m22;
    Quaternion q;
    if (trace > 0) {
        f32 s = std::sqrt(trace + 1.0f) * 2.0f; // s = 4*w
        q.w = 0.25f * s;
        q.x = (m21 - m12) / s;
        q.y = (m02 - m20) / s;
        q.z = (m10 - m01) / s;
    } else if (m00 > m11 && m00 > m22) {
        f32 s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        q.w = (m21 - m12) / s;
        q.x = 0.25f * s;
        q.y = (m01 + m10) / s;
        q.z = (m02 + m20) / s;
    } else if (m11 > m22) {
        f32 s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        q.w = (m02 - m20) / s;
        q.x = (m01 + m10) / s;
        q.y = 0.25f * s;
        q.z = (m12 + m21) / s;
    } else {
        f32 s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        q.w = (m10 - m01) / s;
        q.x = (m02 + m20) / s;
        q.y = (m12 + m21) / s;
        q.z = 0.25f * s;
    }
    return q;
}

} // namespace osc
