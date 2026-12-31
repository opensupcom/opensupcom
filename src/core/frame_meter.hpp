#pragma once

#include "core/types.hpp"

#include <array>
#include <vector>

namespace osc {

/// What the last seconds of a match cost, for the performance overlay (ShowStats). It
/// measures only while that is shown: otherwise nothing is timed, kept or allocated, and
/// each of the places that report to it asks one flag. It hears of the simulation and
/// tells it nothing.
///
/// A frame is cut into parts without a gap: lap() says what the time since the lap
/// before it was spent on, so the parts of a frame always add up to it.
class FrameMeter {
public:
    enum class Part : u8 { Game, Interface, Scene, Waiting };
    static constexpr size_t PARTS = 4;
    enum class Show : u8 { Nothing, Figures, Chart };

    struct Frame {
        f64 end = 0; ///< seconds, on the clock of now()
        f32 ms = 0;
        std::array<f32, PARTS> part{}; ///< ms
    };

    static FrameMeter& instance();
    static bool on() { return on_; }

    Show shown() const { return shown_; }
    void show(Show what);
    /// ShowStats: `what`, or nothing if that is what is there already.
    void toggle(Show what) { show(shown_ == what ? Show::Nothing : what); }
    /// Nothing, the figures, the figures with the chart, nothing.
    void cycle();

    static void lap(Part spent_on) {
        if (on_) instance().lap_at(spent_on, now());
    }
    /// The top of the frame loop. What is left of the frame before it is the interface's.
    static void next_frame() {
        if (on_) instance().next_frame_at(now());
    }
    /// A tick of the simulation is over. It began at the last lap; `scripts_us` is what
    /// the threads of its scripts have taken since the match began.
    static void ticked(u64 scripts_us) {
        if (on_) instance().ticked_at(now(), scripts_us);
    }
    /// The same for one that took `ms` beside the frames, on a thread of its own.
    static void ticked_beside(f64 ms, u64 scripts_us) {
        if (on_) instance().ticked_beside_at(now(), ms, scripts_us);
    }

    /// While on(): how fast the game should go, 1 being ten ticks a second.
    void set_speed(f64 speed, bool paused) { speed_ = paused ? 0 : speed; }
    void drawn(u32 calls, u64 triangles) { draws_ = calls, triangles_ = triangles; }
    /// What the graphics chip was busy with a frame, a frame or two ago.
    void chip(f64 us) { chip_ms_.add(us / 1000); }

    /// The same with the time given, for tests.
    void lap_at(Part spent_on, f64 now);
    void next_frame_at(f64 now);
    void ticked_at(f64 now, u64 scripts_us);
    void ticked_beside_at(f64 now, f64 ms, u64 scripts_us);

    struct Figures {
        f64 fps = 0, frame_ms = 0;   ///< over the last second
        f64 slowest_ms = 0;          ///< the slowest 1 % of the last ten seconds, their mean
        std::array<f64, PARTS> part_ms{}; ///< over the last second; frame_ms in all
        f64 chip_ms = -1;            ///< below 0 when the chip gives no times
        f64 ticks_per_second = 0, asked = 0;
        f64 tick_ms = 0, slowest_tick_ms = 0; ///< over ten seconds, and the slowest 1 %
        f64 may_take_ms = 0;         ///< a tick at this speed; 0 while the game stands
        f64 scripts = 0;             ///< of tick_ms, 0 to 1
        u32 draws = 0;
        u64 triangles = 0;
    };
    Figures figures_at(f64 now);
    Figures figures() { return figures_at(now()); }

    size_t frames() const { return frames_.size(); }
    /// The n-th last one that is over; 0 is the last.
    const Frame& frame(size_t n) const {
        return frames_[(newest_ + frames_.size() - n) % frames_.size()];
    }

    /// Seconds on a clock that only goes on.
    static f64 now();

private:
    /// Ten seconds at 400 frames a second, and ticks at the highest speed there is.
    static constexpr size_t MAX_FRAMES = 4096, MAX_TICKS = 1024;
    struct Tick {
        f64 end = 0;
        f32 ms = 0, scripts_ms = 0;
    };
    /// Smoothed over about a second at 60 frames.
    struct Mean {
        f64 value = -1;
        void add(f64 x) { value = value < 0 ? x : value + (x - value) / 30; }
    };

    static inline bool on_ = false;
    Show shown_ = Show::Nothing;
    std::vector<Frame> frames_; // a ring once it is full, as is the next
    size_t newest_ = 0;
    std::vector<Tick> ticks_;
    size_t newest_tick_ = 0;
    std::vector<f32> sorted_;
    Frame open_;
    f64 began_ = -1; // the frame that is open, or -1
    f64 last_ = 0;   // the last lap
    u64 scripts_us_ = 0;
    bool scripts_known_ = false;
    f64 speed_ = 1;
    u32 draws_ = 0;
    u64 triangles_ = 0;
    Mean chip_ms_;

    f64 slowest_mean();
};

/// Frame_Time and Frame_FPS of the engine statistics that scripts read: each frame counts a
/// tenth, what was there nine (exe 0x007ffe60).
struct EngineFrameTime {
    f32 seconds = 0;
    void next(f32 dt) { seconds = seconds * 0.9f + dt * 0.1f; }
    static EngineFrameTime& instance();
};

} // namespace osc
