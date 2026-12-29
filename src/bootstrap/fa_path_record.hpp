#pragma once

#include <filesystem>
#include <string>

#include "bootstrap/bootstrap_host.hpp"

// Writes <fafRoot>/fa_path.lua, which FAF's init file reads and which counts more than
// --fa-path. FAF's own client writes it as well, with more in it, so only the lines for fa_path
// and custom_vault_path are changed and every other one stays as it is. To a second file first
// and then by a rename, because every start reads it.

namespace osc::bootstrap {

// For text in single quotes, with '/' as separator.
std::string lua_quote_path(const std::filesystem::path& path);

// What is written, for tests.
std::string render_fa_path_lua(const std::filesystem::path& fa_path,
                               const std::filesystem::path& vault_path);

// Puts our two keys into what is there: every line that has one of them is replaced, or one is
// added at the end. All others stay byte for byte. Without a vault that line stays as well.
std::string merge_fa_path_lua(std::string_view existing,
                              const std::filesystem::path& fa_path,
                              const std::filesystem::path& vault_path);

// `faf_root` has to be there. Returns what went wrong and does not throw.
PersistOutcome record_fa_path_file(const std::filesystem::path& faf_root,
                                   const std::filesystem::path& fa_path,
                                   const std::filesystem::path& vault_path = {});

}  // namespace osc::bootstrap
