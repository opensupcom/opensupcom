#pragma once

#include <filesystem>

namespace osc {

/// What is to be changed: what stands in a file, or its place in the folder, as when it is deleted or
/// renamed. A link counts for the file that it leads to in the first case, and for itself in the second.
enum class Change { Contents, Entry };

/// Where `path` really leads, if that is within the folder `own`, else an empty path. Whoever is allowed to
/// change files only there asks this, and then uses the answer and not `path`: it has no "..", no link and
/// no other spelling in it, so that nothing is checked and something else is opened. The folder itself is not
/// within itself, and one that does not exist has nothing within it.
std::filesystem::path place_within(const std::filesystem::path& own, const std::filesystem::path& path,
                                   Change what) noexcept;

} // namespace osc
