#pragma once

#include "core/types.hpp"

#include <spdlog/spdlog.h>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#if defined(__APPLE__)
extern "C" int thread_selfcounts(int kind, void* out, unsigned long bytes)
    __attribute__((weak_import));
#endif

namespace osc {

/// What a zone counts. Time says how long a player waits; on a machine that others use
/// too it says little about the program: the same tick took 19 ms and 24. How many
/// instructions a zone needs is the same to a part in a hundred whatever runs beside it,
/// and the cycles say how much of the rest is waiting for memory.
enum class ProfileUnit : u8 { Microseconds, Instructions, Cycles };

/// How often something happened in a frame. The zones say where the time went, and this may say
/// why.
struct ProfileCounter {
    const char* name = "";
    u64 last = 0;     // this frame
    f64 avg = 0;      // rolling mean over the window
    u64 max = 0;      // worst frame in the window
    u64 total = 0;    // since start
};

/// Over the last frames.
struct ProfileZoneStats {
    const char* name = "";
    f64 last_us = 0;        // most recent sample (microseconds)
    f64 avg_us = 0;         // rolling average
    f64 min_us = 1e12;      // min over window
    f64 max_us = 0;         // max over window
    f64 self_us = 0;        // most recent sample, without the zones inside it
    u32 call_count = 0;     // calls this frame
    u32 depth = 0;          // nesting depth (for display indentation)
};

/// Times named parts of the frame.
///   Profiler::instance().begin_frame();
///   { PROFILE_ZONE("Sim"); ... }
///   { PROFILE_ZONE("Render"); ... }
///   Profiler::instance().end_frame();
///
/// The frames are the main thread's. Another thread writes into a Track of its own, and what is in it
/// comes to a frame with take_over().
class Profiler {
    struct StackEntry {
        u32 zone;
        f64 start;
        u32 depth;
        f64 inside_us; // of the zones that were opened and closed inside
    };

    struct FrameZone {
        f64 elapsed_us = 0;
        f64 inside_us = 0;
        u32 call_count = 0;
        u32 depth = 0;
    };

    static constexpr u32 MAX_STACK = 16;

public:
    static constexpr u32 HISTORY_SIZE = 120;  // ~2 seconds at 60fps
    static constexpr u32 MAX_ZONES = 160;

    /// What one thread has measured and no frame has yet.
    class Track {
        friend class Profiler;
        u32 depth = 0;
        u32 stack_depth = 0;
        StackEntry stack[MAX_STACK] = {};
        FrameZone zones[MAX_ZONES] = {}; // by the zone's number
        u64 counts[MAX_ZONES] = {};      // by the counter's
        u32 tick = 0;
    };

    /// The calling thread writes into this one from now on; null is the main thread's own.
    static void use(Track* track) { track_ = track; }

    /// Everything in `track` belongs to this frame, and it is empty again. On the main thread, while
    /// nobody writes into it.
    void take_over(Track& track) {
        for (u32 i = 0; i < persistent_zone_count_; ++i) {
            const auto& from = track.zones[i];
            if (from.call_count == 0) continue;
            auto& z = main_.zones[i];
            if (z.call_count == 0) z.depth = from.depth;
            z.elapsed_us += from.elapsed_us;
            z.inside_us += from.inside_us;
            z.call_count += from.call_count;
        }
        for (u32 i = 0; i < counter_count_; ++i) main_.counts[i] += track.counts[i];
        if (track.tick != 0) main_.tick = track.tick;
        track = {};
    }

    static Profiler& instance() {
        static Profiler s_instance;
        return s_instance;
    }

    ~Profiler() {
        if (rows_) std::fclose(rows_);
    }

    void set_enabled(bool e) { on_ = e; }
    bool enabled() const { return on(); }
    /// What a zone asks when nothing is measured: one load and one branch.
    static bool on() { return on_.load(std::memory_order_relaxed); }

