#pragma once

#include "sim/sim_input.hpp"

#include <utility>
#include <vector>

namespace osc::sim {

/// What the scripts of the interface have sent and the simulation has not taken yet. The mouse
/// sends at once, after what waits here (lua::send_in_turn).
class SimCallbackQueue {
public:
    void push(SimInput input) {
        queue_.push_back(std::move(input));
    }

    std::vector<SimInput> drain() {
        std::vector<SimInput> result;
        result.swap(queue_);
        return result;
    }

    bool empty() const { return queue_.empty(); }
    /// In order.
    const std::vector<SimInput>& pending() const { return queue_; }

private:
    std::vector<SimInput> queue_;
};

} // namespace osc::sim
