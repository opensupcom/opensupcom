// Some functions of the engine that scripts call: RequestRefreshUI, SetIgnoreArmyUnitCap,
// SetOverlayFilter and SetOverlayFilters, MapBorderAdd and MapBorderClear, and the scrollers of
// a texture (AddThreadScroller, AddPingPongScroller, RemoveScroller). An entity has one
// scroller, which goes with it.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <cmath>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/game_profile.hpp"
#include "lua/lua_state.hpp"
#include "lua/lua_stubs.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/blueprint_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "lua/bindings/moho_internal.hpp"
#include "lua/category_utils.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/entity.hpp"
#include "sim/entity_registry.hpp"
#include "sim/terrain_types.hpp"
#include "map/terrain.hpp"
#include "sim/army_brain.hpp"
#include "sim/manipulator.hpp"   // Unit holds unique_ptr<Manipulator>: needs the type
#include "renderer/input_handler.hpp"
#include "renderer/mesh_cache.hpp"
#include "renderer/world_border.hpp"
#include "ui/ui_control.hpp"
#include "blueprints/blueprint_store.hpp"

#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

using Catch::Approx;

namespace {

void register_test_unit_blueprint(osc::lua::LuaState& state,
                                  osc::blueprints::BlueprintStore& store,
                                  const char* blueprint_id,
                                  double cap_cost) {
    lua_State* L = state.raw();

    lua_newtable(L);
    int bp = lua_gettop(L);

    lua_pushstring(L, "BlueprintId");
    lua_pushstring(L, blueprint_id);
    lua_rawset(L, bp);

    // Only a factory (or a builder) takes an order to build.
    lua_pushstring(L, "CategoriesHash");
    lua_newtable(L);
    lua_pushstring(L, std::string(blueprint_id) == "test_factory" ? "FACTORY" : "TECH1");
    lua_pushboolean(L, 1);
    lua_rawset(L, -3);
    lua_rawset(L, bp);

    lua_pushstring(L, "General");
    lua_newtable(L);
    int general = lua_gettop(L);
    lua_pushstring(L, "CapCost");
    lua_pushnumber(L, cap_cost);
    lua_rawset(L, general);
    lua_rawset(L, bp);

    lua_pushstring(L, "Economy");
    lua_newtable(L);
    int economy = lua_gettop(L);
    lua_pushstring(L, "BuildRate");
    lua_pushnumber(L, 10);
    lua_rawset(L, economy);
    lua_pushstring(L, "BuildTime");
    lua_pushnumber(L, 10);
    lua_rawset(L, economy);
    lua_pushstring(L, "BuildCostMass");
    lua_pushnumber(L, 10);
    lua_rawset(L, economy);
    lua_pushstring(L, "BuildCostEnergy");
    lua_pushnumber(L, 10);
    lua_rawset(L, economy);
    lua_rawset(L, bp);

    lua_pushstring(L, "Defense");
    lua_newtable(L);
    lua_pushstring(L, "MaxHealth");
    lua_pushnumber(L, 100);
    lua_rawset(L, -3);
    lua_rawset(L, bp);

    store.register_blueprint(L, osc::blueprints::BlueprintType::Unit, bp);
    lua_pop(L, 1);
}

/// The simulation's state, as in the program.
struct SimFixture {
    osc::lua::LuaState lua;
    osc::blueprints::BlueprintStore store;
    osc::sim::SimState sim;

    SimFixture() : store(lua.raw()), sim(lua.raw(), &store) {
        osc::lua::register_init_bindings(lua);
        osc::lua::register_blueprint_bindings(lua);
        osc::lua::register_blueprint_store_bindings(lua);
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
        sim.add_army("ARMY_1", "ARMY_1");

        register_test_unit_blueprint(lua, store, "test_unit", 1.0);
        store.expose_to_lua(lua.raw());

        // The scripts' class.lua would build this chain of classes. __index has to be on the
        // table itself: Lua 5.0 does not look for it any further.
        run("rawset(_G, '__unit_class', {__index = function(_, k)\n"
            "    local v = moho.unit_methods[k]\n"
            "    if v ~= nil then return v end\n"
            "    return moho.entity_methods[k]\n"
            "end})");
    }

    void run(const char* code) {
        auto r = lua.do_string(code);
        if (!r.ok()) spdlog::error("Lua failed: {}", r.error().message);
        REQUIRE(r.ok());
    }

    /// By the real CreateUnit, as __u.
    void make_unit_from_lua() {
        auto r = lua.do_string("__u = CreateUnit('test_unit', 1, 100, 0, 100)");
        if (!r.ok()) spdlog::error("CreateUnit failed: {}", r.error().message);
        REQUIRE(r.ok());
    }

