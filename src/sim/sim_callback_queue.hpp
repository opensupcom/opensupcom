#pragma once

#include "core/types.hpp"
#include "lua/lua_value.hpp"
#include <string>
#include <vector>

namespace osc::sim {

struct SimCallbackEntry {
    std::string func_name;
    // As the script passed them, tables included.
    lua::LuaValue args;
    // With addUnitSelection.
    std::vector<u32> unit_ids;
};

class SimCallbackQueue {
public:
    void push(SimCallbackEntry entry) {
        queue_.push_back(std::move(entry));
    }

    std::vector<SimCallbackEntry> drain() {
        std::vector<SimCallbackEntry> result;
        result.swap(queue_);
        return result;
    }

    bool empty() const { return queue_.empty(); }
    /// What has been sent and not applied yet, in order.
    const std::vector<SimCallbackEntry>& pending() const { return queue_; }

private:
    std::vector<SimCallbackEntry> queue_;
};

} // namespace osc::sim
