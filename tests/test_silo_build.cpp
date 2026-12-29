// The missiles that a silo builds, as retail's CAiSiloBuildImpl does it. It has a list of its
// own, which is no part of the unit's orders. Each missile has a Start and an End, its price
// comes from the projectile's Economy at the silo's build rate, and the army pays for it block
// by block: one step to notice the order, one to begin, one for every block, and one to finish.
// Vanilla's takes a block when it is paid for in full, FAF's whatever its army has.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "core/game_profile.hpp"
#include "lua/lua_state.hpp"
#include "lua/lua_value.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "lua/sim_callbacks.hpp"
#include "map/heightmap.hpp"
#include "map/terrain.hpp"
#include "sim/resource_request.hpp"
#include "sim/sim_callback_queue.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"
#include "sim/weapon.hpp"

#include <span>

extern "C" {
#include <lua.h>
}

using osc::sim::CommandType;
using osc::sim::SimCallbackEntry;
using osc::sim::SimCallbackQueue;
using osc::sim::SimContext;
using osc::sim::SimState;
using osc::sim::Unit;
using osc::sim::Weapon;

namespace {

/// Puts the game back afterwards.
struct ProfileGuard {
    osc::GameProfile saved = osc::game_profile();
    ~ProfileGuard() { osc::set_game_profile(saved); }
};

struct Fixture {
    osc::lua::LuaState lua;
    SimState sim{lua.raw(), nullptr};
    SimCallbackQueue queue;

    Fixture() {
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
        sim.add_army("ARMY_1", "ARMY_1");

        osc::map::Heightmap hm(64, 64, 0.1f,
                               std::vector<osc::u16>(65 * 65, 2500));
        sim.set_terrain(
            std::make_unique<osc::map::Terrain>(std::move(hm), 17.5f, true));

        // 100 blocks a missile: 10 * (100 / 10). With enough to pay for it that is 100 ticks.
        auto r = lua.do_string(R"(
            __blueprints = {
                test_nuke_proj = {
                    Economy = {
                        BuildCostEnergy = 1000,
                        BuildCostMass   = 500,
                        BuildTime       = 100,
                    },
                },
            }
            return true
        )");
        if (!r.ok()) {
            FAIL("blueprints do_string: " + r.error().message);
        }
    }

    /// A silo with a weapon for nukes, and a script that counts what it hears.
    Unit* spawn_silo(osc::i32 cap) {
        lua_State* L = lua.raw();
        auto r = lua.do_string(R"(
            __osc_starts = 0
            __osc_ends = 0
            __osc_silo = CreateUnit('uel0001', 1, 50, 25, 50, 0, 0, 0)
            __osc_silo_id = __osc_silo._entity_id
            -- The engine's methods behind it, as the game's classes would have it.
            setmetatable(__osc_silo, { __index = moho.unit_methods })
            function __osc_silo:OnSiloBuildStart(weapon)
                __osc_starts = __osc_starts + 1
            end
            function __osc_silo:OnSiloBuildEnd(weapon)
                __osc_ends = __osc_ends + 1
            end
            return __osc_silo_id
        )");
        if (!r.ok()) {
            FAIL("spawn do_string: " + r.error().message);
        }
        auto* e = sim.entity_registry().find(
            static_cast<osc::u32>(lua_tonumber(L, -1)));
        lua_pop(L, 1);
        REQUIRE(e != nullptr);
        auto* u = static_cast<Unit*>(e);
        REQUIRE(u->lua_table_ref() >= 0);

        auto w = std::make_unique<Weapon>();
        w->label = "TestNukeLauncher";
        w->counted_projectile = true;
        w->nuke_weapon = true;
        w->max_projectile_storage = cap;
        w->projectile_bp_id = "test_nuke_proj";
        u->add_weapon(std::move(w));

        osc::lua::create_unit_weapon_objects(L, u);
        REQUIRE(u->get_weapon(0)->lua_table_ref >= 0);

        u->set_build_rate(10.0f);
        return u;
    }

    /// `ticks` of an army that has `part` of a block to give on each, and then the unit's.
    void run(Unit* u, int ticks, osc::f64 part) {
        SimContext ctx{sim.entity_registry(), lua.raw(), sim.terrain(),
                       nullptr, nullptr, nullptr, &sim};
        for (int i = 0; i < ticks; ++i) {
            if (auto* request = u->silo_request()) {
                const auto& block = request->desired;
                const auto spent = osc::sim::allocate_resource_requests(
                    std::span(&request, 1), {block[0] * part, block[1] * part});
                paid[0] += spent[0];
                paid[1] += spent[1];
            }
            u->update(0.1, ctx);
        }
    }
    osc::sim::ResourcePair paid{}; // energy, mass

    /// The way the button goes: "BuildSiloNuke", IssueCommand, a callback, and then the order.
    void issue_unit_command(Unit* u, const char* name) {
        SimCallbackEntry e;
        e.func_name = "UnitCommand";
        e.args.set("command", osc::lua::LuaValue(std::string(name)));
        e.args.set("clear", osc::lua::LuaValue(true));
        e.unit_ids.push_back(u->entity_id());
        queue.push(std::move(e));
        osc::lua::drain_sim_callbacks(queue, sim, lua.raw());
    }

