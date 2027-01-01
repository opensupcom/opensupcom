#include "windowed_session.hpp"

#include "app/engine_stats.hpp"
#include "app/match_start.hpp"
#include "app/memory_census.hpp"
#include "app/menu_corner.hpp"
#include "app/replay.hpp"
#include "app/score_corner.hpp"
#include "app/session_runtime.hpp"
#include "audio/sound_manager.hpp"
#include "boot_context.hpp"
#include "config/command_line.hpp"
#include "core/app_clock.hpp"
#include "core/beat_clock.hpp"
#include "core/due_ticks.hpp"
#include "core/frame_lengths.hpp"
#include "core/frame_meter.hpp"
#include "core/game_state.hpp"
#include "core/match_thread.hpp"
#include "core/profiler.hpp"
#include "diagnostics/capture_fixtures.hpp"
#include "diagnostics/formation_capture.hpp"
#include "diagnostics/lobby_gates.hpp"
#include "diagnostics/picture_series.hpp"
#include "diagnostics/profile_run.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/engine_stats.hpp"
#include "lua/factory_queue.hpp"
#include "lua/session_chat.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/mp_net_state.hpp"
#include "lua/sim_callbacks.hpp"
#include "lua/smoke_test.hpp"
#include "lua/sync_channel.hpp"
#include "renderer/frustum.hpp"
#include "ui/input_handler.hpp"
#include "renderer/renderer.hpp"
#include "match_beat.hpp"
#include "sim/lockstep_session.hpp"
#include "sim/sim_callback_queue.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/thread_manager.hpp"
#include "start_notice.hpp"
#include "ui/command_mode.hpp"
#include "ui/control_layout.hpp"
#include "ui/selection_events.hpp"
#include "ui/ui_control.hpp"
#include "ui/ui_dispatch.hpp"
#include "ui/world_view.hpp"

extern "C" {
#include <lua.h>
}

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <set>
#include <spdlog/spdlog.h>
#include <string>
#include <vector>

namespace osc {
namespace {

/// Seconds of a frame, of the 16 ms that it has at 60 a second.
constexpr double kTimeForTicks = 0.012;
/// So long a window that is closed waits for a beat at most. None that ends takes as long.
constexpr std::chrono::seconds kLongestBeat{10};
/// See BeatClock::at_work().
constexpr std::chrono::microseconds kTimeForItsEnd{static_cast<int>(BeatClock::TIME_FOR_ITS_END * 1e6)};

/// What goes on from frame to frame, and the longer steps of a frame.
struct FrameLoop {
    FrameLoop(const BootContext& ctx, renderer::Renderer& renderer, ui::InputHandler& input_handler)
        : ctx(ctx), renderer(renderer), input_handler(input_handler), sim_state(ctx.sim_state),
          sim_lua_state(ctx.sim_lua_state), ui_lua_state(ctx.ui_lua_state), game_state_mgr(ctx.game_state_mgr) {}

    const BootContext& ctx;
    renderer::Renderer& renderer;
    ui::InputHandler& input_handler;
    std::unique_ptr<sim::SimState>& sim_state;
    std::unique_ptr<lua::LuaState>& sim_lua_state;
    lua::LuaState& ui_lua_state;
    GameStateManager& game_state_mgr;

    double sim_accumulator = 0.0;
    /// The beat while the game stands. Not sim_accumulator, which goes by the game's speed.
    double paused_beat_accumulator = 0.0;
    /// With pictures no clock counts, so that they are always the same.
    bool clock_pinned = false;
    /// What the scripts have been told is selected.
    std::set<osc::u32> prev_selection;
    /// match_time_passed() when it was last asked.
    double match_time = 0.0;
    double title_update_timer = 0.0;
    double fps_accum = 0.0;
    int fps_frames = 0;
    double display_fps = 0.0;
    bool session_end_notified = false; ///< NoteGameOver is called once
    bool match_stands = false; ///< paused or over, when it was last asked
    // Logged at the end for the test of the beat.
    u64 sim_ticks = 0;
    u64 beats = 0;
    u64 paused_beat_count = 0;
    /// How even the frames of the match are, and those of its pauses.
    FrameLengths playing, standing;
    /// Where the running frame will be counted. Nowhere before the first tick, for that is still
    /// loading, and when the match is over.
    FrameLengths* frame_of = nullptr;

    void count_frame(double dt);
    void begin_match();
    void announce_end();
    void advance_match(double dt);
    void beat(const std::optional<lua::LuaValue>& sync);
    void drop_dead_selection();
    double match_time_passed();
    void place_ear();
    void update_title(double dt, size_t selected);
    void report_profile(double dt);
    void log_cadence(long frame_index, std::chrono::steady_clock::time_point begin) const;
    void log_frames();

