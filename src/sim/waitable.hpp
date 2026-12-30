#pragma once

#include "core/types.hpp"

#include <string>
#include <unordered_set>

namespace osc::sim {

class Waitable {
public:
    /// Every waitable that is alive. WaitFor() gets an address out of a Lua table that may be
    /// older than the object, so it looks here first. Never iterated.
    static std::unordered_set<const Waitable*>& live() {
        static std::unordered_set<const Waitable*> s;
        return s;
    }
    static bool is_live(const Waitable* w) {
        return w != nullptr && live().count(w) > 0;
    }

    Waitable() { live().insert(this); }
    virtual ~Waitable() { live().erase(this); }

    Waitable(const Waitable&) = delete;
    Waitable& operator=(const Waitable&) = delete;

    virtual bool is_done() const = 0;

    virtual bool is_cancelled() const = 0;

    /// Nobody wakes the threads that wait for this: they look at it in every pass. Never one of
    /// the simulation's, whose threads go on where they are woken.
    virtual bool polled() const { return false; }

    /// For the log: a thread that waits for something that never happens says nothing by
    /// itself.
    virtual std::string describe() const { return "waitable"; }

    // The waiting coroutine in the registry, -2 for none.
    int waiting_thread_ref() const { return waiting_thread_ref_; }
    void set_waiting_thread_ref(int ref) { waiting_thread_ref_ = ref; }

protected:
    int waiting_thread_ref_ = -2; // LUA_NOREF
};

} // namespace osc::sim
