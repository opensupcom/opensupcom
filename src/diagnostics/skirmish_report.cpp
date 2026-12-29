#include "diagnostics/skirmish_parts.hpp"

#include "boot_context.hpp"
#include "core/profiler.hpp"
#include "diagnostics/profile_run.hpp"
#include "lua/sim_bindings.hpp"
#include "map/pathfinder.hpp"
#include "sim/army_brain.hpp"
#include "sim/coverage_audit.hpp"
#include "sim/manipulator.hpp"
#include "sim/platoon.hpp"
#include "sim/sim_state.hpp"
#include "sim/thread_manager.hpp"
#include "sim/unit.hpp"

#include <algorithm>
#include <cstdlib>
#include <spdlog/spdlog.h>
#include <utility>
#include <vector>

// Declared here, because moho_internal.hpp is not for this file.
namespace osc::lua {
u64& find_place_threat_rejects();
u64& find_place_threat_rejects(i32 army);
} // namespace osc::lua

namespace osc::diagnostics {
namespace {

constexpr u32 kProfileEvery = 3000; // ticks

double share(u64 part, u64 whole) {
    return whole ? static_cast<double>(part) / static_cast<double>(whole) : 0.0;
}

/// The largest first.
std::vector<std::pair<u64, std::string>> by_count(const std::map<std::string, u64>& counts) {
    std::vector<std::pair<u64, std::string>> list;
    for (const auto& [name, count] : counts) list.push_back({count, name});
    std::sort(list.rbegin(), list.rend());
    return list;
}

} // namespace

SkirmishReport::SkirmishReport(const BootContext& ctx, bool ask_ai) : ctx_(ctx), ask_ai_(ask_ai), ai_(ctx) {}

void SkirmishReport::log(u32 ticks) {
    auto& sim = *ctx_.sim_state;
    u32 alive = 0;
    for (size_t a = 0; a < sim.army_count(); a++) {
        const auto* brain = sim.army_at(a);
        if (brain && !brain->is_civilian()) alive += static_cast<u32>(brain->live_unit_count(sim.entity_registry()));
    }
    spdlog::info("  Tick {}: {:.1f}s | {} units alive", ticks, ticks * sim::SimState::SECONDS_PER_TICK, alive);

    // Which units were ever built, out of all there are.
    auto& audit = sim::CoverageAudit::instance();
    if (!std::exchange(audit.enabled, true)) audit.build_catalogue(ctx_.sim_lua_state->raw());
    audit.sample_living_units(sim.entity_registry());

    platoon_life();
    if (ask_ai_) unit_counts();
    engine_counts();
    current_units();
    ai_counts();
    orders(ticks);
    if (Profiler::instance().enabled() && ticks % kProfileEvery == 0) {
        spdlog::info("--- profile @ tick {} ---", ticks);
        report_profile();
    }
    for (size_t a = 0; a < sim.army_count(); a++) {
        auto* brain = sim.army_at(a);
        if (!brain || brain->is_civilian()) continue;
        army(a, *brain);
        if (ask_ai_) ai_.log(a);
        spdlog::info("    army {} cmds: total={} last='{}'@tick{}", a + 1, brain->commands_issued(),
                     brain->last_command(), brain->last_command_tick());
        spdlog::info("    army {} score: built={} killed={} lost={}", a + 1,
                     static_cast<u64>(brain->get_stat("Units_Built")),
                     static_cast<u64>(brain->get_stat("Enemies_Killed")),
                     static_cast<u64>(brain->get_stat("Units_Killed")));
    }
    if (const auto* pathfinder = sim.pathfinder()) {
        const auto& ps = pathfinder->stats();
        spdlog::info("    routes: {} searches, {} did not reach the goal, {} of them cut off, {} waiting at worst",
                     ps.searches, ps.failures, ps.timeouts, ps.worst_wait);
    }
}

/// How long platoons last, and how they end. 3, 10 and 50 ticks are the times after which the
/// scripts try again.
void SkirmishReport::platoon_life() const {
    const auto& pl = ctx_.sim_state->platoon_life_census();
    spdlog::info("  PLATOON LIFE: made={} reapedEmpty={} disbandedByLua={} neverFilled={} | life<=10:{} <=50:{} "
                 "<=200:{} <=1000:{} >1000:{} | mean={:.0f} ticks",
                 pl.made, pl.reaped_empty, pl.disbanded_lua, pl.never_filled, pl.life_le_10, pl.life_le_50,
                 pl.life_le_200, pl.life_le_1000, pl.life_gt_1000,
                 share(pl.life_sum, pl.reaped_empty + pl.disbanded_lua));
    std::string ages;
    for (int i = 0; i <= 10; i++)
        if (pl.life_exact[i]) ages += fmt::format(" {}t:{}", i, pl.life_exact[i]);
    spdlog::info("  PLATOON AGE (<=10 split):{}", ages.empty() ? " none" : ages);
}

/// Does the count of units by blueprint agree with the units there are? It may lag behind for a
/// moment, but must not stay off.
void SkirmishReport::unit_counts() const {
    const auto& sim = *ctx_.sim_state;
    std::vector<u32> there(sim.army_count(), 0);
    sim.entity_registry().for_each([&](const sim::Entity& e) {
        if (!e.is_unit() || e.destroyed()) return;
        const auto& u = static_cast<const sim::Unit&>(e);
        if (u.is_being_built() || !u.counts_towards_army_stats()) return; // CapCost 0 does not count
        if (u.army() >= 0 && static_cast<size_t>(u.army()) < there.size()) there[u.army()]++;
    });
    std::string counts;
    bool agree = true;
    for (size_t a = 0; a < sim.army_count(); a++) {
        const auto* brain = sim.army_at(a);
        if (!brain) continue;
        const u32 counted = brain->units_active_total();
        agree = agree && counted == there[a];
        counts += fmt::format(" a{}:{}/{}", a + 1, counted, there[a]);
    }
    if (agree) {
        spdlog::info("  UNITS_ACTIVE parity OK (map/scan):{}", counts);
        return;
    }
    spdlog::error("  UNITS_ACTIVE PARITY MISMATCH (map/scan):{}", counts);
    for (size_t a = 0; a < sim.army_count(); a++)
        if (sim.army_at(a)) unit_count_difference(a);
}

/// Which blueprints, and what there is of each: finished, being built, destroyed, and in another army.
void SkirmishReport::unit_count_difference(size_t army) const {
    const auto& registry = ctx_.sim_state->entity_registry();
    std::map<std::string, i64> difference;
    for (const auto& [blueprint, row] : ctx_.sim_state->army_at(army)->blueprint_stats())
        if (const auto n = static_cast<i64>(row.get("Units_Active"))) difference[blueprint] += n;
    registry.for_each([&](const sim::Entity& e) {
        if (!e.is_unit() || e.destroyed() || e.army() != static_cast<i32>(army)) return;
        const auto& u = static_cast<const sim::Unit&>(e);
        if (!u.is_being_built() && u.counts_towards_army_stats()) difference[u.blueprint_id()]--;
    });
    int shown = 0;
    for (const auto& [blueprint, n] : difference) {
        if (n == 0 || shown++ >= 6) continue;
        u64 alive = 0, building = 0, dead = 0, other_army = 0;
        registry.for_each([&](const sim::Entity& e) {
            if (!e.is_unit()) return;
            const auto& u = static_cast<const sim::Unit&>(e);
            if (u.blueprint_id() != blueprint) return;
            if (u.army() != static_cast<i32>(army)) other_army++;
            else if (e.destroyed()) dead++;
            else if (u.is_being_built()) building++;
            else alive++;
        });
        spdlog::error("    PARITY a{} {} map-scan={} | registry: alive={} building={} destroyedStillRegistered={} "
                      "onOtherArmy={}", army + 1, blueprint, n, alive, building, dead, other_army);
    }
}

/// How much there is in the engine: entities, threads, and what scripts have passed to it wrongly.
void SkirmishReport::engine_counts() const {
    auto& sim = *ctx_.sim_state;
    u64 entities = 0, units = 0;
    sim.entity_registry().for_each([&](const sim::Entity& e) {
        ++entities;
        if (e.is_unit() && !e.destroyed()) ++units;
    });
    spdlog::info("  REGISTRY: entities={} units={} ratio={:.1f}x", entities, units, share(entities, units));

    const auto hc = lua::unit_handle_census();
    spdlog::info("  ISSUE HANDLES: entries={} handles={} accepted={} mismatched={} unnamed={} (byScan={} foreign={})",
                 hc.entries, hc.handles, hc.accepted, hc.mismatched, hc.unnamed, hc.by_scan, hc.foreign);

    const auto& tm = sim.thread_manager();
    spdlog::info("  THREADS: live={} resumedLastTick={} totalForked={}", tm.active_count(), tm.resumed_last_tick(),
                 tm.total_forked());

    // How often the detectors of bones have reported, out of how many bones.
    if (std::getenv("OSC_COLLIDER_STATS")) {
        const auto& cs = sim::CollisionDetectorManipulator::stats();
        spdlog::info("  COLLIDER: samples={} terrainBelow={} animInside={} enter={} exit={} animEnter={} badBone={}",
                     cs.samples, cs.terrain_below_samples, cs.anim_inside_samples, cs.terrain_enters,
                     cs.terrain_exits, cs.anim_enters, cs.skipped_bad_bone);
    }
}

/// What GetCurrentUnits costs, since the last time and altogether.
void SkirmishReport::current_units() {
    const auto& g = lua::get_current_units_stats();
    const auto before = std::exchange(units_before_, g);
    const auto us_per_call = [](u64 ns, u64 calls) { return share(ns, calls) / 1000.0; };
    const u64 calls = g.calls - before.calls, shadow_calls = g.shadow_calls - before.shadow_calls;
    const double map_us = us_per_call(g.map_ns - before.map_ns, calls);
    if (calls > 0)
        spdlog::info("  GETCURRENTUNITS: calls={} (+{}) map={:.2f}us/call interval={:.2f}us/call total={:.1f}ms",
                     g.calls, calls, us_per_call(g.map_ns, g.calls), map_us, static_cast<double>(g.map_ns) / 1e6);
    if (shadow_calls > 0) {
        const double scan_us = us_per_call(g.scan_ns - before.scan_ns, shadow_calls);
        spdlog::info("  GETCURRENTUNITS SHADOW: scan={:.2f}us/call interval={:.2f}us/call speedup={:.1f}x "
                     "scanTotal={:.1f}ms mismatches={} sum={}",
                     us_per_call(g.scan_ns, g.shadow_calls), scan_us, map_us > 0.0 ? scan_us / map_us : 0.0,
                     static_cast<double>(g.scan_ns) / 1e6, g.mismatches, g.mismatch_sum);
    }
}

/// How often mass points were refused because of a threat, and what becomes of platoons.
void SkirmishReport::ai_counts() const {
    spdlog::info("  FINDPLACE THREAT REJECTS: {}", lua::find_place_threat_rejects());
    // The scripts' brake on new platoons.
    const auto& th = sim::platoon_disband_throttle();
    spdlog::info("  DISBAND THROTTLE: disbands={} matched={} age1tick={} ageOlder={} creationTimeNil={} "
                 "preemptedByReaper={} armyPoolDisbands={}",
                 th.disbands, th.matched, th.age_1_tick, th.age_older, th.creation_missing, th.already_destroyed,
                 th.army_pool_disbands);
    const auto& rc = sim::platoon_reassign_census();
    spdlog::info("  PLATOON REASSIGN: moves={} pulledFromLive={} emptiedSource={} stillPooledAtAssign={}", rc.moves,
                 rc.pulled_from_live, rc.emptied_source, rc.target_not_pool_but_pooled);
    // Which part of the EngineerManager asks again.
    if (std::getenv("OSC_ENG_FORK_TRACE"))
        for (const auto& [site, n] : ctx_.sim_state->thread_manager().engineer_fork_sites())
            spdlog::info("  ENG FORK: {:7d}  {}", n, site);
}

/// Where build orders end, what CanPathTo answered, and where EngineerBuildAI gives up.
void SkirmishReport::orders(u32 ticks) const {
    const auto& r = sim::build_resume_census();
    spdlog::info("  BUILD RESUME: succeeded={} refused={}", r.succeeded, r.refused);

    const auto& f = sim::build_order_fate();
    const auto cancelled_by = by_count(f.cancel_by_source);
    std::string sources;
    for (size_t i = 0; i < cancelled_by.size() && i < 5; i++)
        sources += fmt::format(" {}={}", cancelled_by[i].second, cancelled_by[i].first);
    spdlog::info("  BUILD ORDER FATE: issued={} reachedRange={} startFailed={} progressFailed={} COMPLETED={} "
                 "cancelled={} diedHolding={} | cancelledBy:{}",
                 f.issued, f.reached_range, f.start_failed, f.progress_failed, f.completed, f.cancelled,
                 f.died_holding, sources.empty() ? " -" : sources);

    const auto& cp = lua::canpath_census();
    if (cp.yes + cp.no > 0)
        spdlog::info("  CANPATH: yes={} no={} ({:.0f}%) | of the no's: onObstacle={}", cp.yes, cp.no,
                     100.0 * cp.no / (cp.yes + cp.no), cp.no_on_obstacle);

    if (ticks % kProfileEvery != 0 || lua::disband_fast_census().empty()) return;
    spdlog::info("  DISBAND<=10 TICKS, top causes:");
    const auto causes = by_count(lua::disband_fast_census());
    for (size_t i = 0; i < causes.size() && i < 8; i++)
        spdlog::info("      {:6}  {}", causes[i].first, causes[i].second);
}

/// Its pool, its platoons, idle engineers and its economy, because the number of units alone does not
/// show that an AI has stopped.
void SkirmishReport::army(size_t army, sim::ArmyBrain& brain) const {
    const auto& registry = ctx_.sim_state->entity_registry();
    const auto index = static_cast<i32>(army);
    u32 alive = 0, idle = 0, building = 0, commanders = 0, factories = 0;
    u32 tech[5] = {}; // 1 to 3, experimental ones, and at 0 those without
    registry.for_each([&](const sim::Entity& e) {
        if (e.destroyed() || !e.is_unit() || e.army() != index) return;
        const auto& u = static_cast<const sim::Unit&>(e);
        alive++;
        if (u.is_building()) building++;
        else if (u.command_queue().empty()) idle++;
        if (u.has_category("COMMAND")) commanders++;
        if (!u.is_killed() && u.has_category("FACTORY")) factories++;
        tech[u.has_category("EXPERIMENTAL") ? 4 : u.has_category("TECH3") ? 3 : u.has_category("TECH2") ? 2
             : u.has_category("TECH1") ? 1 : 0]++;
    });
    const auto* pool = brain.find_platoon_by_name("ArmyPool");
    u32 pool_alive = 0, pool_dead = 0, pool_foreign = 0;
    if (pool)
        for (const u32 id : pool->unit_ids()) {
            const auto* e = registry.find(id);
            (!e || e->destroyed() ? pool_dead : e->army() != index ? pool_foreign : pool_alive)++;
        }
    spdlog::info("    army {}: units={} idle={} building={} platoons={} pool={} (live={} dead={} foreign={}) "
                 "| mass {:.0f}/{:+.1f} energy {:.0f}/{:+.1f}",
                 army + 1, alive, idle, building, brain.platoon_count(), pool ? pool->unit_ids().size() : 0,
                 pool_alive, pool_dead, pool_foreign, brain.get_economy_stored("MASS"),
                 brain.get_economy_trend("MASS"), brain.get_economy_stored("ENERGY"),
                 brain.get_economy_trend("ENERGY"));
    // To tell an army that has no factories from one whose units do not move.
    spdlog::info("    army {} production: live_factories={}", army + 1, factories);
    army_orders(army);
    // An army without a commander has lost.
    spdlog::info("    army {} tech: T1={} T2={} T3={} XP={} ACU={} other={}", army + 1, tech[1], tech[2], tech[3],
                 tech[4], commanders, tech[0]);
    spdlog::info("    army {} econ: mass in={:.1f} req={:.1f} | energy in={:.1f} req={:.1f}", army + 1,
                 brain.get_economy_income("MASS"), brain.get_economy_requested("MASS"),
                 brain.get_economy_income("ENERGY"), brain.get_economy_requested("ENERGY"));
}

void SkirmishReport::army_orders(size_t army) const {
    const auto index = static_cast<i32>(army);
    const auto& fate = sim::build_order_fate(index);
    std::string sources;
    for (const auto& [source, count] : fate.cancel_by_source) sources += fmt::format(" {}={}", source, count);
    spdlog::info("    army {} build fate: issued={} reachedRange={} startFailed={} progressFailed={} COMPLETED={} "
                 "cancelled={} diedHolding={} | cancelledBy:{}",
                 army + 1, fate.issued, fate.reached_range, fate.start_failed, fate.progress_failed, fate.completed,
                 fate.cancelled, fate.died_holding, sources.empty() ? " -" : sources);
    spdlog::info("    army {} findplace threat rejects: {}", army + 1, lua::find_place_threat_rejects(index));
}

} // namespace osc::diagnostics
