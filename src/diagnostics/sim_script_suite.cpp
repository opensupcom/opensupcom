/// The host of the Lua files in tests/sim_scripts, a part of `--path-test`.

#include "diagnostics/suite_tools.hpp"
#include "diagnostics/integration_tests.hpp"

#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "map/footprint.hpp"
#include "map/path_search.hpp"
#include "map/pathfinder.hpp"
#include "map/pathfinding_grid.hpp"
#include "sim/command_names.hpp"
#include "sim/ieffect.hpp"
#include "sim/route.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "vfs/virtual_file_system.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <spdlog/fmt/fmt.h>
#include <spdlog/sinks/base_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace osc::test {

// Runs one Lua file in an ordinary match and reports what it has recorded. The file is named by
// OSC_SIM_SCRIPT; tests/sim_scripts/ has them and tests/check_sim_script_gate.cmake runs them.
// It uses the functions that the game's scripts have, and the global `gate`:
//   gate.want           how many rows a complete run records
//   gate.row(ok, text)  one of them
//   gate.done()         finished
//   gate.watch(x, z, r) the first army sees this place, for as long as the test runs: weapons take only what their army knows of
//   gate.send(from, blueprint, target, x, y, z, dx, dy, dz)
//                       a homing shot by the hand of a script, at an entity or a place
//   gate.ticks          how long the host waits for done() (3000 if not set)
// One that never finishes, or records another number of rows, fails. What no function of the
// game answers, the host does:
//   gate.taken(x, z)    has something that stands still taken this ogrid: its ground, its water
//   gate.may_stand(unit, x, z)
//                       the unit's footprint with its middle there
//   gate.order(units, command, x, z [, target])
//                       an order only the player gives, sent the way a click sends it; `command` as retail calls it
//   gate.steps()        steps from one ogrid to another that any unit on the ground or water has taken so far, how many of them went where it may not stand from where it might, and the first such step
//   gate.asked(unit)    how many paths the unit has asked for so far
//   gate.shown(unit)    the unit as the interface's scripts have it, with the methods of their UserUnit
//   gate.effects(entity)
//                       the live effects that begin at this entity, a list of { beam =, to =, x =, z = }: whether it is a beam, and on which entity and where a beam ends
//   gate.routes()       paths handed out so far, and how many had a step in them that its unit may not take
//   gate.stats_asked()  every name of an army's stat that a script of the game holds in quotes, and in how many files
namespace {
/// Every step of every unit, and every path, held against the one rule.
struct RouteCensus {
    std::unordered_map<u32, map::Ogrid> stood;
    std::unordered_map<u32, u32> answered;
    int steps = 0, bad_steps = 0, routes = 0, bad_routes = 0;
    std::string sample, route_sample;

