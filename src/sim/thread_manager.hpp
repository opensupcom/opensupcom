#pragma once

#include "core/types.hpp"
#include "sim/combat_tally.hpp"

#include <chrono>
#include <map>
#include <set>
#include <string>
#include <vector>

struct lua_State;
struct lua_Debug;

namespace osc::sim {

class Waitable;

struct ThreadEntry {
    lua_State* coroutine = nullptr;
    int lua_ref = -2;       // LUA_NOREF — no registry ref yet
    /// Unused since ForkThread returns the coroutine itself.
    int wrapper_ref = -2;
    i32 wait_until_tick = 0; // Tick at which to resume (0 = at the threads' next turn)
    /// Asleep until ResumeThread or, when `parked`, until the waitable it
    /// handed to WaitFor completes. wait_until_tick is INT32_MAX meanwhile.
    bool suspended = false;
    bool parked = false;
    const Waitable* until = nullptr; ///< a waitable that has to be looked at (Waitable::polled), the watcher's
    bool dead = false;
    std::string source;     // Debug: where this thread was forked from
    CombatTally::Origin origin; ///< whose weapon's doing it is (OSC_COMBAT_TALLY)
    /// How often it has run. Alive does not mean running.
    u32 resumes = 0;
    /// Never used twice, unlike lua_ref: that number goes to another thread as soon as this one
    /// is gone, while scripts may still hold the old one.
    u32 id = 0;
    /// The manager that a thread of the engineer manager was started with, -2 for others. The
    /// unit may point at another one by now.
    int captured_ref = -2;
    /// And the unit.
    int captured_unit_ref = -2;
};

struct ThreadSyncSnapshot {
    lua_State* coroutine = nullptr; // inspection only; never hashed as a pointer
    u32 id = 0;
    i32 wait_until_tick = 0;
    bool dead = false;
    u32 resumes = 0;
    std::string source;
};

class ThreadManager {
public:
    /// Called for each new coroutine, for the profiler. A pointer, because src/sim must not
    /// depend on src/lua.
    static inline void (*fork_observer)(lua_State*, lua_State*) = nullptr;

    static constexpr i32 DEFAULT_INSTRUCTION_BUDGET = 0;

    explicit ThreadManager(lua_State* L);

    /// Expects the function and its arguments on the stack, and returns the coroutine.
    int fork_thread(lua_State* L);

    void kill_thread(int handle);
    /// Kill every thread forked since `next_thread_id()` was `first_id`.
    void kill_forked_since(u32 first_id);

    /// What `thread:Destroy()` and `KillThread(thread)` do.
    void kill_thread_by_coroutine(lua_State* co);

    /// SuspendCurrentThread: put the running thread to sleep. False when `co`
    /// is not a thread this manager is running. The caller must yield.
    bool suspend_current(lua_State* co);

    /// ResumeThread: end whatever wait `co` is in; it runs again in the current
    /// pass if the pass has not reached it yet, otherwise in the next one.
    /// False when `co` is not a live thread of this manager.
    bool resume_thread(lua_State* co);

    /// So that a thread's Destroy() finds it.
    void register_in_registry(lua_State* L);

    /// Resume all eligible threads for the given tick.
    void resume_all(u32 current_tick);

    /// Number of active (non-dead) threads.
    size_t active_count() const;

    /// How many threads ran on the last tick. More may exist.
    size_t resumed_last_tick() const { return resumed_last_tick_; }
    u32 total_forked() const { return next_thread_id_ - 1; }
    u32 next_thread_id() const { return next_thread_id_; }

    /// Microseconds in lua_resume since the start.
    u64 lua_resume_us_total() const { return lua_resume_us_total_; }

    /// Where the living threads were forked, the most common first, each as "count source".
    std::vector<std::string> live_thread_sources(size_t top_n) const;
    std::vector<std::string> thread_resume_sources(size_t top_n) const;
    /// Lua references.
    std::vector<int> captured_manager_refs() const;
    /// The manager and the engineer of each waiting thread.
    std::vector<std::pair<int, int>> captured_manager_unit_pairs() const;

    /// By ascending id. The pointers are for looking and never hashed.
    std::vector<ThreadSyncSnapshot> sync_snapshot() const;