    /// Before the first zone. The thread's instructions or cycles, in thousands, stand
    /// where the microseconds do. False where the system does not count them, or will not.
    bool set_unit(ProfileUnit unit) {
#if defined(__APPLE__)
        if (unit != ProfileUnit::Microseconds) {
            u64 counts[2] = {};
            if (!thread_selfcounts || thread_selfcounts(1, counts, sizeof counts) != 0 ||
                counts[0] == 0 || counts[1] == 0)
                return false;
        }
        unit_ = unit;
        return true;
#else
        return unit == ProfileUnit::Microseconds;
#endif
    }

    /// Write every frame to `path` as well, for tools/profile_game.py: medians and
    /// percentiles need the frames themselves, and the window here is 120 long.
    ///   Z <zone> <depth> <name>    a zone, the first time it runs
    ///   N <counter> <name>         a counter, likewise
    ///   F <tick> <us> <zone>:<us>:<us without the zones inside>:<calls> ... <counter>=<n> ...
    bool record_rows(const char* path) {
        if (rows_) std::fclose(rows_);
        rows_ = std::fopen(path, "w");
        rows_zones_ = rows_counters_ = 0;
        return rows_ != nullptr;
    }
    void set_tick(u32 tick) { mine().tick = tick; }

    /// At the beginning of each frame.
    void begin_frame() {
        if (!on()) return;
        for (u32 i = 0; i < persistent_zone_count_; ++i) main_.zones[i] = {};
        main_.depth = 0;
    }

    /// At its end.
    void end_frame() {
        if (!on()) return;
        frame_count_++;

        auto frame_end = clock::now();
        if (frame_start_valid_) {
            f64 frame_us = to_us(frame_end - frame_start_);
            frame_time_history_[history_index_] = frame_us;
        }
        frame_start_ = frame_end;
        frame_start_valid_ = true;
        if (rows_) write_row(frame_time_history_[history_index_]);

        // A zone that did not run has no sample.
        for (u32 i = 0; i < persistent_zone_count_; ++i) {
            const auto& sample = main_.zones[i];
            const bool ran = sample.call_count > 0;
            auto& zone = zones_[i];
            if (ran) zone.depth = sample.depth;
            zone.last_us = sample.elapsed_us;
            zone.self_us = sample.elapsed_us - sample.inside_us;
            zone.call_count = sample.call_count;

            auto& hist = zone_history_[i];
            hist[history_index_] = ran ? sample.elapsed_us : -1.0;

            // Over the window.
            f64 sum = 0, mn = 1e12, mx = 0;
            u32 valid_count = 0;
            u32 window = std::min(frame_count_, HISTORY_SIZE);
            for (u32 j = 0; j < window; ++j) {
                u32 hi = (history_index_ + HISTORY_SIZE - j) % HISTORY_SIZE;
                f64 v = hist[hi];
                if (v >= 0) {
                    sum += v;
                    mn = std::min(mn, v);
                    mx = std::max(mx, v);
                    valid_count++;
                }
            }
            zone.avg_us = valid_count > 0 ? sum / valid_count : 0;
            zone.min_us = valid_count > 0 ? mn : 0;
            zone.max_us = mx;
        }

        // And for the next frame from 0.
        for (u32 i = 0; i < counter_count_; ++i) {
            auto& c = counters_[i];
            c.last = main_.counts[i];
            c.total += main_.counts[i];
            counter_history_[i][history_index_] = main_.counts[i];
            u64 sum = 0, mx = 0;
            const u32 window = std::min(frame_count_, HISTORY_SIZE);
            for (u32 j = 0; j < window; ++j) {
                u32 hi = (history_index_ + HISTORY_SIZE - j) % HISTORY_SIZE;
                sum += counter_history_[i][hi];
                mx = std::max(mx, counter_history_[i][hi]);
            }
            c.avg = window ? static_cast<f64>(sum) / window : 0;
            c.max = mx;
            main_.counts[i] = 0;
        }

        // A frame that took more than twice the median is logged with all its counters.
        if (frame_start_valid_ && frame_count_ > HISTORY_SIZE / 4) {
            f64 p50 = 0, p95 = 0, p99 = 0, mx = 0;
            frame_percentiles(p50, p95, p99, mx);
            const f64 this_frame = frame_time_history_[history_index_];
            if (p50 > 0 && this_frame > 2.0 * p50 && this_frame > 8000.0) {
                std::string zones;
                for (u32 i = 0; i < persistent_zone_count_; ++i) {
                    if (zones_[i].last_us < this_frame * 0.05) continue;
                    if (!zones.empty()) zones += ", ";
                    zones += fmt::format("{}={:.1f}ms", zones_[i].name,
                                         zones_[i].last_us / 1000.0);
                }
                std::string cnts;
                for (u32 i = 0; i < counter_count_; ++i) {
                    if (counters_[i].last == 0) continue;
                    if (!cnts.empty()) cnts += ", ";
                    cnts += fmt::format("{}={}", counters_[i].name,
                                        counters_[i].last);
                }
                spdlog::warn("[HITCH] {:.1f}ms frame ({:.1f}x median) | {} | {}",
                             this_frame / 1000.0, this_frame / p50,
                             zones.empty() ? "no dominant zone" : zones,
                             cnts.empty() ? "no counters" : cnts);
            }
        }

        history_index_ = (history_index_ + 1) % HISTORY_SIZE;
    }

