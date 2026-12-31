#include "diagnostics/skirmish.hpp"

#include "app/memory_census.hpp"
#include "boot_context.hpp"
#include "core/game_profile.hpp"
#include "core/profiler.hpp"
#include "diagnostics/gates.hpp"
#include "diagnostics/move_census.hpp"
#include "diagnostics/skirmish_parts.hpp"
#include "diagnostics/integration_tests.hpp"
#include "lua/lua_profiler.hpp"
#include "picture/picture_difference.hpp"
#include "picture/picture_maker.hpp"
#include "scripts/diagnostics.hpp"
#include "sim/army_brain.hpp"
#include "sim/combat_tally.hpp"
#include "sim/coverage_audit.hpp"
#include "sim/platoon.hpp"
#include "sim/prop_ledger.hpp"
#include "sim/sim_state.hpp"
#include "sim/thread_manager.hpp"
#include "sim/unit.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <set>
#include <spdlog/fmt/ranges.h>
#include <spdlog/spdlog.h>
#include <utility>
#include <vector>

namespace osc::diagnostics {
namespace {

constexpr u32 kDefaultTicks = 6000; // ten minutes
constexpr u32 kReportEvery = 100;
constexpr u32 kPrintEvery = 50; // --baseline and --sync-digest

f64 seconds(u32 ticks) { return ticks * sim::SimState::SECONDS_PER_TICK; }

/// Calls it with the number and the brain of each army that is no civilian.
template <typename Fn>
void for_each_player(sim::SimState& sim, Fn&& fn) {
    for (size_t a = 0; a < sim.army_count(); a++)
        if (auto* brain = sim.army_at(a); brain && !brain->is_civilian()) fn(a, *brain);
}

u32 units_of(const sim::SimState& sim, size_t army) {
    u32 count = 0;
    sim.entity_registry().for_each([&](const sim::Entity& e) {
        if (!e.destroyed() && e.is_unit() && e.army() == static_cast<i32>(army)) count++;
    });
    return count;
}

/// Asked for with OSC_AI_PROBES=1 (tools/ai_war.py sets it). Off otherwise, because these run Lua and
/// take more time than the game's own scripts.
bool ask_ai() {
    const char* env = std::getenv("OSC_AI_PROBES");
    return env && *env && std::strcmp(env, "0") != 0 && std::strcmp(env, "false") != 0;
}

/// OSC_LUA_PROFILE=<count> or <start>,<count>: which functions of the scripts take how long, over so
/// many ticks. The order counts and not the milliseconds, because measuring takes time as well.
class ScriptProfile {
public:
    ScriptProfile() {
        const char* env = std::getenv("OSC_LUA_PROFILE");
        if (!env) return;
        char* rest = nullptr;
        count_ = static_cast<u32>(std::strtoul(env, &rest, 10));
        if (*rest == ',') start_ = std::exchange(count_, static_cast<u32>(std::strtoul(rest + 1, nullptr, 10)));
        if (count_ > 0) spdlog::info("Lua profiler armed for ticks {}..{}", start_, start_ + count_);
    }

    void before_tick(lua_State* L, u32 tick) {
        if (count_ == 0) return;
        if (tick == start_) {
            // Before it begins, so that new threads are measured, too.
            sim::ThreadManager::fork_observer = [](lua_State* co, lua_State* parent) {
                if (lua::hook_profiler_is_active(parent)) lua::hook_profiler_attach_thread(co, parent);
            };
            lua::hook_profiler_start(L);
        } else if (tick == start_ + count_) {
            report(L);
        }
    }

    /// When the run is over before the window was, or before it began.
    void at_end(lua_State* L, u32 max_ticks) {
        if (count_ == 0) return;
        if (start_ >= max_ticks) {
            spdlog::error("Lua profiler: OSC_LUA_PROFILE window starts at tick {} but this run has only {} ticks — "
                          "the hook was never armed, so there is nothing to report", start_, max_ticks);
            return;
        }
        spdlog::warn("Lua profiler: window {}..{} ran to the end of the run ({} ticks) — reporting at shutdown "
                     "instead of silence", start_, start_ + count_, max_ticks);
        report(L);
    }

private:
    void report(lua_State* L) {
        lua::hook_profiler_report(L, "lua-profile", 25);
        count_ = 0;
    }