    /// The tick in which each living thread wakes and how often it has run, in the order of their turns.
    template <typename F>
    void for_each_thread(F&& fn) const {
        for (const auto* list : {&threads_, &pending_threads_})
            for (const ThreadEntry& t : *list)
                if (!t.dead) fn(t.wait_until_tick, t.resumes);
    }

    /// Threads that have died of an error since the last reset.
    size_t error_count() const { return error_count_; }

    /// Forks refused because their owner was gone.
    size_t forks_orphaned() const { return forks_orphaned_; }

    void reset_error_count() { error_count_ = 0; }

    /// The first error of a thread ends the process, instead of only the thread. Also set by
    /// OSC_STRICT_THREADS.
    void set_strict_threads(bool b) { strict_threads_ = b; }
    bool strict_threads() const { return strict_threads_; }

    /// Wake a thread that is parked on a waitable (WaitFor).
    void wake_thread(int handle);

    /// 0 is no limit, as in retail. The AI's setup needs tens of millions.
    void set_instruction_budget(i32 budget) { instruction_budget_ = budget; }

    /// Names a coroutine that runs longer than this in one turn, without ending it. Also set by
    /// OSC_RUNAWAY_WATCHDOG; 0 is off.
    void set_runaway_watchdog(i32 instructions) { runaway_watchdog_ = instructions; }
    i32 runaway_watchdog() const { return runaway_watchdog_; }

    /// Which lines of the engineer manager have forked, and who called them.
    const std::map<std::string, u64>& engineer_fork_sites() const {
        return engineer_fork_sites_;
    }

private:
    std::map<std::string, u64> engineer_fork_sites_;
    lua_State* L_;
    u32 next_thread_id_ = 1;  // never reused — see ThreadEntry::id
    size_t resumed_last_tick_ = 0;
    u64 lua_resume_us_total_ = 0;
    std::vector<ThreadEntry> threads_;
    /// Of threads_, one for one: the scripts end threads all the time, and each time all are
    /// searched.
    std::vector<const lua_State*> coroutines_;
    std::vector<ThreadEntry> pending_threads_; // buffered during resume_all
    bool resuming_ = false; // true while inside resume_all loop
    ThreadEntry* running_ = nullptr; // the entry inside lua_resume
    i32 instruction_budget_ = DEFAULT_INSTRUCTION_BUDGET;
    size_t error_count_ = 0; // forked-thread Lua errors since last reset
    size_t forks_orphaned_ = 0;
    bool strict_threads_ = false; // OSC_STRICT_THREADS: first error is fatal
    i32 runaway_watchdog_ = 0;    // OSC_RUNAWAY_WATCHDOG: report non-yielding threads

    /// Resume `t` once and decode what it yielded: a tick count, or one of the
    /// negative codes in the .cpp. Adds the time spent to `lua_us_total`.
    i32 execute_thread(ThreadEntry& t, u64& lua_us_total);

    /// The turn of `t` in this tick: run it until it waits or ends.
    void take_turn(ThreadEntry& t, u32 current_tick, u64& lua_us_total);

    /// Clear a sleeping entry's wait and move it behind every other thread,
    /// which is where retail relinks it (SupremeCommander.exe 0x004d1840).
    void rouse(size_t index);

    /// Which of threads_ it is; their number if it is none.
    size_t index_of(const lua_State* co) const;

    void cleanup_dead_threads();

    /// Give every value of the THREAD type its Destroy, using the thread at
    /// `thread_idx` to reach the table they share. Idempotent.
    static void create_thread_metatable(lua_State* L, int thread_idx);

    static void instruction_hook(lua_State* L, lua_Debug* ar);

    /// Logs the stack and switches itself off.
    static void runaway_hook(lua_State* L, lua_Debug* ar);
    std::chrono::steady_clock::time_point resume_started_{};
    std::set<std::string> reported_runaways_; ///< each stack once, or a loop would be there every tick

    /// Counters for the log, since the last time they were written there.
    struct Tally {
        u64 ticks = 0;   ///< calls of resume_all
        u64 live = 0;    ///< the threads there were, over all ticks
        u64 resumed = 0; ///< and those that ran
        u64 lua_us = 0;  ///< the time inside lua_resume
        struct Source { u64 total_us = 0; u64 calls = 0; };
        std::map<std::string, Source> sources; ///< with OSC_THREAD_PROFILE: by where it was forked
    } tally_;
    bool tally_sources_ = false;
};

} // namespace osc::sim
