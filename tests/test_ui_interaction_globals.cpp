// Functions of the interface that ordinary clicks in a match call: IncreaseBuildCountInQueue,
// UISelectionByCategory, UISelectAndZoomTo, UnProject and others. By what they do; above all
// that no two arguments change places, and that UnProject is the way back from what is drawn.

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/factory_queue.hpp"
#include "lua/sim_callbacks.hpp"
#include "lua/sync_channel.hpp"
#include "renderer/camera.hpp"
#include "ui/input_handler.hpp"
#include "map/terrain.hpp"
#include "core/byte_reader.hpp"
#include "sim/command_codec.hpp"
#include "sim/sim_callback_queue.hpp"
#include "sim/sim_state.hpp"
#include "sim/thread_manager.hpp"
#include "sim/unit.hpp"
#include "sim/entity_registry.hpp"
#include "sim/unit_command.hpp"
#include "sim/manipulator.hpp"   // Unit holds unique_ptr<Manipulator>: needs the type
#include "ui/ui_control.hpp"
#include "ui/world_view.hpp"
#include "ui/command_mode.hpp"
#include "ui/console_command.hpp"
#include "core/game_state.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

using Catch::Approx;

TEST_CASE("player ground orders choose authored final formations", "[formation][ui]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    auto spawn = [&](const char* motion, float x) {
        auto unit = std::make_unique<osc::sim::Unit>();
        unit->set_army(0);
        unit->set_max_speed(5);
        unit->set_motion_type(motion);
        unit->set_position({x, 0, 0});
        auto* ptr = unit.get();
        sim.entity_registry().register_entity(std::move(unit));
        return ptr;
    };
    auto* a = spawn("RULEUMT_Land", -5);
    auto* b = spawn("RULEUMT_Land", 5);
    std::vector<osc::u32> ids{a->entity_id(), b->entity_id()};
    REQUIRE(lua.do_string(R"(
        picked = -1
        module = {
            SurfaceFormations = {'surface-first', 'surface-second'},
            AirFormations = {'air-first', 'air-second'},
            ComboFormations = {'mixed-first', 'mixed-second'},
            PickBestFinalFormationIndex = function(kind, distance)
                seenKind, seenDistance = kind, distance
                return picked
            end,
        }
        function import(path)
            assert(path == '/lua/formations.lua')
            return module
        end
    )").ok());
    auto issue = [&]() {
        osc::sim::UnitCommand cmd;
        cmd.type = osc::sim::CommandType::Move;
        cmd.target_pos = {30, 0, 40};
        const int top = lua_gettop(lua.raw());
        osc::ui::prepare_ground_formation(lua.raw(), sim, ids, false, 0, cmd);
        CHECK(lua_gettop(lua.raw()) == top);
        return cmd;
    };
    auto cmd = issue();
    CHECK(cmd.formation_name == "surface-first");
    CHECK(cmd.formation_heading == Approx(std::atan2(30.f, 40.f) * 180.f / 3.141592741f));
    REQUIRE(lua.do_string("assert(seenKind == 'SurfaceFormations' and seenDistance == 50); picked=1").ok());
    CHECK(issue().formation_name == "surface-second");
    b->set_motion_type("RULEUMT_Air");
    CHECK(issue().formation_name == "mixed-second");
    a->set_motion_type("RULEUMT_Air");
    CHECK(issue().formation_name == "air-second");
    REQUIRE(lua.do_string("picked=999").ok());
    CHECK(issue().formation_name == "air-first");
    // One order for all of them, not one each.
    sim.route_command(ids, cmd, true);
    REQUIRE(a->command_queue().front().formation);
    CHECK(a->command_queue().front().formation == b->command_queue().front().formation);
    // A script's own move has no formation.
    cmd.formation_name.clear();
    cmd.formation.reset();
    sim.route_command(ids, cmd, true);
    CHECK_FALSE(a->command_queue().front().formation);
    ids.resize(1);
    CHECK(issue().formation_name.empty());
}

TEST_CASE("queued player formation uses the final known order location", "[formation][ui]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    REQUIRE(lua.do_string(R"(
        function import(path)
            return {SurfaceFormations={'formation'},
                PickBestFinalFormationIndex=function(kind, distance)
                    seenDistance=distance
                    return -1
                end}
        end
    )").ok());
    std::vector<osc::u32> ids;
    for (int i = 0; i < 2; ++i) {
        auto unit = std::make_unique<osc::sim::Unit>();
        unit->set_army(0);
        unit->set_max_speed(5);
        osc::sim::UnitCommand previous;
        previous.type = osc::sim::CommandType::Move;
        previous.target_pos = {100.f + 10.f * i, 0, 0};
        unit->push_command(previous, true);
        auto* ptr = unit.get();
        sim.entity_registry().register_entity(std::move(unit));
        ids.push_back(ptr->entity_id());
    }
    osc::sim::UnitCommand cmd;
    cmd.type = osc::sim::CommandType::Move;
    cmd.target_pos = {105, 0, 20};
    osc::ui::prepare_ground_formation(lua.raw(), sim, ids, true, 0, cmd);
    CHECK(cmd.formation_name == "formation");
    CHECK(cmd.formation_heading == Approx(0));
    REQUIRE(lua.do_string("assert(seenDistance == 20)").ok());
    cmd.formation_name.clear();
    cmd.target_id = ids[0];
    osc::ui::prepare_ground_formation(lua.raw(), sim, ids, true, 0, cmd);
    CHECK(cmd.formation_name.empty());
}

namespace {

/// The interface's state with a selection, a simulation, a factory's list and a view.
struct UiInteractFixture {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::ui::UIControlRegistry registry;
    osc::ui::InputHandler ih;
    osc::lua::FactoryQueueDisplay fq;
    osc::renderer::Camera cam;
    osc::ui::WorldView wv;

    UiInteractFixture() {
        // In the program's order. Vector2 comes with the first of them, and UnProject needs it.
        osc::lua::register_init_bindings(lua);
        osc::lua::register_blueprint_bindings(lua);
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_ui_bindings(lua, registry);

        lua_State* L = lua.raw();
        stash("__osc_input_handler", &ih);
        stash("__osc_factory_queue", &fq);
        stash("__osc_world_view", &wv);
        stash("osc_sim_state", &sim);

        // 0 here, 1 for the scripts.
        lua_pushstring(L, "__osc_focus_army");
        lua_pushnumber(L, 0);
        lua_rawset(L, LUA_REGISTRYINDEX);

        cam.set_target(128.0f, 128.0f);
        cam.set_distance(300.0f);
        cam.set_yaw(0.0f);
        cam.set_pitch(0.9f);
        wv.register_camera("TestCam", &cam);
        wv.set_viewport(1600, 900);
    }

    void stash(const char* key, void* p) {
        lua_State* L = lua.raw();
        lua_pushstring(L, key);
        lua_pushlightuserdata(L, p);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }

    osc::sim::Unit* spawn(int army, osc::f32 x, osc::f32 z,
                          const char* category) {
        while (static_cast<int>(sim.army_count()) <= army) sim.add_army("ARMY", "ARMY");
        auto unit = std::make_unique<osc::sim::Unit>();
        unit->set_army(army);
        unit->add_category(category);
        unit->add_category("SELECTABLE"); // as every selectable blueprint has
        unit->set_position({x, 0.0f, z});
        auto* raw = unit.get();
        sim.entity_registry().register_entity(std::move(unit));
        return raw;
    }

    /// As the engine keeps what a factory has to build.
    static void queue_build(osc::sim::Unit* u, const char* bp, int n) {
        static osc::u32 last_order = 1000;
        for (int i = 0; i < n; ++i) {
            osc::sim::UnitCommand cmd;
            cmd.type = osc::sim::CommandType::BuildFactory;
            cmd.blueprint_id = bp;
            cmd.command_id = last_order += i % 2 == 0; // two builds to an order
            u->push_command(cmd, false);
        }
    }

    /// Row `row` from 1 on, or -1.
    static int row_count(const osc::sim::Unit* u, int row) {
        const auto rows = u->display_build_queue();
        if (row < 1 || row > static_cast<int>(rows.size())) return -1;
        return rows[static_cast<size_t>(row - 1)].count;
    }

    /// As the scripts hold it.
    void push_unit(osc::sim::Unit* u) {
        osc::lua::push_unit_for_ui(lua.raw(), u);
    }

    /// UnProject's first argument.
    void push_view() {
        lua_State* L = lua.raw();
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, static_cast<osc::ui::UIControl*>(&wv));
        lua_rawset(L, -3);
    }

    bool global_is_function(const char* name) {
        lua_State* L = lua.raw();
        lua_getglobal(L, name);
        bool ok = lua_isfunction(L, -1) != 0;
        lua_pop(L, 1);
        return ok;
    }
};

} // namespace

// -- IncreaseBuildCountInQueue --

TEST_CASE("IncreaseBuildCountInQueue is registered alongside its Decrease twin",
          "[bindings][ui]") {
    UiInteractFixture f;
    // And the other one is there, too.
    REQUIRE(f.global_is_function("DecreaseBuildCountInQueue"));
    REQUIRE(f.global_is_function("IncreaseBuildCountInQueue"));
}

