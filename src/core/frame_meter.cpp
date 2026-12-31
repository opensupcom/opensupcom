#include "core/frame_meter.hpp"

#include <algorithm>
#include <chrono>
#include <functional>
#include <numeric>
#include <utility>

namespace osc {
namespace {

/// Into a ring that grows to `most` and then begins again.
template <typename T>
void keep(std::vector<T>& ring, size_t& newest, size_t most, const T& value) {
    if (ring.size() < most) {
        newest = ring.size();
        ring.push_back(value);
    } else {
        newest = (newest + 1) % most;
        ring[newest] = value;
    }
}

/// From the newest back to `since`, while `fn` is told of each.
template <typename T, typename Fn>
void back_to(const std::vector<T>& ring, size_t newest, f64 since, Fn&& fn) {
    for (size_t n = 0; n < ring.size(); ++n) {
        const T& value = ring[(newest + ring.size() - n) % ring.size()];
        if (value.end < since) return;
        fn(value);
    }
}

constexpr f64 kNow = 1, kPace = 3, kLong = 10; // seconds

} // namespace

FrameMeter& FrameMeter::instance() {
    static FrameMeter meter;
    return meter;
}

EngineFrameTime& EngineFrameTime::instance() {
    static EngineFrameTime time;
    return time;
}

f64 FrameMeter::now() {
    return std::chrono::duration<f64>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void FrameMeter::show(Show what) {
    const bool was = shown_ != Show::Nothing;
    shown_ = what;
    on_ = what != Show::Nothing;
    if (on_ == was) return;
    const f64 speed = speed_;
    *this = {}; // nothing of the last time, and its memory goes back
    speed_ = speed;
    shown_ = what;
    if (!on_) return;
    frames_.reserve(MAX_FRAMES);
    ticks_.reserve(MAX_TICKS);
    sorted_.reserve(MAX_FRAMES);
}

void FrameMeter::cycle() {
    show(shown_ == Show::Nothing   ? Show::Figures
         : shown_ == Show::Figures ? Show::Chart
                                   : Show::Nothing);
}

void FrameMeter::lap_at(Part spent_on, f64 now) {
    open_.part[static_cast<size_t>(spent_on)] += static_cast<f32>((now - last_) * 1000);
    last_ = now;
}

void FrameMeter::next_frame_at(f64 now) {
    if (began_ >= 0) {
        lap_at(Part::Interface, now);
        open_.end = now;
        open_.ms = static_cast<f32>((now - began_) * 1000);
        keep(frames_, newest_, MAX_FRAMES, open_);
    }
    open_ = {};
    began_ = last_ = now;
}

void FrameMeter::ticked_at(f64 now, u64 scripts_us) {
    const f64 ms = (now - last_) * 1000;
    lap_at(Part::Game, now);
    ticked_beside_at(now, ms, scripts_us);
}

void FrameMeter::ticked_beside_at(f64 now, f64 ms, u64 scripts_us) {
    // Another match begins from nothing. The first tick only says where the count is.
    const u64 scripts = scripts_us >= scripts_us_ ? scripts_us - scripts_us_ : 0;
    scripts_us_ = scripts_us;
    if (std::exchange(scripts_known_, true))
        keep(ticks_, newest_tick_, MAX_TICKS,
             {now, static_cast<f32>(ms), static_cast<f32>(static_cast<f64>(scripts) / 1000)});
}

f64 FrameMeter::slowest_mean() {
    if (sorted_.empty()) return 0;
    const size_t slowest = std::max<size_t>(sorted_.size() / 100, 1);
    std::nth_element(sorted_.begin(), sorted_.begin() + static_cast<std::ptrdiff_t>(slowest - 1),
                     sorted_.end(), std::greater<>());
    return std::accumulate(sorted_.begin(),
                           sorted_.begin() + static_cast<std::ptrdiff_t>(slowest), 0.0) /
           static_cast<f64>(slowest);
}

FrameMeter::Figures FrameMeter::figures_at(f64 now) {
    Figures out;
    f64 frames = 0, ms = 0;
    const auto add = [&](const Frame& frame) {
        ++frames;
        ms += frame.ms;
        for (size_t i = 0; i < PARTS; ++i) out.part_ms[i] += frame.part[i];
    };
    back_to(frames_, newest_, now - kNow, add);
    if (frames == 0 && !frames_.empty()) add(frame(0)); // slower than one a second
    if (frames > 0 && ms > 0) {
        out.fps = 1000 * frames / ms;
        out.frame_ms = ms / frames;
        for (f64& part : out.part_ms) part /= frames;
    }
    sorted_.clear();
    back_to(frames_, newest_, now - kLong,
            [&](const Frame& frame) { sorted_.push_back(frame.ms); });
    out.slowest_ms = slowest_mean();
    out.chip_ms = chip_ms_.value;

    f64 ticks = 0, tick_ms = 0, scripts_ms = 0;
    sorted_.clear();
    back_to(ticks_, newest_tick_, now - kLong, [&](const Tick& tick) {
        ++ticks;
        tick_ms += tick.ms;
        scripts_ms += tick.scripts_ms;
        sorted_.push_back(tick.ms);
    });
    if (ticks > 0) out.tick_ms = tick_ms / ticks;
    if (tick_ms > 0) out.scripts = std::min(scripts_ms / tick_ms, 1.0);
    out.slowest_tick_ms = slowest_mean();
    out.asked = 10 * speed_;
    out.may_take_ms = speed_ > 0 ? 100 / speed_ : 0;
    // From tick to tick, and up to now when the next one is late.
    f64 paced = 0, first = 0, last = 0;
    back_to(ticks_, newest_tick_, now - kPace, [&](const Tick& tick) {
        if (paced++ == 0) last = tick.end;
        first = tick.end;
    });
    if (paced > 1 && speed_ > 0) {
        const f64 between = (last - first) / (paced - 1);
        const f64 late = std::max(now - last - 2 * between, 0.0);
        out.ticks_per_second = (paced - 1) / (last - first + late);
    }
    out.draws = draws_;
    out.triangles = triangles_;
    return out;
}

} // namespace osc
