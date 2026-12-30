#include "app/command_line_match.hpp"

#include "config/command_line.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/scenario_loader.hpp"
#include "vfs/virtual_file_system.hpp"

#include <spdlog/spdlog.h>

#include <string>
#include <utility>

namespace osc {

lua::SessionConfig command_line_match(const cli::CommandLine& args) {
    lua::SessionConfig config;
    config.scenario = args.text("--map");
    if (args.has("--ai-skirmish") || args.has("--ai-armies")) {
        const int ai_armies = args.integer("--ai-armies", 2);
        for (int i = 0; i < ai_armies; ++i) config.ai_armies.push_back(i);
        config.max_armies = ai_armies;
        config.ai_personality = args.text("--ai-personality", "adaptive");
    }
    // It takes the commanders away, so nobody may be beaten for that. The option has to be there
    // before the scripts look.
    if (args.has("--artillery-test")) {
        config.options.configured = true;
        config.options.set_string("Victory", "sandbox");
        spdlog::info("[diagnostic-session] Victory=sandbox (isolated firing fixture)");
    }
    // --army-factions: without a lobby everybody is UEF.
    if (args.has("--army-factions")) {
        for (const int faction : args.list("--army-factions")) {
            lua::ArmySlotConfig army;
            army.configured = true;
            army.faction = faction;
            army.team = army.slot = static_cast<int>(config.slots.size()) + 1;
            config.slots.push_back(army);
        }
        spdlog::info("Capture faction override: {} configured slot(s)", config.slots.size());
    }
    if (args.has("--army-teams")) {
        const auto& teams = args.list("--army-teams");
        while (config.slots.size() < teams.size()) {
            lua::ArmySlotConfig army;
            army.configured = true;
            army.slot = static_cast<int>(config.slots.size()) + 1;
            config.slots.push_back(army);
        }
        for (size_t i = 0; i < teams.size(); ++i) config.slots[i].team = teams[i];
    }
    if (args.has("--victory")) {
        config.options.configured = true;
        config.options.set_string("Victory", args.text("--victory"));
    }
    return config;
}

Result<void> make_it_a_mission(lua::SessionConfig& match, const cli::CommandLine& args,
                               lua::LuaState& ui, vfs::VirtualFileSystem& vfs) {
    if (match.mission) return {}; // a recording of one
    const auto meta = lua::ScenarioLoader::read_scenario_metadata(vfs, match.scenario);
    if (!meta || meta.value().type != "campaign" || !match.ai_armies.empty() ||
        !match.slots.empty() || match.options.configured) {
        if (args.has("--difficulty") || args.has("--faction"))
            return Error("--difficulty and --faction are for a mission, and " + match.scenario +
                         " is not played as one");
        return {};
    }
    auto mission = lua::mission_session(ui.raw(), match.scenario, args.integer("--difficulty", 2),
                                        args.integer("--faction", 1));
    if (!mission) return Error(mission.error().message);
    match = std::move(mission.value());
    lua::prepare_ui_scenario_info(ui.raw(), vfs, match);
    return {};
}

} // namespace osc
