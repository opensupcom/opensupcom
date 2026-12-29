#include "diagnostics/skirmish_parts.hpp"

#include "boot_context.hpp"
#include "core/game_profile.hpp"
#include "scripts/diagnostics.hpp"
#include "sim/army_brain.hpp"
#include "sim/platoon.hpp"
#include "sim/sim_state.hpp"
#include "sim/thread_manager.hpp"
#include "sim/unit.hpp"

#include <algorithm>
#include <spdlog/spdlog.h>
#include <utility>
#include <vector>

namespace osc::diagnostics {
namespace {

using namespace scripts::diagnostics;

using scripts::InRegistry;

/// The managers that the threads of engineers hold, as a list of {manager, unit}.
struct HeldManagers { const sim::ThreadManager& threads; };
void push(lua_State* L, const HeldManagers& held) {
    lua_newtable(L);
    int count = 0;
    for (const auto [manager, unit] : held.threads.captured_manager_unit_pairs()) {
        lua_newtable(L);
        lua_pushstring(L, "manager");
        scripts::push(L, InRegistry{manager});
        const bool has_manager = lua_istable(L, -1);
        lua_rawset(L, -3);
        lua_pushstring(L, "unit");
        scripts::push(L, InRegistry{unit});
        const bool has_unit = lua_istable(L, -1);
        lua_rawset(L, -3);
        if (has_manager && has_unit) lua_rawseti(L, -2, ++count);
        else lua_pop(L, 1);
    }
}

} // namespace

AiReport::AiReport(const BootContext& ctx) : ctx_(ctx), L_(ctx.sim_lua_state->raw()) {}

void AiReport::line(size_t army, const char* label, const std::string& answer) const {
    const auto level = answer.starts_with("ERR: ") ? spdlog::level::err : spdlog::level::info;
    spdlog::log(level, "    army {} {} {}", army + 1, label, answer);
}

void AiReport::log(size_t army) {
    const size_t number = army + 1; // as Lua counts
    const u32 tick = ctx_.sim_state->tick_count();
    const auto tell = [&](const char* label, const scripts::EmbeddedScript& script, const auto&... more) {
        line(army, label, ask(L_, script, number, more...));
    };
    factories(army);
    tell("latch:", skirmish_assigning_task, tick);
    tell("engreg:", skirmish_lost_engineers, tick);
    tell("conds:", skirmish_condition_count);
    if (!std::exchange(graphs_done_, true))
        spdlog::info("    PATHGRAPHS: {}", ask(L_, skirmish_path_graphs));
    tell("orphanAge:", skirmish_engineers_without_platoon, tick);
    if (game_profile() == GameProfile::FafExe) tell("techgate:", skirmish_extractor_upgrade);
    unfinished(army);
    foreign_units(army);
    platoons(army);
    if (army == 0) threads(army);

    tell("eot: massInc/enInc/massEff/enEff =", skirmish_economy_seen);
    tell("eng: total/UnitBeingBuilt/noPlatoon =", skirmish_engineer_flags);
    tell("bld:", skirmish_builders_ready);
    tell("em:", skirmish_manager_state);
    tell("pick:", skirmish_engineer_picks);
    tell("disc:", skirmish_managers);
    tell("capt:", skirmish_held_managers, HeldManagers{ctx_.sim_state->thread_manager()});
    tell("pwr:", skirmish_power_builders);
    tell("energy:", skirmish_energy_use);
    tell("move:", skirmish_engineer_moves);
    tell("engfac:", skirmish_factory_picks);
    tell("orph:", skirmish_engineer_platoons);
    tell("fac:", skirmish_factories);
    tell("enh:", skirmish_commander_builders);
}

/// The engine's side of factories: an order only begins when build_target_id() is 0.
void AiReport::factories(size_t army) const {
    const auto& registry = ctx_.sim_state->entity_registry();
    std::string states;
    int shown = 0;
    registry.for_each([&](const sim::Entity& e) {
        if (shown >= 4 || e.destroyed() || !e.is_unit() || e.army() != static_cast<i32>(army)) return;
        const auto& u = static_cast<const sim::Unit&>(e);
        if (!u.has_category("FACTORY") || !u.has_category("STRUCTURE")) return;
        const u32 id = u.build_target_id();
        const char* state = "";
        if (id) {
            const auto* target = registry.find(id);
            if (!target || target->destroyed()) state = "(DEAD)";
            else if (target->is_unit() && static_cast<const sim::Unit*>(target)->is_being_built())
                state = "(building)";
            else state = "(COMPLETE)";
        }
        states += fmt::format("[#{} {} q={} tgt=#{}{} busy={} blockQ={}] ", u.entity_id(), u.blueprint_id(),
                              u.command_queue().size(), id, state, u.busy(), u.block_command_queue());
        shown++;
    });
    if (!states.empty()) spdlog::info("    army {} facState: {}", army + 1, states);
}

/// Buildings that are being built and for how long the oldest has been, and builders whose target is
/// gone: they say that they are busy for ever.
void AiReport::unfinished(size_t army) {
    const auto& registry = ctx_.sim_state->entity_registry();
    const u32 now = ctx_.sim_state->tick_count();
    int unfinished = 0, extractors = 0, dangling = 0;
    u32 oldest_age = 0;
    std::string oldest, first_dangling;
    registry.for_each([&](const sim::Entity& e) {
        if (!e.is_unit() || e.destroyed() || e.army() != static_cast<i32>(army)) return;
        const auto& u = static_cast<const sim::Unit&>(e);
        if (u.is_building()) {
            const auto* target = registry.find(u.build_target_id());
            if (!target || target->destroyed()) {
                dangling++;
                if (first_dangling.empty()) first_dangling = u.blueprint_id();
            }
        }
        if (!u.is_being_built()) {
            first_seen_.erase(u.entity_id());
            return;
        }
        unfinished++;
        if (u.has_category("MASSEXTRACTION")) extractors++;
        const u32 age = now - first_seen_.try_emplace(u.entity_id(), now).first->second;
        if (age > oldest_age) {
            oldest_age = age;
            oldest = u.blueprint_id();
        }
    });
    spdlog::info("    army {} building: underConstruction={} mexUnderConstruction={} oldestAge={} ticks {} "
                 "| danglingBuilders={} {}",
                 army + 1, unfinished, extractors, oldest_age, oldest, dangling, first_dangling);
}

/// Every unit in an AI's platoons must be of its own army.
void AiReport::foreign_units(size_t army) const {
    if (auto error = scripts::call(L_, skirmish_foreign_units, 2, army + 1)) {
        line(army, "own:", "ERR: " + *error);
        return;
    }
    const std::string answer = lua_tostring(L_, -2);
    const bool foreign = lua_tonumber(L_, -1) > 0;
    lua_pop(L_, 2);
    if (foreign)
        spdlog::error("    army {} OWNERSHIP VIOLATION: {} -- this AI has units from another army in its platoons",
                      army + 1, answer);
    else line(army, "own:", answer);
}

/// How many platoons are empty or have only units that are gone, and units in more than one.
void AiReport::platoons(size_t army) const {
    auto& sim = *ctx_.sim_state;
    const auto& brain = *sim.army_at(army);
    size_t empty = 0, pools = 0, ghosts = 0;
    std::map<u32, size_t> memberships;
    std::map<std::string, int> by_name;
    for (size_t i = 0; i < brain.platoon_count(); i++) {
        const auto* p = brain.platoon_at(i);
        if (!p || p->destroyed()) continue; // they stay in the list for a while
        by_name[p->name() + "/" + p->plan_name()]++;
        if (p->name() == "ArmyPool") { pools++; continue; }
        if (p->unit_ids().empty()) { empty++; continue; }
        bool any_alive = false;
        for (const u32 id : p->unit_ids()) {
            const auto* e = sim.entity_registry().find(id);
            any_alive = any_alive || (e && !e->destroyed());
            memberships[id]++;
        }
        if (!any_alive) ghosts++;
    }
    size_t shared_units = 0, most = 0;
    for (const auto& [id, count] : memberships) {
        if (count > 1) shared_units++;
        most = std::max(most, count);
    }
    std::vector<std::pair<int, std::string>> names;
    for (const auto& [name, count] : by_name) names.push_back({count, name});
    std::sort(names.rbegin(), names.rend());
    std::string top;
    for (size_t i = 0; i < names.size() && i < 5; i++)
        top += fmt::format("{}x{} ", names[i].first, names[i].second);
    spdlog::info("    army {} platoons: tick={} total={} empty={} ghost={} pools={} "
                 "| multiPlatoonUnits={} (max {}) | threads={} | {}",
                 army + 1, sim.tick_count(), brain.platoon_count(), empty, ghosts, pools, shared_units, most,
                 sim.thread_manager().active_count(), top);
}

void AiReport::threads(size_t army) const {
    const auto& threads = ctx_.sim_state->thread_manager();
    for (const auto& source : threads.thread_resume_sources(12)) spdlog::info("      thread: {}", source);
    for (const int manager : threads.captured_manager_refs()) {
        scripts::push(L_, InRegistry{manager});
        const bool there = lua_istable(L_, -1);
        lua_pop(L_, 1);
        if (there)
            spdlog::info("      capturedMgr: {}", ask(L_, skirmish_held_manager, army + 1, InRegistry{manager}));
    }
}

} // namespace osc::diagnostics