    // -- The match beside the drawing (MatchThread) --
    // A frame takes in what has been calculated, runs the interface's scripts, draws, and begins the
    // next beat when that is due. While one is being calculated a frame only draws: the match, and the
    // Lua states' ways to it, are the thread's then. What is drawn is one beat behind the match.
    BeatClock clock{sim::SimState::SECONDS_PER_TICK, 0};
    bool beside = false;                 ///< whether the match on the screen goes that way
    // Written by the thread, and read here while the match rests.
    std::vector<Beat> calculated;
    Profiler::Track measured;
    std::atomic<bool> enough = false; ///< no further beat after the present one
    std::atomic<int> begun = 0;       ///< how many the thread was asked for
    std::chrono::steady_clock::time_point begun_at;
    std::deque<SoundOrders> unheard;  ///< of the beats whose pictures still wait
    int dropped = 0;
    bool went_on = false; ///< the next beat had begun before the last frame with a resting match was drawn
    struct {
        u64 beats = 0, frames = 0; ///< and frames that were drawn while one was calculated
        u64 still = 0;             ///< frames in which the next picture was due and not there
    } beside_the_drawing;

    /// What buttons, keys and scripts have sent goes to the match, before the next beat begins.
    void hand_over_orders();
    sim::SimCallbackQueue* sent = nullptr;

    void choose_way();
    bool take_in_beats();
    void take_in(Beat& beat);
    void advance_beside(double dt, bool rests);
    bool begin_beats();
    void rest();

