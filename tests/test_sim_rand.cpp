// The simulation's one random generator. In a network match and in a replay everybody has to
// get the same numbers from the same seed. What is made of them is retail's, held here against
// the sums in its program.

#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/sim_random.hpp"
#include "sim/sim_state.hpp"

extern "C" {
#include <lua.h>
}

#include <cmath>
#include <memory>
#include <random>
#include <string>
#include <vector>

using osc::f32;
using osc::u32;
using osc::u64;
using osc::sim::SimRandom;

TEST_CASE("SimRandom is MT19937, one stream per seed", "[simrand]") {
    SimRandom a(12345), b(12345), c(12346);
    std::mt19937 reference(12345);
    bool differs = false;
    for (int i = 0; i < 1000; ++i) {
        const u32 v = a.next_u32();
        REQUIRE(v == reference());
        REQUIRE(v == b.next_u32());
        differs |= v != c.next_u32();
    }
    CHECK(differs);
    // Both halves of a 64-bit lobby seed count.
    CHECK(SimRandom(0x100000000ull).next_u32() != SimRandom(0).next_u32());
}

TEST_CASE("SimRandom maps a draw the way retail does", "[simrand]") {
    SimRandom r(7), raw(7);
    for (int i = 0; i < 1000; ++i) {
        const double u = raw.next_u32() / 4294967296.0;
        REQUIRE(r.unit() == static_cast<f32>(u));
        const double w = raw.next_u32() / 4294967296.0;
        REQUIRE(r.range(-3, 5) == static_cast<f32>(-3 + 8 * w));
        const u64 n = raw.next_u32();
        REQUIRE(r.below(17) == static_cast<u32>(n * 17 >> 32));
    }
}

TEST_CASE("SimRandom's normal deviate comes in pairs and reseeding drops the "
          "kept one", "[simrand]") {
    SimRandom r(99);
    double sum = 0, squares = 0;
    constexpr int kPairs = 20000;
    for (int i = 0; i < kPairs; ++i) {
        const u64 before = r.draws();
        const f32 first = r.gaussian();
        REQUIRE(r.draws() > before);
        const u64 middle = r.draws();
        const f32 second = r.gaussian();
        REQUIRE(r.draws() == middle);
        sum += first + second;
        squares += first * first + second * second;
    }
    CHECK(std::abs(sum / (2 * kPairs)) < 0.03);
    CHECK(std::abs(squares / (2 * kPairs) - 1) < 0.03);

    r.seed(99);
    const f32 first = r.gaussian();
    r.seed(99);
    CHECK(r.gaussian() == first);
}

namespace {
/// A sim with its script state, as one match has them.
struct Match {
    osc::lua::LuaState lua;
    std::unique_ptr<osc::sim::SimState> sim;
    explicit Match(u64 seed) {
        sim = std::make_unique<osc::sim::SimState>(lua.raw(), nullptr);
        osc::lua::register_sim_bindings(lua, *sim);
        lua_pushstring(lua.raw(), "osc_sim_state");
        lua_pushlightuserdata(lua.raw(), sim.get());
        lua_rawset(lua.raw(), LUA_REGISTRYINDEX);
        sim->set_seed(seed);
    }
    double eval(const char* expression) {
        REQUIRE(lua.do_string(std::string("return ") + expression).ok());
        const double v = lua_tonumber(lua.raw(), -1);
        lua_settop(lua.raw(), 0);
        return v;
    }
    std::vector<double> draws() {
        std::vector<double> out;
        for (int i = 0; i < 20; ++i) out.push_back(eval("Random(1, 1000000)"));
        return out;
    }
};
} // namespace

TEST_CASE("a match's Random() depends on its seed and nothing before it",
          "[simrand][binding]") {
    const auto first = Match(4711).draws();
    CHECK(Match(4711).draws() == first);
    CHECK(Match(4712).draws() != first);
}

TEST_CASE("scripts and the engine draw from one stream",
          "[simrand][binding]") {
    Match m(31);
    SimRandom expected(31);
    CHECK(m.eval("Random()") == expected.unit());
    CHECK(m.sim->sim_rand() == expected.next_u32());
    CHECK(m.eval("Random(6)") == 1 + expected.below(6));
    CHECK(m.eval("Random(-4, 4)") == -4.0 + expected.below(9));
    // Arguments are truncated, not rounded, and one value is its own range.
    CHECK(m.eval("Random(2.9, 5.9)") == 2 + expected.below(4));
    CHECK(m.eval("Random(8, 8)") == 8);
}

TEST_CASE("a script's draw shows in the sync digest",
          "[simrand][binding]") {
    Match a(5), b(5);
    REQUIRE(a.sim->compute_sync_digest().clock_rng_ids ==
            b.sim->compute_sync_digest().clock_rng_ids);
    b.eval("Random()");
    CHECK(a.sim->compute_sync_digest().clock_rng_ids !=
          b.sim->compute_sync_digest().clock_rng_ids);
}
