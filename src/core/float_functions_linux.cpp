// sin, atan2 and their like for floats, in place of those of the system's library. std::atan2 of
// two f32 is atan2f, and that of glibc 2.39 misses the nearest float in one of six answers. The
// small match of determinism_digest_pin then differs from the one of a Mac with the first turn of
// a unit; with the nearest float it is the same. Worked out as a double and rounded once, the
// answer is the nearest float with every version of the library.
// The program's own definition comes before the library's, for every caller in the program. All
// are in one file, because the linker takes a file out of osc_core as a whole or not at all.

#if defined(__linux__)

#include <math.h>

extern "C" {

float sinf(float x) noexcept { return static_cast<float>(sin(static_cast<double>(x))); }
float cosf(float x) noexcept { return static_cast<float>(cos(static_cast<double>(x))); }
float tanf(float x) noexcept { return static_cast<float>(tan(static_cast<double>(x))); }
float asinf(float x) noexcept { return static_cast<float>(asin(static_cast<double>(x))); }
float acosf(float x) noexcept { return static_cast<float>(acos(static_cast<double>(x))); }
float atanf(float x) noexcept { return static_cast<float>(atan(static_cast<double>(x))); }
float expf(float x) noexcept { return static_cast<float>(exp(static_cast<double>(x))); }
float logf(float x) noexcept { return static_cast<float>(log(static_cast<double>(x))); }
float atan2f(float y, float x) noexcept {
    return static_cast<float>(atan2(static_cast<double>(y), static_cast<double>(x)));
}
float powf(float x, float y) noexcept {
    return static_cast<float>(pow(static_cast<double>(x), static_cast<double>(y)));
}
/// GCC makes one call of a sine and a cosine of the same angle.
void sincosf(float x, float* sine, float* cosine) noexcept {
    *sine = static_cast<float>(sin(static_cast<double>(x)));
    *cosine = static_cast<float>(cos(static_cast<double>(x)));
}

} // extern "C"

#endif // defined(__linux__)
