#pragma once

#include <string>
#include <vector>

namespace osc::platform {

/// Starts this program once more with these options, as an app of its own that comes to the front, and
/// returns when the system has it. To be the last thing that this one does, or there are two of them for
/// longer than a moment. False, and nothing was started, when that fails, and always on Windows.
bool start_again(const std::vector<std::string>& options);

} // namespace osc::platform
