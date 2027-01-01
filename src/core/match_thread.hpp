#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>

namespace osc {

/// Calculates the beats of a match beside the drawing, as the original's thread "Sim" (exe 0x00743ce0).
/// While it does, the match with its Lua state belongs to it alone; otherwise to whoever has this. There
/// is one in the program, and it knows nothing of what it calculates.
class MatchThread {
public:
    MatchThread();
    ~MatchThread(); ///< when it has come to rest

    MatchThread(const MatchThread&) = delete;
    MatchThread& operator=(const MatchThread&) = delete;

    /// Does `work` over there and returns at once. It has to rest.
    void start(std::function<void()> work);

    /// Until it rests, whatever it has been doing. A fault in it is kept for finish().
    void wait() const;
    /// Not longer than that. Does it rest then?
    bool wait_for(std::chrono::microseconds time) const;
    /// Until it rests. What the work has thrown is thrown here, once.
    void finish();

    /// Nobody calculates: the match can be read and changed. What the work has written is there.
    static bool match_rests() { return !works_.load(std::memory_order_acquire); }

    /// For every way from the interface to the match. While a beat is calculated nobody should come by:
    /// then the log says so, and the beat ends first. `who` is for the log.
    static void ask(const char* who) {
        if (!match_rests() && !here_) wait_at_the_door(who);
    }
    /// Is this the thread that calculates?
    static bool here() { return here_; }
    /// How often that has happened. Any number but 0 is a fault of ours.
    static unsigned long intrusions() { return intrusions_.load(); }

private:
    struct Native;
    void run();
    static void wait_at_the_door(const char* who);

    static inline std::atomic<bool> works_ = false;
    static inline std::atomic<unsigned long> intrusions_ = 0;
    static inline thread_local bool here_ = false; ///< this is the thread that calculates

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    mutable std::condition_variable over_; ///< a piece of work
    std::function<void()> work_;
    std::exception_ptr fault_;
    bool ends_ = false;
    std::unique_ptr<Native> native_;
};

} // namespace osc