    void look(sim::SimState& sim) {
        const auto* grid = sim.pathfinding_grid();
        if (!grid) return;
        for (const u32 id : sim.entity_registry().ordered_ids()) {
            const auto* e = sim.entity_registry().find(id);
            if (!e || e->destroyed() || !e->is_unit()) continue;
            const auto& unit = static_cast<const sim::Unit&>(*e);
            if (unit.is_air_unit() || unit.max_speed() <= 0 || unit.is_killed() ||
                unit.is_being_built() || unit.transport_id() != 0) {
                stood.erase(id);
                continue;
            }
            const map::Footprint body = unit.footprint();
            const map::Ogrid now = body.origin(unit.position().x, unit.position().z);
            const auto [last, first] = stood.try_emplace(id, now);
            if (!first && !(last->second == now)) {
                ++steps;
                if (!grid->may_stand(body, now) && grid->may_stand(body, last->second)) {
                    if (!bad_steps++)
                        sample = fmt::format("{} from ({},{}) to ({},{})", unit.blueprint_id(),
                                             last->second.x, last->second.z, now.x, now.z);
                }
                last->second = now;
            }
            const auto* route = unit.navigator().route();
            if (!route || answered[id] == route->answers()) continue;
            answered[id] = route->answers();
            const auto& path = route->last_answer();
            if (path.empty() || !grid->may_stand(body, {path.front().x, path.front().z}))
                continue; // it is getting out
            ++routes;
            std::vector<map::PathCell> steps_of;
            bool good = map::expand_path(sim.pathfinder()->clusters(body), path, steps_of);
            for (const auto& c : steps_of) good = good && grid->may_stand(body, {c.x, c.z});
            if (!good && !bad_routes++) {
                route_sample = unit.blueprint_id();
                for (const auto& c : path)
                    route_sample += fmt::format(" {},{}{}", c.x, c.z,
                                                grid->may_stand(body, {c.x, c.z}) ? "" : "!");
            }
        }
    }
};
RouteCensus* g_route_census = nullptr;
int l_gate_steps(lua_State* L) {
    lua_pushnumber(L, g_route_census->steps);
    lua_pushnumber(L, g_route_census->bad_steps);
    lua_pushstring(L, g_route_census->sample.c_str());
    return 3;
}
int l_gate_routes(lua_State* L) {
    lua_pushnumber(L, g_route_census->routes);
    lua_pushnumber(L, g_route_census->bad_routes);
    lua_pushstring(L, g_route_census->route_sample.c_str());
    return 3;
}

sim::SimState& script_sim(lua_State* L) {
    return *static_cast<sim::SimState*>(lua_touserdata(L, lua_upvalueindex(1)));
}
int l_gate_taken(lua_State* L) {
    const auto* grid = script_sim(L).pathfinding_grid();
    const map::Ogrid at{static_cast<i32>(luaL_checknumber(L, 1)),
                        static_cast<i32>(luaL_checknumber(L, 2))};
    lua_pushboolean(L, grid && grid->ground_taken(at));
    lua_pushboolean(L, grid && grid->water_taken(at));
    return 2;
}
const sim::Unit* script_unit(lua_State* L, int arg) {
    lua_pushstring(L, "GetEntityId");
    lua_gettable(L, arg);
    lua_pushvalue(L, arg);
    lua_call(L, 1, 1);
    const u32 id = static_cast<u32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    const auto* e = script_sim(L).entity_registry().find(id);
    return e && e->is_unit() ? static_cast<const sim::Unit*>(e) : nullptr;
}
int l_gate_asked(lua_State* L) {
    const auto* unit = script_unit(L, 1);
    const auto* route = unit ? unit->navigator().route() : nullptr;
    lua_pushnumber(L, route ? route->requests() : 0);
    return 1;
}
int l_gate_shown(lua_State* L) {
    const auto* unit = script_unit(L, 1);
    if (!unit) return luaL_error(L, "gate.shown: no unit");
    osc::lua::push_unit_for_ui(L, script_sim(L).entity_registry().find(unit->entity_id()));
    return 1;
}
int l_gate_effects(lua_State* L) {
    auto& sim = script_sim(L);
    lua_pushstring(L, "GetEntityId");
    lua_gettable(L, 1);
    lua_pushvalue(L, 1);
    lua_call(L, 1, 1);
    const u32 id = static_cast<u32>(lua_tonumber(L, -1));
    lua_newtable(L);
    int n = 0;
    for (const auto& fx : sim.effect_registry().all()) {
        if (!fx || fx->destroyed() || id == 0 || fx->entity_id() != id) continue;
        const auto* end = sim.entity_registry().find(fx->target_entity_id());
        lua_newtable(L);
        lua_pushstring(L, "beam");
        lua_pushboolean(L, fx->type() == sim::EffectType::BEAM_ENTITY_TO_ENTITY);
        lua_rawset(L, -3);
        for (const auto& [name, value] : {std::pair{"to", static_cast<f32>(fx->target_entity_id())},
                                          std::pair{"x", end ? end->position().x : 0.0f},
                                          std::pair{"z", end ? end->position().z : 0.0f}}) {
            lua_pushstring(L, name);
            lua_pushnumber(L, value);
            lua_rawset(L, -3);
        }
        lua_rawseti(L, -2, ++n);
    }
    return 1;
}
int l_gate_may_stand(lua_State* L) {
    const auto* unit = script_unit(L, 1);
    const auto* grid = script_sim(L).pathfinding_grid();
    const auto body = unit ? unit->footprint() : map::Footprint{};
    lua_pushboolean(L, unit && grid &&
        grid->may_stand(body, body.origin(static_cast<f32>(luaL_checknumber(L, 2)),
                                          static_cast<f32>(luaL_checknumber(L, 3)))));
    return 1;
}
/// What the scripts of the game raised: the engine logs it, and a script cannot see
/// that. gate.errors() gives what was said since the last time, and forgets it.
class ScriptErrors final : public spdlog::sinks::base_sink<std::mutex> {
public:
    std::vector<std::string> take() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return std::exchange(said_, {});
    }

protected:
    void sink_it_(const spdlog::details::log_msg& msg) override {
        if (msg.level < spdlog::level::warn || said_.size() >= 5000) return;
        std::string text(msg.payload.data(), msg.payload.size());
        // The place a Lua error names, or a function that we do not have.
        const auto place = text.find(".lua:");
        if ((place != std::string::npos && place + 5 < text.size() && std::isdigit(static_cast<unsigned char>(text[place + 5]))) ||
            text.find("[stub]") != std::string::npos)
            said_.push_back(std::move(text));
    }
    void flush_() override {}

private:
    std::vector<std::string> said_;
};
std::shared_ptr<ScriptErrors> g_script_errors;
int l_gate_errors(lua_State* L) {
    lua_newtable(L);
    int n = 0;
    for (const auto& text : g_script_errors->take()) {
        lua_pushstring(L, text.c_str());
        lua_rawseti(L, -2, ++n);
    }
    return 1;
}
const vfs::VirtualFileSystem* g_script_files = nullptr;
int l_gate_stats_asked(lua_State* L) {
    std::map<std::string, int> asked;
    for (const auto& path : g_script_files->find_files("/", "*.lua")) {
        const auto bytes = g_script_files->read_file(path);
        if (!bytes) continue;
        const std::string_view text(bytes->data(), bytes->size());
        std::set<std::string> here;
        for (const std::string_view family : {"Economy_", "Units_", "Enemies_", "UnitCap_"})
            for (size_t at = text.find(family); at != text.npos; at = text.find(family, at + 1)) {
                const char quote = at ? text[at - 1] : ' ';
                const size_t end = text.find_first_not_of(
                    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_", at);
                if ((quote == '"' || quote == '\'') && end != text.npos && text[end] == quote &&
                    text[end - 1] != '_') // that is the beginning of a name put together
                    here.emplace(text.substr(at, end - at));
            }
        for (const auto& n : here) ++asked[n];
    }
    lua_newtable(L);
    for (const auto& [n, files] : asked) {
        lua_pushstring(L, n.c_str());
        lua_pushnumber(L, files);
        lua_rawset(L, -3);
    }
    return 1;
}
/// gate.order(units, command, x, z [, target]): what the player's click does.
int l_gate_order(lua_State* L) {
    auto& sim = script_sim(L);
    std::vector<u32> ids;
    lua_checkstack(L, 8);
    for (int i = 1, n = luaL_getn(L, 1); i <= n; ++i) {
        lua_rawgeti(L, 1, i);
        if (const auto* u = script_unit(L, lua_gettop(L))) ids.push_back(u->entity_id());
        lua_pop(L, 1);
    }
    const auto* name = sim::find_command_by_name(luaL_checkstring(L, 2));
    if (!name) return luaL_error(L, "no such order");
    sim::UnitCommand cmd;
    cmd.type = name->type;
    cmd.target_pos = {static_cast<f32>(lua_tonumber(L, 3)), 0, static_cast<f32>(lua_tonumber(L, 4))};
    cmd.target_pos.y = sim.surface_height(cmd.target_pos.x, cmd.target_pos.z);
    if (lua_istable(L, 5))
        if (const auto* target = script_unit(L, 5)) cmd.target_id = target->entity_id();
    // A click is at what the army knows of a stranger's unit (send_order in ui_dispatch.cpp).
    const auto* first = ids.empty() ? nullptr : sim.entity_registry().find(ids.front());
    if (first && cmd.target_id != 0 &&
        sim.get_blip_snapshot(cmd.target_id, static_cast<u32>(first->army())))
        cmd.blip = cmd.target_id;
    cmd.command_id = sim.next_command_id();
    sim.route_command(ids, cmd, true);
    return 0;
}
} // namespace

