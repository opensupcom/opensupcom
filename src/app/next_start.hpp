#pragma once

#include "platform/notice.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace osc {

/// What comes after this run: nothing, or this program once more. Declared before everything else in main(),
/// so that the other one starts when all of this one is gone, its window, its settings and its log.
struct NextStart {
    /// platform::start_again, for a player. Empty in every other run, and then nothing is ever started.
    std::function<bool(const std::vector<std::string>&)> start = {};
    /// Set when it is asked for: the options of the other one.
    std::optional<std::vector<std::string>> options = {};

    ~NextStart() {
        if (options && start && !start(*options))
            platform::tell_player("OpenSupcom could not start again",
#if defined(__APPLE__)
                                  "Please open it yourself. The setup screen comes when you hold the Option key "
                                  "while it starts, or with --setup.");
#else
                                  "Please open it yourself. The setup screen comes with the option --setup.");
#endif
    }
};

} // namespace osc