TEST_CASE("SetCurrentFactoryForQueueDisplay reports the unit's real queue",
          "[bindings][ui]") {
    UiInteractFixture f;
    lua_State* L = f.lua.raw();

    auto* factory = f.spawn(0, 10.0f, 10.0f, "FACTORY");
    UiInteractFixture::queue_build(factory, "uel0201", 3);
    UiInteractFixture::queue_build(factory, "uel0202", 2);

    // As many as the factory really has to build.
    REQUIRE(factory->command_queue().size() == 5u);

    f.fq.set_current(L, factory);
    REQUIRE(lua_istable(L, -1));
    CHECK(luaL_getn(L, -1) == 2); // two runs -> two icons

    auto row = [&](int i, const char* field) {
        lua_rawgeti(L, -1, i);
        lua_pushstring(L, field);
        lua_rawget(L, -2);
        return lua_gettop(L);
    };
    row(1, "id");
    CHECK(std::string(lua_tostring(L, -1)) == "uel0201");
    lua_pop(L, 2);
    row(1, "count");
    CHECK(static_cast<int>(lua_tonumber(L, -1)) == 3);
    lua_pop(L, 2);
    row(2, "id");
    CHECK(std::string(lua_tostring(L, -1)) == "uel0202");
    lua_pop(L, 2);
    row(2, "count");
    CHECK(static_cast<int>(lua_tonumber(L, -1)) == 2);
    lua_pop(L, 2);
    lua_pop(L, 1); // the queue table
}

TEST_CASE("IncreaseBuildCountInQueue adds count at the queue index",
          "[bindings][ui]") {
    UiInteractFixture f;
    lua_State* L = f.lua.raw();

    auto* factory = f.spawn(0, 10.0f, 10.0f, "FACTORY");
    // One each in rows 1 and 5: if the arguments changed places row 5 would grow.
    const char* bps[5] = {"uel0201", "uel0202", "uel0103", "uel0104",
                          "uel0105"};
    for (int i = 0; i < 5; ++i)
        UiInteractFixture::queue_build(factory, bps[i], 1);

    f.fq.set_current(L, factory);
    lua_pop(L, 1); // set_current pushes the queue table

    lua_getglobal(L, "IncreaseBuildCountInQueue");
    lua_pushnumber(L, 1); // queueIndex — construction.lua's item.position
    lua_pushnumber(L, 5); // count — its Ctrl/Shift multiplier
    REQUIRE(lua_pcall(L, 2, 0, 0) == 0);

    CHECK(UiInteractFixture::row_count(factory, 1) == 6); // 1 + 5
    // It has not.
    CHECK(UiInteractFixture::row_count(factory, 5) == 1);
    CHECK(factory->command_queue().size() == 10u);
}

TEST_CASE("IncreaseBuildCountInQueue and Decrease read arguments the same way",
          "[bindings][ui]") {
    UiInteractFixture f;
    lua_State* L = f.lua.raw();

    auto* factory = f.spawn(0, 10.0f, 10.0f, "FACTORY");
    UiInteractFixture::queue_build(factory, "uel0201", 4);
    UiInteractFixture::queue_build(factory, "uel0202", 4);

    f.fq.set_current(L, factory);
    lua_pop(L, 1);

    // Both take (row, count).
    lua_getglobal(L, "IncreaseBuildCountInQueue");
    lua_pushnumber(L, 2);
    lua_pushnumber(L, 3);
    REQUIRE(lua_pcall(L, 2, 0, 0) == 0);
    CHECK(UiInteractFixture::row_count(factory, 2) == 7);

    lua_getglobal(L, "DecreaseBuildCountInQueue");
    lua_pushnumber(L, 2);
    lua_pushnumber(L, 3);
    REQUIRE(lua_pcall(L, 2, 0, 0) == 0);
    CHECK(UiInteractFixture::row_count(factory, 2) == 4);
    CHECK(UiInteractFixture::row_count(factory, 1) == 4);
    CHECK(factory->command_queue().size() == 8u);
}

TEST_CASE("IncreaseBuildCountInQueue defaults count to 1 and ignores bad index",
          "[bindings][ui]") {
    UiInteractFixture f;
    lua_State* L = f.lua.raw();

    auto* factory = f.spawn(0, 10.0f, 10.0f, "FACTORY");
    UiInteractFixture::queue_build(factory, "uel0201", 2);
    f.fq.set_current(L, factory);
    lua_pop(L, 1);

    lua_getglobal(L, "IncreaseBuildCountInQueue");
    lua_pushnumber(L, 1);
    REQUIRE(lua_pcall(L, 1, 0, 0) == 0);
    CHECK(UiInteractFixture::row_count(factory, 1) == 3);

    // A row that is not there changes nothing.
    lua_getglobal(L, "IncreaseBuildCountInQueue");
    lua_pushnumber(L, 9);
    lua_pushnumber(L, 5);
    REQUIRE(lua_pcall(L, 2, 0, 0) == 0);
    CHECK(factory->display_build_queue().size() == 1u);
    CHECK(UiInteractFixture::row_count(factory, 1) == 3);
}

TEST_CASE("DecreaseBuildCountInQueue takes from the END of the run",
          "[bindings][ui]") {
    // The first is being built already, so one is taken from the end.
    UiInteractFixture f;
    lua_State* L = f.lua.raw();

    auto* factory = f.spawn(0, 10.0f, 10.0f, "FACTORY");
    UiInteractFixture::queue_build(factory, "uel0201", 1);
    UiInteractFixture::queue_build(factory, "uel0202", 4);
    f.fq.set_current(L, factory);
    lua_pop(L, 1);

    lua_getglobal(L, "DecreaseBuildCountInQueue");
    lua_pushnumber(L, 2);
    lua_pushnumber(L, 3);
    REQUIRE(lua_pcall(L, 2, 0, 0) == 0);

    REQUIRE(factory->command_queue().size() == 2u);
    CHECK(factory->command_queue()[0].blueprint_id == "uel0201");
    CHECK(factory->command_queue()[1].blueprint_id == "uel0202");
}

TEST_CASE("The display queue collapses runs, not every same-id command",
          "[bindings][ui]") {
    // An engineer's list has moves in between. Two builds beside a move are one row, and the
    // move stays.
    UiInteractFixture f;
    lua_State* L = f.lua.raw();

    auto* eng = f.spawn(0, 10.0f, 10.0f, "ENGINEER");
    UiInteractFixture::queue_build(eng, "ueb1103", 1);
    {
        osc::sim::UnitCommand mv;
        mv.type = osc::sim::CommandType::Move;
        mv.target_pos = {20.0f, 0.0f, 20.0f};
        eng->push_command(mv, false);
    }
    UiInteractFixture::queue_build(eng, "ueb1103", 1);

    const auto rows = eng->display_build_queue();
    REQUIRE(rows.size() == 1u);
    CHECK(rows[0].count == 2);

    f.fq.set_current(L, eng);
    lua_pop(L, 1);
    lua_getglobal(L, "DecreaseBuildCountInQueue");
    lua_pushnumber(L, 1);
    lua_pushnumber(L, 1);
    REQUIRE(lua_pcall(L, 2, 0, 0) == 0);

    REQUIRE(eng->command_queue().size() == 2u);
    CHECK(eng->command_queue()[0].blueprint_id == "ueb1103");
    CHECK(eng->command_queue()[1].type == osc::sim::CommandType::Move);
}

TEST_CASE("A change of the queue is an order, and reaches every player's sim",
          "[bindings][ui][net]") {
    UiInteractFixture f;
    lua_State* L = f.lua.raw();
    auto* factory = f.spawn(0, 10.0f, 10.0f, "FACTORY");
    UiInteractFixture::queue_build(factory, "uel0201", 5);
    f.fq.set_current(L, factory);
    lua_pop(L, 1);

    std::vector<osc::u8> wire;
    size_t sent = 0;
    f.sim.set_network_sink([&](const osc::sim::SimInput& input) {
        const auto& given = std::get<osc::sim::SimInput::Order>(input.what);
        osc::sim::ScheduledCommand order;
        order.unit_ids = input.unit_ids;
        order.command = given.command;
        order.clear_existing = given.clear_existing;
        osc::sim::write_command(wire, order);
        ++sent;
    });
    REQUIRE(f.lua.do_string("IncreaseBuildCountInQueue(1, 2) DecreaseBuildCountInQueue(1, 4)").ok());
    CHECK(UiInteractFixture::row_count(factory, 1) == 5); // not before its tick
    REQUIRE(sent == 4); // two more for the last order; one, two and one fewer
    f.sim.clear_network_sink();

    osc::ByteReader reader(wire);
    std::vector<int> counts;
    while (sent-- > 0) {
        osc::sim::ScheduledCommand order;
        REQUIRE(osc::sim::read_command(reader, order));
        f.sim.route_command(order.unit_ids, order.command, order.clear_existing);
        counts.push_back(UiInteractFixture::row_count(factory, 1));
    }
    CHECK(counts.front() == 7);
    CHECK(counts.back() == 3);

    // What a script has ordered has no id: the row is changed that was clicked.
    factory->clear_commands();
    for (const char* kind : {"uel0201", "uel0201", "uel0202", "uel0201", "uel0201"}) {
        osc::sim::UnitCommand build;
        build.type = osc::sim::CommandType::BuildFactory;
        build.blueprint_id = kind;
        factory->push_command(build, false);
    }
    const auto rows = [&] {
        std::vector<int> out;
        for (const auto& row : factory->display_build_queue()) out.push_back(row.count);
        return out;
    };
    REQUIRE(rows() == std::vector<int>{2, 1, 2});
    REQUIRE(f.lua.do_string("IncreaseBuildCountInQueue(1, 3)").ok());
    CHECK(rows() == std::vector<int>{5, 1, 2});
    REQUIRE(f.lua.do_string("DecreaseBuildCountInQueue(3, 1)").ok());
    CHECK(rows() == std::vector<int>{5, 1, 1});
    REQUIRE(f.lua.do_string("DecreaseBuildCountInQueue(2, 9)").ok());
    CHECK(rows() == std::vector<int>{6}); // what is left stands side by side
}

