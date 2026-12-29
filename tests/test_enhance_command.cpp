// The button for a commander's upgrade: UNITCOMMAND_Script with TaskName = "EnhanceTask" and
// the upgrade's name. The command by itself says nothing; which script is meant is in TaskName.

#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "lua/lua_value.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "lua/sim_callbacks.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/sim_callback_queue.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"

extern "C" {
#include <lua.h>
}

using osc::sim::CommandType;
using osc::sim::SimCallbackEntry;
using osc::sim::SimCallbackQueue;
using osc::sim::SimState;
using osc::sim::Unit;

namespace {

struct Fixture {
    osc::lua::LuaState lua;
    SimState sim{lua.raw(), nullptr};
    SimCallbackQueue queue;

    Unit* spawn() {
        auto u = std::make_unique<Unit>();
        u->set_army(0);
        auto id = sim.entity_registry().register_entity(std::move(u));
        return static_cast<Unit*>(sim.entity_registry().find(id));
    }

    /// As l_IssueCommand hands it on: all fields of the table.
    void issue_script(Unit* u, const char* task, const char* enhancement) {
        SimCallbackEntry e;
        e.func_name = "UnitCommand";
        e.args.set("command", osc::lua::LuaValue(std::string("UNITCOMMAND_Script")));
        if (task) e.args.set("TaskName", osc::lua::LuaValue(std::string(task)));
        if (enhancement)
            e.args.set("Enhancement", osc::lua::LuaValue(std::string(enhancement)));
        e.args.set("clear", osc::lua::LuaValue(true));
        e.unit_ids.push_back(u->entity_id());
        queue.push(std::move(e));
        osc::lua::drain_sim_callbacks(queue, sim, lua.raw());
    }
};

} // namespace

TEST_CASE("UNITCOMMAND_Script/EnhanceTask becomes an Enhance command",
          "[enhance][command]") {
    Fixture f;
    Unit* acu = f.spawn();

    f.issue_script(acu, "EnhanceTask", "AdvancedEngineering");

    const auto& q = acu->command_queue();
    REQUIRE(q.size() == 1);
    CHECK(q[0].type == CommandType::Enhance);
    // The name is there, by which the upgrade is looked up.
    CHECK(q[0].blueprint_id == "AdvancedEngineering");
}

TEST_CASE("any other task is a script order, never an enhancement",
          "[enhance][command]") {
    Fixture f;
    Unit* u = f.spawn();

    // Any other name is a script of its own.
    f.issue_script(u, "SomeOtherTask", "AdvancedEngineering");
    REQUIRE(u->command_queue().size() == 1);
    CHECK(u->command_queue().front().type == osc::sim::CommandType::Script);
    CHECK(u->command_queue().front().script_params.find("SomeOtherTask") !=
          std::string::npos);

    // Without a name it is no enhancement of ours either.
    f.issue_script(u, "EnhanceTask", nullptr);
    CHECK(u->command_queue().back().type == osc::sim::CommandType::Script);
}
