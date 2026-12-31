#pragma once

#include <filesystem>

namespace osc::platform {

/// Opens the system's file manager at the folder of `file`, in front of our window, with the file selected
/// where the system can do that (macOS and Windows). False if it could not be started.
bool show_in_folder(const std::filesystem::path& file);

} // namespace osc::platform
