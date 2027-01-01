#include "core/maths.h"

#include <algorithm>
#include <bit>
#include <limits>

using osc::f32;
using osc::f64;

namespace {

/// r * 2^n for a whole n. A product of doubles is exact here, so only the way back to a float
/// rounds, also for the very small ones.
f32 times_power_of_two(f32 r, f64 n) {
    const auto exponent = static_cast<osc::i32>(std::clamp(n, -400.0, 400.0));
    return static_cast<f32>(r * std::bit_cast<f64>(static_cast<osc::u64>(1023 + exponent) << 52));
}

bool whole(f64 v) { return std::nearbyint(v) == v; }

} // namespace

extern "C" {

// The three roundings under the root are the original's (exe 0x00acc603, 0x00acc4b3). From 1 on
// the root and atan2 give what it has as constants, and outside of -1..1 no number.
float osc_asinf(float x) { return cr_atan2f(x, std::sqrt((1.0f + x) * (1.0f - x))); }
float osc_acosf(float x) { return cr_atan2f(std::sqrt((1.0f + x) * (1.0f - x)), x); }

/// exe 0x009854ad. The product is rounded to a float, and with it goes most of the accuracy: at
/// 20 the answer is up to 11 floats off. Of an infinity it is no number.
float osc_expf(float x) {
    constexpr f64 kLog2OfE = 1.4426950408889634;
    const f32 t = static_cast<f32>(x * kLog2OfE);
    const f32 n = std::nearbyint(t);
    const f32 rest = t - n;
    return rest == rest ? times_power_of_two(cr_exp2f(rest), n) : rest;
}

/// exe 0x00acc8ad.
float osc_powf(float x, float y) {
    if (x != x || y != y) return x + y; // also for y = 0 and x = 1
    if (y == 0.0f) return 1.0f;
    const f64 size = std::fabs(f64{x});
    const bool negative = std::signbit(x) && whole(y) && !whole(y * 0.5);
    if (size == 0.0 || size > std::numeric_limits<f32>::max() || std::isinf(y)) {
        const f32 r = size == 1.0               ? 1.0f
                      : (size > 1.0) == (y > 0) ? std::numeric_limits<f32>::infinity()
                                                : 0.0f;
        return negative ? -r : r;
    }
    if (x < 0 && !whole(y)) return std::numeric_limits<f32>::quiet_NaN();
    const f64 t = y * cr_log2(size);
    const f64 n = std::nearbyint(t);
    const f32 r = times_power_of_two(cr_exp2f(static_cast<f32>(t - n)), n);
    return negative ? -r : r;
}

} // extern "C"