TEST_CASE("One more of what the factory is just rolling out is built, not taken for done",
          "[bindings][ui]") {
    UiInteractFixture f;
    f.sim.add_army("ARMY_1", "ARMY_1");
    auto* factory = f.spawn(0, 10.0f, 10.0f, "FACTORY");
    osc::sim::UnitCommand last;
    last.type = osc::sim::CommandType::BuildFactory;
    last.blueprint_id = "uel0201";
    last.factory_finish_pending = true; // it is on the pad, the script has the factory busy
    factory->push_command(last, false);
    factory->set_busy(true);
    f.sim.tick();
    f.fq.set_current(f.lua.raw(), factory);
    lua_pop(f.lua.raw(), 1);
    REQUIRE(f.lua.do_string("IncreaseBuildCountInQueue(1, 2)").ok());
    REQUIRE(factory->command_queue().size() == 3);

    factory->set_block_command_queue(true); // the next one waits where we can look at it
    factory->set_busy(false);
    f.sim.tick();
    REQUIRE(factory->command_queue().size() == 2);
    for (const auto& order : factory->command_queue()) CHECK_FALSE(order.factory_finish_pending);
}

TEST_CASE("what a stranger does is not told, and nothing changes it",
          "[bindings][ui]") {
    UiInteractFixture f;
    lua_State* L = f.lua.raw();
    f.sim.add_army("ARMY_1", "ARMY_1");
    f.sim.add_army("ARMY_2", "ARMY_2");
    f.sim.set_alliance(0, 1, osc::sim::Alliance::Enemy);
    osc::sim::SimCallbackQueue sent;
    f.stash("__osc_sim_callback_queue", &sent);

    const auto make = [&](int army) {
        auto* u = f.spawn(army, 10.0f + 20 * army, 10.0f, "ENGINEER");
        UiInteractFixture::queue_build(u, "uel0201", 3);
        u->economy().consumption_mass = 7;
        u->economy().production_energy = 9;
        for (const char* cap : {"RULEUCC_Move", "RULEUCC_Attack", "RULEUCC_Dock", "RULEUCC_Pause"})
            u->add_command_cap(cap);
        u->snapshot_command_caps();
        u->add_toggle_cap("RULEUTC_ShieldToggle");
        u->set_fire_state(1);
        u->set_paused(true);
        auto cargo = std::make_unique<osc::sim::Unit>();
        cargo->set_army(army);
        u->add_cargo(f.sim.entity_registry().register_entity(std::move(cargo)));
        return u;
    };
    auto* mine = make(0);
    auto* theirs = make(1);
    const auto run = [&](const char* text) {
        const auto r = f.lua.do_string(text);
        INFO((r.ok() ? "" : r.error().message));
        REQUIRE(r.ok());
    };
    // What the shipped panels ask of the selection.
    const auto told = [&](osc::sim::Unit* u) {
        f.push_unit(u);
        lua_setglobal(L, "unit");
        f.ih.set_selected({u->entity_id()});
        run(R"(
            local units = {unit}
            local orders, toggles = GetUnitCommandData(units)
            local econ = unit:GetEconData()
            told = {
                selected = GetSelectedUnits()[1] == unit,
                orders = table.getn(orders), toggles = table.getn(toggles),
                queue = table.getn(SetCurrentFactoryForQueueDisplay(unit)),
                plans = table.getn(unit:GetCommandQueue()),
                economy = econ.massConsumed + econ.energyProduced,
                cargo = table.getn(GetAttachedUnitsList(units)),
                fire = GetFireState(units), paused = GetIsPaused(units),
                attackers = table.getn(GetValidAttackingUnits()),
            }
        )");
        const auto field = [&](const char* name) {
            lua_getglobal(L, "told");
            lua_pushstring(L, name);
            lua_rawget(L, -2);
            const double v = lua_isboolean(L, -1) ? lua_toboolean(L, -1) : lua_tonumber(L, -1);
            lua_pop(L, 2);
            return v;
        };
        return std::vector<double>{field("selected"), field("orders"), field("toggles"), field("queue"),
                                   field("plans"), field("economy"), field("cargo"),
                                   field("fire"), field("paused"), field("attackers")};
    };
    CHECK(told(mine) == std::vector<double>{1, 4, 1, 1, 3, 16, 1, 1, 1, 1});
    CHECK(told(theirs) == std::vector<double>{1, 0, 0, 0, 0, 0, 0, -1, 0, 0});

    // And what the panels do.
    const char* const acts = R"(
        local units = {unit}
        IncreaseBuildCountInQueue(1, 1) DecreaseBuildCountInQueue(1, 1) -- these two send what waits
        SetPaused(units, false) SetFireState(units, 'HoldFire') ToggleFireState(units, 1)
        ToggleScriptBit(units, 0, false) SetAutoMode(units, true)
        unit:ProcessInfo('SetPaused', 'false') unit:SetCustomName('x')
        IssueCommand('Stop') IssueUnitCommand(units, 'Stop') IssueDockCommand(true)
        IssueBlueprintCommand('UNITCOMMAND_BuildFactory', 'uel0201', 1)
    )";
    const auto count = [&](osc::sim::Unit* u) {
        told(u);
        run(acts);
        size_t about = 0;
        for (const auto& entry : sent.drain())
            about += std::count(entry.unit_ids.begin(), entry.unit_ids.end(), u->entity_id());
        return about;
    };
    CHECK(count(mine) >= 10);
    CHECK(f.fq.current_factory_id() == mine->entity_id());
    CHECK(count(theirs) == 0);
    CHECK(f.fq.current_factory_id() == 0); // nor is one's own still on show beside it
    CHECK(theirs->command_queue().size() == 3);

    // Selected together, the panel is about one's own.
    f.push_unit(mine);
    lua_setglobal(L, "own");
    run("local o = GetUnitCommandData({unit, own}) both = table.getn(o)");
    lua_getglobal(L, "both");
    CHECK(lua_tonumber(L, -1) == 4);
    lua_pop(L, 1);

    // Who only looks on is told everything of everybody.
    osc::lua::set_focus_army(L, -1);
    CHECK(told(theirs)[1] == 4);
}

TEST_CASE("GetRolloverInfo is silent when the contact is lost", "[bindings][ui]") {
    UiInteractFixture f;
    f.sim.add_army("ARMY_1", "ARMY_1");
    f.sim.add_army("ARMY_2", "ARMY_2");
    f.sim.set_alliance(0, 1, osc::sim::Alliance::Enemy);
    osc::map::Heightmap flat(256, 256, 0.1f, std::vector<osc::u16>(257 * 257, 0));
    f.sim.set_terrain(std::make_unique<osc::map::Terrain>(std::move(flat), 0.0f, false));
    f.sim.set_fog_of_war("unexplored");
    f.sim.build_visibility_grid();
    f.sim.set_fog_presentation_enabled(true);
    auto* scout = f.spawn(0, 100, 100, "LAND");
    scout->init_intel("Radar", 24);
    scout->enable_intel("Radar");
    auto* tank = f.spawn(1, 105, 100, "VISIBLETORECON");
    tank->set_motion_type("RULEUMT_Land");
    tank->set_blueprint_id("url0202");
    lua_State* L = f.lua.raw();
    const auto look = [&] {
        for (int i = 0; i < 2; ++i) f.sim.tick();
        lua_pushstring(L, "__osc_hover_entity_id"); // of the last frame
        lua_pushnumber(L, tank->entity_id());
        lua_rawset(L, LUA_REGISTRYINDEX);
        REQUIRE(f.lua.do_string("local i = GetRolloverInfo() name = i and i.blueprintId or 'nothing'").ok());
        lua_getglobal(L, "name");
        const std::string name = lua_tostring(L, -1);
        lua_pop(L, 1);
        return name;
    };
    CHECK(look() == "unknown");
    scout->set_position({20, 0, 20});
    CHECK(look() == "nothing");
}

