#pragma once
// What these files take from GCC and Clang and Visual C++ does not have. CMakeLists.txt puts this
// before each of them and has them compiled as C++: there is no integer of 128 bits here, and in
// C++ a class can be one. As C, atan2f.c and atanf.c would also seem to compile and then call
// functions that nobody has declared.

#include "core_math.h"

#if defined(_MSC_VER) && !defined(__clang__)

#include <bit>
#include <fenv.h>
#include <intrin.h>
#include <math.h>
#include <stdint.h>

/// An unsigned number of 128 bits, as far as these files need one: they only shift by 64.
struct osc_u128 {
    uint64_t low, high;
    osc_u128(uint64_t v, uint64_t h = 0) : low(v), high(h) {}
    operator uint64_t() const { return low; }
    osc_u128 operator*(uint64_t b) const { return {low * b, high * b + __umulh(low, b)}; }
    osc_u128 operator>>(int) const { return {high}; }
    osc_u128& operator+=(osc_u128 b) {
        low += b.low;
        high += b.high + (low < b.low);
        return *this;
    }
};
// `typedef unsigned __int128 u128;` becomes a typedef that nobody uses, and one of the class.
#define __int128 int osc_not_used; typedef osc_u128

#define __attribute__(x) __declspec(noinline) // no other is asked for
#define __builtin_expect(x, y) (x)
#define __builtin_fma fma
#define __builtin_fmaf fmaf
#define __builtin_fabs fabs
#define __builtin_fabsf fabsf
#define __builtin_fmax fmax
#define __builtin_round round
#define __builtin_copysign copysign
#define __builtin_copysignf copysignf
#define __builtin_inff() INFINITY
#define __builtin_nanf(x) NAN
#define __builtin_clz(x) std::countl_zero(static_cast<uint32_t>(x))
#define __builtin_clzll(x) std::countl_zero(static_cast<uint64_t>(x))
#define __builtin_ctzll(x) std::countr_zero(static_cast<uint64_t>(x))

// Whatever flags the build has, /fp:fast or /arch:AVX2 included, the bits stay the same. The last
// one is the files' own `#pragma STDC FENV_ACCESS ON`; without it 0.0f/0.0f is an error (C2124).
#pragma float_control(precise, on)
#pragma fp_contract(off)
#pragma fenv_access(on)

#endif