    u32 start_ = 0, count_ = 0;
};

/// By the clock, because the number of instructions does not say how long it takes.
class TickTimes {
public:
    explicit TickTimes(const sim::ThreadManager& threads) : threads_(threads), lua_us_(threads.lua_resume_us_total()) {}

    void add(u32 tick, f64 ms) {
        ticks_++;
        ms_ += ms;
        slowest_.push_back({ms, tick});
        std::sort(slowest_.rbegin(), slowest_.rend());
        if (slowest_.size() > 8) slowest_.pop_back();
    }

    void log_slowest() const {
        std::string list;
        for (const auto& [ms, tick] : slowest_) list += fmt::format(" tick{}={:.0f}ms", tick, ms);
        spdlog::info("  SLOWEST TICKS:{}", list);
    }

    /// How much of a tick is Lua at all, every thousand ticks.
    void log_share_of_lua(u32 ticks_run, bool last) {
        if (ticks_ < 1000 && !last) return;
        const u64 now = threads_.lua_resume_us_total();
        const f64 us = static_cast<f64>(now - lua_us_), wall_us = ms_ * 1000.0;
        spdlog::info("[LUA-SIZE] ticks {}..{}: lua_resume={}us / sim-wall={:.0f}us = {:.1f}% (rank "
                     "sources/functions only after this size)",
                     ticks_run - ticks_ + 1, ticks_run, now - lua_us_, wall_us,
                     wall_us > 0.0 ? 100.0 * us / wall_us : 0.0);
        lua_us_ = now;
        ms_ = 0.0;
        ticks_ = 0;
    }

private:
    const sim::ThreadManager& threads_;
    u64 lua_us_;
    f64 ms_ = 0.0;
    u32 ticks_ = 0;
    std::vector<std::pair<f64, u32>> slowest_;
};

// -- Before the match --

/// Both armies have to be computers: retail's script sets BrainType = 'AI'.
bool all_are_computers(sim::SimState& sim, lua_State* L) {
    bool all = true;
    for_each_player(sim, [&](size_t a, const sim::ArmyBrain& brain) {
        if (!all || brain.lua_table_ref() < 0) return;
        lua_rawgeti(L, LUA_REGISTRYINDEX, brain.lua_table_ref());
        lua_pushstring(L, "BrainType");
        lua_rawget(L, -2);
        const char* type = lua_tostring(L, -1);
        all = type && std::strcmp(type, "AI") == 0;
        if (!all) spdlog::error("[FAIL] army {} BrainType={} (expected AI)", a + 1, type ? type : "nil");
        lua_pop(L, 2);
    });
    if (all) spdlog::info("[PASS] all AI armies BrainType=AI (OnCreateAI ran)");
    return all;
}

/// How many entries a global table has, or its table `field`; -1 if there is none.
int entries(lua_State* L, const char* global, const char* field = nullptr) {
    const int top = lua_gettop(L);
    lua_pushstring(L, global);
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (field && lua_istable(L, -1)) {
        lua_pushstring(L, field);
        lua_rawget(L, -2);
    }
    int count = -1;
    if (lua_istable(L, -1)) {
        count = 0;
        for (lua_pushnil(L); lua_next(L, -2) != 0; lua_pop(L, 1)) count++;
    }
    lua_settop(L, top);
    return count;
}

/// How many armies there are, counted in four places that have to agree, and with the number that was asked
/// for, as far as the map has room.
bool armies_agree(const BootContext& ctx, i32 wanted) {
    auto& sim = *ctx.sim_state;
    lua_State* L = ctx.sim_lua_state->raw();
    const int in_setup = entries(L, "ScenarioInfo", "ArmySetup"), brains = entries(L, "ArmyBrains");
    const int in_sim = static_cast<int>(sim.army_count());
    const int on_map = static_cast<int>(ctx.scenario_meta.armies.size());
    const int extras = static_cast<int>(ctx.scenario_meta.extra_armies.size()); // the map's civilians
    const int players = std::min(wanted, on_map), expected = players + extras;

    int playable = 0, with_units = 0, civilian = 0;
    for (size_t a = 0; a < sim.army_count(); a++) {
        const auto* brain = sim.army_at(a);
        if (!brain) continue;
        if (brain->is_civilian()) { civilian++; continue; } // may have no units
        playable++;
        if (brain->live_unit_count(sim.entity_registry()) > 0) with_units++;
    }
    spdlog::info("  [gate] army census: --ai-armies {} on a {}-army map (+{} ExtraArmies) => expected {} | "
                 "SimState {} | ScenarioInfo.ArmySetup {} | ArmyBrains {} | {} of {} playable armies have units | "
                 "{} civilian", wanted, on_map, extras, expected, in_sim, in_setup, brains, with_units, playable,
                 civilian);
    if (players < 1 || playable < 1) {
        spdlog::error("[FAIL] army census: expected {} armies of which {} playable — the scenario reported {} and "
                      "the flag {}; a census over an empty population proves nothing",
                      expected, playable, on_map, wanted);
        return false;
    }
    if (in_sim != expected || in_setup != expected || brains != expected || with_units != playable ||
        playable != players || civilian != extras) {
        spdlog::error("[FAIL] army census: an N-way skirmish must create N player armies plus the map's {} "
                      "ExtraArmies in EVERY representation. Expected {} ({} playable + {} civilian); got SimState={} "
                      "ArmySetup={} ArmyBrains={} playable={} civilian={} with-units={}",
                      extras, expected, players, extras, in_sim, in_setup, brains, playable, civilian, with_units);
        return false;
    }
    spdlog::info("[PASS] army census: {}-way skirmish + {} civilian — {} sim armies, {} ArmySetup entries, {} "
                 "ArmyBrains, and all {} playable armies have units",
                 players, civilian, in_sim, in_setup, brains, with_units);
    return true;
}

// -- While it is played --

/// The sync checksum and a few counts, so that a difference shows when it begins.
void print_baseline(sim::SimState& sim, u32 tick) {
    std::printf("BASELINE tick=%u checksum=%08x entities=%zu armies=%zu threads=%zu\n", tick,
                sim.compute_sync_checksum(), static_cast<size_t>(sim.entity_registry().count()),
                static_cast<size_t>(sim.army_count()), static_cast<size_t>(sim.thread_manager().active_count()));
}

/// Who is allied to whom, which is up to the scripts. An alliance has a direction, so pairs are counted
/// both ways.
void print_alliances(const sim::SimState& sim, u32 tick) {
    const int armies = static_cast<int>(sim.army_count());
    const auto civilian = [&](int a) {
        const auto* brain = sim.army_at(static_cast<size_t>(a));
        return brain && brain->is_civilian();
    };
    int allied = 0, enemy = 0, neutral = 0, allied_civilian = 0, one_sided = 0;
    for (int a = 0; a < armies; ++a)
        for (int b = 0; b < armies; ++b) {
            if (a == b) continue;
            if (sim.is_ally(a, b)) {
                allied++;
                if (civilian(a) || civilian(b)) allied_civilian++;
            } else {
                (sim.is_neutral(a, b) ? neutral : enemy)++;
            }
            if (b > a && (sim.is_ally(a, b) != sim.is_ally(b, a) || sim.is_neutral(a, b) != sim.is_neutral(b, a)))
                one_sided++;
        }
    std::printf("ALLIANCE tick=%u armies=%d ordered_pairs=%d allied=%d enemy=%d neutral=%d allied_civ=%d "
                "allied_nonciv=%d asym=%d\n", tick, armies, armies * (armies - 1), allied, enemy, neutral,
                allied_civilian, allied - allied_civilian, one_sided);
}

/// --pictures. What takes a picture remembers the one before, and looks at a tree only when that says that
/// it has changed: so whoever changes something without saying so is found here.
class PictureCheck {
public:
    void after_tick(const sim::SimState& sim, u32 ticks) {
        // The watched army changes now and then, and is nobody's for a while.
        const i32 viewer = static_cast<i32>(ticks / 500 % (sim.army_count() + 1)) - 1;
        before_ = std::exchange(now_, maker_.make(sim, viewer)); // two are kept, as for drawing between them
        if (ticks % kPrintEvery != 0) return;
        ++compared_;
        const auto found = picture::first_difference(*now_, *picture::picture_of(sim, viewer));
        if (!found.empty() && ++wrong_ <= 20) spdlog::error("[pictures] tick {} of army {}: {}", ticks, viewer, found);
    }
    /// How many were wrong.
    u32 report() const {
        size_t props = 0;
        for (const auto& cell : now_->props->cells) props += cell ? cell->props.size() : 0;
        spdlog::info("[pictures] {} compared, {} wrong; the last has {} units, {} others, {} props, {} blips", compared_,
                     wrong_, now_->units.size(), now_->others.size(), props, now_->blips.size());
        size_t effects = 0, orders = 0;
        for (const auto& piece : now_->effects->pieces)
            effects += piece->emitters.size() + piece->beams.size() + piece->marks.size();
        for (const auto& unit : now_->units) orders += unit.orders ? unit.orders->queue.size() : 0;
        const auto squares = now_->heights ? now_->heights->squares.size() - std::ranges::count(now_->heights->squares, nullptr) : 0;
        spdlog::info("[pictures] and {} effects, {} orders, {} squares of ground with other heights", effects, orders, squares);
        return wrong_;
    }

private:
    picture::PictureMaker maker_;
    std::shared_ptr<const picture::Picture> now_, before_;
    u32 compared_ = 0, wrong_ = 0;
};

/// Plays until one has won or the ticks are over; with `upgrade` always the full length. Returns the ticks.
u32 play(const BootContext& ctx, const SkirmishOptions& options, u32 max_ticks, bool ask,
         CommanderUpgrade* upgrade, PictureCheck* pictures) {
    auto& sim = *ctx.sim_state;
    lua_State* L = ctx.sim_lua_state->raw();
    ScriptProfile script_profile;
    TickTimes times(sim.thread_manager());
    SkirmishReport report(ctx, ask);
    u32 ticks = 0;
    while (ticks < max_ticks) {
        script_profile.before_tick(L, ticks);
        Profiler::instance().begin_frame(); // a tick is a frame for the profiler
        const auto begin = std::chrono::steady_clock::now();
        sim.tick();
        times.add(ticks, std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - begin).count());
        if (sim::CombatTally::on() && sim.tick_count() % sim::CombatTally::kLookTicks == 0)
            sim::CombatTally::instance().look(sim);
        if (pictures) pictures->after_tick(sim, ticks + 1);
        Profiler::instance().end_frame();
        log_memory_while_playing(ctx, nullptr);
        ticks++;
        const bool last = ticks == max_ticks || sim.game_ended();
        if (last) times.log_slowest();

        if (upgrade) upgrade->after_tick(ticks);
        if (move_census_enabled()) move_census_sample_tick(sim);
        times.log_share_of_lua(ticks, last);
        if (ticks % kPrintEvery == 0) {
            if (options.print_baseline) {
                print_baseline(sim, ticks);
                print_alliances(sim, ticks);
            }
            if (options.print_digest) std::printf("%s\n", sync_digest_line(sim, ticks).c_str());
            std::fflush(stdout);
        }
        if (ticks % kReportEvery == 0) report.log(ticks);

        if (sim.game_ended()) {
            spdlog::info("=== Game Over at tick {} ({:.1f}s): {} ===", ticks, seconds(ticks), sim.winners());
            if (!upgrade) break;
        }
    }
    script_profile.at_end(L, max_ticks);
    return ticks;
}

// -- Afterwards --

void log_summary(const BootContext& ctx, u32 ticks, bool ask_scripts) {
    auto& sim = *ctx.sim_state;
    if (!sim.game_ended()) spdlog::info("=== AI Skirmish: tick limit reached, no winner ===");
    if (sim::CombatTally::on()) sim::CombatTally::instance().write(sim, ctx.sim_lua_state->raw());
    spdlog::info("=== AI Skirmish Summary ===");
    spdlog::info("  Map: {}", ctx.map_path);
    spdlog::info("  Ticks: {} ({:.1f}s game time)", ticks, seconds(ticks));
    spdlog::info("  Result: {}", sim.game_ended() ? sim.winners() : "No winner (timeout)");
    for_each_player(sim, [&](size_t a, const sim::ArmyBrain& brain) {
        spdlog::info("  Army {} ({}): {} units surviving", a + 1,
                     brain.state() == sim::BrainState::Defeat ? "DEFEATED" : "alive", units_of(sim, a));
        if (ask_scripts)
            spdlog::info("  Army {} ACU: {}", a + 1,
                         ask(ctx.sim_lua_state->raw(), scripts::diagnostics::skirmish_commanders_at_end, a + 1));
    });
    sim::CoverageAudit::instance().report();
}

/// Where projectiles and units got their class from: a fallback has no script of its own.
void log_script_classes() {
    const auto pc = lua::projectile_script_census();
    spdlog::info("PROJECTILE SCRIPT CLASSES: attached={} noBlueprint={} notProjBp={} noScriptFile={} "
                 "importFailed={} noTypeClass={} -> baseClassFallback={}",
                 pc.attached, pc.no_blueprint, pc.not_proj_bp, pc.no_script_file, pc.import_failed,
                 pc.no_typeclass, pc.base_class_fallback);
    const auto uc = lua::unit_script_census();
    spdlog::info("UNIT SCRIPT CLASSES: typeClass={} byName={} noScriptFile={} importFailed={} -> "
                 "baseClassFallback={} (distinctBps: typeClass={} byName={} fallback={} noScript={} importFailed={})",
                 uc.typeclass, uc.by_name, uc.no_script_file, uc.import_failed, uc.fallback, uc.typeclass_bps.size(),
                 uc.by_name_bps.size(), uc.fallback_bps.size(), uc.no_script_bps.size(),
                 uc.import_failed_bps.size());
    if (!uc.fallback_bps.empty())
        spdlog::warn("UNIT SCRIPT CLASSES: {} unit(s) fell back to the base class: {}", uc.fallback_bps.size(),
                     fmt::join(uc.fallback_bps, " "));
}

/// After a minute every AI must have made something.
bool all_have_produced(sim::SimState& sim, u32 ticks) {
    if (ticks < 600) return true;
    bool all = true;
    for_each_player(sim, [&](size_t a, const sim::ArmyBrain& brain) {
        if (brain.is_out_of_game() || units_of(sim, a) >= 2) return;
        spdlog::error("[FAIL] army {} produced nothing in {} ticks (ACU only)", a + 1, ticks);
        all = false;
    });
    if (all) spdlog::info("[PASS] all AI armies producing after {} ticks", ticks);
    return all;
}

/// The units of some platoons: alive, dead, and of another army.
struct Members {
    u32 alive = 0, dead = 0, foreign = 0;
    void add(const sim::EntityRegistry& registry, const sim::Platoon* platoon, size_t army) {
        if (!platoon) return;
        for (const u32 id : platoon->unit_ids()) {
            const auto* e = registry.find(id);
            (!e || e->destroyed() ? dead : e->army() != static_cast<i32>(army) ? foreign : alive)++;
        }
    }
};

/// Whoever leaves the world should have been told before.
void log_deaths(sim::SimState& sim) {
    const auto& dc = sim::death_census();
    spdlog::info("  [gate] deaths: {} OnKilled dispatched, {} unit teardown(s), {} torn down without ever being "
                 "killed", dc.on_killed, dc.units_destroyed, dc.destroyed_unkilled);
    spdlog::info("  [gate] air deaths (how many did not fall, {}): {} killed — {} reached OnImpact (fall), {} "
                 "destroyed pre-impact (no-fall), {} unresolved at run end",
                 game_profile_name(), dc.air_deaths, dc.air_deaths_impact, dc.air_deaths_nofall,
                 dc.air_deaths - dc.air_deaths_impact - dc.air_deaths_nofall);
    // Threads that were refused because their owner was gone. Should be 0.
    spdlog::info("  [gate] forks orphaned (owner already reaped before the fork): {}",
                 sim.thread_manager().forks_orphaned());
    sim::log_prop_ledger();
}

/// The AI takes transports and new platoons from the pool, so a unit that is in no platoon at all is lost to
/// it.
void log_pools(sim::SimState& sim) {
    const auto& registry = sim.entity_registry();
    u32 all_lost = 0;
    for_each_player(sim, [&](size_t a, sim::ArmyBrain& brain) {
        Members in_pool, in_all;
        std::set<u32> in_platoon;
        for (size_t i = 0; i < brain.platoon_count(); i++) {
            const auto* platoon = brain.platoon_at(i);
            in_all.add(registry, platoon, a);
            if (platoon) in_platoon.insert(platoon->unit_ids().begin(), platoon->unit_ids().end());
        }
        const auto* pool = brain.find_platoon_by_name("ArmyPool");
        in_pool.add(registry, pool, a);
        u32 units = 0, lost = 0;
        registry.for_each([&](const sim::Entity& e) {
            if (e.destroyed() || !e.is_unit() || e.army() != static_cast<i32>(a)) return;
            units++;
            if (!in_platoon.contains(e.entity_id())) lost++;
        });
        all_lost += lost;
        spdlog::info("  [gate] army {}: {} units, {} in ArmyPool, {} in no platoon at all", a + 1, units,
                     pool ? pool->unit_ids().size() : 0, lost);
        spdlog::info("  [gate] army {} pool composition: live={} dead={} foreign={} | all platoons: live={} dead={} "
                     "foreign={}", a + 1, in_pool.alive, in_pool.dead, in_pool.foreign, in_all.alive, in_all.dead,
                     in_all.foreign);
    });
    log_deaths(sim);
    if (all_lost > 0)
        spdlog::warn("  [gate] {} unit(s) belong to no platoon — the AI can neither form platoons from them nor "
                     "find them as transports", all_lost);
    else
        spdlog::info("  [gate] [PASS] ArmyPool intact: every living unit is still reachable through a platoon");
}

} // namespace

