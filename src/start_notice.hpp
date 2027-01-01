#pragma once

#include "core/log.hpp"
#include "core/types.hpp"
#include "platform/notice.hpp"

#include <string>

namespace osc {

/// The graphics did not start, and with them the window. With what the renderer said last, such as a chip that is too old.
inline std::string no_window() {
    const auto why = osc::log::last_error();
    return "No window could be opened: this computer's graphics did not start (Vulkan)." + (why.empty() ? "" : "\n\n" + why);
}

/// Started from the Finder there is no terminal: a program that could not start
/// came, went and said nothing. This tells the player the last error, if the run ends
/// before they have seen the menu or a match, or later over the graphics.
struct StartNotice {
    fs::path log; ///< the player's; empty where nobody sits in front
    std::string title = "OpenSupcom could not start";
    ~StartNotice() {
        const auto why = osc::log::last_error();
        if (!log.empty() && !why.empty())
            platform::tell_player(title, why + "\n\nThe log says more:\n" + log.string());
    }
};

/// The graphics chip was reset under a running program.
inline constexpr const char* kGraphicsGone =
    "The graphics of this computer were reset, and the game could not go on.";
inline constexpr const char* kHadToEnd = "OpenSupcom had to end";

} // namespace osc
