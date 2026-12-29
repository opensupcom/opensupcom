#pragma once
// Counters for finding faults in the intel triggers. They count only if OSC_INTEL_PROBE is set,
// and are logged when the simulation ends.

#include <atomic>
#include <mutex>
#include <set>

namespace osc::sim::intel_probe {

struct Counters {
    std::atomic<bool> enabled { false };
    std::atomic<long> dispatched_losnow { 0 };
    std::atomic<long> dispatched_radar { 0 };
    std::atomic<long> dispatched_sonar { 0 };
    std::atomic<long> dispatched_omni { 0 };
    std::mutex entity_mutex;
    std::set<unsigned> entities_seen;
    std::atomic<long> distinct_entities { 0 };   // entities seen >=1 dispatch
    std::atomic<long> trigger_samples { 0 };
    std::atomic<long> trigger_entries_max { 0 };
    std::atomic<long> cat_calls { 0 };
    std::atomic<long> cat_string_arg { 0 };
    std::atomic<long> cat_table_arg { 0 };
};

inline Counters g_counters;

inline bool enabled() {
    return g_counters.enabled.load(std::memory_order_relaxed);
}

} // namespace osc::sim::intel_probe
