#include "lua/sim_callbacks.hpp"

#include "lua/script_task.hpp"
#include "sim/command_names.hpp"
#include "sim/sim_callback_queue.hpp"
#include "sim/sim_state.hpp"

#include <spdlog/spdlog.h>

#include <utility>

extern "C" {
#include <lua.h>
}

namespace osc::lua {

void drain_sim_callbacks(sim::SimCallbackQueue& queue, sim::SimState& sim) {
    for (auto& input : queue.drain()) sim.send_input(std::move(input));
}

void send_in_turn(lua_State* ui_L, sim::SimState& sim, sim::SimInput input) {
    lua_pushstring(ui_L, "__osc_sim_callback_queue");
    lua_rawget(ui_L, LUA_REGISTRYINDEX);
    auto* queue = static_cast<sim::SimCallbackQueue*>(lua_touserdata(ui_L, -1));
    lua_pop(ui_L, 1);
    if (queue) drain_sim_callbacks(*queue, sim);
    sim.send_input(std::move(input));
}

std::optional<sim::UnitCommand> order_by_name(lua_State* L, std::string_view name, const LuaValue& params) {
    constexpr std::string_view kPrefix = "UNITCOMMAND_";
    if (name.starts_with(kPrefix)) name.remove_prefix(kPrefix.size());
    const auto* known = sim::find_command_by_name(name);
    if (!known) {
        spdlog::warn("There is no order '{}'", name);
        return std::nullopt;
    }
    sim::UnitCommand order{};
    order.type = known->type;
    if (order.type != sim::CommandType::Script) return order;

    // The TaskName in its parameters says which task (lua/script_task.hpp). A commander's
    // upgrade comes that way as well, and that one the simulation knows itself: its name is in
    // blueprint_id, as for other orders with a name.
    const auto text = [&](const char* key) {
        const auto* value = params.find(key);
        const auto* string = value ? value->as_string() : nullptr;
        return string ? *string : std::string();
    };
    if (text("TaskName") == "EnhanceTask" && !text("Enhancement").empty()) {
        order.type = sim::CommandType::Enhance;
        order.blueprint_id = text("Enhancement");
        return order;
    }
    push_lua_value(L, params.as_table() ? params : LuaValue(LuaValue::Table{}));
    order.script_params = script_params_text(L, -1);
    lua_pop(L, 1);
    return order;
}

} // namespace osc::lua
