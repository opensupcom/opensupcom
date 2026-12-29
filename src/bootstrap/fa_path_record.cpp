#include "bootstrap/fa_path_record.hpp"

#include <cctype>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string_view>
#include <system_error>

#include <spdlog/spdlog.h>

namespace osc::bootstrap {

namespace {

// A line that begins with the key and goes on with '='. Without a value it is still ours.
// Longer names, such as fa_path2, are not.
bool is_owned_key_line(std::string_view line, std::string_view key) {
    std::size_t i = 0;
    while (i < line.size() &&
           std::isspace(static_cast<unsigned char>(line[i]))) {
        ++i;
    }
    if (line.size() - i < key.size()) return false;
    if (line.substr(i, key.size()) != key) return false;
    i += key.size();
    while (i < line.size() &&
           std::isspace(static_cast<unsigned char>(line[i]))) {
        ++i;
    }
    return i < line.size() && line[i] == '=';
}

}  // namespace

std::string lua_quote_path(const std::filesystem::path& path) {
    // With '/', as the scripts expect.
    const std::string raw = path.generic_string();
    std::string out;
    out.reserve(raw.size() + 8);
    for (char c : raw) {
        // Only these end the text or begin an escape.
        if (c == '\\' || c == '\'') out.push_back('\\');
        if (c == '\n') { out += "\\n"; continue; }
        out.push_back(c);
    }
    return out;
}

std::string render_fa_path_lua(const std::filesystem::path& fa_path,
                               const std::filesystem::path& vault_path) {
    std::string out;
    out += "-- Written by OpenSupcom. Do not edit by hand: the setup screen\n";
    out += "-- rewrites this file whenever the Forged Alliance location\n";
    out += "-- changes. This is the file init_faf.lua dofile()s, and it is the\n";
    out += "-- only route by which a chosen FA path reaches the shipped init\n";
    out += "-- script.\n";
    out += "fa_path = '" + lua_quote_path(fa_path) + "'\n";
    if (!vault_path.empty()) {
        out += "custom_vault_path = '" + lua_quote_path(vault_path) + "'\n";
    }
    return out;
}

std::string merge_fa_path_lua(const std::string_view existing,
                              const std::filesystem::path& fa_path,
                              const std::filesystem::path& vault_path) {
    // Our two lines.
    const std::string fa_line =
        "fa_path = '" + lua_quote_path(fa_path) + "'";
    const std::string vault_line = vault_path.empty()
                                       ? std::string{}
                                       : "custom_vault_path = '" +
                                             lua_quote_path(vault_path) + "'";

    // Each line keeps its own end.
    std::string out;
    out.reserve(existing.size() + 64);
    bool fa_seen = false;
    bool vault_seen = false;
    // Only if we have something to put there: without a vault the line of FAF's client stays.
    const bool vault_owned = !vault_line.empty();
    std::size_t cursor = 0;
    while (cursor < existing.size()) {
        const auto nl = existing.find('\n', cursor);
        const std::size_t end =
            (nl == std::string_view::npos ? existing.size() : nl);
        const std::string_view line = existing.substr(cursor, end - cursor);
        const std::string_view terminator = existing.substr(
            end, nl == std::string_view::npos ? 0 : 1);
        cursor = (nl == std::string_view::npos ? existing.size() : nl + 1);

        if (is_owned_key_line(line, "fa_path")) {
            out += fa_line;
            out.append(terminator);
            fa_seen = true;
        } else if (vault_owned &&
                   is_owned_key_line(line, "custom_vault_path")) {
            out += vault_line;
            out.append(terminator);
            vault_seen = true;
        } else {
            out.append(line);
            out.append(terminator);
        }
    }

    // At the end, so that ours count: Lua goes by the last.
    if (!fa_seen) {
        if (!out.empty() && out.back() != '\n') out.push_back('\n');
        out += fa_line;
        out.push_back('\n');
    }
    if (!vault_line.empty() && !vault_seen) {
        if (!out.empty() && out.back() != '\n') out.push_back('\n');
        out += vault_line;
        out.push_back('\n');
    }
    return out;
}

PersistOutcome record_fa_path_file(const std::filesystem::path& faf_root,
                                   const std::filesystem::path& fa_path,
                                   const std::filesystem::path& vault_path) {
    PersistOutcome outcome;

    std::error_code ec;
    if (!std::filesystem::is_directory(faf_root, ec)) {
        outcome.code = "faf_root_not_a_directory";
        outcome.message = "the FAF data location is not a directory: " +
                          faf_root.string();
        return outcome;
    }

    const std::filesystem::path dest = faf_root / "fa_path.lua";
    // In the same folder, for only then is a rename done at once.
    const std::filesystem::path temp = faf_root / "fa_path.lua.osc-tmp";

    // What FAF's client has written stays.
    std::string body;
    if (std::filesystem::exists(dest, ec)) {
        if (ec) {
            outcome.code = "fa_path_unreadable";
            outcome.message = "cannot inspect existing " + dest.string() +
                              ": " + ec.message();
            return outcome;
        }
        std::ifstream in(dest, std::ios::binary);
        if (!in.is_open()) {
            // If it cannot be read it is not overwritten.
            outcome.code = "fa_path_unreadable";
            outcome.message = "cannot read existing " + dest.string() +
                              " (check permissions); refusing to overwrite it";
            return outcome;
        }
        std::ostringstream buf;
        buf << in.rdbuf();
        if (in.bad()) {
            outcome.code = "fa_path_unreadable";
            outcome.message = "reading existing " + dest.string() + " failed";
            return outcome;
        }
        body = merge_fa_path_lua(buf.str(), fa_path, vault_path);
    } else if (ec) {
        outcome.code = "fa_path_unreadable";
        outcome.message = "cannot inspect existing " + dest.string() +
                          ": " + ec.message();
        return outcome;
    } else {
        body = render_fa_path_lua(fa_path, vault_path);
    }

    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            outcome.code = "faf_root_not_writable";
            outcome.message = "cannot write " + temp.string() +
                              " (the FAF data location is not writable)";
            return outcome;
        }
        out.write(body.data(), static_cast<std::streamsize>(body.size()));
        out.flush();
        if (!out.good()) {
            out.close();
            std::filesystem::remove(temp, ec);
            outcome.code = "fa_path_write_failed";
            outcome.message = "writing " + temp.string() + " failed";
            return outcome;
        }
    }

    std::filesystem::rename(temp, dest, ec);
    if (ec) {
        // The file itself has not been touched.
        std::error_code cleanup;
        std::filesystem::remove(temp, cleanup);
        outcome.code = "fa_path_rename_failed";
        outcome.message = "renaming " + temp.string() + " over " +
                          dest.string() + " failed: " + ec.message();
        return outcome;
    }

    spdlog::info("first run: recorded FA location in {}", dest.string());
    outcome.ok = true;
    return outcome;
}

}  // namespace osc::bootstrap
