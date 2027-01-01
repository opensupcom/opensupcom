#pragma once

#include "core/maths.h"
#include "core/types.hpp"

#include <cmath>
#include <random>

namespace osc::sim {

// The simulation's one random generator, for the engine and for the scripts' Random(), as in
// retail (exe 0x0074b4c6, 0x0040eb60, 0x0040e9f0). The same seed and the same calls give the
// same values on every machine. The std:: distributions do not, so the mappings below are
// retail's own. Never draw from interface code.
class SimRandom {
public:
    /// MT19937's own default, and retail's for an unseeded generator
    /// (0x0040ea40).
    static constexpr u64 kDefaultSeed = 5489;

    explicit SimRandom(u64 s = kDefaultSeed) { seed(s); }

    /// Retail's seed has 32 bits, that of a LAN lobby 64.
    void seed(u64 s) {
        seed_ = static_cast<u32>(s ^ (s >> 32));
        engine_.seed(seed_);
        draws_ = 0;
        has_spare_ = false;
        spare_ = 0;
    }

    u32 next_u32() {
        ++draws_;
        return static_cast<u32>(engine_());
    }

    /// Uniform in [0, 1], retail's `u * 2^-32` rounded to f32 (0x0040ea70).
    /// The rounding can reach exactly 1; retail's does too.
    f32 unit() { return static_cast<f32>(next_u32() * kPerU32); }

    /// Uniform between lo and hi, `lo + (hi - lo) * u * 2^-32` (0x006a1ca0).
    f32 range(f32 lo, f32 hi) {
        return static_cast<f32>(lo + (static_cast<f64>(hi) - lo) *
                                         (next_u32() * kPerU32));
    }

    /// Integer in [0, n): the high word of n * u (0x0076064d).
    u32 below(u32 n) {
        return static_cast<u32>((static_cast<u64>(next_u32()) * n) >> 32);
    }

    /// Normal deviate: Marsaglia's polar method, which makes two and keeps the
    /// second for the next call (0x0040eec0).
    f32 gaussian() {
        if (has_spare_) {
            has_spare_ = false;
            return spare_;
        }
        f32 x, y, s;
        do {
            x = static_cast<f32>(next_u32() * (2 * kPerU32) - 1);
            y = static_cast<f32>(next_u32() * (2 * kPerU32) - 1);
            s = x * x + y * y;
        } while (s >= 1.0f);
        const f32 scale = std::sqrt(-2.0f * maths::log(s) / s);
        spare_ = y * scale;
        has_spare_ = true;
        return x * scale;
    }

    // These three are the whole state, for the digest.
    u32 seed_value() const { return seed_; }
    u64 draws() const { return draws_; }
    bool has_spare() const { return has_spare_; }
    f32 spare() const { return spare_; }

private:
    static constexpr f64 kPerU32 = 1.0 / 4294967296.0;

    std::mt19937 engine_;
    u64 draws_ = 0;
    f32 spare_ = 0;
    u32 seed_ = 0;
    bool has_spare_ = false;
};

} // namespace osc::sim
