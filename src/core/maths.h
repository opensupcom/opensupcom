#pragma once
/// sin, atan2 and their like for floats: the same answer, to the last bit, with every compiler and
/// on every system. The libraries of the systems do not agree about them, and a match that is one
/// bit off soon is another match, so everything that calculates one takes these (`system_maths`
/// checks it). The scripts' math.* have the same ones, hence C.
///
/// The original has its answers from the x87 with a precision of 24 bits (exe 0x00743ed6). For sin,
/// cos, tan, atan, atan2, log and log10 that is the nearest float. For asin, acos, exp and pow it
/// rounds on the way as well, and so do ours.

#include "core_math.h"

#include <float.h>
#include <math.h>

#if defined(__FAST_MATH__) || defined(_M_FP_FAST) || FLT_EVAL_METHOD == 1 || FLT_EVAL_METHOD == 2
#error "A match needs sums that are rounded as they are written: no fast-math, no x87."
#endif

#ifdef __cplusplus
extern "C" {
#endif

float osc_asinf(float x);
float osc_acosf(float x);
float osc_expf(float x);
float osc_powf(float x, float y);

#ifdef __cplusplus
}

#include "core/types.hpp"

#include <bit>
#include <cmath>

namespace osc::maths {

inline f32 sin(f32 x) { return cr_sinf(x); }
inline f32 cos(f32 x) { return cr_cosf(x); }
inline f32 tan(f32 x) { return cr_tanf(x); }
inline f32 asin(f32 x) { return osc_asinf(x); }
inline f32 acos(f32 x) { return osc_acosf(x); }
inline f32 atan(f32 x) { return cr_atanf(x); }
inline f32 atan2(f32 y, f32 x) { return cr_atan2f(y, x); }
inline f32 exp(f32 x) { return osc_expf(x); }
inline f32 log(f32 x) { return cr_logf(x); }
inline f32 log10(f32 x) { return cr_log10f(x); }
inline f32 pow(f32 x, f32 y) { return osc_powf(x, y); }

struct SinCos {
    f32 sin, cos;
};
/// Both of one angle, for little more than the price of one.
inline SinCos sincos(f32 x) {
    SinCos r;
    cr_sincosf(x, &r.sin, &r.cos);
    return r;
}

/// The length of (x, y), and of (x, y, z). std::hypot rounds in another way in each library, and
/// the original rounds each step to a float (exe 0x005f7a93, 0x005b8771).
inline f32 length(f32 x, f32 y) { return std::sqrt(x * x + y * y); }
inline f32 length(f32 x, f32 y, f32 z) { return std::sqrt(x * x + y * y + z * z); }

/// The bits of a number for a checksum. What is no number counts as one and the same: 0/0 has the
/// sign bit on an Intel or AMD processor and not on an ARM one.
inline u32 bits(f32 x) { return x == x ? std::bit_cast<u32>(x) : 0x7fc00000u; }
inline u64 bits(f64 x) { return x == x ? std::bit_cast<u64>(x) : 0x7ff8000000000000u; }

// A double would be rounded on the way in without a word.
f32 sin(f64) = delete;
f32 cos(f64) = delete;
f32 tan(f64) = delete;
f32 asin(f64) = delete;
f32 acos(f64) = delete;
f32 atan(f64) = delete;
f32 atan2(f64, f64) = delete;
f32 exp(f64) = delete;
f32 log(f64) = delete;
f32 log10(f64) = delete;
f32 pow(f64, f64) = delete;
SinCos sincos(f64) = delete;
f32 length(f64, f64) = delete;
f32 length(f64, f64, f64) = delete;

} // namespace osc::maths
#endif
