#pragma once

#include <filesystem>

namespace osc::bootstrap {

/// The setup screen's files in the build folder. Here and not in the program, which would carry
/// the path of the computer that built it.
inline std::filesystem::path developer_resource_dir() { return OSC_TEST_RESOURCE_DIR; }

} // namespace osc::bootstrap