    /// Null: everything on one thread, one after the other. The last member, for it writes into the
    /// others until it is gone.
    std::unique_ptr<MatchThread> thread;
};

/// For the title.
void FrameLoop::count_frame(double dt) {
    fps_accum += dt;
    fps_frames++;
    if (fps_accum >= 0.5) {
        display_fps = fps_frames / fps_accum;
        fps_accum = 0.0;
        fps_frames = 0;
    }
}

/// Another match, or none, is on the screen from now on.
void FrameLoop::begin_match() {
    log_frames(); // of one that was left before its end
    sim_accumulator = 0.0;
    beside = false; // until choose_way() sees the new one
    unheard.clear();
    prev_selection.clear();
    session_end_notified = false;
}

/// The scripts find out who has lost, show the result and then call EndGame(), and a recording comes
/// to its end or is another match from here on. NoteGameOver comes only after that, because the result
/// goes by the watched army.
void FrameLoop::announce_end() {
    if (!sim_state || session_end_notified) return;
    const auto* replay = replay_on_screen(ctx);
    if (!sim_state->game_ended() && !(replay && replay->finished(*sim_state))) return;
    session_end_notified = true;
    log_frames();
    game_state_mgr.set_game_over(true);
    lua_State* uiL = ui_lua_state.raw();
    const osc::i32 player = sim_state->focus_army();
    if (replay && replay->parted()) {
        const std::string why = why_it_parted(ctx, *replay);
        spdlog::warn("{}", why);
        osc::lua::show_notice(uiL, why);
    } else {
        // To an observer, and the scripts hear of it.
        osc::lua::set_focus_army(uiL, -1);
        lua_pushstring(uiL, "NoteGameOver");
        lua_rawget(uiL, LUA_GLOBALSINDEX);
        if (lua_isfunction(uiL, -1)) {
            if (lua_pcall(uiL, 0, 0, 0) != 0) {
                spdlog::warn("NoteGameOver error: {}", lua_tostring(uiL, -1));
                lua_pop(uiL, 1);
            }
        } else {
            lua_pop(uiL, 1);
        }
    }
    game_state_mgr.set_paused(true);
    game_state_mgr.transition_to(osc::GameState::SCORE, uiL);
    if (replay) return replay->log_end(*sim_state);
    const osc::i32 result = sim_state->result_of(player);
    spdlog::info("Session ended by the shipped victory condition "
                 "({}) — NoteGameOver delivered, sim paused",
                 result == 1   ? "victory"
                 : result == 2 ? "defeat"
                               : "draw");
}

/// A unit that died leaves the selection before a script of the interface asks for it. See
/// selection_events.hpp.
void FrameLoop::drop_dead_selection() {
    input_handler.prune_hidden_selection(*sim_state);
    osc::ui::announce_selection(ui_lua_state.raw(), input_handler.selected(), false, prev_selection);
}

/// What the interface does for each beat of the match: the scripts' table and OnSync, and then OnBeat,
/// one beat after another and never two tables before the first OnBeat (exe 0x0089b50a, 0x0089b51e).
/// So a panel hears that another army is on the screen before it asks for that army's units.
void FrameLoop::beat(const std::optional<lua::LuaValue>& sync) {
    if (sync) {
        PROFILE_ZONE("Frame::sync_beat");
        osc::lua::deliver_sync(ui_lua_state.raw(), *sync);
    }
    drop_dead_selection();
    ++beats;
    PROFILE_ZONE("Frame::on_beat");
    osc::core::call_on_beat(ui_lua_state.raw(), osc::sim::SimState::SECONDS_PER_TICK);
}

/// The ticks, in fixed steps and by the speed of the game.
void FrameLoop::advance_match(double dt) {
    frame_of = !sim_state || session_end_notified || sim_state->tick_count() == 0 ? nullptr
               : game_state_mgr.paused()                                        ? &standing
                                                                                : &playing;
    if (game_state_mgr.take_end() && sim_state && !sim_state->game_ended() && !osc::lua::mp_net_state().active()) {
        sim_state->leave();
        sim_state->tick();
        ++sim_ticks;
        beat(lua::gather_sync(sim_lua_state->raw()));
    }
    // EndGame() stops the match for good, also when somebody presses the button of the pause.
    const bool stands = game_state_mgr.paused() || game_state_mgr.game_over() ||
                        (sim_state && sim_state->game_ended());
    if (osc::FrameMeter::on()) {
        osc::FrameMeter::lap(osc::FrameMeter::Part::Interface);
        osc::FrameMeter::instance().set_speed(game_state_mgr.speed(), stands || !sim_state);
    }
    if (!sim_state || !sim_lua_state) return;
    if (stands) {
        // The beat goes on in a pause, for the scripts count on it.
        const int due = osc::lua::beats_for_frame(paused_beat_accumulator, dt);
        for (int i = 0; i < due; ++i) beat(lua::gather_sync(sim_lua_state->raw()));
        paused_beat_count += static_cast<osc::u64>(due);
        return;
    }
    sim_accumulator += dt * game_state_mgr.speed();
    if (osc::lua::mp_net_state().active()) {
        // A network match: a frame for the others at each tick, and the simulation
        // goes on when all have confirmed the next one.
        auto* session = osc::lua::mp_net_state().session.get();
        int guard = 0;
        while (sim_accumulator >= osc::sim::SimState::SECONDS_PER_TICK && guard++ < 4) {
            sim_accumulator -= osc::sim::SimState::SECONDS_PER_TICK;
            osc::lua::mp_pump(); // drain mux game channel + peers
            session->send_frame();
            osc::FrameMeter::lap(osc::FrameMeter::Part::Interface);
            session->receive_and_advance([&] {
                osc::FrameMeter::ticked(sim_state->thread_manager().lua_resume_us_total());
                renderer.take_picture();
            });
            osc::FrameMeter::lap(osc::FrameMeter::Part::Game);
            // Whoever is gone leaves the match, or everybody would wait for them.
            for (osc::u32 src : session->take_dropped()) {
                spdlog::warn("[mp] peer {} dropped — its army is "
                             "abandoned",
                             src);
                sim_state->take_input({src, {}, osc::sim::SimInput::Departure{}});
            }
            ++sim_ticks;
            beat(lua::gather_sync(sim_lua_state->raw()));
        }
    } else {
        auto* replay = replay_on_screen(ctx);
        // A test says what a tick costs, where no clock counts.
        static const char* const cost = std::getenv("OSC_STAGE_TICK_MS");
        static const double tick_costs = cost ? std::atof(cost) / 1000 : 0;
        int played = 0;
        const auto now = [&] {
            return clock_pinned ? played * tick_costs
                                : std::chrono::duration<double>(
                                      std::chrono::steady_clock::now().time_since_epoch()).count();
        };
        const auto ticks = osc::play_due_ticks(
            sim_accumulator, osc::sim::SimState::SECONDS_PER_TICK, kTimeForTicks, now, [&] {
                play_tick(ctx);
                ++played;
                osc::FrameMeter::ticked(sim_state->thread_manager().lua_resume_us_total());
                renderer.take_picture();
                ++sim_ticks;
                beat(lua::gather_sync(sim_lua_state->raw()));
                osc::FrameMeter::lap(osc::FrameMeter::Part::Interface);
                return !game_state_mgr.paused() && !sim_state->game_ended() &&
                       !(replay && replay->finished(*sim_state));
            });
        game_state_mgr.note_ticks(dt, ticks.played, ticks.dropped);
    }
    paused_beat_accumulator = sim_accumulator;
}

void FrameLoop::hand_over_orders() {
    if (sent && sim_state && sim_lua_state) lua::drain_sim_callbacks(*sent, *sim_state);
}

/// Which way the match on the screen goes, before anything of a frame. A network match keeps to one
/// thread, because its ticks wait for the other players.
void FrameLoop::choose_way() {
    const bool should = thread && sim_state && sim_lua_state && renderer.pictures() &&
                        !osc::lua::mp_net_state().active();
    if (should == beside && (!should || renderer.pictures()->ahead())) return;
    beside = should;
    unheard.clear();
    clock.reset();
    if (renderer.pictures()) renderer.pictures()->go_ahead(beside);
}

/// What has been calculated comes to the interface as soon as the match rests, and not when it is
/// drawn: its scripts ask the match itself, and must have heard before of what is there. False while a
/// beat is being calculated.
bool FrameLoop::take_in_beats() {
    static OddMoments odd(2);
    odd.pause();
    if (!MatchThread::match_rests()) {
        const auto found = clock.at_work(std::chrono::duration<double>(std::chrono::steady_clock::now() - begun_at).count());
        if (found.enough) enough = true;
        if (!found.wait || !thread->wait_for(kTimeForItsEnd)) return false;
    }
    thread->finish();
    Profiler::instance().take_over(measured);
    renderer.pictures()->set_match_rests(true);
    if (enough && !calculated.empty() && calculated.size() < static_cast<size_t>(begun)) clock.cut_short();
    for (auto& one : calculated) take_in(one);
    calculated.clear();
    return true;
}

void FrameLoop::take_in(Beat& calculated_beat) {
    renderer.pictures()->wait_for_its_time(std::move(calculated_beat.picture));
    unheard.push_back(std::move(calculated_beat.sounds));
    FrameMeter::ticked_beside(calculated_beat.ms, calculated_beat.scripts_us);
    ++sim_ticks;
    ++beside_the_drawing.beats;
    beat(calculated_beat.sync);
}

/// Every frame: the pictures whose time has come, with their sounds. The rest only while the match rests.
void FrameLoop::advance_beside(double dt, bool rests) {
    auto& pictures = *renderer.pictures();
    if (rests) {
        // From the first beat that is on the screen, as on one thread.
        frame_of = session_end_notified || renderer.drawn_tick() == 0 ? nullptr
                   : game_state_mgr.paused()                          ? &standing
                                                                      : &playing;
        if (game_state_mgr.take_end() && !sim_state->game_ended()) {
            sim_state->leave();
            auto end = calculate_beat(ctx, pictures, renderer.player_army());
            take_in(end);
        }
        match_stands = game_state_mgr.paused() || game_state_mgr.game_over() || sim_state->game_ended();
        if (FrameMeter::on()) {
            FrameMeter::lap(FrameMeter::Part::Interface);
            FrameMeter::instance().set_speed(game_state_mgr.speed(), match_stands);
        }
        if (match_stands) {
            const int due = lua::beats_for_frame(paused_beat_accumulator, dt);
            for (int i = 0; i < due; ++i) beat(lua::gather_sync(sim_lua_state->raw()));
            paused_beat_count += static_cast<u64>(due);
        } else {
            paused_beat_accumulator = 0;
        }
    }
    // What the last beat has brought is still shown when the match is over.
    int shown = 0;
    if (!match_stands || (session_end_notified && pictures.waiting() > 0)) clock.pass(dt, game_state_mgr.speed());
    for (; clock.due() && pictures.waiting() > 0; ++shown) {
        clock.shown();
        pictures.show_next();
        renderer.take_picture();
        if (ctx.sound_manager) ctx.sound_manager->hear(unheard.front());
        unheard.pop_front();
    }
    const bool counted = !rests && frame_of; // of those that the log counts as played
    beside_the_drawing.frames += counted;
    if (!rests && !match_stands) {
        begun = clock.go_on(static_cast<int>(pictures.waiting()));
        beside_the_drawing.still += counted && clock.due();
    }
    if (!match_stands) game_state_mgr.note_ticks(dt, shown, std::exchange(dropped, 0));
}

/// As soon as nothing in a frame asks the match any more. False if none begins.
bool FrameLoop::begin_beats() {
    if (!beside || !sim_state || !renderer.pictures()) return false;
    hand_over_orders();
    auto& pictures = *renderer.pictures();
    // Another army is watched, and its picture was shown at once.
    if (pictures.waiting() < unheard.size()) {
        for (; unheard.size() > pictures.waiting(); unheard.pop_front())
            if (ctx.sound_manager) ctx.sound_manager->hear(unheard.front());
        clock.reset();
    }
    const auto* replay = replay_on_screen(ctx);
    if (game_state_mgr.paused() || game_state_mgr.game_over() || sim_state->game_ended() ||
        (replay && replay->finished(*sim_state)))
        return false;
    begun = clock.begin(static_cast<int>(pictures.waiting()), dropped);
    if (begun == 0) return false;
    begun_at = std::chrono::steady_clock::now();
    enough = false;
    pictures.set_match_rests(false);
    thread->start([this, &pictures, viewer = renderer.player_army()] {
        Profiler::use(&measured);
        for (int i = 0; i < begun && (i == 0 || !enough); ++i) {
            calculated.push_back(calculate_beat(ctx, pictures, viewer));
            if (calculated.back().last) break;
        }
    });
    return true;
}

/// The match is about to go, or the program: nobody hears any more of what is calculated.
void FrameLoop::rest() {
    if (!thread) return;
    enough = true;
    if (!thread->wait_for(std::chrono::seconds(1))) {
        spdlog::warn("A beat of the match is still being calculated. The program waits {} s for it.", kLongestBeat.count());
        if (!thread->wait_for(kLongestBeat)) {
            // A script that never comes back. Nobody else can end it, and the match is its own.
            spdlog::error("It has not come to its end, so the program ends without it.");
            spdlog::shutdown();
            std::_Exit(1);
        }
    }
    calculated.clear();
    unheard.clear();
}

/// How far the match has come since this was last asked, in its own seconds (exe 0x007adc30).
double FrameLoop::match_time_passed() {
    const double before = match_time;
    const u32 tick = beside ? renderer.drawn_tick() : sim_state ? sim_state->tick_count() : 0;
    match_time = sim_state ? tick * sim::SimState::SECONDS_PER_TICK + (beside ? clock.owed() : sim_accumulator) : 0.0;
    return std::max(match_time - before, 0.0); // less than nothing when a new one has begun
}

/// The ear is above the point that the camera looks at, by its zoom (exe
/// 0x008b15a9). So everything gets quieter as the camera goes up.
void FrameLoop::place_ear() {
    if (sim_state && ctx.sound_manager) {
        auto& cam = renderer.camera();
        osc::sim::Vector3 lp{cam.target_x(), cam.target_y() + cam.distance(),
                             cam.target_z()};
        const auto v = cam.view();
        ctx.sound_manager->set_listener_position(
            lp, cam.distance(), {v[0], v[4], v[8]}, {-v[2], -v[6], -v[10]});
        const osc::renderer::Frustum shown(cam.view_proj(
            static_cast<osc::f32>(renderer.width()) /
            static_cast<osc::f32>(std::max(renderer.height(), 1u))));
        ctx.sound_manager->set_view(
            [shown](const osc::sim::Vector3& at, osc::f32 radius) {
                return shown.is_sphere_visible(at.x, at.y, at.z, radius);
            });
    }
}

void FrameLoop::update_title(double dt, size_t selected) {
    title_update_timer += dt;
    if (title_update_timer >= 0.25) {
        title_update_timer = 0.0;
        char title[256];
        if (sim_state) {
            const char* status_str =
                game_state_mgr.game_over() ? "GAME OVER " :
                game_state_mgr.paused() ? "PAUSED " : "";
            std::snprintf(title, sizeof(title),
                "OpenSupcom | %s%.1fx | T:%u (%.1fs) | %zu entities | %zu sel | %.0f FPS",
                status_str,
                std::pow(10.0, game_state_mgr.kept_speed() / 10.0),
                sim_state->tick_count(),
                sim_state->game_time(),
                sim_state->entity_registry().count(),
                selected,
                display_fps);
        } else {
            std::snprintf(title, sizeof(title),
                "OpenSupcom | Lobby | %.0f FPS", display_fps);
        }
        renderer.set_window_title(title);
    }
}

/// --profile: every 10 s, because one number for a whole match would not show when
/// it was slow.
void FrameLoop::report_profile(double dt) {
    static osc::f64 profile_report_timer = 0;
    profile_report_timer += dt;
    if (profile_report_timer >= 10.0) {
        profile_report_timer = 0;
        // With how many units are selected, to compare. There is no simulation in
        // the menu.
        spdlog::info("--- profile snapshot: {} unit(s) "
                     "selected, {} entities ---",
                     input_handler.selected().size(),
                     sim_state
                         ? sim_state->entity_registry().count()
                         : 0u);
        osc::diagnostics::report_profile();
    }
}

/// How many ticks, beats and frames there were. The test of the beat reads this line:
/// `beats` has to be `sim_ticks + paused_beats`.
void FrameLoop::log_cadence(long frame_index, std::chrono::steady_clock::time_point begin) const {
    const double wall = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - begin).count();
    spdlog::info(
        "[beatcadence] frames={} sim_ticks={} beats={} paused_beats={} "
        "wall={:.3f}s -> {:.2f} frames/s, {:.2f} beats/s, "
        "{:.2f} ticks/s",
        frame_index, sim_ticks, beats, paused_beat_count,
        wall,
        wall > 0.0 ? static_cast<double>(frame_index) / wall : 0.0,
        wall > 0.0 ? static_cast<double>(beats) / wall : 0.0,
        wall > 0.0 ? static_cast<double>(sim_ticks) / wall : 0.0);
}

/// For the match that was on the screen, once, and then the count begins anew.
void FrameLoop::log_frames() {
    const auto say = [](const char* when, FrameLengths& lengths) {
        const auto f = lengths.figures();
        lengths = {};
        if (f.frames == 0) return;
        spdlog::info("[frames] {}: {} in {:.1f} s, {:.1f} a second; middle {:.2f} ms, slowest 1 % {:.2f} ms, "
                     "slowest 0.1 % {:.2f} ms, longest {:.2f} ms; over 33 ms {}, over 50 ms {}, over 100 ms {}",
                     when, f.frames, f.seconds, f.seconds > 0 ? static_cast<double>(f.frames) / f.seconds : 0.0,
                     f.middle, f.slowest_hundredth, f.slowest_thousandth, f.longest, f.over[0], f.over[1], f.over[2]);
    };
    say("playing", playing);
    say("paused", standing);
    if (const auto was = std::exchange(beside_the_drawing, {}); was.beats > 0)
        spdlog::info("[beside] {} beats were calculated beside the drawing, and {} frames drawn meanwhile. In {} the "
                     "next beat was not ready", was.beats, was.frames, was.still);
    frame_of = nullptr;
}

/// A frame of the loading screen. No beat, for there is no simulation yet.
static void pump_ui_frame_no_beat(
    osc::lua::LuaState& ui_lua_state,
    osc::sim::ThreadManager& ui_thread_manager,
    osc::u32& ui_frame_counter) {
    ui_frame_counter++;
    ui_thread_manager.resume_all(ui_frame_counter);
}

} // namespace