    /// The unit behind __u, or nullptr.
    osc::sim::Unit* unit_under_test() {
        lua_State* L = lua.raw();
        lua_getglobal(L, "__u");
        if (!lua_istable(L, -1)) { lua_pop(L, 1); return nullptr; }
        lua_pushstring(L, "_c_object");
        lua_rawget(L, -2);
        auto* e = static_cast<osc::sim::Entity*>(lua_touserdata(L, -1));
        lua_pop(L, 2);
        return e && e->is_unit() ? static_cast<osc::sim::Unit*>(e) : nullptr;
    }
};

/// The interface's state, as in the program. The simple answers last, because they only fill
/// gaps.
struct UiFixture {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::ui::UIControlRegistry registry;

    UiFixture() {
        osc::lua::register_init_bindings(lua);
        osc::lua::register_blueprint_bindings(lua);
        osc::lua::register_blueprint_store_bindings(lua);
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_ui_bindings(lua, registry);
        osc::lua::register_front_end_fallback_bindings(lua);

        // This chain, too, would come from class.lua.
        run("setmetatable(moho.unit_methods, {__index = moho.entity_methods})");
    }

    void run(const char* code) {
        auto r = lua.do_string(code);
        if (!r.ok()) spdlog::error("Lua failed: {}", r.error().message);
        REQUIRE(r.ok());
    }

    bool bool_global(const char* name) {
        lua_State* L = lua.raw();
        lua_getglobal(L, name);
        bool v = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        return v;
    }

