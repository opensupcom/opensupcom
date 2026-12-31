// What a match calculates with gives the same bits with every compiler and on every system. The
// checksums below are of the right answers, worked out by another program with 200 bits and rounded
// as core/maths.h says. If one differs, the functions are at fault and not the checksum.
// docs/same-on-every-system.md says what to do then.

#include "core/maths.h"
#include "sim/sim_random.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>
#include <set>
#include <string>

using namespace osc;

namespace {

std::set<std::string> failures;

void check(bool good, const std::string& what) {
    if (!good && failures.insert(what).second) std::printf("FAIL: %s\n", what.c_str());
}

/// Always the same numbers, from plain sums that every computer has alike.
class Arguments {
public:
    f32 between(f32 lo, f32 hi) {
        state_ ^= state_ << 13;
        state_ ^= state_ >> 17;
        state_ ^= state_ << 5;
        return lo + (hi - lo) * (static_cast<f32>(state_ >> 8) / 16777216.0f);
    }

private:
    u32 state_ = 2463534242u;
};

class Checksum {
public:
    void add(f32 answer) {
        const u32 bits = maths::bits(answer);
        for (int shift = 0; shift < 32; shift += 8) value_ = (value_ ^ ((bits >> shift) & 255)) * 1099511628211ull;
    }
    void expect(const std::string& name, u64 right) const {
        std::printf("%-22s %016llx\n", name.c_str(), static_cast<unsigned long long>(value_));
        check(value_ == right, name + " gives other bits here than elsewhere");
    }

private:
    u64 value_ = 14695981039346656037ull;
};

/// How many floats lie between two of the same sign.
i32 floats_apart(f32 a, f32 b) {
    return std::abs(std::bit_cast<i32>(a) - std::bit_cast<i32>(b));
}

constexpr int kArguments = 4096;

struct Function {
    const char* name;
    f32 lo, hi, lo2, hi2;
    std::function<f32(f32, f32)> ours;
    std::function<f64(f64, f64)> exact; // by the library of the system, for doubles
    i32 most_off;                       // floats beside the nearest one
    u64 checksum;
};

const Function kFunctions[] = {
    {"sin", -600, 600, 0, 1, [](f32 x, f32) { return maths::sin(x); }, [](f64 x, f64) { return std::sin(x); }, 0,
     0xcc4aaa6aecf75039},
    {"cos", -600, 600, 0, 1, [](f32 x, f32) { return maths::cos(x); }, [](f64 x, f64) { return std::cos(x); }, 0,
     0xfa612dfd967a7f73},
    {"tan", -7, 7, 0, 1, [](f32 x, f32) { return maths::tan(x); }, [](f64 x, f64) { return std::tan(x); }, 0,
     0xf85dfeb34617a155},
    {"asin", -1, 1, 0, 1, [](f32 x, f32) { return maths::asin(x); }, [](f64 x, f64) { return std::asin(x); }, 2,
     0xb0050b9988d2ae0b},
    {"acos", -1, 1, 0, 1, [](f32 x, f32) { return maths::acos(x); }, [](f64 x, f64) { return std::acos(x); }, 2,
     0xca456beb56aa977b},
    {"atan", -20, 20, 0, 1, [](f32 x, f32) { return maths::atan(x); }, [](f64 x, f64) { return std::atan(x); }, 0,
     0x0a7b87a98abd8d43},
    {"atan2", -600, 600, -600, 600, [](f32 y, f32 x) { return maths::atan2(y, x); },
     [](f64 y, f64 x) { return std::atan2(y, x); }, 0, 0x126486698013ec27},
    {"exp", -20, 20, 0, 1, [](f32 x, f32) { return maths::exp(x); }, [](f64 x, f64) { return std::exp(x); }, 12,
     0x5f31d3ba75ae71b1},
    {"log", 0, 9000, 0, 1, [](f32 x, f32) { return maths::log(x); }, [](f64 x, f64) { return std::log(x); }, 0,
     0x71be5c085f5dc471},
    {"log10", 0, 9000, 0, 1, [](f32 x, f32) { return maths::log10(x); }, [](f64 x, f64) { return std::log10(x); }, 0,
     0x38477d3565347727},
    {"pow", 0, 30, -7, 9, [](f32 x, f32 y) { return maths::pow(x, y); }, [](f64 x, f64 y) { return std::pow(x, y); }, 1,
     0xb539bc8da8f000b1},
    {"length", -600, 600, -600, 600, [](f32 x, f32 y) { return maths::length(x, y); },
     [](f64 x, f64 y) { return std::sqrt(x * x + y * y); }, 1, 0x4ad4e992c9565bd9},
};

/// The compiler may not work out what is asked here, or it would not be a test of the program.
template <typename T>
T unknown(T v) {
    volatile T hidden = v;
    return hidden;
}

void sums_are_rounded_as_written() {
    // One operation for both would keep the last bit of the product, and give 2^-24.
    const f32 a = unknown(1.0f + 0x1p-12f), c = unknown(-1.0f - 0x1p-11f);
    check(a * a + c == 0.0f, "a * b + c is joined into one operation: see cmake/same_numbers.cmake");
    const f64 d = unknown(1.0 + 0x1p-27), e = unknown(-1.0 - 0x1p-26);
    check(d * d + e == 0.0, "a * b + c is joined into one operation for doubles: see cmake/same_numbers.cmake");
    check(unknown(0x1p-126f) * unknown(0.5f) > 0.0f, "the smallest floats become 0");
    check(std::nearbyint(unknown(2.5f)) == 2.0f && std::nearbyint(unknown(-1.5f)) == -2.0f, "halves are not rounded to even");
    const f32 none = unknown(0.0f) / unknown(0.0f);
    check(maths::bits(none) == maths::bits(-none) && maths::bits(f64{none}) == maths::bits(-f64{none}),
          "what is no number has another checksum");
    // The root needs no function of ours, because it is exact by definition.
    Arguments arguments;
    for (int i = 0; i < kArguments; ++i) {
        const f32 x = arguments.between(0, 9000);
        check(std::sqrt(x) == static_cast<f32>(std::sqrt(f64{x})), "sqrt is not the nearest float");
    }
}

void functions() {
    for (const Function& f : kFunctions) {
        Arguments arguments;
        Checksum sum;
        i32 most_off = 0;
        for (int i = 0; i < kArguments; ++i) {
            const f32 x = arguments.between(f.lo, f.hi), y = arguments.between(f.lo2, f.hi2);
            const f32 ours = f.ours(x, y);
            sum.add(ours);
            most_off = std::max(most_off, floats_apart(ours, static_cast<f32>(f.exact(x, y))));
        }
        sum.expect(f.name, f.checksum);
        check(most_off <= f.most_off, std::string(f.name) + " is further from the exact answer than it should be");
    }

    Arguments arguments;
    Checksum in_space;
    for (int i = 0; i < kArguments; ++i) {
        const f32 x = arguments.between(-600, 600), y = arguments.between(-600, 600), z = arguments.between(-600, 600);
        in_space.add(maths::length(x, y, z));
        check(floats_apart(maths::length(x, y, z), static_cast<f32>(std::sqrt(f64{x} * x + f64{y} * y + f64{z} * z))) <= 1,
              "the length in space is further from the exact answer than it should be");
        const auto both = maths::sincos(x);
        check(both.sin == maths::sin(x) && both.cos == maths::cos(x), "sincos gives something else than sin and cos");
    }
    in_space.expect("length in space", 0x3b16da7400b02437);

    // An angle so large that it takes more than a double to find its place in the circle.
    for (const f32 x : {1e9f, -3e20f, std::numeric_limits<f32>::max()})
        check(maths::sincos(x).sin == static_cast<f32>(std::sin(f64{x})) && maths::cos(x) == static_cast<f32>(std::cos(f64{x})) &&
                  maths::tan(x) == static_cast<f32>(std::tan(f64{x})),
              "the sine of a very large angle");
}

/// asin, acos, exp and pow round on the way as the original does.
void roundings_of_the_original() {
    Arguments arguments;
    for (int i = 0; i < kArguments; ++i) {
        const f32 x = arguments.between(-1, 1), y = arguments.between(-9, 9);
        const f32 root = std::sqrt((1 + x) * (1 - x));
        check(maths::asin(x) == static_cast<f32>(std::atan2(f64{x}, f64{root})), "asin does not go by the rounded root");
        check(maths::acos(x) == static_cast<f32>(std::atan2(f64{root}, f64{x})), "acos does not go by the rounded root");

        const f32 twos = static_cast<f32>(y / std::log(2.0)), whole = std::nearbyint(twos);
        check(maths::exp(y) == std::ldexp(static_cast<f32>(std::exp2(f64{twos - whole})), static_cast<int>(whole)),
              "exp does not go by the rounded power of two");

        const f64 power = y * std::log2(std::abs(f64{x})), steps = std::nearbyint(power);
        const f32 rest = static_cast<f32>(power - steps);
        check(maths::pow(std::abs(x), y) == static_cast<f32>(std::ldexp(f64{static_cast<f32>(std::exp2(f64{rest}))}, static_cast<int>(steps))),
              "pow does not go by the rounded power of two");
    }

    constexpr f32 kInfinite = std::numeric_limits<f32>::infinity(), kPi = 3.14159265358979f;
    check(maths::asin(1.0f) == kPi / 2 && maths::asin(-1.0f) == -kPi / 2 && std::isnan(maths::asin(1.0001f)), "the ends of asin");
    check(maths::acos(1.0f) == 0 && maths::acos(-1.0f) == kPi && std::isnan(maths::acos(-2.0f)), "the ends of acos");
    // Of an infinity it subtracts it from itself.
    check(maths::exp(0.0f) == 1 && maths::exp(1000.0f) == kInfinite && maths::exp(-1000.0f) == 0 && std::isnan(maths::exp(kInfinite)),
          "the ends of exp");
    // Whole powers are exact as long as a float can hold them.
    for (int base = 1; base <= 10; ++base) {
        f32 product = 1;
        for (int power = 0; power <= 7; ++power, product *= static_cast<f32>(base))
            check(maths::pow(static_cast<f32>(base), static_cast<f32>(power)) == product &&
                      maths::pow(static_cast<f32>(-base), static_cast<f32>(power)) == (power % 2 ? -product : product),
                  "a whole power is not exact");
    }
    check(maths::pow(4.0f, 0.5f) == 2 && std::isnan(maths::pow(-8.0f, 0.5f)), "pow by a half");
    check(maths::pow(2.0f, -149.0f) == std::numeric_limits<f32>::denorm_min() && maths::pow(2.0f, 128.0f) == kInfinite, "the ends of pow");
    check(maths::pow(0.0f, 0.0f) == 1 && maths::pow(0.0f, 2.0f) == 0 && maths::pow(0.0f, -2.0f) == kInfinite &&
              maths::pow(-0.0f, -3.0f) == -kInfinite,
          "powers of 0");
    check(maths::pow(0.5f, kInfinite) == 0 && maths::pow(-kInfinite, 3.0f) == -kInfinite, "pow and infinity");
    // C says 1, the original not.
    check(std::isnan(maths::pow(std::numeric_limits<f32>::quiet_NaN(), 0.0f)), "pow of what is no number");
}

void chance() {
    sim::SimRandom random(4711);
    Checksum sum;
    for (int i = 0; i < kArguments; ++i) {
        sum.add(random.unit());
        sum.add(random.range(-3, 5));
        sum.add(static_cast<f32>(random.below(1000)));
        sum.add(random.gaussian());
    }
    sum.expect("SimRandom", 0x4f6093f6e31cb12d);
}

/// What an expression gives in a state of Lua.
f32 number(lua_State* L, const std::string& expression) {
    const std::string code = "return " + expression;
    if (luaL_loadbuffer(L, code.data(), code.size(), code.c_str()) != 0 || lua_pcall(L, 0, 1, 0) != 0)
        check(false, code + ": " + lua_tostring(L, -1));
    const f32 answer = lua_isboolean(L, -1) ? static_cast<f32>(lua_toboolean(L, -1)) : lua_tonumber(L, -1);
    lua_pop(L, 1);
    return answer;
}

lua_State* new_state() {
    lua_State* L = lua_open();
    luaopen_base(L);
    luaopen_string(L);
    luaopen_math(L);
    lua_settop(L, 0);
    return L;
}

void scripts() {
    lua_State* L = new_state();
    for (const Function& f : kFunctions) {
        const std::string name = f.name;
        if (name == "length") continue;
        Arguments arguments;
        Checksum sum;
        lua_getglobal(L, "math");
        lua_pushstring(L, f.name);
        lua_rawget(L, -2);
        for (int i = 0; i < kArguments; ++i) {
            lua_pushvalue(L, -1);
            lua_pushnumber(L, arguments.between(f.lo, f.hi));
            lua_pushnumber(L, arguments.between(f.lo2, f.hi2));
            check(lua_pcall(L, 2, 1, 0) == 0, "math." + name + " raises an error");
            sum.add(lua_tonumber(L, -1));
            lua_pop(L, 1);
        }
        lua_settop(L, 0);
        sum.expect("math." + name, f.checksum);
    }

    // What Visual C++'s rand gives first, from the seed 1. What another state draws changes nothing.
    lua_State* other = new_state();
    const int row[] = {41, 18467, 6334, 26500, 19169, 15724, 11478, 29358};
    for (const int drawn : row) {
        check(number(L, "math.random()") == static_cast<f32>(drawn) * (1.0f / 32767), "math.random() draws other numbers");
        number(other, "math.random()");
        number(other, "math.random()");
    }
    number(L, "math.randomseed(1)");
    for (const int drawn : row)
        check(number(L, "math.random(100)") == std::floor(drawn / 32767.0 * 100) + 1, "math.random(100) draws other numbers");
    number(L, "math.randomseed(1)");
    for (const int drawn : row)
        check(number(L, "math.random(-3, 6)") == std::floor(drawn / 32767.0 * 10) - 3, "math.random(-3, 6) draws other numbers");
    lua_close(other);

    for (const char* right : {
             // FAF's SetBallisticAcceleration looks for the '#'.
             "tostring(1/0) == '1.#INF'", "tostring(-1/0) == '-1.#INF'", "tostring(0/0) == '-1.#IND'",
             "tostring(0.1) == '0.10000000149012'", "tonumber('0.1') == 0.1", "tostring(1e30) == '1.0000000150475e+30'",
             // Bits of what does not fit into 32, or is negative.
             "(-1 & 255) == 255", "((1/0) | 0) == 0", "((0/0) | 0) == 0", "(1e30 | 0) == 0", "(1 << 33) == 2",
             "string.format('%x', -1) == 'ffffffff'", "string.format('%d', 1e30) == '-2147483648'",
             "string.format('%d', 0/0) == '-2147483648'",
             "string.format('%.2f %g', 0/0, 1/0) == '-1.#IND 1.#INF'", "tonumber('ff', 16) == 255",
             "tonumber('fffffffff', 16) == tonumber('ffffffff', 16)", "tonumber('-10', 16) == 4294967280"})
        check(number(L, right) == 1, std::string("in Lua: ") + right);
    lua_close(L);
}

} // namespace

int main() {
    sums_are_rounded_as_written();
    functions();
    roundings_of_the_original();
    chance();
    scripts();
    if (!failures.empty()) {
        std::printf("%zu failure(s). A match would not be the same here: docs/same-on-every-system.md\n", failures.size());
        return 1;
    }
    std::printf("The same as everywhere.\n");
    return 0;
}