TEST_CASE("GetCommandQueue does not say where a lost contact is", "[bindings][ui]") {
    UiInteractFixture f;
    f.sim.add_army("ARMY_1", "ARMY_1");
    f.sim.add_army("ARMY_2", "ARMY_2");
    f.sim.set_alliance(0, 1, osc::sim::Alliance::Enemy);
    osc::map::Heightmap flat(256, 256, 0.1f, std::vector<osc::u16>(257 * 257, 0));
    f.sim.set_terrain(std::make_unique<osc::map::Terrain>(std::move(flat), 0.0f, false));
    f.sim.set_fog_of_war("unexplored");
    f.sim.build_visibility_grid();
    f.sim.set_fog_presentation_enabled(true);
    auto* scout = f.spawn(0, 100, 100, "LAND");
    scout->init_intel("Radar", 24);
    scout->enable_intel("Radar");
    auto* tank = f.spawn(1, 105, 100, "VISIBLETORECON");
    tank->set_motion_type("RULEUMT_Land");
    const auto look = [&] { for (int i = 0; i < 3; ++i) f.sim.tick(); }; // one that publishes, and each army's
    look();

    const char* const kind = GENERATE("LAND", "FACTORY");
    auto* mine = f.spawn(0, 30, 30, kind);
    mine->set_motion_type("RULEUMT_Land");
    osc::sim::UnitCommand order;
    order.type = osc::sim::CommandType::Move;
    order.target_pos = {200, 0, 200};
    order.for_products = std::string_view(kind) == "FACTORY";
    mine->set_block_command_queue(true); // it has not come to them yet
    f.sim.route_command({mine->entity_id()}, order, true);
    order.type = osc::sim::CommandType::Attack;
    order.target_id = order.blip = tank->entity_id();
    f.sim.route_command({mine->entity_id()}, order, false);
    lua_State* L = f.lua.raw();
    f.push_unit(mine);
    lua_setglobal(L, "unit");
    /// Where the order that waits leads, or -1 for nowhere.
    const auto second = [&] {
        REQUIRE(f.lua.do_string(R"(
            local q = unit:GetCommandQueue()
            count, x = table.getn(q), q[2].position[1]
            if x ~= x then x = -1 end
        )").ok());
        lua_getglobal(L, "count");
        CHECK(lua_tonumber(L, -1) == 2);
        lua_getglobal(L, "x");
        const double x = lua_tonumber(L, -1);
        lua_pop(L, 2);
        return x;
    };
    CHECK(second() == 105);
    tank->set_position({106, 0, 100});
    look();
    CHECK(second() == 106); // it follows the contact
    scout->set_position({20, 0, 20});
    look();
    CHECK(second() == -1);
    scout->set_position({100, 0, 100});
    look();
    REQUIRE(f.sim.get_blip_snapshot(tank->entity_id(), 0));
    CHECK(second() == -1); // the interface has a new thing for it, not the one the order was at

    // An order at the unit itself, as a script gives it and as aircraft give chase, goes on
    // without a contact, and does not say where.
    order.blip = 0;
    f.sim.route_command({mine->entity_id()}, order, false);
    const auto third = [&] {
        REQUIRE(f.lua.do_string(R"(
            local q = unit:GetCommandQueue()
            count, x = table.getn(q), q[3] and q[3].position[1]
            if x ~= x then x = -1 end
        )").ok());
        lua_getglobal(L, "count");
        CHECK(lua_tonumber(L, -1) == 3);
        lua_getglobal(L, "x");
        const double x = lua_tonumber(L, -1);
        lua_pop(L, 2);
        return x;
    };
    f.sim.tick();
    CHECK(third() == 106);
    scout->set_position({20, 0, 20});
    look();
    REQUIRE_FALSE(f.sim.get_blip_snapshot(tank->entity_id(), 0));
    CHECK(third() == -1);
}

// -- UISelectionByCategory --

TEST_CASE("UISelectionByCategory selects the focus army's matching units",
          "[bindings][ui]") {
    UiInteractFixture f;
    lua_State* L = f.lua.raw();
    REQUIRE(f.global_is_function("UISelectionByCategory"));

    auto* eng_a = f.spawn(0, 20.0f, 20.0f, "ENGINEER");
    auto* eng_b = f.spawn(0, 30.0f, 30.0f, "ENGINEER");
    f.spawn(0, 40.0f, 40.0f, "FACTORY");   // wrong category
    f.spawn(1, 50.0f, 50.0f, "ENGINEER");  // wrong army

    lua_getglobal(L, "UISelectionByCategory");
    lua_pushstring(L, "ENGINEER");
    lua_pushboolean(L, 0); // addToCurSel
    lua_pushboolean(L, 0); // inViewFrustum
    lua_pushboolean(L, 0); // nearestToMouse
    lua_pushboolean(L, 0); // mustBeIdle
    REQUIRE(lua_pcall(L, 5, 0, 0) == 0);

    std::set<osc::u32> want{eng_a->entity_id(), eng_b->entity_id()};
    CHECK(f.ih.selected() == want);
}

TEST_CASE("UISelectionByCategory parses a category EXPRESSION, not a name",
          "[bindings][ui]") {
    // With several categories, as the scripts use it.
    UiInteractFixture f;
    lua_State* L = f.lua.raw();

    auto* both = f.spawn(0, 20.0f, 20.0f, "LAND");
    both->add_category("RESEARCH");
    both->add_category("TECH3");
    f.spawn(0, 30.0f, 30.0f, "LAND"); // LAND only — must not match

    lua_getglobal(L, "UISelectionByCategory");
    lua_pushstring(L, "LAND RESEARCH TECH3");
    lua_pushboolean(L, 0);
    lua_pushboolean(L, 0);
    lua_pushboolean(L, 0);
    lua_pushboolean(L, 0);
    REQUIRE(lua_pcall(L, 5, 0, 0) == 0);

    std::set<osc::u32> want{both->entity_id()};
    CHECK(f.ih.selected() == want);
}

TEST_CASE("UISelectionByCategory honours addToCurSel and mustBeIdle",
          "[bindings][ui]") {
    UiInteractFixture f;
    lua_State* L = f.lua.raw();

    auto* idle = f.spawn(0, 20.0f, 20.0f, "ENGINEER");
    auto* busy = f.spawn(0, 30.0f, 30.0f, "ENGINEER");
    osc::sim::UnitCommand move{};
    move.type = osc::sim::CommandType::Move;
    move.target_pos = {60.0f, 0.0f, 60.0f};
    busy->push_command(move, false);
    auto* other = f.spawn(0, 40.0f, 40.0f, "FACTORY");

    // Only idle ones.
    lua_getglobal(L, "UISelectionByCategory");
    lua_pushstring(L, "ENGINEER");
    lua_pushboolean(L, 0);
    lua_pushboolean(L, 0);
    lua_pushboolean(L, 0);
    lua_pushboolean(L, 1); // mustBeIdle
    REQUIRE(lua_pcall(L, 5, 0, 0) == 0);
    CHECK(f.ih.selected() == std::set<osc::u32>{idle->entity_id()});

    // Added to what is selected.
    f.ih.set_selected({other->entity_id()});
    lua_getglobal(L, "UISelectionByCategory");
    lua_pushstring(L, "ENGINEER");
    lua_pushboolean(L, 1); // addToCurSel
    lua_pushboolean(L, 0);
    lua_pushboolean(L, 0);
    lua_pushboolean(L, 1);
    REQUIRE(lua_pcall(L, 5, 0, 0) == 0);
    std::set<osc::u32> want{other->entity_id(), idle->entity_id()};
    CHECK(f.ih.selected() == want);
}

TEST_CASE("UISelectionByCategory inViewFrustum drops off-screen units",
          "[bindings][ui]") {
    UiInteractFixture f;
    lua_State* L = f.lua.raw();

    // One in the picture and one far away.
    auto* on_screen = f.spawn(0, 128.0f, 128.0f, "ENGINEER");
    f.spawn(0, 5000.0f, 5000.0f, "ENGINEER");

    lua_getglobal(L, "UISelectionByCategory");
    lua_pushstring(L, "ENGINEER");
    lua_pushboolean(L, 0);
    lua_pushboolean(L, 1); // inViewFrustum — avatars.lua:401 passes true
    lua_pushboolean(L, 0);
    lua_pushboolean(L, 0);
    REQUIRE(lua_pcall(L, 5, 0, 0) == 0);

    CHECK(f.ih.selected() == std::set<osc::u32>{on_screen->entity_id()});
}

// -- UISelectAndZoomTo --

TEST_CASE("UI_SelectByCategory words: modifiers anywhere, commas unite",
          "[bindings][ui]") {
    using osc::ui::parse_select_by_category;
    // The trailing form is FAF's own ("AIR INTELLIGENCE +nearest +idle").
    const auto w = parse_select_by_category(
        "+ExcludeEngineers AIR MOBILE,  LAND +nearest +wat +IDLE");
    CHECK(w.expression == "AIR MOBILE, LAND");
    CHECK(w.exclude_engineers);
    CHECK(w.nearest);
    CHECK(w.idle);
    CHECK_FALSE(w.add);
    CHECK_FALSE(w.in_view);
    CHECK_FALSE(w.go_to);
    CHECK(w.unknown == std::vector<std::string>{"+wat"});
}

TEST_CASE("Selecting by category applies retail's IsSelectable",
          "[bindings][ui]") {
    UiInteractFixture f;
    lua_State* L = f.lua.raw();
    auto select = [&](const char* command) {
        f.ih.set_selected({});
        CHECK(osc::ui::console_execute(L, command) ==
              osc::ui::ConsoleResult::Ran);
        return f.ih.selected();
    };
    using Ids = std::set<osc::u32>;
    auto* plain = f.spawn(0, 10.0f, 10.0f, "ENGINEER");
    auto* warping = f.spawn(0, 20.0f, 10.0f, "ENGINEER");
    warping->set_motion_type("RULEUMT_Amphibious");
    warping->set_busy(true);
    warping->set_parent(plain->entity_id(), 0);
    auto* hidden = f.spawn(0, 30.0f, 10.0f, "ENGINEER");
    hidden->set_unselectable(true);
    auto* site = f.spawn(0, 40.0f, 10.0f, "ENGINEER");
    site->set_is_being_built(true);
    auto* factory_site = f.spawn(0, 50.0f, 10.0f, "FACTORY");
    factory_site->set_is_being_built(true);

    CHECK(select("UI_SelectByCategory ENGINEER") == Ids{plain->entity_id()});
    CHECK(select("ui_selectbycategory FACTORY") ==
          Ids{factory_site->entity_id()});

    // A POD that is fixed to something stays selectable, as does what cannot move.
    warping->add_category("POD");
    CHECK(select("UI_SelectByCategory ENGINEER") ==
          Ids{plain->entity_id(), warping->entity_id()});
    // ...but neither is idle.
    CHECK(select("UI_SelectByCategory +idle ENGINEER") ==
          Ids{plain->entity_id()});

    // +add keeps what was selected.
    f.ih.set_selected({factory_site->entity_id()});
    osc::ui::console_execute(L, "UI_SelectByCategory +add +idle ENGINEER");
    CHECK(f.ih.selected() ==
          Ids{plain->entity_id(), factory_site->entity_id()});
}

TEST_CASE("ToggleScriptBit reaches the sim through the queue, and only for "
          "units it may change", "[bindings][ui]") {
    UiInteractFixture f;
    lua_State* L = f.lua.raw();
    osc::sim::SimCallbackQueue queue;
    f.stash("__osc_sim_callback_queue", &queue);
    f.sim.set_focus_army(0);

    auto* on = f.spawn(0, 10.0f, 10.0f, "ENGINEER");
    auto* off = f.spawn(0, 20.0f, 10.0f, "ENGINEER");
    auto* incapable = f.spawn(0, 30.0f, 10.0f, "ENGINEER");
    auto* foreign = f.spawn(1, 40.0f, 10.0f, "ENGINEER");
    auto* carried = f.spawn(0, 50.0f, 10.0f, "ENGINEER");
    auto* transport = f.spawn(0, 60.0f, 10.0f, "TRANSPORTATION");
    carried->set_transport_id(transport->entity_id());
    const std::vector<osc::sim::Unit*> all{on, off, incapable, foreign, carried};
    for (auto* u : all)
        if (u != incapable) u->add_toggle_cap("RULEUTC_ShieldToggle");
    on->set_script_bit(0, true);
    incapable->set_script_bit(0, true);

    auto push_all = [&]() {
        lua_newtable(L);
        for (size_t i = 0; i < all.size(); ++i) {
            f.push_unit(all[i]);
            lua_rawseti(L, -2, static_cast<int>(i) + 1);
        }
    };
    // Any unit with the toggle and the bit: `on`. Alone, `incapable` is no.
    lua_getglobal(L, "GetScriptBit");
    push_all();
    lua_pushnumber(L, 0);
    REQUIRE(lua_pcall(L, 2, 1, 0) == 0);
    CHECK(lua_toboolean(L, -1));
    lua_pop(L, 1);
    lua_getglobal(L, "GetScriptBit");
    lua_newtable(L);
    f.push_unit(incapable);
    lua_rawseti(L, -2, 1);
    lua_pushnumber(L, 0);
    REQUIRE(lua_pcall(L, 2, 1, 0) == 0);
    CHECK_FALSE(lua_toboolean(L, -1));
    lua_pop(L, 1);

    // The third argument is the state being left: turn on what is off.
    lua_getglobal(L, "ToggleScriptBit");
    push_all();
    lua_pushnumber(L, 0);
    lua_pushboolean(L, 0);
    REQUIRE(lua_pcall(L, 3, 0, 0) == 0);
    CHECK_FALSE(off->get_script_bit(0)); // nothing until the sim drains it
    osc::lua::drain_sim_callbacks(queue, f.sim);
    CHECK(on->get_script_bit(0));
    CHECK(off->get_script_bit(0));
    CHECK_FALSE(foreign->get_script_bit(0)); // not the player's to order
    CHECK_FALSE(carried->get_script_bit(0)); // cargo does not switch
}

TEST_CASE("UISelectAndZoomTo both selects the unit and moves the camera",
          "[bindings][ui]") {
    UiInteractFixture f;
    lua_State* L = f.lua.raw();
    REQUIRE(f.global_is_function("UISelectAndZoomTo"));

    auto* target = f.spawn(0, 77.0f, 33.0f, "ENGINEER");
    f.ih.set_selected({});

    lua_getglobal(L, "UISelectAndZoomTo");
    f.push_unit(target);
    REQUIRE(lua_pcall(L, 1, 0, 0) == 0);

    // And it is selected, because avatars.lua goes on from there.
    CHECK(f.ih.selected() == std::set<osc::u32>{target->entity_id()});
    CHECK(f.cam.target_x() == Approx(77.0f));
    CHECK(f.cam.target_z() == Approx(33.0f));
}

TEST_CASE("SelectUnits(nil) lets go of the selection", "[bindings][ui]") {
    // eschandler.lua, uiutil.lua and both games' OnApplicationResize ask so.
    UiInteractFixture f;
    f.ih.set_selected({f.spawn(0, 77.0f, 33.0f, "ENGINEER")->entity_id()});
    REQUIRE(f.lua.do_string("SelectUnits(nil)").ok());
    CHECK(f.ih.selected().empty());
}

TEST_CASE("The idle engineers are not the commander, the idle factories stand",
          "[bindings][ui]") {
    UiInteractFixture f;
    const auto* plain = f.spawn(0, 10.0f, 10.0f, "ENGINEER");
    f.spawn(0, 20.0f, 10.0f, "ENGINEER")->add_category("COMMAND");
    f.spawn(0, 30.0f, 10.0f, "ENGINEER")->add_category("SCOUT");
    f.spawn(0, 40.0f, 10.0f, "ENGINEER")->add_category("UNTARGETABLE");
    f.spawn(1, 50.0f, 10.0f, "ENGINEER");
    auto* factory = f.spawn(0, 60.0f, 10.0f, "FACTORY");
    factory->add_category("STRUCTURE");
    f.spawn(0, 70.0f, 10.0f, "FACTORY"); // a Fatboy builds and moves
    const auto only = [&](const char* list) {
        const auto r = f.lua.do_string(std::string("local t = ") + list +
            "() assert(table.getn(t) == 1) return t[1]:GetEntityId()");
        INFO((r ? std::string() : r.error().message));
        REQUIRE(r.ok());
        const auto id = static_cast<osc::u32>(std::atoi(lua_tostring(f.lua.raw(), -1)));
        lua_settop(f.lua.raw(), 0);
        return id;
    };
    CHECK(only("GetIdleEngineers") == plain->entity_id());
    CHECK(only("GetIdleFactories") == factory->entity_id());
    // With nobody idle it is nil: the panel asks `if engineers then`.
    f.sim.entity_registry().unregister_entity(plain->entity_id());
    REQUIRE(f.lua.do_string("assert(GetIdleEngineers() == nil)").ok());
    // Nor has an army without a commander an empty list: at the start of a mission gamemain.lua
    // would take the first of nobody.
    REQUIRE(f.lua.do_string("assert(table.getn(GetArmyAvatars()) == 1)").ok());
    osc::lua::set_focus_army(f.lua.raw(), 1);
    CHECK(f.lua.do_string("assert(GetArmyAvatars() == nil)").ok());
    // An observer has no army, so none of its lists either.
    osc::lua::set_focus_army(f.lua.raw(), -1);
    const auto none = f.lua.do_string("assert(GetArmyAvatars() == nil and "
                                      "GetIdleFactories() == nil)");
    osc::lua::set_focus_army(f.lua.raw(), 0);
    CHECK(none.ok());
}

TEST_CASE("UISelectAndZoomTo accepts the optional seconds argument",
          "[bindings][ui]") {
    // The seconds may be left out.
    UiInteractFixture f;
    lua_State* L = f.lua.raw();
    auto* target = f.spawn(0, 12.0f, 90.0f, "ENGINEER");

    lua_getglobal(L, "UISelectAndZoomTo");
    f.push_unit(target);
    lua_pushnumber(L, 0.5);
    REQUIRE(lua_pcall(L, 2, 0, 0) == 0);
    CHECK(f.cam.target_x() == Approx(128.0f));
    f.cam.frame(0.5f);
    CHECK(f.cam.target_x() == Approx(12.0f));
    CHECK(f.cam.distance() == Approx(40.0f)); // cam_EntityBoxExpand to each side
}

TEST_CASE("UIZoomTo shows all the units, in the time it is given", "[bindings][ui]") {
    UiInteractFixture f;
    lua_State* L = f.lua.raw();
    const auto zoom_to = [&](std::initializer_list<osc::sim::Unit*> units, float seconds) {
        lua_getglobal(L, "UIZoomTo");
        lua_newtable(L);
        int n = 0;
        for (auto* unit : units) {
            f.push_unit(unit);
            lua_rawseti(L, -2, ++n);
        }
        lua_pushnumber(L, seconds);
        REQUIRE(lua_pcall(L, 2, 0, 0) == 0);
    };
    auto *one = f.spawn(0, 100, 200, "COMMAND"), *other = f.spawn(0, 130, 260, "COMMAND");
    zoom_to({one}, 1);
    CHECK(f.cam.distance() == Approx(300));
    f.cam.frame(1);
    CHECK(f.cam.target_x() == Approx(100));
    CHECK(f.cam.target_z() == Approx(200));
    CHECK(f.cam.distance() == Approx(2 * 20));
    zoom_to({one, other}, 0);
    CHECK(f.cam.target_x() == Approx(115));
    CHECK(f.cam.target_z() == Approx(230));
    CHECK(f.cam.distance() == Approx(60 + 2 * 20));
    zoom_to({}, 0);
    CHECK(f.cam.target_x() == Approx(115));
}

TEST_CASE("the interface's threads wait until a camera has arrived", "[bindings][ui][camera]") {
    // As usercamera.lua does it for the films of the missions.
    UiInteractFixture f;
    f.wv.register_camera("WorldCamera", &f.cam);
    f.registry.add_world_view(&f.wv);
    osc::sim::ThreadManager threads(f.lua.raw());
    f.stash("__osc_ui_thread_manager", &threads);
    auto *lead = f.spawn(0, 40, 50, "AIR"), *next = f.spawn(0, 60, 50, "AIR");
    const std::string ids = std::to_string(lead->entity_id()) + "', '" + std::to_string(next->entity_id());
    const auto lua = [&](const std::string& chunk) {
        const auto r = f.lua.do_string(chunk);
        INFO((r ? std::string() : r.error().message));
        REQUIRE(r.ok());
    };
    int frame = 0;
    const auto done = [&](float seconds) {
        f.cam.frame(seconds);
        threads.resume_all(++frame);
        lua("return done");
        const int n = static_cast<int>(lua_tonumber(f.lua.raw(), -1));
        lua_settop(f.lua.raw(), 0);
        return n;
    };
    lua("done = 0\n"
        "local function wait() WaitFor(GetCamera('WorldCamera')) done = done + 1 end\n"
        "ForkThread(function() wait()\n" // it is there: at once
        "    GetCamera('WorldCamera'):TrackEntities({'" + ids + "'}, 30, 2)\n"
        "    ForkThread(wait) wait() end)");
    CHECK(done(0) == 1);
    CHECK(f.cam.followed() == lead->entity_id());
    CHECK(done(1.5f) == 1);
    CHECK(done(1) == 3); // both of them
    CHECK((f.cam.target_x() == Approx(40) && f.cam.distance() == Approx(30)));

    // Whoever is gone is left out, and without anybody there is nothing to wait for.
    f.sim.entity_registry().unregister_entity(lead->entity_id());
    lua("GetCamera('WorldCamera'):TrackEntities({'" + ids + "'}, 30, 0)");
    CHECK(f.cam.followed() == next->entity_id());
    f.sim.entity_registry().unregister_entity(next->entity_id());
    lua("ForkThread(function() GetCamera('WorldCamera'):TrackEntities({'" + ids + "'}, 30, 2)\n"
        "    WaitFor(GetCamera('WorldCamera')) done = done + 1 end)");
    CHECK(done(0) == 4);

    // Its view is gone while somebody waits: they go on, as without a camera.
    lua("ForkThread(function() GetCamera('WorldCamera'):MoveTo({9, 0, 9}, {0, 1, 0}, 30, 2)\n"
        "    WaitFor(GetCamera('WorldCamera')) done = done + 1 end)");
    CHECK(done(0) == 4);
    f.wv.register_camera("WorldCamera", nullptr);
    lua("ForkThread(function() WaitFor(GetCamera('WorldCamera')) done = done + 1 end)");
    CHECK(done(0) == 5);
    f.stash("__osc_ui_thread_manager", nullptr);
}

// -- UnProject --

namespace {

/// It returns a VECTOR3.
bool call_unproject(UiInteractFixture& f, osc::f32 sx, osc::f32 sy,
                    osc::f32& wx, osc::f32& wy, osc::f32& wz) {
    lua_State* L = f.lua.raw();
    lua_getglobal(L, "UnProject");
    f.push_view();
    lua_getglobal(L, "Vector2");
    lua_pushnumber(L, sx);
    lua_pushnumber(L, sy);
    if (lua_pcall(L, 2, 1, 0) != 0) {
        UNSCOPED_INFO("Vector2 raised: " << lua_tostring(L, -1));
        lua_pop(L, 1);
        return false;
    }
    if (lua_pcall(L, 2, 1, 0) != 0) {
        UNSCOPED_INFO("UnProject raised: " << lua_tostring(L, -1));
        lua_pop(L, 1);
        return false;
    }
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return false; }
    // By numbers, as reclaim.lua reads it.
    lua_rawgeti(L, -1, 1); wx = static_cast<osc::f32>(lua_tonumber(L, -1)); lua_pop(L, 1);
    lua_rawgeti(L, -1, 2); wy = static_cast<osc::f32>(lua_tonumber(L, -1)); lua_pop(L, 1);
    lua_rawgeti(L, -1, 3); wz = static_cast<osc::f32>(lua_tonumber(L, -1)); lua_pop(L, 1);
    lua_pop(L, 1);
    return true;
}

} // namespace

TEST_CASE("UnProject is a global taking the view as its first argument",
          "[bindings][ui]") {
    UiInteractFixture f;
    REQUIRE(f.global_is_function("UnProject"));
    // Always as a function and never as view:UnProject(...).
}

TEST_CASE("UnProject round-trips the projection it is the inverse of",
          "[bindings][ui]") {
    UiInteractFixture f;

    // On flat ground at 0: to the screen, with the camera that draws, and back again.
    struct { osc::f32 x, z; } points[] = {
        {128.0f, 128.0f}, {100.0f, 150.0f}, {160.0f, 96.0f}, {128.0f, 200.0f},
    };

    for (auto& p : points) {
        osc::f32 sx = 0, sy = 0;
        REQUIRE(f.wv.project(p.x, 0.0f, p.z, sx, sy));

        osc::f32 wx = 0, wy = 0, wz = 0;
        REQUIRE(call_unproject(f, sx, sy, wx, wy, wz));

        CHECK(wx == Approx(p.x).margin(0.05));
        CHECK(wy == Approx(0.0f).margin(0.05));
        CHECK(wz == Approx(p.z).margin(0.05));
    }
}

TEST_CASE("UnProject moves with the screen point, monotonically",
          "[bindings][ui]") {
    // The four corners, as reclaim.lua uses them.
    UiInteractFixture f;
    osc::f32 lx = 0, ly = 0, lz = 0, rx = 0, ry = 0, rz = 0;
    REQUIRE(call_unproject(f, 200.0f, 700.0f, lx, ly, lz));
    REQUIRE(call_unproject(f, 1400.0f, 700.0f, rx, ry, rz));
    // Yaw 0 looks down -z, so screen-right is world +x.
    CHECK(rx > lx);

    osc::f32 tx = 0, ty = 0, tz = 0, bx = 0, by = 0, bz = 0;
    REQUIRE(call_unproject(f, 800.0f, 300.0f, tx, ty, tz));
    REQUIRE(call_unproject(f, 800.0f, 800.0f, bx, by, bz));
    // Higher on screen is farther from the camera.
    CHECK(tz != Approx(bz));
    CHECK(std::abs(tz - 128.0f) > 0.0f);
}

TEST_CASE("UnProject returns NaN components when the ray misses the ground",
          "[bindings][ui]") {
    // Without ground there is no number, and worldview.lua asks for that (`v != v`).
    UiInteractFixture f;
    // The upper edge is above the horizon.
    f.cam.set_pitch(0.1f);

    osc::f32 wx = 0, wy = 0, wz = 0;
    REQUIRE(call_unproject(f, 800.0f, 1.0f, wx, wy, wz));
    CHECK(std::isnan(wx));
    CHECK(std::isnan(wz));
}

TEST_CASE("GetSelectedUnits returns an orphaned recon UserUnit",
          "[bindings][ui]") {
    UiInteractFixture f;
    f.sim.add_army("ARMY_1", "ARMY_1");
    f.sim.add_army("ARMY_2", "ARMY_2");
    f.sim.set_victory_condition("sandbox");
    f.sim.set_fog_of_war("unexplored");
    f.sim.set_fog_presentation_enabled(true);
    osc::map::Heightmap hm(256, 256, 0.1f,
                           std::vector<osc::u16>(257 * 257, 0));
    f.sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false));
    f.sim.build_visibility_grid();

    auto scout = std::make_unique<osc::sim::Unit>();
    scout->set_army(0);
    scout->set_position({64.0f, 0.0f, 64.0f});
    scout->init_intel("Vision", 24.0f);
    scout->enable_intel("Vision");
    const auto scout_id =
        f.sim.entity_registry().register_entity(std::move(scout));

    auto structure = std::make_unique<osc::sim::Unit>();
    structure->set_army(1);
    structure->set_blueprint_id("ueb0101");
    structure->set_position({68.0f, 0.0f, 64.0f});
    structure->set_health(900.0f);
    structure->set_max_health(1000.0f);
    structure->set_footprint_size(3.0f, 4.0f);
    structure->add_category("STRUCTURE");
    structure->add_category("VISIBLETORECON");
    const auto structure_id =
        f.sim.entity_registry().register_entity(std::move(structure));

    f.sim.tick();
    f.sim.tick_recon(0);
    f.sim.entity_registry().find(scout_id)->set_position(
        {200.0f, 0.0f, 200.0f});
    f.sim.tick();
    f.sim.tick_recon(0);
    auto* live = f.sim.entity_registry().find(structure_id);
    REQUIRE(live);
    live->set_health(25.0f);
    live->set_position({140.0f, 0.0f, 140.0f});
    live->mark_destroyed();
    f.sim.tick();
    f.sim.tick_recon(0);

    f.ih.set_player_army(0);
    f.ih.set_selected({structure_id});
    f.ih.prune_hidden_selection(f.sim);
    REQUIRE(f.ih.selected().size() == 1);

    auto result = f.lua.do_string(R"(
        __blueprints = {
            ueb0101 = { BlueprintId = 'ueb0101' },
        }
        local s = GetSelectedUnits()
        __recon_count = table.getn(s)
        local u = s[1]
        __recon_no_live_ptr = (u._c_object == nil)

        -- The 36 methods of retail's UserUnit. A unit without an object has to answer each of
        -- them by itself.
        local methods = {
            'AddSelectionSet', 'CanAttackTarget', 'GetArmy', 'GetBlueprint',
            'GetBuildRate', 'GetCommandQueue', 'GetCreator', 'GetCustomName',
            'GetEconData', 'GetEntityId', 'GetFocus', 'GetFootPrintSize',
            'GetFuelRatio', 'GetGuardedEntity', 'GetHealth', 'GetMaxHealth',
            'GetMissileInfo', 'GetPosition', 'GetSelectionSets',
            'GetShieldRatio', 'GetStat', 'GetUnitId', 'GetWorkProgress',
            'HasSelectionSet', 'HasUnloadCommandQueuedUp', 'IsAutoMode',
            'IsAutoSurfaceMode', 'IsDead', 'IsIdle', 'IsInCategory',
            'IsOverchargePaused', 'IsRepeatQueue', 'IsStunned', 'ProcessInfo',
            'RemoveSelectionSet', 'SetCustomName',
        }
        local missing = {}
        for i = 1, table.getn(methods) do
            if type(u[methods[i]]) != 'function' then
                table.insert(missing, methods[i])
            end
        end
        __recon_method_count = table.getn(methods)
        __recon_missing_methods = table.concat(missing, ',')

        local failures = {}
        local function check(name, ok)
            if not ok then table.insert(failures, name) end
        end

        __recon_id = u:GetEntityId()
        __recon_unit_id = u:GetUnitId()
        __recon_army = u:GetArmy()
        __recon_health = u:GetHealth()
        __recon_max_health = u:GetMaxHealth()
        __recon_dead = u:IsDead()
        __recon_position = u:GetPosition()

        local bp = u:GetBlueprint()
        check('GetBlueprint', bp and bp.BlueprintId == 'ueb0101')
        check('GetBuildRate', u:GetBuildRate() == 1)
        check('GetCommandQueue', table.getn(u:GetCommandQueue()) == 0)
        check('GetCreator', u:GetCreator() == nil)
        check('GetCustomName', u:GetCustomName(u) == nil)
        local econ = u:GetEconData()
        check('GetEconData',
            econ.energyConsumed == 0 and econ.energyProduced == 0 and
            econ.energyRequested == 0 and econ.massConsumed == 0 and
            econ.massProduced == 0 and econ.massRequested == 0)
        check('GetFocus', u:GetFocus() == nil)
        check('GetFootPrintSize', u:GetFootPrintSize() == 4)
        check('GetFuelRatio', u:GetFuelRatio() == -1)
        check('GetGuardedEntity', u:GetGuardedEntity() == nil)
        local missile = u:GetMissileInfo()
        check('GetMissileInfo',
            missile.nukeSiloStorageCount == 0 and
            missile.nukeSiloMaxStorageCount == 0 and
            missile.tacticalSiloStorageCount == 0 and
            missile.tacticalSiloMaxStorageCount == 0 and
            missile.nukeSiloBuildCount == 0 and
            missile.tacticalSiloBuildCount == 0)
        check('GetShieldRatio', u:GetShieldRatio() == 0)
        check('GetStat', u:GetStat('KILLS', 7).Value == 7)
        check('GetWorkProgress', u:GetWorkProgress() == 1)
        check('CanAttackTarget', u:CanAttackTarget(nil, true) == false)
        check('HasUnloadCommandQueuedUp',
              u:HasUnloadCommandQueuedUp() == false)
        check('IsAutoMode', u:IsAutoMode() == false)
        check('IsAutoSurfaceMode', u:IsAutoSurfaceMode() == false)
        check('IsIdle', u:IsIdle() == false)
        check('IsInCategory+', u:IsInCategory('STRUCTURE') == true)
        check('IsInCategory-', u:IsInCategory('MOBILE') == false)
        check('IsOverchargePaused', u:IsOverchargePaused() == false)
        check('IsRepeatQueue', u:IsRepeatQueue() == false)
        check('IsStunned', u:IsStunned() == false)

        u:AddSelectionSet('remembered')
        check('HasSelectionSet+', u:HasSelectionSet('remembered') == true)
        check('GetSelectionSets', table.getn(u:GetSelectionSets()) == 1 and
                                      u:GetSelectionSets()[1] == 'remembered')
        u:RemoveSelectionSet('remembered')
        check('HasSelectionSet-', u:HasSelectionSet('remembered') == false)
        u:ProcessInfo('SetRepeatQueue', 'true')
        u:SetCustomName('must-not-touch-live-entity')

        __recon_contract_failures = table.concat(failures, ',')
    )");
    if (!result.ok()) FAIL(result.error().message);

    lua_State* L = f.lua.raw();
    auto number = [&](const char* name) {
        lua_getglobal(L, name);
        const double value = lua_tonumber(L, -1);
        lua_pop(L, 1);
        return value;
    };
    CHECK(number("__recon_count") == 1.0);
    CHECK(number("__recon_method_count") == 36.0);
    CHECK(number("__recon_id") == static_cast<double>(structure_id));
    CHECK(number("__recon_army") == 2.0);
    CHECK(number("__recon_health") == 900.0);
    CHECK(number("__recon_max_health") == 1000.0);
    lua_getglobal(L, "__recon_unit_id");
    REQUIRE(lua_isstring(L, -1));
    CHECK(std::string(lua_tostring(L, -1)) == "ueb0101");
    lua_pop(L, 1);
    lua_getglobal(L, "__recon_missing_methods");
    REQUIRE(lua_isstring(L, -1));
    CHECK(std::string(lua_tostring(L, -1)).empty());
    lua_pop(L, 1);
    lua_getglobal(L, "__recon_contract_failures");
    REQUIRE(lua_isstring(L, -1));
    CHECK(std::string(lua_tostring(L, -1)).empty());
    lua_pop(L, 1);
    lua_getglobal(L, "__recon_no_live_ptr");
    CHECK(lua_toboolean(L, -1));
    lua_pop(L, 1);
    lua_getglobal(L, "__recon_dead");
    CHECK_FALSE(lua_toboolean(L, -1));
    lua_pop(L, 1);
    lua_getglobal(L, "__recon_position");
    REQUIRE(lua_istable(L, -1));
    lua_rawgeti(L, -1, 1);
    CHECK(lua_tonumber(L, -1) == Approx(68.0));
    lua_pop(L, 1);
    lua_rawgeti(L, -1, 3);
    CHECK(lua_tonumber(L, -1) == Approx(64.0));
    lua_pop(L, 2);
}
// -- ToggleFireState, templates of buildings, WorldIsPlaying --
// What some keys of the game call.

