// Orders whose work is a script's (lua/script_task.hpp).

#include "registered_entity.hpp"

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/script_task.hpp"
#include "lua/sim_bindings.hpp"
#include "lua/engine_bindings.hpp"
#include "sim/command_codec.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <catch2/catch_test_macros.hpp>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

using namespace osc;

namespace {

/// A sim whose `import` answers with task files of the test's own. The class is
/// a plain table that is its own __index, which is what the shipped Class makes.
struct TaskFixture {
    lua::LuaState state;
    sim::SimState sim{state.raw(), nullptr};
    sim::Unit* unit = nullptr;

    TaskFixture() {
        lua::register_init_bindings(state);
        lua::register_moho_bindings(state, sim);
        lua::register_sim_bindings(state, sim);
        run("log, unit, statuses = '', {}, {}\n"
            "local Task = {OnCreate = function(self, p)\n"
            "    log = log .. 'create ' .. p.To .. ' '\n"
            "    mine = self:GetUnit() == unit end,\n"
            "  TaskTick = function(self)\n"
            "    log = log .. 'tick '\n"
            "    self:SetAIResult(1)\n"
            "    return table.remove(statuses, 1) or -1 end,\n"
            "  OnDestroy = function(self) log = log .. 'destroy ' end}\n"
            "Task.__index = Task\n"
            "Task.GetUnit = moho.ScriptTask_Methods.GetUnit\n"
            "Task.SetAIResult = moho.ScriptTask_Methods.SetAIResult\n"
            "function import(file)\n"
            "  assert(file == '/lua/sim/tasks/Probe.lua', file)\n"
            "  return {Probe = Task} end");
        auto& u = test::registered<sim::Unit>(sim);
        unit = &u;
        lua_State* L = state.raw();
        lua_getglobal(L, "unit");
        u.set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    }
    void run(const std::string& chunk) {
        auto r = state.do_string(chunk);
        INFO((r ? std::string() : r.error().message));
        REQUIRE(r.ok());
    }
    std::string text(const char* global) {
        lua_State* L = state.raw();
        lua_getglobal(L, global);
        std::string s = lua_isstring(L, -1) ? lua_tostring(L, -1)
                        : lua_toboolean(L, -1) ? "true" : "";
        lua_pop(L, 1);
        return s;
    }
    void order(bool clear) {
        lua_State* L = state.raw();
        run("params = {TaskName = 'Probe', To = 3}");
        sim::UnitCommand cmd;
        cmd.type = sim::CommandType::Script;
        lua_getglobal(L, "params");
        cmd.script_params = lua::script_params_text(L, -1);
        lua_pop(L, 1);
        unit->push_command(cmd, clear);
    }
};

} // namespace

TEST_CASE("a script order runs its task until the task is done", "[script-task]") {
    TaskFixture f;
    // Two ticks' rest, then once more at once, then done.
    f.run("statuses = {2, 0, -1}");
    f.order(true);
    f.sim.tick();
    CHECK(f.text("log") == "create 3 tick ");
    CHECK(f.text("mine") == "true");
    f.sim.tick();
    CHECK(f.text("log") == "create 3 tick ");
    f.sim.tick();
    CHECK(f.text("log") == "create 3 tick tick tick destroy ");
    CHECK(f.unit->command_queue().empty());
}

TEST_CASE("a script order that is replaced tells its task", "[script-task]") {
    TaskFixture f;
    f.run("statuses = {50}");
    f.order(true);
    f.sim.tick();
    CHECK(f.text("log") == "create 3 tick ");
    f.run("log = ''");
    f.unit->clear_commands();
    f.sim.tick();
    CHECK(f.text("log") == "destroy ");
    f.sim.tick();
    CHECK(f.text("log") == "destroy ");
}

TEST_CASE("a script order keeps its parameters on the wire", "[script-task][net]") {
    TaskFixture f;
    f.order(true);
    sim::ScheduledCommand sent;
    sent.command = f.unit->command_queue().front();
    sent.unit_ids = {f.unit->entity_id()};
    std::vector<u8> bytes;
    sim::write_command(bytes, sent, sim::CommandLayout::WithFormation);
    ByteReader reader(bytes);
    sim::ScheduledCommand got;
    REQUIRE(sim::read_command(reader, got, sim::CommandLayout::WithFormation));
    CHECK(got.command.type == sim::CommandType::Script);
    CHECK(got.command.script_params == sent.command.script_params);
    CHECK(got.command.script_params.find("Probe") != std::string::npos);
    CHECK(got.command.blueprint_id.empty());
}