bool run_windowed_session(const osc::BootContext& ctx,
                          osc::renderer::Renderer* boot_renderer,
                          std::unique_ptr<osc::lua::SmokeTestHarness>& instrument_harness,
                          const osc::cli::CommandLine& args,
                          bool no_decals,
                          bool profile_enabled,
                          const MatchWay& way) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    auto& ui_lua_state = ctx.ui_lua_state;
    auto& vfs = ctx.vfs;
    auto& ui_frame_count = ctx.ui_frame_count;
    auto& ui_registry = ctx.ui_registry;
    auto& ui_thread_manager = ctx.ui_thread_manager;

    // The one that has shown the loading screen.
    osc::renderer::Renderer& renderer = *boot_renderer;
    {
        // Or blueprints that are loaded later would draw the loading screen over the game.
        osc::lua::set_blueprint_progress_hook(nullptr);

        // The interface is laid out in points and scaled up when it is drawn. The mouse has to
        // be in the same units.
        {
            osc::ui::set_root_frame_size(ui_lua_state.raw(), renderer.ui_width(),
                                         renderer.ui_height());
            spdlog::info("UI root frame matched to logical size {}x{}",
                         renderer.ui_width(), renderer.ui_height());
        }

        const bool capturing = args.has("--capture-frames");
        osc::diagnostics::prepare_capture(ctx, args);

        // With a match only.
        if (sim_state) {
            renderer.build_scene(std::make_unique<osc::picture::PictureSource>(*sim_state), &vfs, ui_lua_state.raw(),
                                 &ctx.ui_store);
        }

        // For the scripts' views.
        {
            lua_State* uL = ui_lua_state.raw();
            lua_pushstring(uL, "__osc_renderer");
            lua_pushlightuserdata(uL, &renderer);
            lua_rawset(uL, LUA_REGISTRYINDEX);
        }

        // Without a match nobody else has done it.
        if (!sim_state) {
            renderer.init_ui_caches(&vfs);
        }

        osc::diagnostics::CaptureMapPaint capture_map_paint(ctx, args);
        osc::diagnostics::open_capture_dialog(ctx, args);

        osc::ui::InputHandler input_handler;
        osc::diagnostics::FormationCapture formation_capture(capturing,
            sim_state.get(), sim_lua_state->raw(), renderer,
            args.text("--capture-formation-drag"),
            args.integer("--capture-formation-scale", 2),
            args.number("--camera-x", 128.0),
            args.number("--camera-z", 128.0));
        input_handler.set_player_army(0);
        renderer.set_player_army(0);
        {
            lua_State* uL = ui_lua_state.raw();
            lua_pushstring(uL, "__osc_input_handler");
            lua_pushlightuserdata(uL, &input_handler);
            lua_rawset(uL, LUA_REGISTRYINDEX);
            // For DebugGetSelection.
            lua_State* sL = sim_lua_state->raw();
            lua_pushstring(sL, "__osc_input_handler");
            lua_pushlightuserdata(sL, &input_handler);
            lua_rawset(sL, LUA_REGISTRYINDEX);
        }

        osc::lua::FactoryQueueDisplay factory_queue;
        {
            lua_State* uL = ui_lua_state.raw();
            lua_pushstring(uL, "__osc_factory_queue");
            lua_pushlightuserdata(uL, &factory_queue);
            lua_rawset(uL, LUA_REGISTRYINDEX);
        }
        // OnQueueChanged for the panel of a factory, when its list has changed since the last
        // time.
        osc::u32 queue_watch_fid = 0;
        std::vector<osc::sim::BuildQueueEntry> queue_watch_rows;

        osc::sim::SimCallbackQueue sim_callback_queue;
        {
            lua_State* uL = ui_lua_state.raw();
            lua_pushstring(uL, "__osc_sim_callback_queue");
            lua_pushlightuserdata(uL, &sim_callback_queue);
            lua_rawset(uL, LUA_REGISTRYINDEX);
        }

        // 0 until the mouse is on something.
        {
            lua_State* uL = ui_lua_state.raw();
            lua_pushstring(uL, "__osc_hover_entity_id");
            lua_pushnumber(uL, 0);
            lua_rawset(uL, LUA_REGISTRYINDEX);
        }

        // On unless --no-fow says otherwise.
        renderer.set_fog_enabled(ctx.fog_on);
        if (no_decals) renderer.set_decals_enabled(false);
        // The test of what comes into view while it moves reads textures as a player's game does.
        renderer.texture_cache().wait_for_files(args.has("--capture-frames") &&
                                                !std::getenv("OSC_STAGE_READ_AHEAD"));
        if (args.has("--no-water"))
            renderer.set_water_enabled(false);

        FrameLoop loop{ctx, renderer, input_handler};
        loop.sent = &sim_callback_queue;
        if (way.on && (!capturing || way.also_for_pictures)) {
            loop.clock = {osc::sim::SimState::SECONDS_PER_TICK, way.begin_later};
            loop.thread = std::make_unique<osc::MatchThread>();
            spdlog::info("The match is calculated beside the drawing, each beat {:.0f} ms after the one before is "
                         "shown", way.begin_later * 1000);
        }
        auto& prev_selection = loop.prev_selection;
        auto prev_time = std::chrono::steady_clock::now();

        osc::diagnostics::PictureSeries pictures(ctx, renderer, args);
        osc::diagnostics::CaptureCamera capture_camera(ctx, renderer, args);
        long frame_index = 0;
        long staged = 0; ///< the next frame for stage_ui_lua_once
        const auto loop_wall_t0 = std::chrono::steady_clock::now();
        osc::diagnostics::ProfileStops profile_stops(ctx);
        pictures.open(args);

        // --lan-window-host and --lan-window-join: the connection is made first, and the loop
        // does the rest.
        const bool capture_lobby_launch =
            args.has("--capture-lobby-launch");
        {
            const auto lport =
                static_cast<osc::u16>(args.integer("--mp-port", 47624));
            if (args.has("--lan-window-host")) {
                osc::lua::mp_begin_host(lport);
            }
            std::string lwj = args.text("--lan-window-join");
            if (!lwj.empty()) osc::lua::mp_begin_join(lwj, lport);
        }

        const osc::MatchView match_view{
            &renderer, &input_handler,
            // No beat while loading.
            [&] {
                pump_ui_frame_no_beat(ui_lua_state, ui_thread_manager, ui_frame_count);
                renderer.render_ui_only(ui_lua_state.raw(), &ui_registry);
            },
            [&](osc::lua::LuaState& sim) { // --instrument
                if (!instrument_harness) return;
                instrument_harness->install_panic_handler(sim.raw());
                instrument_harness->install_global_interceptor(sim.raw());
                instrument_harness->install_all_method_interceptors(sim.raw());
            }};

        /// What a frame does with the match when its scripts have run: above all what they have asked for.
        enum class Served { Nothing, OtherMatch, Leave };
        const auto serve = [&](double dt) {
            loop.update_title(dt, renderer.ui_dispatch().shown_selected(input_handler.selected()).size());

            lua_State* uiL = ui_lua_state.raw();
            lua_pushstring(uiL, "__osc_exit_requested");
            lua_rawget(uiL, LUA_REGISTRYINDEX);
            const bool leave = lua_toboolean(uiL, -1);
            lua_pop(uiL, 1);
            if (leave) return Served::Leave;

            if (osc::serve_menu_corner(ctx)) {
                osc::ask_for_setup(ctx, args);
                return Served::Leave;
            }

            osc::serve_score_corner(ctx);
            osc::serve_lan_lobby(ctx);

            // The lobby's launch, RestartSession(), a LAN host's. And ExitGame(): the score screen's
            // Continue, the menu's End Game.
            bool other = osc::serve_launch_request(ctx, match_view);
            if (other) loop.begin_match();
            if (osc::serve_exit_request(ctx, &renderer, &input_handler)) {
                loop.begin_match();
                other = true;
            }
            return other ? Served::OtherMatch : Served::Nothing;
        };

        osc::lua::set_replay_opener([&](const std::string& file) { return osc::ask_for_replay(ctx, file); });
        while (!renderer.should_close() && !renderer.device_lost()) {
            osc::Profiler::instance().begin_frame();
            osc::FrameMeter::next_frame();
            auto now = std::chrono::steady_clock::now();
            double dt = std::chrono::duration<double>(now - prev_time).count();
            prev_time = now;
            if (loop.frame_of) loop.frame_of->add(dt * 1000);
            // Not more than that, or it would never catch up.
            if (dt > 0.25) dt = 0.25;

            // With pictures every frame is 1/60 s, so that frame N is always the same tick and
            // the same animation. Otherwise the clock counts. The interface's clock is fixed
            // with it.
            loop.choose_way();
            // Until the match has come to a stop it is waited for, or the frames would be counted without it.
            if (loop.beside && pictures.wanted() &&
                profile_stops.ahead(pictures.next(), frame_index, renderer.drawn_tick()))
                loop.thread->wait();
            const bool on_the_way = pictures.wanted() && osc::MatchThread::match_rests() &&
                profile_stops.on_the_way(pictures.next(), frame_index);
            loop.clock_pinned = pictures.wanted();
            if (pictures.wanted()) {
                dt = on_the_way ? osc::sim::SimState::SECONDS_PER_TICK : 1.0 / 60.0;
                osc::core::pin_app_clock(dt);
                osc::core::app_clock_next_frame();
            }

            osc::EngineFrameTime::instance().next(static_cast<osc::f32>(dt));
            loop.count_frame(dt);

            if (capture_lobby_launch && frame_index == 120) osc::diagnostics::click_launch(ctx);
            static const char* const close_at = std::getenv("OSC_STAGE_CLOSE_AT"); // for a test, by its frame
            if (close_at && frame_index == std::atol(close_at)) renderer.ask_to_close();

            // With the match beside the drawing the frame waits first for its image, which is most of
            // its time, and then asks whether the beat is over.
            bool rests = true;
            if (loop.beside) {
                renderer.poll_events(dt);
                if (!on_the_way) renderer.wait_for_image();
                rests = loop.take_in_beats();
                // What was asked for in a frame that had let go of the match before its end.
                if (rests && std::exchange(loop.went_on, false)) {
                    const auto served = serve(dt);
                    if (served == Served::Leave) break;
                    if (profile_enabled) loop.report_profile(dt);
                    if (served == Served::OtherMatch) {
                        osc::Profiler::instance().end_frame();
                        continue;
                    }
                }
            }

            // Everything up to the drawing asks the match or runs the interface's scripts, which do.
            if (!rests) {
                loop.advance_beside(dt, false);
                renderer.move_camera(dt, loop.match_time_passed());
                loop.place_ear();
                if (ctx.sound_manager) ctx.sound_manager->frame(static_cast<osc::f32>(dt));
            } else {
                // OSC_STAGE_UI_LUA at frame OSC_STAGE_UI_FRAME, see lobby_gates.hpp.
                for (staged = std::min(staged, frame_index); staged <= frame_index; ++staged)
                    osc::diagnostics::stage_ui_lua_once(ui_lua_state, staged);

                // No keys are asked for here: the game's key map has them all.

                loop.announce_end();

                loop.hand_over_orders();
                if (loop.beside) loop.advance_beside(dt, true);
                else loop.advance_match(dt);

                osc::log_memory_while_playing(ctx, &renderer);

                loop.hand_over_orders();

                if (sim_state) loop.drop_dead_selection();

                // The scripts call OnFirstUpdate themselves, with the first frame.

                if (!loop.beside) renderer.poll_events(dt);
                renderer.move_camera(dt, loop.match_time_passed());
                osc::ui::follow_window_size(ui_lua_state.raw(), renderer.ui_width(),
                                            renderer.ui_height());

                osc::lua::deliver_chat(ui_lua_state.raw());

                // Resume UI coroutines
                ++ui_frame_count;
                {
                    PROFILE_ZONE("Frame::ui_threads");
                    ui_thread_manager.resume_all(ui_frame_count);
                }

                // The view is made by those threads, so FAF's shapes can be drawn from now on.
                capture_map_paint.stage();

                // Player input: selection + commands
                if (sim_state) {
                    PROFILE_ZONE("Frame::input");
                    input_handler.prune_hidden_selection(*sim_state);
                    renderer.set_player_army(input_handler.player_army());
                }

                const bool refresh = sim_state && input_handler.take_selection_refresh(*sim_state, prev_selection);
                osc::ui::announce_selection(ui_lua_state.raw(),
                                            input_handler.selected(), refresh,
                                            prev_selection);

                // When the list of the factory on show has changed.
                if (sim_state) {
                    osc::lua::dispatch_queue_changed(
                        ui_lua_state.raw(), *sim_state, factory_queue,
                        queue_watch_fid, queue_watch_rows);
                }

                if (sim_state && ctx.sound_manager) ctx.sound_manager->hear(sim_state->take_sounds());
                loop.place_ear();
                if (ctx.sound_manager) ctx.sound_manager->frame(static_cast<osc::f32>(dt));

                pictures.probe_voices(frame_index);

                // The building that is about to be placed follows the mode of the interface.
                if (sim_state)
                    osc::ui::sync_build_ghost(ui_lua_state.raw());

                // The scripts choose the mouse cursor (OnUpdateCursor).
                {
                    PROFILE_ZONE("Frame::cursor");
                    osc::ui::update_world_view_cursors(ui_lua_state.raw(),
                                                       ui_registry);
                }

                capture_camera.pan(frame_index);
                formation_capture.step(frame_index, renderer, ui_lua_state.raw(), input_handler);
                if (sim_state && !on_the_way)
                    profile_stops.look(pictures.next(), frame_index, renderer.player_army(),
                                       renderer.camera());
            }

            // The rest of the drawing goes by its picture alone. For pictures of tests the match rests.
            const auto let_go = [&] {
                if (!pictures.wanted() || (capture_camera.placed() && !pictures.asks_the_match(frame_index + 1)))
                    loop.went_on = loop.begin_beats();
            };
            const auto& sel = renderer.ui_dispatch().shown_selected(
                input_handler.selected());
            if (on_the_way) {
                // OSC_PROFILE_STOPS: played, not drawn.
            } else if (sim_state) {
                // How far between two ticks, from the same clock that drives the ticks. With
                // pictures it is always the same.
                const auto sim_blend_fraction = static_cast<osc::f32>(
                    loop.beside ? loop.clock.share()
                                : std::clamp(loop.sim_accumulator / osc::sim::SimState::SECONDS_PER_TICK,
                                             0.0, 1.0));
                renderer.render(ui_lua_state.raw(),
                                &ui_registry,
                                sel.empty() ? nullptr : &sel,
                                sim_blend_fraction, rests, let_go);
            } else {
                renderer.render_ui_only(ui_lua_state.raw(), &ui_registry);
            }

            if (rests && !loop.went_on) capture_camera.place();

            // After it has been drawn, with the interface on it.
            if (!on_the_way) ++frame_index;
            if (loop.beside && pictures.asks_the_match(frame_index)) loop.thread->wait();
            pictures.take(frame_index);
            pictures.kill_subject(frame_index);
            if (pictures.all_taken()) break;
            if (!on_the_way) pictures.say_what_is_next(frame_index);

            // What the scripts have asked for, unless the match is at work again already.
            if (rests && !loop.went_on && serve(dt) == Served::Leave) break;

            osc::Profiler::instance().end_frame();

            if (rests && !loop.went_on) {
                if (profile_enabled) loop.report_profile(dt);
                loop.begin_beats();
            }
            if (loop.beside && on_the_way) loop.thread->wait();
        }
        loop.rest();

        osc::lua::set_replay_opener({});
        loop.log_cadence(frame_index, loop_wall_t0);
        loop.log_frames();

        const bool all_captured = pictures.close(frame_index);

        const bool lost = renderer.device_lost();
        if (lost) spdlog::error(kGraphicsGone); // the last error there is: the player is told it
        renderer.shutdown();
        return all_captured && !lost;
    }
}

} // namespace osc