std::string sync_digest_line(const sim::SimState& sim, u32 tick) {
    const auto d = sim.compute_sync_digest();
    return fmt::format("SYNC tick={} total={:016x} clock_rng_ids={:016x} armies={:016x} "
                       "scheduler={:016x} entities={:016x} unit_orders={:016x} "
                       "weapons={:016x} economy_events={:016x} lua_state={:016x}",
                       tick, d.aggregate(), d.clock_rng_ids, d.armies, d.scheduler,
                       d.entities, d.unit_orders, d.weapons, d.economy_events, d.lua_state);
}

int run_ai_skirmish(const BootContext& ctx, const SkirmishOptions& options) {
    auto& sim = *ctx.sim_state;
    lua_State* L = ctx.sim_lua_state->raw();
    if (!all_are_computers(sim, L) || !armies_agree(ctx, options.armies)) return 1;

    const u32 max_ticks = ctx.tick_count > 0 ? ctx.tick_count : kDefaultTicks;
    spdlog::info("=== AI-vs-AI Skirmish: up to {} ticks ({:.0f}s) ===", max_ticks, seconds(max_ticks));
    const bool ask = ask_ai() || options.upgrade_commander;
    if (ask) {
        spdlog::info("AI deep Lua probes ENABLED (OSC_AI_PROBES) — these cost ~57 % of Lua time; do not quote tick "
                     "rates from this run");
        if (auto error = scripts::run(L, scripts::diagnostics::skirmish_tools)) {
            spdlog::error("[FAIL] {}", *error);
            return 1;
        }
    }
    std::optional<CommanderUpgrade> upgrade;
    if (options.upgrade_commander) upgrade.emplace(ctx, max_ticks);

    std::optional<PictureCheck> pictures;
    if (options.pictures) pictures.emplace();

    const u32 ticks = play(ctx, options, max_ticks, ask, upgrade ? &*upgrade : nullptr, pictures ? &*pictures : nullptr);
    log_summary(ctx, ticks, ask);
    if (upgrade) return upgrade->passed(ticks) ? 0 : 1;

    log_script_classes();
    spdlog::info("=== End AI Skirmish ===");
    if (!all_have_produced(sim, ticks)) return 1;
    if (pictures && pictures->report() > 0) return 1;
    log_pools(sim);
    if (move_census_enabled()) {
        move_census_sweep_structures(sim, L);
        move_census_report();
    }
    // A thread that has died makes no noise otherwise.
    if (test::check_thread_errors(sim, "ai-skirmish") > 0) return 1;
    spdlog::info("[PASS] ai-skirmish: 0 forked-thread errors in {} ticks", ticks);
    return b5_blueprint_lookup_gate("after AI skirmish", ctx.store, L, ctx.ui_store, ctx.ui_lua_state.raw(), &sim)
               ? 0 : 1;
}

} // namespace osc::diagnostics
