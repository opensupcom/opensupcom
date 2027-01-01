#include "diagnostics/profile_run.hpp"

#include "boot_context.hpp"
#include "core/profiler.hpp"
#include "lua/lua_profiler.hpp"
#include "renderer/camera.hpp"
#include "sim/entity_registry.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <cstdlib>
#include <map>
#include <string_view>
#include <spdlog/spdlog.h>
#include <utility>

namespace osc::diagnostics {

namespace {
constexpr long kFirstFrames = 600;
}

void begin_profile(const BootContext& ctx) {
    auto& profiler = Profiler::instance();
    profiler.set_enabled(true);
    spdlog::info("Performance profiling enabled");
    if (const char* rows = std::getenv("OSC_PROFILE_ROWS"); rows && *rows) {
        if (profiler.record_rows(rows)) spdlog::info("[profile] rows go to {}", rows);
        else spdlog::error("[profile] cannot write {}", rows);
    }
    if (const std::string_view unit = std::getenv("OSC_PROFILE_UNIT") ? std::getenv("OSC_PROFILE_UNIT") : "";
        !unit.empty()) {
        const bool known = unit == "instructions" || unit == "cycles";
        if (known && profiler.set_unit(unit == "cycles" ? ProfileUnit::Cycles : ProfileUnit::Instructions))
            spdlog::info("[profile] a millisecond of a zone below stands for a million {}", unit);
        else spdlog::error("[profile] OSC_PROFILE_UNIT: '{}' cannot be counted here", unit);
    }
    const char* sample = std::getenv("OSC_LUA_SAMPLE");
    const int every = sample ? std::atoi(sample) : 0;
    if (every <= 0) return;
    lua::sampler_start(every);
    sim::ThreadManager::fork_observer = [](lua_State* co, lua_State*) { lua::sampler_attach(co); };
    const auto attach = [](lua_State* L, const sim::ThreadManager& threads) {
        lua::sampler_attach(L);
        for (const auto& thread : threads.sync_snapshot())
            if (!thread.dead) lua::sampler_attach(thread.coroutine);
    };
    if (ctx.sim_lua_state && ctx.sim_state)
        attach(ctx.sim_lua_state->raw(), ctx.sim_state->thread_manager());
    attach(ctx.ui_lua_state.raw(), ctx.ui_thread_manager);
}

void report_profile() {
    Profiler::instance().log_summary();
    lua::sampler_report(40);
}

ProfileStops::ProfileStops(const BootContext& ctx) : ctx_(ctx) {
    const char* text = std::getenv("OSC_PROFILE_STOPS");
    if (text && *text && ctx.sim_state)
        ctx.wld_provider.create_game_interface(ctx.ui_lua_state.raw(), false);
    while (text && *text) {
        char* end = nullptr;
        Stop stop;
        stop.tick = static_cast<u32>(std::strtoul(text, &end, 10));
        if (end == text) {
            spdlog::error("[profile] OSC_PROFILE_STOPS: '{}' is not <tick>@<zoom>,...", text);
            stops_.clear();
            return;
        }
        if (*end == '@') stop.zoom = std::strtof(end + 1, &end);
        if (*end == '+') stop.select = true, ++end;
        stops_.push_back(stop);
        text = *end == ',' ? end + 1 : end;
        if (*end && *end != ',') break;
    }
}

bool ProfileStops::on_the_way(size_t picture, long frame) const {
    // A match that is over, or paused, gets nowhere any more.
    return picture < stops_.size() && frame >= kFirstFrames && ctx_.sim_state &&
           !ctx_.sim_state->game_ended() && !ctx_.game_state_mgr.paused() &&
           ctx_.sim_state->tick_count() < stops_[picture].tick;
}

bool ProfileStops::ahead(size_t picture, long frame, u32 drawn_tick) const {
    return picture < stops_.size() && frame >= kFirstFrames && drawn_tick < stops_[picture].tick;
}

void ProfileStops::look(size_t picture, long frame, i32 army, renderer::Camera& camera) {
    if (picture >= stops_.size() || looked_ > picture || frame < kFirstFrames ||
        !ctx_.sim_state)
        return;
    looked_ = picture + 1;
    const auto& sim = *ctx_.sim_state;

    constexpr f32 kSide = 48.0f; // about what a close view shows
    struct Crowd {
        u32 units = 0;
        f32 x = 0, z = 0;
    };
    std::map<std::pair<i32, i32>, Crowd> crowds;
    sim.entity_registry().for_each_unit([&](const sim::Entity& e) {
        if (e.destroyed() || !sim.selectable_by(e, army)) return;
        const auto& p = e.position();
        auto& crowd = crowds[{static_cast<i32>(p.x / kSide), static_cast<i32>(p.z / kSide)}];
        ++crowd.units;
        crowd.x += p.x;
        crowd.z += p.z;
    });
    Crowd most;
    for (const auto& [cell, crowd] : crowds)
        if (crowd.units > most.units) most = crowd;
    if (most.units > 0) {
        const f32 n = static_cast<f32>(most.units);
        camera.set_target(most.x / n, most.z / n);
    }
    if (stops_[picture].zoom > 0) camera.set_distance(stops_[picture].zoom);
    const char* select = stops_[picture].select
                             ? "UISelectionByCategory('MOBILE', false, true, false, false)"
                             : "SelectUnits({})";
    if (auto r = ctx_.ui_lua_state.do_string(select); !r)
        spdlog::error("[profile] {}: {}", select, r.error().message);
    spdlog::info("[profile] stop {} at tick {}: {} units round ({:.0f}, {:.0f}), zoom {:.0f}",
                 picture + 1, sim.tick_count(), most.units, camera.target_x(),
                 camera.target_z(), camera.distance());
}

} // namespace osc::diagnostics
