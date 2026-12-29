// brain:SetResourceSharing: what an army has no room for goes to its allies (exe 0x007796a2).

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "sim/army_brain.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
}

#include <memory>
#include <string>

using Catch::Matchers::WithinAbs;
using osc::sim::Alliance;
using osc::sim::SimState;
using osc::sim::Unit;

namespace {

/// Armies with room for 200 of each, all allies, of which the first is full and
/// makes 100 mass a tick.
struct Allies {
    lua_State* L = lua_open();
    SimState sim{L, nullptr};

    explicit Allies(int armies) {
        sim.set_victory_condition("sandbox");
        for (int i = 0; i < armies; ++i) {
            const std::string name = "ARMY_" + std::to_string(i + 1);
            sim.add_army(name, name).give_storage(200, 200);
            for (int k = 0; k < i; ++k) sim.set_alliance(k, i, Alliance::Ally);
        }
        sim.get_army(0)->set_stored_resources(200.0, 0.0);
        sim.get_army(0)->set_resource_sharing(true);
        auto u = std::make_unique<Unit>();
        u->set_army(0);
        u->economy().production_active = true;
        u->economy().production_mass = 1000.0;
        sim.entity_registry().register_entity(std::move(u));
    }
    ~Allies() { lua_close(L); }
    double mass(int army) { return sim.get_army(army)->economy().mass.stored; }
    double lost() { return sim.get_army(0)->get_stat("Economy_AccumExcess_Mass"); }
};

} // namespace

TEST_CASE("An army that shares gives its ally what it has no room for", "[share]") {
    Allies a(2);
    a.sim.tick();
    CHECK_THAT(a.mass(0), WithinAbs(200.0, 1e-6));
    CHECK_THAT(a.mass(1), WithinAbs(100.0, 1e-6));
    CHECK_THAT(a.lost(), WithinAbs(0.0, 1e-6));
}

TEST_CASE("Without the switch it is lost, and counted", "[share]") {
    Allies a(2);
    a.sim.get_army(0)->set_resource_sharing(false);
    a.sim.get_army(1)->set_resource_sharing(true); // it is the giver's that counts
    a.sim.tick();
    CHECK_THAT(a.mass(1), WithinAbs(0.0, 1e-6));
    CHECK_THAT(a.lost(), WithinAbs(100.0, 1e-6));
}

TEST_CASE("Nothing for enemies", "[share]") {
    Allies a(2);
    a.sim.set_alliance(0, 1, Alliance::Enemy);
    a.sim.tick();
    CHECK_THAT(a.mass(1), WithinAbs(0.0, 1e-6));
}

TEST_CASE("Allies get the same part each, as far as it goes in", "[share]") {
    Allies a(4);
    a.sim.get_army(1)->set_stored_resources(190.0, 0.0); // room for 10
    a.sim.get_army(2)->set_stored_resources(0.0, 0.0);
    a.sim.get_army(3)->set_stored_resources(200.0, 200.0); // room for nothing
    a.sim.tick();
    // 100 in two parts, of which one takes 10; the rest is the second's.
    CHECK_THAT(a.mass(1), WithinAbs(200.0, 1e-6));
    CHECK_THAT(a.mass(2), WithinAbs(90.0, 1e-6));
    CHECK_THAT(a.lost(), WithinAbs(0.0, 1e-6));
}

TEST_CASE("An ally that had its turn already has it in the next tick", "[share]") {
    Allies a(2);
    // The other way round: the second army is the full one.
    a.sim.get_army(0)->set_stored_resources(0.0, 0.0);
    a.sim.get_army(0)->give_storage(400, 0);
    a.sim.get_army(1)->set_stored_resources(200.0, 0.0);
    a.sim.get_army(0)->set_resource_sharing(false);
    a.sim.get_army(1)->set_resource_sharing(true);
    auto u = std::make_unique<Unit>();
    u->set_army(1);
    u->economy().production_active = true;
    u->economy().production_mass = 500.0;
    a.sim.entity_registry().register_entity(std::move(u));
    a.sim.tick();
    CHECK_THAT(a.mass(0), WithinAbs(100.0, 1e-6)); // its own
    a.sim.tick();
    CHECK_THAT(a.mass(0), WithinAbs(250.0, 1e-6)); // another 100, and the ally's 50
}