    osc::i32 lua_int(const char* name) {
        lua_State* L = lua.raw();
        lua_getglobal(L, name);
        const osc::i32 v = static_cast<osc::i32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        return v;
    }
};

} // namespace

TEST_CASE("an order for a missile adds one to the silo's own list",
          "[silo][command]") {
    Fixture f;
    Unit* silo = f.spawn_silo(2);

    f.issue_unit_command(silo, "BuildSiloNuke");
    CHECK(silo->silo_builds(true) == 1);
    CHECK(silo->command_queue().empty());

    // There is no weapon here for the other kind.
    f.issue_unit_command(silo, "UNITCOMMAND_BuildSiloTactical");
    CHECK(silo->silo_builds(false) == 0);
    CHECK(silo->silo_builds(true) == 1);

    auto r = f.lua.do_string("IssueSiloBuildNuke({__osc_silo}) return true");
    REQUIRE(r.ok());
    CHECK(silo->silo_builds(true) == 2);
    CHECK(silo->command_queue().empty());

    // Two are all there is room for.
    f.issue_unit_command(silo, "BuildSiloNuke");
    CHECK(silo->silo_builds(true) == 2);
}

/// Vanilla's rule and FAF's, one after the other.
constexpr osc::GameProfile kBoth[] = {osc::GameProfile::VanillaExe, osc::GameProfile::FafExe};

TEST_CASE("a missile is a step to notice, one to begin, its blocks, and one to finish",
          "[silo][build]") {
    ProfileGuard guard;
    for (const auto profile : kBoth) {
        osc::set_game_profile(profile);
        INFO(osc::game_profile_name());
        Fixture f;
        Unit* silo = f.spawn_silo(2);
        f.issue_unit_command(silo, "BuildSiloNuke");
        f.run(silo, 1, 1.0);
        CHECK(f.lua_int("__osc_starts") == 0);
        f.run(silo, 1, 1.0);
        CHECK(f.lua_int("__osc_starts") == 1);
        CHECK(f.paid == osc::sim::ResourcePair{0, 0});

        f.run(silo, 100, 1.0); // its hundred blocks
        CHECK(silo->nuke_silo_ammo() == 0);
        CHECK(silo->work_progress() >= 0.98f);
        CHECK(f.paid[0] == Catch::Approx(1000));
        CHECK(f.paid[1] == Catch::Approx(500));

        f.run(silo, 1, 1.0);
        CHECK(silo->nuke_silo_ammo() == 1);
        CHECK(silo->work_progress() == 0.0f);
        CHECK(f.lua_int("__osc_ends") == 1);

        // One was asked for, and there is room for another: it stays at one. The request is
        // still there after the last block and is paid for once more (exe 0x005d5e8c).
        f.run(silo, 300, 1.0);
        CHECK(silo->nuke_silo_ammo() == 1);
        CHECK(f.lua_int("__osc_starts") == 1);
        CHECK(f.paid[0] == Catch::Approx(1010));
        CHECK(f.paid[1] == Catch::Approx(505));
    }
}

TEST_CASE("the Start/End pair fires exactly once per missile",
          "[silo][build]") {
    Fixture f;
    Unit* silo = f.spawn_silo(2);

    f.issue_unit_command(silo, "BuildSiloNuke");
    f.issue_unit_command(silo, "BuildSiloNuke");
    f.run(silo, 103, 1.0);
    CHECK(f.lua_int("__osc_starts") == 1);
    CHECK(f.lua_int("__osc_ends") == 1);
    CHECK(silo->nuke_silo_ammo() == 1);

    f.run(silo, 103, 1.0);
    CHECK(f.lua_int("__osc_starts") == 2);
    CHECK(f.lua_int("__osc_ends") == 2);
    CHECK(silo->nuke_silo_ammo() == 2);
    CHECK(silo->silo_builds(true) == 0);
}

TEST_CASE("the cap refuses a grant when storage is full", "[silo][build]") {
    Fixture f;
    Unit* silo = f.spawn_silo(2);

    // Full already: nothing is built and nothing is heard.
    silo->give_nuke_silo_ammo(2);
    f.issue_unit_command(silo, "BuildSiloNuke");
    f.run(silo, 50, 1.0);

    CHECK(silo->nuke_silo_ammo() == 2);
    CHECK(silo->silo_builds(true) == 0);
    CHECK(silo->work_progress() == 0.0f);
    CHECK(f.lua_int("__osc_starts") == 0);
    CHECK(f.lua_int("__osc_ends") == 0);
}