    /// Start timing a named zone (typically called via PROFILE_ZONE macro).
    /// `slot` is where the caller keeps the zone's number; 0 is "not known yet".
    /// The track it is on, for pop_zone(). Null when it could not be opened: then there is nothing to end.
    Track* push_zone(const char* name, std::atomic<u32>& slot) {
        Track& t = mine();
        if (t.stack_depth >= MAX_STACK) return nullptr;
        u32 number = slot.load(std::memory_order_relaxed);
        if (number == 0) {
            number = find_or_create_zone(name);
            slot.store(number, std::memory_order_relaxed);
        }
        if (number == 0) return nullptr;
        t.stack[t.stack_depth++] = {number - 1, now(), t.depth, 0};
        t.depth++;
        return &t;
    }

    /// Ends the zone that is running.
    void pop_zone(Track& t) {
        if (t.stack_depth == 0) return;
        const auto& entry = t.stack[--t.stack_depth];
        const f64 elapsed = now() - entry.start;
        t.depth = entry.depth;
        if (t.stack_depth > 0) t.stack[t.stack_depth - 1].inside_us += elapsed;
        add_to(t, entry.zone, elapsed, entry.inside_us, entry.depth);
    }

    /// A time that was measured elsewhere, by the GPU's clock for one.
    void add_sample(const char* name, f64 us) {
        if (!on()) return;
        if (const u32 slot = find_or_create_zone(name)) add_to(mine(), slot - 1, us, 0, 0);
    }

    const ProfileZoneStats* zone_stats() const { return zones_; }
    u32 zone_count() const { return persistent_zone_count_; }

    const f64* frame_time_history() const { return frame_time_history_; }
    u32 history_index() const { return history_index_; }
    u32 frame_count() const { return frame_count_; }

    /// Costs next to nothing when nothing is measured.
    void count(const char* name, u64 n = 1) {
        if (!on() || n == 0) return;
        if (const u32 number = find_or_create_counter(name)) mine().counts[number - 1] += n;
    }

    const ProfileCounter* counter_stats() const { return counters_; }
    u32 counter_count() const { return counter_count_; }

    /// In microseconds. Not the mean, which would not tell a slow game from one that stalls now
    /// and then.
    void frame_percentiles(f64& p50, f64& p95, f64& p99, f64& mx) const {
        p50 = p95 = p99 = mx = 0;
        const u32 window = std::min(frame_count_, HISTORY_SIZE);
        if (window == 0) return;
        std::vector<f64> v;
        v.reserve(window);
        for (u32 i = 0; i < window; ++i) {
            u32 hi = (history_index_ + HISTORY_SIZE - 1 - i) % HISTORY_SIZE;
            if (frame_time_history_[hi] > 0) v.push_back(frame_time_history_[hi]);
        }
        if (v.empty()) return;
        std::sort(v.begin(), v.end());
        auto pick = [&](f64 q) {
            return v[std::min(v.size() - 1,
                              static_cast<size_t>(q * (v.size() - 1)))];
        };
        p50 = pick(0.50); p95 = pick(0.95); p99 = pick(0.99);
        mx = v.back();
    }

