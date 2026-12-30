#include "core/preferences.hpp"
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>
#include <vector>
#include <spdlog/spdlog.h>

namespace osc::core {

namespace {

// "a.b.c" into its parts.
std::vector<std::string> split_key(const std::string& key) {
    std::vector<std::string> segs;
    size_t start = 0;
    while (true) {
        size_t dot = key.find('.', start);
        if (dot == std::string::npos) {
            segs.push_back(key.substr(start));
            break;
        }
        segs.push_back(key.substr(start, dot - start));
        start = dot + 1;
    }
    return segs;
}

// A number counts from 1, as in Lua; -1 if it is none.
int segment_index(const std::string& seg) {
    if (seg.empty()) return -1;
    long long v = 0;
    auto [ptr, ec] = std::from_chars(seg.data(), seg.data() + seg.size(), v);
    if (ec != std::errc() || ptr != seg.data() + seg.size() || v < 1)
        return -1;
    return static_cast<int>(v);
}

} // namespace

const nlohmann::json* Preferences::resolve(const std::string& key) const {
    const nlohmann::json* node = &root_;
    for (const auto& seg : split_key(key)) {
        if (node->is_object()) {
            auto it = node->find(seg);
            if (it == node->end()) return nullptr;
            node = &(*it);
        } else if (node->is_array()) {
            int i = segment_index(seg);
            if (i < 1 || static_cast<size_t>(i) > node->size()) return nullptr;
            node = &(*node)[static_cast<size_t>(i - 1)];
        } else {
            return nullptr;
        }
    }
    return node;
}

nlohmann::json* Preferences::resolve_create(const std::string& key) {
    nlohmann::json* node = &root_;
    for (const auto& seg : split_key(key)) {
        int arr_idx = segment_index(seg);
        if (node->is_array() && arr_idx >= 1) {
            while (node->size() < static_cast<size_t>(arr_idx))
                node->push_back(nullptr);
            node = &(*node)[static_cast<size_t>(arr_idx - 1)];
        } else {
            if (!node->is_object()) *node = nlohmann::json::object();
            node = &(*node)[seg];
        }
    }
    return node;
}

void Preferences::load(const std::string& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) && !ec) {
        spdlog::debug("Preferences: no file at {}", path);
        return;
    }
    std::string why;
    std::string text;
    if (std::ifstream f(path, std::ios::binary); f.is_open()) {
        text.assign(std::istreambuf_iterator<char>(f), {});
        try {
            auto j = nlohmann::json::parse(text);
            if (j.is_object()) {
                root_ = std::move(j);
                on_disk_ = std::move(text);
                spdlog::info("Preferences: loaded {} top-level keys from {}",
                             root_.size(), path);
                return;
            }
            why = "not a JSON object";
        } catch (const std::exception& e) {
            why = e.what();
        }
    } else {
        why = "it cannot be opened";
    }

    // Unreadable, so the next save would put the defaults in its place.
    std::string copy = path + ".unreadable";
    for (int n = 2; n < 100 && std::filesystem::exists(copy, ec); ++n)
        copy = path + ".unreadable" + std::to_string(n);
    if (std::filesystem::copy_file(path, copy, ec) && !ec) {
        spdlog::warn("Preferences: {} cannot be read ({}). It is kept as {}, and the settings "
                     "begin anew", path, why, copy);
    } else {
        untouched_ = path;
        spdlog::warn("Preferences: {} cannot be read ({}) nor copied ({}). It stays as it is, "
                     "and no settings are saved", path, why, ec.message());
    }
}

void Preferences::save(const std::string& path) {
    // Whatever goes wrong here, a match is not to end over the settings. The lobby
    // saves at Launch.
    try {
        write(path);
    } catch (const std::exception& e) {
        spdlog::warn("Preferences: {} is not saved: {}", path, e.what());
    }
}

void Preferences::write(const std::string& path) {
    if (path == untouched_) return;
    // Scripts store what they are given: a map's own name can be Latin-1. JSON is
    // UTF-8, and dump() throws at any other byte unless it may replace it.
    std::string text = root_.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
    std::error_code ec;
    if (text == on_disk_ && std::filesystem::exists(path, ec)) return;

    const std::string beside = path + ".new";
    {
        std::ofstream f(beside, std::ios::binary | std::ios::trunc);
        f << text;
        f.close();
        if (!f) {
            spdlog::warn("Preferences: cannot write {}", beside);
            std::filesystem::remove(beside, ec);
            return;
        }
    }
    std::filesystem::rename(beside, path, ec);
    if (ec) {
        spdlog::warn("Preferences: cannot replace {}: {}", path, ec.message());
        std::filesystem::remove(beside, ec);
        return;
    }
    on_disk_ = std::move(text);
    spdlog::debug("Preferences: saved {} top-level keys to {}", root_.size(), path);
}

std::string Preferences::get_string(const std::string& key,
                                     const std::string& def) const {
    const auto* node = resolve(key);
    if (node && node->is_string()) return node->get<std::string>();
    return def;
}

float Preferences::get_float(const std::string& key, float def) const {
    const auto* node = resolve(key);
    if (node && node->is_number()) return node->get<float>();
    return def;
}

bool Preferences::get_bool(const std::string& key, bool def) const {
    const auto* node = resolve(key);
    if (node && node->is_boolean()) return node->get<bool>();
    return def;
}

bool Preferences::get_option(const std::string& key, bool def) const {
    return get_bool(profile_key() + ".options." + key, def);
}

std::string Preferences::profile_name() const { return get_string(profile_key() + ".Name", ""); }

std::string Preferences::profile_key() const {
    const auto* current = resolve("profile.current");
    std::string which;
    if (current && current->is_string()) which = current->get<std::string>();
    if (current && current->is_number()) which = std::to_string(current->get<int>());
    return "profile.profiles." + which;
}

int Preferences::get_int(const std::string& key, int def) const {
    const auto* node = resolve(key);
    if (node && node->is_number()) return node->get<int>();
    return def;
}

void Preferences::set_string(const std::string& key, const std::string& val) {
    *resolve_create(key) = val;
}

void Preferences::set_float(const std::string& key, float val) {
    *resolve_create(key) = val;
}

void Preferences::set_bool(const std::string& key, bool val) {
    *resolve_create(key) = val;
}

void Preferences::set_int(const std::string& key, int val) {
    *resolve_create(key) = val;
}

void Preferences::set_table(const std::string& key,
                            const nlohmann::json& val) {
    *resolve_create(key) = val;
}

bool Preferences::get_table(const std::string& key,
                            nlohmann::json& out) const {
    const auto* node = resolve(key);
    if (!node || (!node->is_object() && !node->is_array())) return false;
    out = *node;
    return true;
}

bool Preferences::get_value(const std::string& key,
                            nlohmann::json& out) const {
    const auto* node = resolve(key);
    if (!node) return false;
    out = *node;
    return true;
}

} // namespace osc::core
