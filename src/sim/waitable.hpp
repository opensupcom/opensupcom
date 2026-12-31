#pragma once

#include "core/side.hpp"
#include "core/types.hpp"

#include <string>
#include <unordered_set>

namespace osc::sim {

class Waitable {
public:
    /// WaitFor() gets an address out of a Lua table that may be older than the object, so it asks
    /// here first, for the side whose scripts have the table.
    static bool is_live(Side side, const Waitable* w) {
        return w != nullptr && live(side).count(w) > 0;
    }

    explicit Waitable(Side side) : side_(side) { live(side).insert(this); }
    virtual ~Waitable() { live(side_).erase(this); }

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

private:
    /// Every one that is alive. Never iterated.
    static std::unordered_set<const Waitable*>& live(Side side) {
        static std::unordered_set<const Waitable*> both[2];
        return both[static_cast<size_t>(side)];
    }
    const Side side_;
};

} // namespace osc::sim