    osc::sim::Unit* make_unit() {
        auto u = std::make_unique<osc::sim::Unit>();
        u->set_army(0);
        u->set_position({100.0f, 0.0f, 100.0f});
        auto* ptr = static_cast<osc::sim::Unit*>(
            sim.entity_registry().find(
                sim.entity_registry().register_entity(std::move(u))));
        return ptr;
    }
};

/// As main.cpp hands it over. Both states have it, because the function reads it from either.
void park_input_handler(osc::lua::LuaState& lua, osc::renderer::InputHandler* ih) {
    lua_State* L = lua.raw();
    lua_pushstring(L, "__osc_input_handler");
    lua_pushlightuserdata(L, ih);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

struct BuildRuleHarness {
    osc::lua::LuaState state;
    osc::blueprints::BlueprintStore store;
    osc::sim::SimState sim;

    BuildRuleHarness() : store(state.raw()), sim(state.raw(), &store) {
        osc::lua::register_moho_bindings(state, sim);
        osc::lua::register_sim_bindings(state, sim);
        sim.add_army("ARMY_1", "ARMY_1");

        register_test_unit_blueprint(state, store, "test_factory", 1.0);
        register_test_unit_blueprint(state, store, "test_tank", 1.0);
        store.expose_to_lua(state.raw());
    }
};

} // namespace

// -- The unit cap --

TEST_CASE("SetIgnoreArmyUnitCap bypasses the army cap gate", "[cap]") {
    BuildRuleHarness h;
    h.sim.get_army(0)->set_unit_cap(1);

    auto result = h.state.do_string(
        "local factory = CreateUnit('test_factory', 1, 0, 0, 0)\n"
        "IssueBuildFactory({factory}, 'test_tank', 1)\n");
    REQUIRE(result);
    REQUIRE(h.sim.entity_registry().count() == 1);
    h.sim.tick();
    CHECK(h.sim.entity_registry().count() == 1);  // still blocked

    REQUIRE(h.state.do_string("SetIgnoreArmyUnitCap(1, true)\n"));
    for (int i = 0; i < 9; ++i) h.sim.tick();
    REQUIRE(h.sim.entity_registry().count() == 2);

    // Closed again: 2 of 2, so a third one is refused.
    h.state.do_string(
        "SetIgnoreArmyUnitCap(1, false)\n"
        "local f = GetEntityById(" +
        std::to_string(h.sim.entity_registry().ordered_ids()[0]) + ")\n"
        "IssueBuildFactory({f}, 'test_tank', 1)\n");
    h.sim.tick();
    CHECK(h.sim.entity_registry().count() == 2);
}

TEST_CASE("SetIgnoreArmyUnitCap registers on the sim state for real", "[cap]") {
    SimFixture f;
    f.run("__probe = (SetIgnoreArmyUnitCap ~= nil)");
    REQUIRE(f.lua.do_string("__probe = SetIgnoreArmyUnitCap(1, true)").ok());

    lua_State* L = f.lua.raw();
    lua_getglobal(L, "SetIgnoreArmyUnitCap");
    REQUIRE(lua_iscfunction(L, -1));
    CHECK(lua_tocfunction(L, -1) == osc::lua::l_Sim_SetIgnoreArmyUnitCap);
    lua_pop(L, 1);

    auto* brain = f.sim.get_army(0);
    REQUIRE(brain != nullptr);
    CHECK(brain->ignore_unit_cap());
    f.run("SetIgnoreArmyUnitCap(1, false)");
    CHECK_FALSE(brain->ignore_unit_cap());
}

// -- The scrollers of a texture --

TEST_CASE("AddThreadScroller engages a tread scroller with its params", "[scroller]") {
    SimFixture f;
    f.make_unit_from_lua();
    auto* unit = f.unit_under_test();
    REQUIRE(unit != nullptr);
    lua_State* L = f.lua.raw();

    // As the scripts call it: self:AddThreadScroller(1.0, mult).
    f.run("__probe = __u:AddThreadScroller(1.0, 0.5)");
    lua_getglobal(L, "__probe");
    CHECK(lua_toboolean(L, -1) != 0);   // retail returns 1
    lua_pop(L, 1);

    const auto& s = unit->scroller();
    REQUIRE(s.engaged());
    CHECK(s.kind == osc::sim::ScrollerState::Kind::TREAD);
    CHECK(s.params[0] == Approx(1.0));
    CHECK(s.params[1] == Approx(0.5));
}

TEST_CASE("AddPingPongScroller engages with all eight params", "[scroller]") {
    SimFixture f;
    f.make_unit_from_lua();
    auto* unit = f.unit_under_test();
    REQUIRE(unit != nullptr);
    lua_State* L = f.lua.raw();

    f.run("__probe = __u:AddPingPongScroller(0.1, 0.5, 0.9, 1.0, 0.2, 0.6, 0.8, 1.2)");
    lua_getglobal(L, "__probe");
    CHECK(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);

    const auto& s = unit->scroller();
    REQUIRE(s.engaged());
    CHECK(s.kind == osc::sim::ScrollerState::Kind::PINGPONG);
    CHECK(s.params[0] == Approx(0.1));
    CHECK(s.params[1] == Approx(0.5));
    CHECK(s.params[2] == Approx(0.9));
    CHECK(s.params[3] == Approx(1.0));
    CHECK(s.params[4] == Approx(0.2));
    CHECK(s.params[5] == Approx(0.6));
    CHECK(s.params[6] == Approx(0.8));
    CHECK(s.params[7] == Approx(1.2));
}

TEST_CASE("Adding another scroller replaces what the first one does", "[scroller]") {
    SimFixture f;
    f.make_unit_from_lua();
    auto* unit = f.unit_under_test();
    REQUIRE(unit != nullptr);

    f.run("__u:AddThreadScroller(1.0, 0.2)");
    f.run("__u:AddPingPongScroller(0.1, 0.5, 0.9, 1.0, 0.2, 0.6, 0.8, 1.2)");

    // The object is made only once, but takes on the whole record, its kind first (exe
    // 0x0077ec20).
    const auto& s = unit->scroller();
    REQUIRE(s.engaged());
    CHECK(s.kind == osc::sim::ScrollerState::Kind::PINGPONG);
    CHECK(s.params[0] == Approx(0.1));
    CHECK(s.params[1] == Approx(0.5));
}

TEST_CASE("Treads scroll as far as each side went forward", "[scroller]") {
    SimFixture f;
    f.make_unit_from_lua();
    auto* unit = f.unit_under_test();
    REQUIRE(unit != nullptr);
    using osc::sim::Quaternion;
    const auto face = [](osc::f32 radians) {
        return Quaternion{0, std::sin(radians / 2), 0, std::cos(radians / 2)};
    };
    const auto beat = [&](osc::Vector3 to, osc::f32 heading) {
        unit->set_position(to);
        unit->set_orientation(face(heading));
        unit->publish_sim_position();
        unit->tick_scroller();
    };
    f.run("__u:AddThreadScroller(1.5, 0.5)");
    beat({10, 0, 10}, 0);
    beat({10, 0, 10}, 0);
    const auto start = unit->scroll(1.0f);

    beat({10, 0, 12}, 0); // two ogrids straight ahead (+Z)
    CHECK(unit->scroll(1.0f)[0] - start[0] == Approx(1.0));
    CHECK(unit->scroll(1.0f)[1] - start[1] == Approx(1.0));
    // Half way through the beat they are half way.
    CHECK(unit->scroll(0.5f)[0] - start[0] == Approx(0.5));
    beat({10, 0, 11}, 0); // backing up runs them the other way
    CHECK(unit->scroll(1.0f)[0] - start[0] == Approx(0.5));

    // Turning towards +X, the tread on that side runs less far.
    const auto before = unit->scroll(1.0f);
    beat({10.1f, 0, 13}, 0.1f);
    const osc::f32 inner = unit->scroll(1.0f)[0] - before[0];
    const osc::f32 outer = unit->scroll(1.0f)[1] - before[1];
    CHECK(outer > inner);
    CHECK(inner > 0);

    // Sliding sideways moves nothing.
    beat({10.1f, 0, 13}, 0);
    const auto still = unit->scroll(1.0f);
    beat({12.1f, 0, 13}, 0);
    CHECK(unit->scroll(1.0f)[0] == Approx(still[0]).margin(1e-5));

    f.run("__u:RemoveScroller()");
    CHECK_FALSE(unit->scroller().engaged());
    const auto stopped = unit->scroll(1.0f);
    beat({12.1f, 0, 20}, 0);
    CHECK(unit->scroll(1.0f) == stopped); // it stays where it stopped
}

TEST_CASE("A ping-pong scroller waits its seconds at each end", "[scroller]") {
    SimFixture f;
    f.make_unit_from_lua();
    auto* unit = f.unit_under_test();
    REQUIRE(unit != nullptr);
    // Strip 1 between 0.1 (0.3 s) and 0.9 (0.2 s); strip 2 much slower.
    f.run("__u:AddPingPongScroller(0.1, 0.3, 0.9, 0.2, 0.25, 5, 0.75, 5)");
    std::vector<osc::f32> seen;
    for (int i = 0; i < 10; ++i) {
        unit->tick_scroller();
        seen.push_back(unit->scroll(0.0f)[0]);
        CHECK(unit->scroll(0.0f) == unit->scroll(1.0f)); // it jumps
        CHECK(unit->scroll(1.0f)[1] == Approx(0.25));
    }
    const osc::f32 ping = seen.front();
    CHECK(ping == Approx(0.1));
    for (size_t i = 0; i < seen.size(); ++i) {
        INFO("beat " << i);
        CHECK(seen[i] == Approx(i % 5 < 3 ? 0.1 : 0.9)); // 3 beats, then 2
    }
}

TEST_CASE("RemoveScroller clears the slot, twice without a raise", "[scroller]") {
    SimFixture f;
    f.make_unit_from_lua();
    auto* unit = f.unit_under_test();
    REQUIRE(unit != nullptr);
    lua_State* L = f.lua.raw();
    f.run("__u:AddThreadScroller(1.0, 2.0)");
    REQUIRE(unit->scroller().engaged());
    for (int i = 0; i < 2; ++i) {
        f.run("__probe = __u:RemoveScroller()");
        lua_getglobal(L, "__probe");
        CHECK(lua_toboolean(L, -1) != 0);
        lua_pop(L, 1);
        CHECK_FALSE(unit->scroller().engaged());
    }
}

TEST_CASE("A unit's script hears what ground it comes onto", "[terrain]") {
    SimFixture f;
    f.make_unit_from_lua();
    auto* unit = f.unit_under_test();
    REQUIRE(unit != nullptr);
    lua_State* L = f.lua.raw();
    f.run("Heard = {} __u.OnTerrainTypeChange = function(self, new, old) "
          "table.insert(Heard, (new and new.Name or 'nil') .. '<' .. "
          "(old and old.Name or 'nil')) end");
    lua_pushstring(L, osc::sim::kTerrainTypesKey);
    lua_newtable(L);
    for (const auto& [code, name] :
         std::vector<std::pair<int, const char*>>{{1, "Default"}, {7, "Ice"}}) {
        lua_newtable(L);
        lua_pushstring(L, "Name");
        lua_pushstring(L, name);
        lua_rawset(L, -3);
        lua_rawseti(L, -2, code);
    }
    lua_rawset(L, LUA_REGISTRYINDEX);

    // Ice from x = 8 on.
    osc::map::Terrain ground(
        osc::map::Heightmap(16, 16, 1.0f, std::vector<osc::u16>(17 * 17, 0)),
        0.0f, false);
    std::vector<osc::u8> types(16 * 16, 1);
    for (size_t i = 0; i < types.size(); ++i)
        if (i % 16 >= 8) types[i] = 7;
    ground.set_terrain_types(std::move(types));
    unit->set_footprint_size(2, 2);
    const auto stand = [&](osc::f32 x) {
        unit->set_position({x, 0, 4});
        unit->take_terrain_type_of_place(ground, L);
    };
    stand(4);
    stand(6);
    stand(8);     // its corner is at 7
    stand(9.4f);  // 8.4 rounds to 8
    stand(11);
    stand(100);   // off the map is the default ground
    f.run("Heard = table.concat(Heard, ' ')");
    lua_getglobal(L, "Heard");
    CHECK(std::string(lua_tostring(L, -1)) ==
          "Default<nil Ice<Default Default<Ice");
    lua_pop(L, 1);
}

TEST_CASE("A scroller dies with its unit", "[scroller]") {
    SimFixture f;
    f.make_unit_from_lua();
    auto* unit = f.unit_under_test();
    REQUIRE(unit != nullptr);

    f.run("__u:AddThreadScroller(1.0, 0.2)");
    REQUIRE(unit->scroller().engaged());

    // It goes with its unit, and a new unit has none.
    f.sim.entity_registry().unregister_entity(unit->entity_id());
    f.make_unit_from_lua();
    auto* fresh = f.unit_under_test();
    REQUIRE(fresh != nullptr);
    CHECK_FALSE(fresh->scroller().engaged());
}

// -- The interface has to look at the selection again --

TEST_CASE("RequestRefreshUI flags a refresh only for a selected unit", "[refresh-ui]") {
    UiFixture f;
    osc::renderer::InputHandler ih;
    std::set<osc::u32> told;
    ih.set_player_army(0);
    park_input_handler(f.lua, &ih);

    auto* unit = f.make_unit();
    REQUIRE(unit != nullptr);
    lua_State* L = f.lua.raw();
    osc::lua::push_unit_for_ui(L, unit);
    lua_pushstring(L, "__u");
    lua_pushvalue(L, -2);
    lua_rawset(L, LUA_GLOBALSINDEX);
    lua_pop(L, 1);

    f.run("moho.entity_methods.RequestRefreshUI(__u)");
    CHECK_FALSE(ih.take_selection_refresh(f.sim, told));

    // Selected: what it asked for before is over, the scripts have just heard of it.
    ih.set_selected({unit->entity_id()});
    CHECK_FALSE(ih.take_selection_refresh(f.sim, told));
    f.run("moho.entity_methods.RequestRefreshUI(__u)");
    CHECK(ih.take_selection_refresh(f.sim, told));

    // One call is one time.
    CHECK_FALSE(ih.take_selection_refresh(f.sim, told));
}

TEST_CASE("the panels are asked again when what they show has changed", "[refresh-ui]") {
    using osc::sim::CommandType;
    UiFixture f;
    struct Guard { osc::GameProfile was = osc::game_profile(); ~Guard() { osc::set_game_profile(was); } } guard;
    osc::renderer::InputHandler ih;
    auto* unit = f.make_unit();
    REQUIRE(unit != nullptr);
    std::set<osc::u32> told{unit->entity_id()};
    ih.set_selected(told);
    lua_pushstring(f.lua.raw(), "__u");
    osc::lua::push_unit_for_ui(f.lua.raw(), unit);
    lua_rawset(f.lua.raw(), LUA_GLOBALSINDEX);
    const auto asks = [&](auto&& change) {
        ih.take_selection_refresh(f.sim, told);
        change();
        return ih.take_selection_refresh(f.sim, told);
    };
    CHECK(asks([&] { unit->set_fire_state(1); }));
    CHECK(asks([&] { unit->toggle_script_bit(3); }));
    CHECK(asks([&] { unit->add_command_cap("RULEUCC_Teleport"); }));
    CHECK(asks([&] { unit->restore_command_caps(); }));
    CHECK(asks([&] { unit->remove_toggle_cap("RULEUTC_ShieldToggle"); }));
    CHECK(asks([&] { unit->add_build_restriction("TECH2"); }));
    CHECK(told.size() == 1);
    for (const auto profile : {osc::GameProfile::FafExe, osc::GameProfile::VanillaExe}) {
        osc::set_game_profile(profile);
        const bool vanilla = profile == osc::GameProfile::VanillaExe;
        CHECK(asks([&] { f.run("moho.unit_methods.SetUnSelectable(__u, true)\n"
                               "moho.unit_methods.SetUnSelectable(__u, false)"); }) == vanilla);
        CHECK(told.empty() == vanilla); // told as new
    }
    CHECK_FALSE(asks([&] { unit->set_unselectable(true); }));
    CHECK_FALSE(asks([] {}));
    // An order that is over: some change what the unit can do next (exe 0x006f4d2c).
    const auto over = [&](CommandType type) {
        osc::sim::UnitCommand order;
        order.type = type;
        unit->push_command(order, true);
        return asks([&] { unit->clear_commands(); });
    };
    CHECK(over(CommandType::Upgrade));
    CHECK(over(CommandType::Reclaim));
    CHECK(over(CommandType::BuildFactory));
    CHECK_FALSE(over(CommandType::Move));
    CHECK_FALSE(over(CommandType::Attack));

    // A factory's order for five is one order, and over with the fifth (exe 0x0059f9c7);
    // one that is repeated goes to the back and is never over (0x0059fa05).
    const auto products = [&](std::vector<std::pair<osc::u32, const char*>> builds) {
        unit->clear_commands();
        for (const auto& [id, blueprint] : builds) {
            osc::sim::UnitCommand build;
            build.type = CommandType::BuildFactory;
            build.command_id = id;
            build.blueprint_id = blueprint;
            build.factory_finish_pending = true;
            unit->push_command(build, false);
        }
        int refreshes = 0;
        while (!unit->command_queue().empty()) refreshes += asks([&] { unit->drop_front_order(); });
        return refreshes;
    };
    CHECK(products({{7, "a"}, {7, "a"}, {7, "a"}, {7, "a"}, {7, "a"}}) == 1);
    CHECK(products({{1, "a"}, {2, "b"}, {3, "c"}, {4, "d"}, {5, "e"}}) == 5);
    CHECK(products({{1, "a"}, {1, "a"}, {2, "a"}}) == 2);
    unit->switch_repeat_build_queue(true, f.lua.raw());
    CHECK(products({{1, "a"}, {2, "b"}}) == 0);
}

TEST_CASE("RequestRefreshUI also runs on the sim state", "[refresh-ui]") {
    SimFixture f;
    osc::renderer::InputHandler ih;
    std::set<osc::u32> told;
    ih.set_player_army(0);
    park_input_handler(f.lua, &ih);

    f.make_unit_from_lua();
    auto* unit = f.unit_under_test();
    REQUIRE(unit != nullptr);
    lua_State* L = f.lua.raw();

    ih.set_selected({unit->entity_id()});
    ih.take_selection_refresh(f.sim, told);
    f.run("__u:RequestRefreshUI()");
    CHECK(ih.take_selection_refresh(f.sim, told));
}

// -- The rings on the map --

TEST_CASE("SetOverlayFilter stores the parsed filter config", "[overlay]") {
    UiFixture f;
    f.run(R"(
        SetOverlayFilter('DirectFire', 42, '00ff2c2c', '08ff5253', '10ff6363',
                         0.02, 2.0, 0.04, 4.0)
        SetOverlayFilter('AntiAir', categories.ALLUNITS,
                         '0029def2', '0852eafc', '1063efff',
                         0.03, 3.0, 0.06, 6.0)
    )");

    // By its name, with the colours read (AARRGGBB) and the widths.
    lua_State* L = f.lua.raw();
    lua_pushstring(L, "__osc_overlay_filters");
    lua_rawget(L, LUA_REGISTRYINDEX);
    REQUIRE(lua_istable(L, -1));
    const int filters_idx = lua_gettop(L);

    lua_pushstring(L, "DirectFire");
    lua_rawget(L, filters_idx);
    REQUIRE(lua_istable(L, -1));
    const int t = lua_gettop(L);

    lua_pushstring(L, "categories");
    lua_rawget(L, t);
    CHECK(lua_tonumber(L, -1) == Approx(42.0));
    lua_pop(L, 1);

    // '00ff2c2c' -> a=0, r=1, g=0.1725..., b=0.1725... (255 = 1.0)
    lua_pushstring(L, "normal");
    lua_rawget(L, t);
    REQUIRE(lua_istable(L, -1));
    lua_pushstring(L, "r");
    lua_rawget(L, -2);
    CHECK(lua_tonumber(L, -1) == Approx(1.0));
    lua_pop(L, 1);
    lua_pushstring(L, "g");
    lua_rawget(L, -2);
    CHECK(lua_tonumber(L, -1) == Approx(44.0 / 255.0));
    lua_pop(L, 1);
    lua_pop(L, 1);  // normal

    lua_pushstring(L, "inner");
    lua_rawget(L, t);
    REQUIRE(lua_istable(L, -1));
    lua_rawgeti(L, -1, 1);
    CHECK(lua_tonumber(L, -1) == Approx(0.02));
    lua_pop(L, 1);
    lua_rawgeti(L, -1, 2);
    CHECK(lua_tonumber(L, -1) == Approx(2.0));
    lua_pop(L, 2);  // inner + DirectFire config

    // A second one beside it. Its category is a moho.EntityCategory, a userdata and not a
    // number, so it is read as the engine does it.
    lua_pushstring(L, "AntiAir");
    lua_rawget(L, filters_idx);
    REQUIRE(lua_istable(L, -1));
    lua_pushstring(L, "categories");
    lua_rawget(L, -2);
    REQUIRE(lua_type(L, -1) == LUA_TUSERDATA);   // a category, not a number
    REQUIRE(osc::lua::is_category(L, -1));
    osc::lua::push_category_field(L, -1, "__name");
    REQUIRE(lua_isstring(L, -1));
    CHECK(std::string(lua_tostring(L, -1)) == "ALLUNITS");
    lua_pop(L, 3);  // __name + categories + AntiAir config

    // The same name again replaces the first: the scripts do that whenever the panel is opened.
    f.run(R"(
        SetOverlayFilter('DirectFire', 99, '00ffffff', '08ffffff', '10ffffff',
                         1.0, 1.0, 1.0, 1.0)
    )");
    lua_pushstring(L, "DirectFire");
    lua_rawget(L, filters_idx);
    REQUIRE(lua_istable(L, -1));
    lua_pushstring(L, "categories");
    lua_rawget(L, -2);
    CHECK(lua_tonumber(L, -1) == Approx(99.0));
    lua_pop(L, 3);  // categories + DirectFire + filters table
}

TEST_CASE("SetOverlayFilters replaces the active list and clears on {}", "[overlay]") {
    UiFixture f;
    lua_State* L = f.lua.raw();

    f.run("SetOverlayFilters({'AllMilitary', 'AntiAir'})");
    lua_pushstring(L, "__osc_active_overlays");
    lua_rawget(L, LUA_REGISTRYINDEX);
    REQUIRE(lua_istable(L, -1));
    CHECK(luaL_getn(L, -1) == 2);
    lua_rawgeti(L, -1, 1);
    REQUIRE(lua_isstring(L, -1));
    CHECK(std::string(lua_tostring(L, -1)) == "AllMilitary");
    lua_pop(L, 3);

    // {} clears them all.
    f.run("SetOverlayFilters({})");
    lua_pushstring(L, "__osc_active_overlays");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const bool cleared = lua_isnil(L, -1) ||
                         (lua_istable(L, -1) && luaL_getn(L, -1) == 0);
    lua_pop(L, 1);
    CHECK(cleared);

    f.run("SetOverlayFilters({'Defense'})");
    lua_pushstring(L, "__osc_active_overlays");
    lua_rawget(L, LUA_REGISTRYINDEX);
    REQUIRE(lua_istable(L, -1));
    CHECK(luaL_getn(L, -1) == 1);
    lua_rawgeti(L, -1, 1);
    REQUIRE(lua_isstring(L, -1));
    CHECK(std::string(lua_tostring(L, -1)) == "Defense");
    lua_pop(L, 3);
}

TEST_CASE("Overlay and border names are real bindings, not fallback stubs", "[overlay]") {
    UiFixture f;
    lua_State* L = f.lua.raw();
    for (const char* name : {"SetOverlayFilter", "SetOverlayFilters",
                             "MapBorderAdd", "MapBorderClear"}) {
        lua_getglobal(L, name);
        REQUIRE(lua_iscfunction(L, -1));
        CHECK(lua_tocfunction(L, -1) != lua_stubs::noop);
        lua_pop(L, 1);
    }
}

// -- The border of the map --

TEST_CASE("MapBorderAdd accumulates border meshes; MapBorderClear drops them", "[border]") {
    UiFixture f;
    // Up to two meshes, added again after each change of the skin.
    f.run(R"(
        MapBorderAdd('/meshes/game/map-border_hor_uef_mesh')
        MapBorderAdd('/meshes/game/map-border_hor_uef_a_mesh')
    )");

    lua_State* L = f.lua.raw();
    lua_pushstring(L, "__osc_map_border");
    lua_rawget(L, LUA_REGISTRYINDEX);
    REQUIRE(lua_istable(L, -1));
    CHECK(luaL_getn(L, -1) == 2);
    lua_rawgeti(L, -1, 1);
    REQUIRE(lua_isstring(L, -1));
    CHECK(std::string(lua_tostring(L, -1)) ==
          "/meshes/game/map-border_hor_uef_mesh");
    lua_pop(L, 2);  // the string + the border table

    f.run("MapBorderClear()");
    lua_pushstring(L, "__osc_map_border");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const bool cleared = lua_isnil(L, -1);
    lua_pop(L, 1);
    CHECK(cleared);

    f.run(R"(
        MapBorderAdd('/meshes/game/map-border_squ_aeon_mesh')
        MapBorderAdd('/meshes/game/map-border_squ_aeon_a_mesh')
    )");
    lua_pushstring(L, "__osc_map_border");
    lua_rawget(L, LUA_REGISTRYINDEX);
    REQUIRE(lua_istable(L, -1));
    CHECK(luaL_getn(L, -1) == 2);  // fresh collection, not 4
    lua_pop(L, 1);
}

TEST_CASE("world border consumes installed paths and retail placement",
          "[border]") {
    UiFixture f;
    f.run(R"(
        MapBorderAdd('/meshes/game/map-border_squ_aeon_mesh')
        MapBorderAdd('/meshes/game/map-border_squ_aeon_a_mesh')
    )");
    const int top = lua_gettop(f.lua.raw());
    const auto paths = osc::renderer::world_border_paths(f.lua.raw());
    REQUIRE(paths.size() == 2);
    CHECK(paths[0] == "/meshes/game/map-border_squ_aeon_mesh");
    CHECK(paths[1] == "/meshes/game/map-border_squ_aeon_a_mesh");
    CHECK(lua_gettop(f.lua.raw()) == top);

    // The middle of the world, and its width times the mesh's scale for all three sides (exe
    // 0x007df828).
    const auto p = osc::renderer::world_border_placement(
        0.0f, 12.0f, 0.0f, 1024.0f, 44.0f, 512.0f, 1.0f / 512.0f);
    CHECK(p.x == Approx(512.0f));
    CHECK(p.y == Approx(28.0f));
    CHECK(p.z == Approx(256.0f));
    CHECK(p.scale == Approx(2.0f));

    // The skin names a mesh blueprint, whose scale is not in Display.
    osc::lua::LuaState mesh_lua;
    osc::blueprints::BlueprintStore mesh_store(mesh_lua.raw());
    lua_State* mesh_L = mesh_lua.raw();
    lua_newtable(mesh_L);
    lua_pushstring(mesh_L, "BlueprintId");
    lua_pushstring(mesh_L, "/meshes/game/map-border_squ_uef_mesh");
    lua_rawset(mesh_L, -3);
    lua_pushstring(mesh_L, "UniformScale");
    lua_pushnumber(mesh_L, 1.0 / 512.0);
    lua_rawset(mesh_L, -3);
    mesh_store.register_blueprint(mesh_L,
                                  osc::blueprints::BlueprintType::Mesh,
                                  lua_gettop(mesh_L));
    lua_pop(mesh_L, 1);

    osc::renderer::MeshCache mesh_cache;
    mesh_cache.init(VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE,
                    VK_NULL_HANDLE, nullptr, &mesh_store);
    CHECK(mesh_cache.resolve_uniform_scale(
              "/meshes/game/map-border_squ_uef_mesh", mesh_L) ==
          Approx(1.0 / 512.0));
}

TEST_CASE("a size of nought that a blueprint writes is a size") {
    osc::lua::LuaState lua;
    lua_State* L = lua.raw();
    osc::blueprints::BlueprintStore store(L);
    const auto put = [&](const char* id, std::optional<double> scale,
                         osc::blueprints::BlueprintType type) {
        lua_newtable(L);
        lua_pushstring(L, "BlueprintId");
        lua_pushstring(L, id);
        lua_rawset(L, -3);
        lua_pushstring(L, "Display");
        lua_newtable(L);
        if (scale) {
            lua_pushstring(L, "UniformScale");
            lua_pushnumber(L, *scale);
            lua_rawset(L, -3);
        }
        lua_rawset(L, -3);
        store.register_blueprint(L, type, lua_gettop(L));
        lua_pop(L, 1);
    };
    using osc::blueprints::BlueprintType;
    put("/env/sand_prop.bp", 0.0, BlueprintType::Prop);
    put("/env/rock_prop.bp", {}, BlueprintType::Prop);
    put("uab0101", 0.275, BlueprintType::Unit);

    osc::renderer::MeshCache meshes;
    meshes.init(VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE,
                nullptr, &store);
    CHECK(meshes.resolve_uniform_scale("/env/sand_prop.bp", L) == 0.0f);
    CHECK(meshes.entity_uniform_scale("/env/sand_prop.bp", L) == 0.0f);
    // Whatever it wears.
    CHECK(meshes.render_uniform_scale("/env/sand_prop.bp", "/env/sand_mesh_wreck",
                                      1.0f, L) == 0.0f);
    // Nothing written is the whole size, and a build mesh has the building's.
    CHECK(meshes.resolve_uniform_scale("/env/rock_prop.bp", L) == 1.0f);
    CHECK(meshes.entity_uniform_scale("/env/rock_prop.bp", L) == 1.0f);
    CHECK(meshes.resolve_uniform_scale("/units/uab0101/uab0101_mesh_build", L) ==
          Approx(0.275f));
}