int test_sim_script(TestContext& ctx, const char* path) {
    std::ifstream file(path, std::ios::binary);
    std::string body((std::istreambuf_iterator<char>(file)),
                     std::istreambuf_iterator<char>());
    if (body.empty()) {
        spdlog::error("[FAIL] sim script: cannot read {}", path);
        return 1;
    }
    auto number = [&](const char* expr) {
        auto r = ctx.lua_state.do_string(fmt::format("return {}", expr).c_str());
        const double v = r && lua_isnumber(ctx.L, -1) ? lua_tonumber(ctx.L, -1) : -1;
        lua_settop(ctx.L, 0);
        return v;
    };
    if (const auto error = scripts::run(ctx.L, script::suite_sim_script)) {
        spdlog::error("[FAIL] sim script: {}", *error);
        return 1;
    }
    lua_pushstring(ctx.L, "gate");
    lua_rawget(ctx.L, LUA_GLOBALSINDEX);
    for (const auto& [name, probe] : {std::pair<const char*, lua_CFunction>{"taken", l_gate_taken},
                                      {"may_stand", l_gate_may_stand},
                                      {"order", l_gate_order},
                                      {"steps", l_gate_steps},
                                      {"errors", l_gate_errors},
                                      {"asked", l_gate_asked},
                                      {"shown", l_gate_shown},
                                      {"effects", l_gate_effects},
                                      {"stats_asked", l_gate_stats_asked},
                                      {"routes", l_gate_routes}}) {
        lua_pushstring(ctx.L, name);
        lua_pushlightuserdata(ctx.L, &ctx.sim);
        lua_pushcclosure(ctx.L, probe, 1);
        lua_rawset(ctx.L, -3);
    }
    lua_pop(ctx.L, 1);
    g_script_files = &ctx.vfs;
    g_script_errors = std::make_shared<ScriptErrors>();
    auto& sinks = spdlog::default_logger()->sinks();
    sinks.push_back(g_script_errors);
    const auto ok = ctx.lua_state.do_buffer(body.data(), body.size(), path);
    if (!ok) {
        spdlog::error("[FAIL] sim script: {}", ok.error().message);
        return 1;
    }
    const int limit = static_cast<int>(number("gate.ticks"));
    int ran = 0;
    RouteCensus census;
    g_route_census = &census;
    while (ran < limit && number("gate.finished") != 1) {
        ctx.sim.tick();
        census.look(ctx.sim);
        ++ran;
    }
    std::erase(sinks, g_script_errors);
    int pass = 0, failures = 0;
    auto report = [&](bool good, const std::string& text) {
        spdlog::log(good ? spdlog::level::info : spdlog::level::err,
                    "[{}] sim script: {}", good ? "PASS" : "FAIL", text);
        ++(good ? pass : failures);
    };
    const int rows = static_cast<int>(number("gate.n"));
    for (int i = 1; i <= rows; ++i) {
        const auto row = ask(ctx.L, script::suite_sim_script_row, i);
        report(row.number() == 1, row.text(1));
    }
    const int want = static_cast<int>(number("gate.want"));
    report(rows > 0 && rows == want && number("gate.finished") == 1,
           fmt::format("the script finished: {} of {} rows, {} ticks", rows,
                       want, ran));
    const size_t deaths = ctx.sim.thread_manager().error_count();
    report(deaths == static_cast<size_t>(std::max(0.0, number("gate.expected_deaths"))),
           fmt::format("{} threads died with an error", deaths));
    spdlog::info("Sim script test: {}/{} passed", pass, pass + failures);
    return failures;
}

} // namespace osc::test
