#pragma once

#include <string>
#include <unordered_map>
#include <vector>

struct lua_State;

namespace osc::vfs {
class VirtualFileSystem;
}

namespace osc::core {

/// The texts of /loc/us/strings_db.lua, without going through Lua each time.
class Localization {
public:
    void add(const std::string& key, const std::string& value);

    /// Loads them.
    void load_from_vfs(lua_State* L, vfs::VirtualFileSystem* vfs);

    /// The key itself if there is no text. Takes "<LOC key>" as well.
    const std::string& lookup(const std::string& key) const;

    /// The text with %s and %d filled in, in their order.
    std::string format(const std::string& key,
                       const std::vector<std::string>& args) const;

    size_t size() const { return strings_.size(); }

private:
    std::unordered_map<std::string, std::string> strings_;
    mutable std::string fallback_; // for returning ref to missing keys
};

} // namespace osc::core
