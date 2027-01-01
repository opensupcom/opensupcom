#include "match_beat.hpp"

#include "app/replay.hpp"
#include "boot_context.hpp"
#include "diagnostics/skirmish.hpp"
#include "lua/sync_channel.hpp"
#include "picture/picture_source.hpp"

#include <spdlog/spdlog.h>

#include <chrono>
#include <cstdlib>
#include <stdexcept>
#include <thread>

namespace osc {
namespace {

using Clock = std::chrono::steady_clock;

long number_from(const char* variable) {
    const char* text = std::getenv(variable);
    return text ? std::strtol(text, nullptr, 10) : 0;
}

} // namespace

void play_tick(const BootContext& ctx) {
    // For tests: so long a beat takes at least, after so many ticks each the log has the sync hash, and at
    // this one something goes wrong.
    static const std::chrono::milliseconds at_least(number_from("OSC_STAGE_BEAT_MS"));
    static const long hash_every = number_from("OSC_STAGE_BEAT_SYNC");
    static const long fault_at = number_from("OSC_STAGE_BEAT_FAULT");
    const auto end = Clock::now() + at_least;
    auto& sim = *ctx.sim_state;
    if (auto* replay = replay_on_screen(ctx)) replay->tick(sim);
    else sim.tick();
    if (at_least.count() > 0) std::this_thread::sleep_until(end);
    if (fault_at > 0 && sim.tick_count() == static_cast<u32>(fault_at))
        throw std::runtime_error("this fault was asked for");
    if (hash_every > 0 && sim.tick_count() % static_cast<u32>(hash_every) == 0)
        spdlog::info("{}", diagnostics::sync_digest_line(sim, sim.tick_count()));
}

Beat calculate_beat(const BootContext& ctx, picture::PictureSource& pictures, i32 viewer) {
    static OddMoments odd(1);
    Beat beat;
    auto& sim = *ctx.sim_state;
    const auto begin = Clock::now();
    play_tick(ctx);
    beat.ms = std::chrono::duration<f64, std::milli>(Clock::now() - begin).count();
    beat.scripts_us = sim.thread_manager().lua_resume_us_total();
    odd.pause();
    beat.sync = lua::gather_sync(ctx.sim_lua_state->raw());
    beat.sounds = sim.take_sounds();
    beat.picture = pictures.now(viewer);
    const auto* replay = replay_on_screen(ctx);
    beat.last = sim.game_ended() || (replay && replay->finished(sim));
    odd.pause();
    return beat;
}

OddMoments::OddMoments(u32 which) {
    const long seed = number_from("OSC_STAGE_ODD_MOMENTS");
    on_ = seed > 0;
    draw_.seed(static_cast<u32>(seed) * 16 + which);
}

void OddMoments::pause() {
    if (!on_) return;
    const u32 drawn = draw_() % 64;
    if (drawn < 40) std::this_thread::sleep_for(std::chrono::microseconds(drawn * 500));
}

} // namespace osc
