#pragma once

#include <string>
#include <vector>

namespace osc::platform {

/// Starts this program once more with these options, as an app of its own that comes to the front, and
/// returns when the system has it. To be the last thing that this one does, or there are two of them for
/// longer than a moment. False, and nothing was started, when that fails.
bool start_again(const std::vector<std::string>& options);

/// These arguments as the one line that Windows hands to a program, which takes it apart again by the rules of
/// CommandLineToArgvW. The first is the program. On every system, for the test.
std::wstring windows_command_line(const std::vector<std::wstring>& arguments);

} // namespace osc::platform
