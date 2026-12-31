#include "app/overlay_context.hpp"

#include "boot_context.hpp"
#include "core/frame_meter.hpp"
#include "core/match_thread.hpp"
#include "core/game_state.hpp"
#include "lua/scenario_loader.hpp"
#include "renderer/renderer.hpp"
#include "sim/army_brain.hpp"
#include "sim/sim_state.hpp"

#include <spdlog/fmt/fmt.h>
#include <spdlog/fmt/ranges.h>

#include <algorithm>
#include <map>

extern "C" {
#include <lua.h>
}

namespace osc {
namespace {

/// By the scripts' own LOC: a map can have its name as "<LOC key>Name".
std::string localized(lua_State* L, const std::string& text) {
    if (text.rfind("<LOC", 0) != 0) return text;
    const int top = lua_gettop(L);
    lua_getglobal(L, "LOC");
    lua_pushstring(L, text.c_str());
    std::string out = text;
    if (lua_isfunction(L, -2) && lua_pcall(L, 1, 1, 0) == 0 && lua_isstring(L, -1))
        out = lua_tostring(L, -1);
    lua_settop(L, top);
    return out;
}

/// "0:21", "1:02:03".
std::string clock(f64 seconds) {
    const auto all = static_cast<u64>(std::max(seconds, 0.0));
    const u64 h = all / 3600, m = all / 60 % 60, s = all % 60;
    return h > 0 ? fmt::format("{}:{:02}:{:02}", h, m, s) : fmt::format("{}:{:02}", m, s);
}

} // namespace

std::vector<std::string> match_facts(const sim::SimState& sim, const GameStateManager& state,
                                     const lua::ScenarioMetadata& scenario,
                                     std::string_view map) {
    std::vector<std::string> facts;
    if (!map.empty()) facts.emplace_back(map);
    // As the lobby says it (lobby.lua): fifty to the kilometre, and nothing after the point.
    if (scenario.map_width > 0)
        facts.push_back(fmt::format("{} x {} km", scenario.map_width / 50,
                                    scenario.map_height / 50));
    facts.push_back(clock(sim.game_time()));
    if (state.game_speed() != 0) facts.push_back(fmt::format("speed {:+d}", state.game_speed()));
    if (state.paused()) facts.push_back("paused");
    if (sim.cheats_enabled()) facts.push_back("cheats on");
    return facts;
}

std::vector<std::string> army_facts(const sim::SimState& sim) {
    size_t armies = 0, ai = 0;
    i32 least = 0, most = 0;
    std::map<std::string, int> kinds;
    for (size_t i = 0; i < sim.army_count(); ++i) {
        const auto* army = sim.army_at(i);
        if (!army || army->is_civilian()) continue;
        least = armies == 0 ? army->unit_cap() : std::min(least, army->unit_cap());
        most = std::max(most, army->unit_cap());
        ++armies;
        if (army->ai_personality().empty()) continue;
        ++ai;
        ++kinds[army->ai_personality()];
    }
    std::vector<std::string> facts{fmt::format("{} {}", armies, armies == 1 ? "army" : "armies")};
    if (ai > 0) {
        std::vector<std::string> names;
        for (const auto& [name, count] : kinds)
            names.push_back(kinds.size() == 1 ? name : fmt::format("{} {}", count, name));
        facts.push_back(fmt::format("{} AI ({})", ai, fmt::join(names, ", ")));
    }
    facts.push_back(least == most ? fmt::format("unit cap {}{}", most, armies > 1 ? " each" : "")
                                  : fmt::format("unit cap {} to {}", least, most));
    const auto& registry = sim.entity_registry();
    size_t others = 0;
    registry.for_each_other([&](const sim::Entity&) { ++others; });
    if (const size_t props = registry.count() - registry.unit_count() - others)
        facts.push_back(fmt::format("{} props", props));
    return facts;
}

std::vector<std::string> machine_facts(const platform::Machine& machine,
                                       std::string_view graphics_chip) {
    std::vector<std::string> facts{machine.model, machine.chip,
                                   machine.cores.empty()
                                       ? std::string{}
                                       : fmt::format("{} cores", fmt::join(machine.cores, " + "))};
    if (machine.graphics_cores > 0)
        facts.push_back(fmt::format("{} graphics cores", machine.graphics_cores));
    if (graphics_chip != machine.chip) facts.emplace_back(graphics_chip);
    facts.push_back(machine.memory);
    std::erase(facts, std::string{});
    return facts;
}

std::vector<std::string> strain_facts(const platform::MachineState& state) {
    using Heat = platform::MachineState::Heat;
    std::vector<std::string> facts;
    if (state.heat == Heat::Warm) facts.push_back("the computer is warm");
    if (state.heat == Heat::Hot) facts.push_back("the computer is hot and slows down");
    if (state.heat == Heat::Critical) facts.push_back("the computer is very hot and slows down a lot");
    if (state.low_power) facts.push_back("low power mode");
    if (state.on_battery) facts.push_back("on battery");
    return facts;
}

renderer::PerformanceOverlay::Context overlay_context(const BootContext& ctx,
                                                      const renderer::Renderer& renderer,
                                                      const std::string& about) {
    renderer::PerformanceOverlay::Context context;
    const auto& machine = platform::machine();
    if (const auto* sim = ctx.sim_state.get()) {
        // As they were, while a beat is calculated.
        static std::array<std::vector<std::string>, 2> of_match;
        if (MatchThread::match_rests())
            of_match = {match_facts(*sim, ctx.game_state_mgr, ctx.scenario_meta,
                                    localized(ctx.ui_lua_state.raw(), ctx.scenario_meta.name)),
                        army_facts(*sim)};
        context.lines.insert(context.lines.end(), of_match.begin(), of_match.end());
    }
    context.lines.push_back(machine_facts(machine, renderer.chip_name()));
    context.lines.push_back(renderer.picture_facts());
    context.lines.push_back({about});
    if (!machine.system.empty()) context.lines.back().push_back(machine.system);
    // The battery is asked of another process, which takes longer than all the rest.
    static f64 asked = -1;
    static platform::MachineState state;
    if (const f64 now = FrameMeter::now(); asked < 0 || now >= asked + 10) {
        state = platform::machine_state();
        asked = now;
    }
    context.strain = strain_facts(state);
    context.memory_mb = platform::process_megabytes();
    return context;
}

} // namespace osc
