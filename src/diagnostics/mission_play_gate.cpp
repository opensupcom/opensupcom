/// `--mission-play-test --map <a mission> [--difficulty n] [--faction n]`: the mission from its film to
/// its end, by its objectives (gate_mission_play.lua): a machine that shoots at what is to be
/// destroyed, and nobody who builds, defends or attacks. It fails when a script raises something,
/// when an objective does not count what was shot, or when there is no end.
///
/// One mission takes from half a minute to several. It is no part of ctest.

#include "diagnostics/gates.hpp"
#include "diagnostics/mission_player.hpp"

namespace osc::diagnostics {

int run_mission_play_gate(const osc::BootContext& ctx) {
    constexpr int kPatience = 20;              // seconds from an objective's order to the first shot
    constexpr int kLongest = 3 * 60 * 60 * 10; // ticks
    UiGate g{.name = "mission"};
    {
        MissionPlayer p(g, ctx);
        const std::string name = ctx.scenario_meta.name;
        if (g.check(ctx.command_line_match && osc::enter_match(ctx, *ctx.command_line_match, {.input = &p.input}),
                    name + ": it starts")) {
            const std::string faction = p.sim("return ScenarioInfo.ArmySetup.Player.Faction");
            p.faction = faction == "2" ? "AEON" : faction == "3" ? "Cybran" : "UEF";
            ask(ctx.sim_lua_state->raw(), script::gate_mission_play, "watch", 0).logged(g.name);
            bool over = false, stuck = false;
            for (int tick = 0; tick < kLongest && !over; ++tick) {
                p.beat();
                if (tick % 10 != 0) continue;
                p.choose_faction();
                const Answer said = ask(ctx.sim_lua_state->raw(), script::gate_mission_play, "play", kPatience);
                if (!said) p.no_faults({said.error}, name);
                for (const auto& line : pieces(said.text(), '\n')) {
                    spdlog::info("[mission] NOTE: {}: {}", name, line);
                    stuck |= line.find("STUCK") != std::string::npos;
                }
                p.no_faults(name);
                if (tick % 6000 == 0)
                    spdlog::info("[mission] NOTE: {}: {} min, {} things on the map", name, tick / 600,
                                 ctx.sim_state->entity_registry().count());
                over = p.can_press("<LOC _Ok>"); // under the result
            }
            g.check(over, fmt::format("{}: it ends, after {} minutes of the match", name,
                                      ctx.sim_state->tick_count() / 600));
            g.check(!stuck, name + ": every objective that was shot at is fulfilled");
            g.check(over && p.reads(p.words("<LOC CAMPMGR_0000>Operation completed")), name + ": and it is won");
        }
    }
    spdlog::info("[mission] RESULT: {} passed, {} failed", g.pass, g.fail);
    return g.fail == 0 ? 0 : 1;
}

} // namespace osc::diagnostics