    f64 avg_frame_time_us() const {
        u32 window = std::min(frame_count_, HISTORY_SIZE);
        if (window == 0) return 0;
        f64 sum = 0;
        for (u32 i = 0; i < window; ++i) {
            u32 hi = (history_index_ + HISTORY_SIZE - 1 - i) % HISTORY_SIZE;
            sum += frame_time_history_[hi];
        }
        return sum / window;
    }

    void log_summary() const {
        if (persistent_zone_count_ == 0) return;

        f64 p50 = 0, p95 = 0, p99 = 0, mx = 0;
        frame_percentiles(p50, p95, p99, mx);
        spdlog::info("=== Performance Profile ===");
        // p50 is what a player sees as the frame rate, p99 and the largest are the stalls.
        spdlog::info("  frame p50 {:.1f}ms ({:.0f} FPS) | p95 {:.1f} | p99 {:.1f}"
                     " | max {:.1f}ms",
                     p50 / 1000.0, p50 > 0 ? 1e6 / p50 : 0,
                     p95 / 1000.0, p99 / 1000.0, mx / 1000.0);
        spdlog::info("  {:<28s} {:>9s} {:>9s} {:>9s} {:>6s}",
                     "Zone", "last", "avg", "max", "%p50");
        for (u32 i = 0; i < persistent_zone_count_; ++i) {
            auto& z = zones_[i];
            std::string indent(z.depth * 2, ' ');
            spdlog::info("  {:<28s} {:>7.2f}ms {:>7.2f}ms {:>7.2f}ms {:>5.1f}%",
                         indent + z.name, z.last_us / 1000.0,
                         z.avg_us / 1000.0, z.max_us / 1000.0,
                         p50 > 0 ? 100.0 * z.avg_us / p50 : 0.0);
        }
        if (counter_count_ > 0) {
            spdlog::info("  {:<28s} {:>9s} {:>9s} {:>9s}",
                         "Per-frame counter", "last", "avg", "max");
            for (u32 i = 0; i < counter_count_; ++i) {
                auto& c = counters_[i];
                if (c.total == 0) continue;
                spdlog::info("  {:<28s} {:>9d} {:>9.1f} {:>9d}",
                             c.name, c.last, c.avg, c.max);
            }
        }
        spdlog::info("===========================");
    }

private:
    using clock = std::chrono::high_resolution_clock;
    using time_point = clock::time_point;

    static f64 to_us(std::chrono::high_resolution_clock::duration d) {
        return std::chrono::duration<f64, std::micro>(d).count();
    }

    /// Microseconds, or thousands of what is counted.
    f64 now() const {
#if defined(__APPLE__)
        if (unit_ != ProfileUnit::Microseconds) {
            u64 counts[2] = {}; // THSC_CPI: instructions, cycles
            thread_selfcounts(1, counts, sizeof counts);
            return static_cast<f64>(counts[unit_ == ProfileUnit::Cycles]) / 1000.0;
        }
#endif
        return to_us(clock::now() - since_);
    }

    static inline std::atomic<bool> on_ = false;
    ProfileUnit unit_ = ProfileUnit::Microseconds;
    clock::time_point since_ = clock::now();

    Track main_;
    static inline thread_local Track* track_ = nullptr;
    Track& mine() { return track_ ? *track_ : main_; }

    // Any thread may name a new zone or counter. The row is complete before the number goes up.
    std::mutex naming_;
    ProfileZoneStats zones_[MAX_ZONES] = {};
    std::atomic<u32> persistent_zone_count_ = 0;

    ProfileCounter counters_[MAX_ZONES] = {};
    std::array<u64, HISTORY_SIZE> counter_history_[MAX_ZONES] = {};
    std::atomic<u32> counter_count_ = 0;

    std::array<f64, HISTORY_SIZE> zone_history_[MAX_ZONES] = {};
    f64 frame_time_history_[HISTORY_SIZE] = {};
    u32 history_index_ = 0;
    u32 frame_count_ = 0;