TEST_CASE("ToggleFireState advances the shared fire state modulo 3",
          "[bindings][ui]") {
    UiInteractFixture f;
    lua_State* L = f.lua.raw();
    REQUIRE(f.global_is_function("ToggleFireState"));

    osc::sim::SimCallbackQueue queue;
    f.stash("__osc_sim_callback_queue", &queue);
    f.sim.set_focus_army(0);
    auto* unit = f.spawn(0, 10.0f, 10.0f, "LAND");
    unit->set_fire_state(0);

    auto toggle = [&](int current) {
        const int before = unit->fire_state();
        lua_settop(L, 0);
        lua_getglobal(L, "ToggleFireState");
        lua_newtable(L);
        f.push_unit(unit);
        lua_rawseti(L, -2, 1);
        lua_pushnumber(L, current);
        REQUIRE(lua_pcall(L, 2, 0, 0) == 0);
        CHECK(unit->fire_state() == before);  // nothing until a tick
        osc::lua::drain_sim_callbacks(queue, f.sim);
    };

    // (current + 1) % 3 for every unit (exe 0x008c1510).
    toggle(0);
    CHECK(unit->fire_state() == 1);
    toggle(1);
    CHECK(unit->fire_state() == 2);
    toggle(2);
    CHECK(unit->fire_state() == 0);
    // -1, for a mixed selection, becomes 0.
    toggle(-1);
    CHECK(unit->fire_state() == 0);
}

