#pragma once

#include "core/types.hpp"
#include "sim/unit_command.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <unordered_map>
#include <vector>

namespace osc::sim {

/// An order for a certain tick. Replays and lockstep exchange these.
struct ScheduledCommand {
    u32 exec_tick = 0;          // tick at which the order is applied
    u32 source = 0;             // originating command source (player / peer / AI)
    u64 sequence = 0;           // submission order — deterministic tiebreak
    UnitCommand command;        // the order payload
    std::vector<u32> unit_ids;  // entities that receive the order
    bool clear_existing = true; // replace the queue (fresh order) vs append (queued)
    u32 count = 1;              // see SimInput::Order
};

/// Orders by tick, given out in the same order on every machine. In lockstep a tick runs only
/// when every source has confirmed it, if only with an empty frame.
class CommandScheduler {
public:
    void submit(ScheduledCommand cmd) {
        register_source(cmd.source);
        cmd.sequence = next_sequence_++;
        by_tick_[cmd.exec_tick].push_back(std::move(cmd));
    }

    /// So that ready_to_run waits for a source that has sent no command yet.
    void add_source(u32 source) { register_source(source); }

    void remove_source(u32 source) {
        auto it = std::lower_bound(sources_.begin(), sources_.end(), source);
        if (it != sources_.end() && *it == source) sources_.erase(it);
        confirmed_frame_.erase(source);
    }

    void confirm_frame(u32 source, u32 tick) {
        register_source(source);
        u32& c = confirmed_frame_[source];
        if (tick > c) c = tick;
    }

    /// Always true without lockstep.
    bool ready_to_run(u32 tick) const {
        if (!lockstep_) return true;
        for (u32 s : sources_) {
            auto it = confirmed_frame_.find(s);
            if (it == confirmed_frame_.end() || it->second < tick) return false;
        }
        return true;
    }

    /// By source, then in the order they were submitted.
    void dispatch_due(u32 tick,
                      const std::function<void(const ScheduledCommand&)>& apply) {
        auto it = by_tick_.find(tick);
        if (it == by_tick_.end()) return;
        sort_canonical(it->second);
        for (const auto& c : it->second) apply(c);
        by_tick_.erase(it);
    }

    std::vector<ScheduledCommand> commands_for(u32 tick) const {
        auto it = by_tick_.find(tick);
        if (it == by_tick_.end()) return {};
        std::vector<ScheduledCommand> v = it->second;
        sort_canonical(v);
        return v;
    }

    void set_lockstep(bool on) { lockstep_ = on; }
    bool lockstep() const { return lockstep_; }

    u32 next_pending_tick() const {
        return by_tick_.empty() ? 0u : by_tick_.begin()->first;
    }

    size_t pending_count() const {
        size_t n = 0;
        for (const auto& [tick, cmds] : by_tick_) n += cmds.size();
        return n;
    }

    /// For the digest, so in the order of the sources.
    template <typename F>
    void for_each_pending(F&& fn) const {
        for (const auto& [tick, commands] : by_tick_) {
            std::vector<ScheduledCommand> ordered = commands;
            sort_canonical(ordered);
            for (const auto& command : ordered) fn(command);
        }
    }
    const std::vector<u32>& sources() const { return sources_; }
    u32 confirmed_frame(u32 source) const {
        auto it = confirmed_frame_.find(source);
        return it == confirmed_frame_.end() ? 0 : it->second;
    }
    u64 next_sequence() const { return next_sequence_; }

    void clear() {
        by_tick_.clear();
        confirmed_frame_.clear();
        sources_.clear();
        next_sequence_ = 0;
    }

private:
    void register_source(u32 s) {
        auto it = std::lower_bound(sources_.begin(), sources_.end(), s);
        if (it == sources_.end() || *it != s) sources_.insert(it, s);
    }

    static void sort_canonical(std::vector<ScheduledCommand>& v) {
        std::stable_sort(v.begin(), v.end(),
                         [](const ScheduledCommand& a, const ScheduledCommand& b) {
                             if (a.source != b.source) return a.source < b.source;
                             return a.sequence < b.sequence;
                         });
    }

    std::map<u32, std::vector<ScheduledCommand>> by_tick_; // ordered by exec tick
    std::unordered_map<u32, u32> confirmed_frame_;          // source -> confirmed tick
    std::vector<u32> sources_;                              // participants (sorted, unique)
    u64 next_sequence_ = 0;
    bool lockstep_ = false;
};

} // namespace osc::sim