TEST_CASE("a silo builds beside the unit's orders", "[silo][build]") {
    Fixture f;
    Unit* silo = f.spawn_silo(2);

    osc::sim::UnitCommand guard;
    guard.type = CommandType::Guard;
    guard.target_id = silo->entity_id() + 1000; // whatever it is, it is an order
    f.issue_unit_command(silo, "BuildSiloNuke");
    f.run(silo, 50, 1.0);
    // Orders that replace the queue, and IssueClearCommands, leave the missile be.
    silo->push_command(guard, true);
    auto r = f.lua.do_string("IssueClearCommands({__osc_silo}) return true");
    REQUIRE(r.ok());
    CHECK(silo->silo_builds(true) == 1);
    f.run(silo, 53, 1.0);
    CHECK(silo->nuke_silo_ammo() == 1);
    CHECK(f.lua_int("__osc_ends") == 1);
}

TEST_CASE("vanilla's silo waits for a whole block, FAF's takes what there is",
          "[silo][build][profile]") {
    // With 0.4 of a block a tick a block is paid for on every third tick, and what that tick
    // had too much was never granted (`outstanding`). FAF gets on by 0.4 a tick.
    ProfileGuard guard;
    const auto progress_after = [](osc::GameProfile profile, int ticks) {
        osc::set_game_profile(profile);
        Fixture f;
        Unit* silo = f.spawn_silo(2);
        f.issue_unit_command(silo, "BuildSiloNuke");
        f.run(silo, 2 + ticks, 0.4);
        return silo->silo_blocks();
    };
    CHECK(progress_after(osc::GameProfile::VanillaExe, 2) == 0.0f);
    CHECK(progress_after(osc::GameProfile::VanillaExe, 3) == 1.0f);
    CHECK(progress_after(osc::GameProfile::VanillaExe, 30) == 10.0f);
    CHECK(progress_after(osc::GameProfile::FafExe, 1) == Catch::Approx(0.4));
    CHECK(progress_after(osc::GameProfile::FafExe, 30) == Catch::Approx(12));
}

TEST_CASE("what a helper brings is kept until it makes a block, or makes part of one",
          "[silo][build][profile]") {
    ProfileGuard guard;
    for (const auto profile : kBoth) {
        osc::set_game_profile(profile);
        INFO(osc::game_profile_name());
        const bool faf = profile == osc::GameProfile::FafExe;
        Fixture f;
        Unit* silo = f.spawn_silo(2);
        silo->fund_silo(1000, 500); // nothing is being built
        f.issue_unit_command(silo, "BuildSiloNuke");
        f.run(silo, 2, 1.0);
        CHECK(silo->silo_blocks() == 0.0f);
        silo->fund_silo(7, 3.5); // a block is 10 and 5
        CHECK(silo->silo_blocks() == Catch::Approx(faf ? 0.7 : 0.0));
        silo->fund_silo(7, 3.5);
        CHECK(silo->silo_blocks() == Catch::Approx(faf ? 1.4 : 1.0));
        silo->fund_silo(100, 0); // of one thing alone nothing is made
        CHECK(silo->silo_blocks() == Catch::Approx(faf ? 1.4 : 1.0));
        // Enough for all that is missing: the silo finishes on its next step.
        silo->fund_silo(2000, 1000);
        f.run(silo, 1, 0.0);
        CHECK(silo->nuke_silo_ammo() == 1);
    }
}

TEST_CASE("StopSiloBuild cancels the missile and tells no script",
          "[silo][build]") {
    Fixture f;
    Unit* silo = f.spawn_silo(2);

    f.issue_unit_command(silo, "BuildSiloNuke");
    f.run(silo, 30, 1.0);
    CHECK(silo->work_progress() > 0.0f);
    CHECK(f.lua_int("__osc_starts") == 1);
    CHECK(f.lua_int("__osc_ends") == 0);

    auto r = f.lua.do_string(R"(
        __osc_silo:StopSiloBuild()
        return true
    )");
    REQUIRE(r.ok());
    CHECK(f.lua_int("__osc_ends") == 0); // (exe 0x005d5c00)
    CHECK(!silo->has_unit_state("SiloBuildingAmmo"));
    CHECK(silo->command_queue().empty());
    CHECK(silo->work_progress() == 0.0f);

    // Nothing more accrues afterwards.
    f.run(silo, 30, 1.0);
    CHECK(f.lua_int("__osc_ends") == 0);
    CHECK(silo->nuke_silo_ammo() == 0);
}

TEST_CASE("a Stop order ends the missile and tells no script",
          "[silo][build]") {
    Fixture f;
    Unit* silo = f.spawn_silo(2);

    f.issue_unit_command(silo, "BuildSiloNuke");
    f.issue_unit_command(silo, "BuildSiloNuke");
    f.run(silo, 30, 1.0);
    CHECK(f.lua_int("__osc_starts") == 1);
    CHECK(f.lua_int("__osc_ends") == 0);

    f.issue_unit_command(silo, "Stop");
    CHECK(f.lua_int("__osc_ends") == 0);
    CHECK(silo->silo_builds(true) == 0);
    f.run(silo, 200, 1.0);
    CHECK(silo->nuke_silo_ammo() == 0);
}