    time_point frame_start_;
    bool frame_start_valid_ = false;

    std::FILE* rows_ = nullptr;
    u32 rows_zones_ = 0;    // of zones_, how many the file knows
    u32 rows_counters_ = 0; // of counters_

    static void add_to(Track& track, u32 zone, f64 elapsed, f64 inside, u32 depth) {
        auto& z = track.zones[zone];
        if (z.call_count == 0) z.depth = depth;
        z.elapsed_us += elapsed;
        z.inside_us += inside;
        z.call_count++;
    }

    void write_row(f64 frame_us) {
        for (; rows_zones_ < persistent_zone_count_; ++rows_zones_)
            std::fprintf(rows_, "Z %u %u %s\n", rows_zones_,
                         main_.zones[rows_zones_].depth, zones_[rows_zones_].name);
        for (; rows_counters_ < counter_count_; ++rows_counters_)
            std::fprintf(rows_, "N %u %s\n", rows_counters_, counters_[rows_counters_].name);
        std::fprintf(rows_, "F %u %.0f", main_.tick, frame_us);
        for (u32 i = 0; i < persistent_zone_count_; ++i)
            if (const auto& z = main_.zones[i]; z.call_count > 0)
                std::fprintf(rows_, " %u:%.1f:%.1f:%u", i, z.elapsed_us,
                             z.elapsed_us - z.inside_us, z.call_count);
        for (u32 i = 0; i < counter_count_; ++i)
            if (main_.counts[i] > 0)
                std::fprintf(rows_, " %u=%llu", i,
                             static_cast<unsigned long long>(main_.counts[i]));
        std::fputc('\n', rows_);
    }

    /// The number of `name` in `rows` plus one, or 0 when there is no room for another.
    template <class Row, class Prepare>
    u32 number_of(const char* name, Row (&rows)[MAX_ZONES], std::atomic<u32>& count, Prepare prepare) {
        const auto find = [&]() -> u32 {
            for (u32 i = 0, n = count.load(std::memory_order_acquire); i < n; ++i)
                if (std::strcmp(rows[i].name, name) == 0) return i + 1;
            return 0;
        };
        if (const u32 known = find()) return known;
        const std::lock_guard lock(naming_);
        if (const u32 known = find()) return known;
        const u32 next = count.load(std::memory_order_relaxed);
        if (next >= MAX_ZONES) return 0;
        rows[next].name = name;
        prepare(next);
        count.store(next + 1, std::memory_order_release);
        return next + 1;
    }
    u32 find_or_create_zone(const char* name) {
        return number_of(name, zones_, persistent_zone_count_, [&](u32 i) { zone_history_[i].fill(-1.0); });
    }
    u32 find_or_create_counter(const char* name) {
        return number_of(name, counters_, counter_count_, [&](u32 i) { counter_history_[i].fill(0); });
    }
};

/// A zone for as long as it lives.
struct ProfileScope {
    ProfileScope(const char* name, std::atomic<u32>& slot)
        : track_(Profiler::on() ? Profiler::instance().push_zone(name, slot) : nullptr) {}
    ~ProfileScope() {
        if (track_) Profiler::instance().pop_zone(*track_);
    }
    ProfileScope(const ProfileScope&) = delete;
    ProfileScope& operator=(const ProfileScope&) = delete;

private:
    Profiler::Track* const track_;
};

} // namespace osc

/// Where nothing is measured it costs a load and a branch, so it may stand in what runs for every unit.
#define PROFILE_CONCAT_(a, b) a##b
#define PROFILE_CONCAT(a, b) PROFILE_CONCAT_(a, b)
#define PROFILE_ZONE(name)                                          \
    static ::std::atomic<::osc::u32> PROFILE_CONCAT(_profile_slot_, __LINE__) = 0; \
    ::osc::ProfileScope PROFILE_CONCAT(_profile_scope_, __LINE__)(  \
        name, PROFILE_CONCAT(_profile_slot_, __LINE__))