TEST_CASE("ToggleFireState applies one target to every unit in the list",
          "[bindings][ui]") {
    UiInteractFixture f;
    lua_State* L = f.lua.raw();
    osc::sim::SimCallbackQueue queue;
    f.stash("__osc_sim_callback_queue", &queue);
    f.sim.set_focus_army(0);
    auto* a = f.spawn(0, 0.0f, 0.0f, "LAND");
    auto* b = f.spawn(0, 5.0f, 5.0f, "LAND");
    a->set_fire_state(0);
    b->set_fire_state(2); // a deliberately MIXED pair

    lua_getglobal(L, "ToggleFireState");
    lua_newtable(L);
    f.push_unit(a);
    lua_rawseti(L, -2, 1);
    f.push_unit(b);
    lua_rawseti(L, -2, 2);
    lua_pushnumber(L, 0);
    REQUIRE(lua_pcall(L, 2, 0, 0) == 0);
    osc::lua::drain_sim_callbacks(queue, f.sim);
    CHECK(a->fire_state() == 1);
    CHECK(b->fire_state() == 1);

    // Without the second argument it is an error.
    lua_settop(L, 0);
    lua_getglobal(L, "ToggleFireState");
    lua_newtable(L);
    REQUIRE(lua_pcall(L, 1, 0, 0) != 0);
    lua_pop(L, 1);
}

