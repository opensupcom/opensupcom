#pragma once

#include <string>

#include <nlohmann/json.hpp>

namespace osc::core {

/// The player's settings, in one JSON file. A key with dots is a path: prefs.lua writes
/// "profile.current" and "profile.profiles" and also reads all of "profile".
class Preferences {
public:
    /// A file that is there and cannot be read (a damaged one, or the original game's,
    /// which is Lua) is copied to `<path>.unreadable` before anything can replace it. If
    /// not even that works, save() leaves it alone.
    void load(const std::string& path);
    /// Into a file beside it that then takes its place, so that a program killed on the
    /// way leaves the old one whole. Nothing is written when nothing changed.
    /// Never throws: what cannot be written is said in the log.
    void save(const std::string& path);

    std::string get_string(const std::string& key,
                           const std::string& default_val) const;
    float get_float(const std::string& key, float default_val) const;
    bool get_bool(const std::string& key, bool default_val) const;
    int get_int(const std::string& key, int default_val) const;
    /// The name of the profile that is in use, "" without one.
    std::string profile_name() const;
    /// One of the player's options, of the profile that is in use (prefs.lua GetOption).
    bool get_option(const std::string& key, bool default_val) const;

    void set_string(const std::string& key, const std::string& val);
    void set_float(const std::string& key, float val);
    void set_bool(const std::string& key, bool val);
    void set_int(const std::string& key, int val);

    /// For a table. The other one: is there a table at that place?
    void set_table(const std::string& key, const nlohmann::json& val);
    bool get_table(const std::string& key, nlohmann::json& out) const;

    /// Whatever is there, a value or a table.
    bool get_value(const std::string& key, nlohmann::json& out) const;

private:
    void write(const std::string& path);
    /// "profile.profiles.2", the one that is in use.
    std::string profile_key() const;

    /// Null if there is nothing. Numbers count from 1, as in Lua.
    const nlohmann::json* resolve(const std::string& key) const;
    /// Makes what is missing on the way.
    nlohmann::json* resolve_create(const std::string& key);

    nlohmann::json root_ = nlohmann::json::object();
    std::string on_disk_;   ///< the text of the file as last read or written
    std::string untouched_; ///< a file that save() must not replace
};

} // namespace osc::core
