// The table by which the scripts know a blip: which one they get, what they may hang on it, and
// when they are told that it is over.

#include <catch2/catch_test_macros.hpp>

#include "lua/engine_bindings.hpp"
#include "lua/lua_handles.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "sim/army_brain.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <memory>
#include <string>
#include <vector>

namespace {

/// Two armies that look, and a third with something to be seen.
struct Watched {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::sim::Unit* eyes[2];

    Watched() {
        osc::lua::register_init_bindings(lua);
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
        for (const char* name : {"ARMY_1", "ARMY_2", "ARMY_3"}) sim.add_army(name, name);
        sim.set_victory_condition("sandbox");
        sim.set_fog_of_war("unexplored");
        sim.set_terrain(std::make_unique<osc::map::Terrain>(
            osc::map::Heightmap(256, 256, 0.1f, std::vector<osc::u16>(257 * 257, 0)), 0.0f, false));
        sim.build_visibility_grid();
        // What /lua/sim/Blip.lua adds to the engine's methods.
        run(R"(
            Class = {}
            for name, method in moho.blip_methods do Class[name] = method end
            Class.__index = Class
            Class.OnDestroy = function(self) for _, hook in self.DestroyHooks do hook(self) end end
        )");
        lua_State* L = lua.raw();
        lua_pushstring(L, "__blip_class");
        lua_getglobal(L, "Class");
        lua_rawset(L, LUA_REGISTRYINDEX);
        for (int army = 0; army < 2; ++army) {
            eyes[army] = &unit("eyes", army, 64);
            eyes[army]->init_intel("Vision", 24.0f);
        }
    }

    void run(const std::string& chunk) {
        const auto result = lua.do_string(chunk);
        INFO(chunk);
        INFO((result ? std::string() : result.error().message));
        REQUIRE(result.ok());
    }

    osc::sim::Unit& unit(const char* name, int army, float x) {
        auto made = std::make_unique<osc::sim::Unit>();
        made->set_army(army);
        made->set_position({x, 0, 64});
        made->add_category("VISIBLETORECON");
        const auto id = sim.entity_registry().register_entity(std::move(made));
        auto& unit = static_cast<osc::sim::Unit&>(*sim.entity_registry().find(id));
        lua_State* L = lua.raw();
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, &unit);
        lua_rawset(L, -3);
        lua_pushvalue(L, -1);
        unit.set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        osc::lua::set_handle_entity_id(L, -1, id);
        lua_setglobal(L, name);
        run(std::string(name) + ".GetBlip = moho.unit_methods.GetBlip");
        return unit;
    }

    /// Each tick one army looks round, so everybody gets a turn.
    void look(bool first, bool second) {
        for (int army = 0; army < 2; ++army)
            (army == 0 ? first : second) ? eyes[army]->enable_intel("Vision") : eyes[army]->disable_intel("Vision");
        for (size_t i = 0; i < sim.army_count(); ++i) sim.tick();
    }
};

} // namespace

TEST_CASE("a unit has one blip for all armies, and it lasts as long as the unit", "[blip][fow][lua]") {
    Watched w;
    auto& tank = w.unit("tank", 2, 66);
    tank.set_motion_type("RULEUMT_Land");
    w.run(R"(
        over = 0
        brain = { OnIntelChange = function(self, seen) heard = seen end }
    )");
    lua_State* L = w.lua.raw();
    lua_getglobal(L, "brain");
    w.sim.army_at(1)->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));

    w.look(true, false);
    w.run(R"(
        blip = tank:GetBlip(1)
        assert(blip and blip == tank:GetBlip(1))
        assert(IsBlip(blip) and not blip:BeenDestroyed() and blip:GetSource() == tank)
        assert(blip:GetEntityId() == moho.entity_methods.GetEntityId(tank))
        assert(not tank:GetBlip(2), 'the second army does not see it')
        assert(coroutine.wrap(function() return tank:GetBlip(1) end)() == blip, 'a thread gets it too')
        blip.DestroyHooks = { function(self) assert(self == blip) over = over + 1 end }
    )");
    w.look(true, true);
    w.run("assert(tank:GetBlip(2) == blip and heard == blip)");

    // Out of sight it is no contact any more, but its blip is kept for the next time.
    w.look(false, false);
    w.run("assert(not tank:GetBlip(1) and not blip:BeenDestroyed() and over == 0)");
    w.look(true, true);
    w.run("assert(tank:GetBlip(1) == blip and over == 0)");

    // Dead, it goes with the last army that has it.
    tank.mark_killed();
    w.look(false, true);
    w.run("assert(not tank:GetBlip(1) and tank:GetBlip(2) == blip and over == 0)");
    w.look(false, false);
    w.run("assert(blip:BeenDestroyed() and over == 1 and not blip:GetSource())");
    w.look(false, false);
    w.run("assert(over == 1, 'told once')");
}

TEST_CASE("the blip of a building that is gone stays until somebody looks", "[blip][fow][lua]") {
    Watched w;
    auto& hall = w.unit("hall", 2, 66);
    const auto id = hall.entity_id();
    w.look(true, false);
    w.run(R"(
        over = 0
        blip = coroutine.wrap(function() return hall:GetBlip(1) end)() -- made by a thread
        x = blip:GetPosition()[1]
        blip.DestroyHooks = { function() over = over + 1 end }
    )");
    w.look(false, false);
    hall.mark_killed();
    w.sim.queue_destroy(hall);
    w.look(false, false);
    REQUIRE(w.sim.entity_registry().find(id) == nullptr);
    w.run("assert(not blip:BeenDestroyed() and blip:GetPosition()[1] == x and over == 0)");
    w.look(true, false);
    w.run("assert(blip:BeenDestroyed() and over == 1)");
}