TEST_CASE("A fire state is a name or a number", "[unit]") {
    using osc::sim::Unit;
    CHECK(Unit::parse_fire_state("ReturnFire") == 0);
    CHECK(Unit::parse_fire_state("HoldFire") == 1);
    CHECK(Unit::parse_fire_state("FIRESTATE_HoldGround") == 2);
    CHECK(Unit::parse_fire_state("1") == 1);
    CHECK_FALSE(Unit::parse_fire_state("3").has_value());
    CHECK_FALSE(Unit::parse_fire_state("Mix").has_value());
    CHECK_FALSE(Unit::parse_fire_state("").has_value());
}

TEST_CASE("GenerateBuildTemplateFromSelection emits the retail template shape",
          "[bindings][ui]") {
    UiInteractFixture f;
    lua_State* L = f.lua.raw();
    REQUIRE(f.global_is_function("GenerateBuildTemplateFromSelection"));

    // Two buildings, of which the first one made is further away: the order goes by the id.
    auto* first = f.spawn(0, 100.0f, 100.0f, "STRUCTURE");
    first->set_blueprint_id("ueb1101");
    first->set_footprint_size(2.0f, 2.0f);
    auto* second = f.spawn(0, 110.0f, 100.0f, "STRUCTURE");
    second->set_blueprint_id("ueb1102");
    second->set_footprint_size(2.0f, 2.0f);

    f.ih.set_selected({first->entity_id(), second->entity_id()});

    lua_getglobal(L, "GenerateBuildTemplateFromSelection");
    REQUIRE(lua_pcall(L, 0, 0, 0) == 0);
    lua_getglobal(L, "GetActiveBuildTemplate");
    REQUIRE(lua_pcall(L, 0, 1, 0) == 0);
    REQUIRE(lua_istable(L, -1));

    // The size: two numbers.
    lua_rawgeti(L, -1, 1);
    CHECK(lua_isnumber(L, -1));
    lua_pop(L, 1);
    lua_rawgeti(L, -1, 2);
    CHECK(lua_isnumber(L, -1));
    lua_pop(L, 1);

    // The first of them is where the template begins.
    lua_rawgeti(L, -1, 3);
    REQUIRE(lua_istable(L, -1));
    {
        // entry = {blueprintId, entityId, offX, offZ}
        lua_rawgeti(L, -1, 1);
        CHECK(std::string(lua_tostring(L, -1)) == "ueb1101");
        lua_pop(L, 1);
        lua_rawgeti(L, -1, 3);
        CHECK(lua_tonumber(L, -1) == Approx(0.0f).margin(1e-6));
        lua_pop(L, 1);
        lua_rawgeti(L, -1, 4);
        CHECK(lua_tonumber(L, -1) == Approx(0.0f).margin(1e-6));
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    lua_rawgeti(L, -1, 4);
    REQUIRE(lua_istable(L, -1));
    {
        lua_rawgeti(L, -1, 1);
        CHECK(std::string(lua_tostring(L, -1)) == "ueb1102");
        lua_pop(L, 1);
        lua_rawgeti(L, -1, 3);
        CHECK(lua_tonumber(L, -1) == Approx(10.0f).margin(1e-6));
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    // No fifth element.
    lua_rawgeti(L, -1, 5);
    CHECK(lua_isnil(L, -1));
    lua_pop(L, 1);
    lua_pop(L, 1); // template

    // Emptied, it is an empty table and not nil.
    lua_getglobal(L, "ClearBuildTemplates");
    REQUIRE(lua_pcall(L, 0, 0, 0) == 0);
    lua_getglobal(L, "GetActiveBuildTemplate");
    REQUIRE(lua_pcall(L, 0, 1, 0) == 0);
    REQUIRE(lua_istable(L, -1));
    lua_rawgeti(L, -1, 1);
    CHECK(lua_isnil(L, -1));
    lua_pop(L, 2);

    // Without a selection nothing changes.
    f.ih.set_selected({});
    lua_getglobal(L, "GenerateBuildTemplateFromSelection");
    REQUIRE(lua_pcall(L, 0, 0, 0) == 0);
    lua_getglobal(L, "GetActiveBuildTemplate");
    REQUIRE(lua_pcall(L, 0, 1, 0) == 0);
    REQUIRE(lua_istable(L, -1));
    lua_rawgeti(L, -1, 3);
    CHECK(lua_isnil(L, -1));
    lua_pop(L, 2);
}

TEST_CASE("SetActiveBuildTemplate stores and GetActiveBuildTemplate copies",
          "[bindings][ui]") {
    // A saved one is made the active one again, and FAF turns the table that it gets. So it has
    // to be a copy.
    UiInteractFixture f;

    REQUIRE(f.lua.do_string(R"(
        SetActiveBuildTemplate({12, 8, {'ueb1101', 7, 3, 4}})
    )").ok());

    // Turned as FAF's script does it.
    REQUIRE(f.lua.do_string(R"(
        local function deepcopy(t)
            local c = {}
            for k, v in t do
                if type(v) == 'table' then c[k] = deepcopy(v) else c[k] = v end
            end
            return c
        end
        local activeTemplate = GetActiveBuildTemplate()
        local tempTemplate = deepcopy(activeTemplate)
        activeTemplate[1] = tempTemplate[2]
        activeTemplate[2] = tempTemplate[1]
        for i = 3, table.getn(activeTemplate) do
            activeTemplate[i][3] = 0 - tempTemplate[i][4]
            activeTemplate[i][4] = tempTemplate[i][3]
        end
    )").ok());
    // The engine's own has not changed.
    REQUIRE(f.lua.do_string(R"(
        local t = GetActiveBuildTemplate()
        assert(t[1] == 12, 'store extent X corrupted: ' .. tostring(t[1]))
        assert(t[2] == 8,  'store extent Z corrupted: ' .. tostring(t[2]))
        assert(t[3][1] == 'ueb1101', 'store record bpid corrupted')
        assert(t[3][2] == 7,         'store record key corrupted')
        assert(t[3][3] == 3 and t[3][4] == 4, 'store offsets corrupted')
    )").ok());
}

TEST_CASE("WorldIsPlaying is the GAME-state predicate",
          "[bindings][ui]") {
    // Only while there is a match (exe 0x00893c50).
    UiInteractFixture f;
    lua_State* L = f.lua.raw();
    REQUIRE(f.global_is_function("WorldIsPlaying"));

    osc::GameStateManager mgr;
    f.stash("__osc_game_state_mgr", &mgr);

    auto wip = [&]() {
        lua_settop(L, 0);
        lua_getglobal(L, "WorldIsPlaying");
        REQUIRE(lua_pcall(L, 0, 1, 0) == 0);
        bool v = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        return v;
    };

    CHECK_FALSE(wip()); // INIT
    mgr.transition_to(osc::GameState::FRONT_END, nullptr);
    CHECK_FALSE(wip());
    mgr.transition_to(osc::GameState::LOADING, nullptr);
    CHECK_FALSE(wip());
    mgr.transition_to(osc::GameState::GAME, nullptr);
    CHECK(wip());
    mgr.transition_to(osc::GameState::SCORE, nullptr);
    CHECK_FALSE(wip());
}
