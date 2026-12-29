#include "lua/loader_trace.hpp"

#include "scripts/game.hpp"
#include "vfs/virtual_file_system.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <sstream>

extern "C" {
#include <lauxlib.h>
}

namespace osc::lua {

const char* role_name(LoadRole r) {
    switch (r) {
    case LoadRole::Root:          return "root";
    case LoadRole::EnginePreload: return "engine-preload";
    case LoadRole::ScenarioData:  return "scenario-data";
    case LoadRole::Hook:          return "hook";
    case LoadRole::OtherNative:   return "other-native";
    case LoadRole::Script:        return "script";
    }
    return "?";
}

namespace {

std::mutex g_mutex;
std::vector<LoadSpan> g_spans;
std::vector<unsigned> g_stack;      ///< open spans, for parent attribution
bool g_enabled = false;
std::string g_scenario = "-";
std::string g_variant = "?";
std::string g_run_id = "-";
unsigned g_next_id = 0;
unsigned g_sequence = 0;

std::string json_escape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (char c : in) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                out += buf;
            } else {
                out += c;
            }
        }
    }
    return out;
}

/// FNV-1a of the text that ran. Which archive a file came from is another question.
std::string content_hash(const char* data, std::size_t len) {
    if (!data) return "";
    std::uint64_t h = 1469598103934665603ull;
    for (std::size_t i = 0; i < len; ++i) {
        h ^= static_cast<unsigned char>(data[i]);
        h *= 1099511628211ull;
    }
    char buf[24];
    std::snprintf(buf, sizeof buf, "%016llx",
                  static_cast<unsigned long long>(h));
    return buf;
}

std::string registry_string(lua_State* L, const char* key, const char* fallback) {
    lua_pushstring(L, key);
    lua_rawget(L, LUA_REGISTRYINDEX);
    const char* v = lua_tostring(L, -1);
    std::string out = v ? v : fallback;   // COPY before the pop; Lua owns v
    lua_pop(L, 1);
    return out;
}

void caller_of(lua_State* L, std::string& source, int& line, std::string& kind) {
    lua_Debug ar;
    for (int level = 1; lua_getstack(L, level, &ar); ++level) {
        if (lua_getinfo(L, "Sl", &ar) == 0) continue;
        const std::string what = ar.what ? ar.what : "";
        if (what == "C") continue;
        source = ar.source ? ar.source : "?";
        line = ar.currentline;
        kind = "lua";
        return;
    }
    // From C++. What kind of load that is only the caller can say.
    source = "[C]";
    line = -1;
    kind = "native";
}

} // namespace

void set_loader_trace(bool enabled, const char* scenario, const char* variant) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_enabled = enabled;
    g_scenario = scenario && *scenario ? scenario : "-";
    g_variant = variant && *variant ? variant : "?";
    // From the scenario and a counter and not from the clock, so that the same command gives
    // the same.
    static unsigned run_counter = 0;
    g_run_id = g_scenario + "#" + std::to_string(++run_counter);
}

bool loader_trace_enabled() { return g_enabled; }

void set_vm_instance(lua_State* L, const char* instance_id) {
    if (!L) return;
    lua_pushstring(L, "__osc_vm_instance");
    lua_pushstring(L, instance_id ? instance_id : "?");
    lua_rawset(L, LUA_REGISTRYINDEX);
}

namespace {
LoadRole g_next_role = LoadRole::OtherNative;
std::string g_next_root_id;
unsigned g_last_finalized = 0;
unsigned g_next_parent = 0;
} // namespace

unsigned last_finalized_span() { return g_last_finalized; }

void set_next_parent_span(unsigned parent_id) { g_next_parent = parent_id; }

void set_next_load_role(LoadRole role, const char* root_id) {
    g_next_role = role;
    g_next_root_id = root_id ? root_id : "";
}

LoadRole take_next_load_role() {
    const LoadRole r = g_next_role;
    // It counts for one load only.
    g_next_role = LoadRole::OtherNative;
    return r;
}

std::string take_next_root_id() {
    std::string id = g_next_root_id;
    g_next_root_id.clear();
    return id;
}

unsigned begin_load(lua_State* L, const std::string& loader,
                    const std::string& requested, const std::string& resolved,
                    LoadRole role, const std::string& root_id,
                    const std::string& env_kind,
                    const osc::vfs::VirtualFileSystem* vfs,
                    const char* content, std::size_t content_len) {
    if (!g_enabled) return 0;

    // All that touches Lua or the files comes before the lock, because a load may start
    // another.
    LoadSpan s;
    s.run_id = g_run_id;
    s.scenario = g_scenario;
    s.variant = g_variant;
    s.loader = loader;
    s.role = role;
    s.root_id = root_id;
    s.requested = requested;
    s.resolved = resolved;
    s.env_kind = env_kind;
    s.outcome = "pending";
    if (L) {
        s.vm = registry_string(L, "__osc_vm_name", "?");
        s.vm_instance = registry_string(L, "__osc_vm_instance", "?");
        s.phase = registry_string(L, "__osc_deprecation_phase", "boot");
        caller_of(L, s.caller_source, s.caller_line, s.caller_kind);
        s.call_site_id = s.caller_source + ":" + std::to_string(s.caller_line);
        // To recognise the same environment again.
        std::ostringstream env;
        env << s.vm_instance << ":" << env_kind;
        s.env_id = env.str();
    }
    s.content_sha = content_hash(content, content_len);
    if (vfs) {
        if (auto r = vfs->resolve_provider(resolved)) {
            s.provider = r->provider;
            s.candidate_mount_instances = r->candidates;
        }
        // In order and each once: the same archives are mounted several times.
        for (const auto& p : vfs->provider_candidates(resolved)) {
            if (std::find(s.candidates.begin(), s.candidates.end(), p) ==
                s.candidates.end())
                s.candidates.push_back(p);
        }
    }

    std::lock_guard<std::mutex> lock(g_mutex);
    s.id = ++g_next_id;
    s.sequence = ++g_sequence;
    // One that was named counts first, and only once.
    if (g_next_parent) {
        s.parent_id = g_next_parent;
        g_next_parent = 0;
    } else {
        s.parent_id = g_stack.empty() ? 0 : g_stack.back();
    }
    g_stack.push_back(s.id);
    g_spans.push_back(std::move(s));
    return g_spans.back().id;
}

void finalize_load(unsigned id, const char* outcome, const std::string& error) {
    if (!g_enabled || id == 0) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    for (auto it = g_spans.rbegin(); it != g_spans.rend(); ++it) {
        if (it->id != id) continue;
        it->outcome = outcome ? outcome : "?";
        it->error = error;
        g_last_finalized = it->id;
        break;
    }
    // One that was never closed stays `pending` in the list.
    auto pos = std::find(g_stack.begin(), g_stack.end(), id);
    if (pos != g_stack.end()) g_stack.erase(pos, g_stack.end());
}

unsigned record_import_attempt(lua_State* L, const std::string& module,
                               bool cache_hit) {
    if (!g_enabled) return 0;
    const unsigned id = begin_load(L, "import", module, module,
                                   LoadRole::Script, "", "module-env",
                                   nullptr, nullptr, 0);
    // Closed at once, so that import can be a tail call. The load that follows is found by its
    // path and its number.
    finalize_load(id, cache_hit ? "cache-hit" : "cache-miss", "");
    return id;
}

static int import_probe(lua_State* L) {
    const char* name = lua_tostring(L, 1);
    const int hit = lua_toboolean(L, 2);
    record_import_attempt(L, name ? name : "?", hit != 0);
    return 0;
}

void install_import_trace(lua_State* L) {
    if (!g_enabled || !L) return;
    if (auto error = scripts::call(L, scripts::game::trace_imports, 0, &import_probe))
        spdlog::warn("[LOADER-MANIFEST] could not install import trace: {}", *error);
}

const std::vector<LoadSpan>& loader_spans() { return g_spans; }

int write_loader_manifest(const char* path, bool log_result) {
    std::vector<LoadSpan> snapshot;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        snapshot = g_spans;
    }
    std::ofstream out(path);
    if (!out) {
        if (log_result)
            spdlog::error("[LOADER-MANIFEST] could not write {}", path);
        return -1;
    }
    out << "{\"_note\":\"loader manifest, JSON Lines. One span per load "
           "ATTEMPT with exactly one outcome: success | read-error | "
           "compile-error | runtime-error | cache-hit | cache-miss | pending. "
           "`pending` means the span was never finalized and is NOT a success. "
           "`role` is DECLARED by the caller; caller_kind=native establishes "
           "native origin only, never rootness. An import cache hit is "
           "OBSERVED, never inferred from a missing event.\"}\n";
    for (const auto& s : snapshot) {
        out << "{"
            << "\"id\":" << s.id
            << ",\"parent_id\":" << s.parent_id
            << ",\"seq\":" << s.sequence
            << ",\"run_id\":\"" << json_escape(s.run_id) << "\""
            << ",\"scenario\":\"" << json_escape(s.scenario) << "\""
            << ",\"variant\":\"" << json_escape(s.variant) << "\""
            << ",\"vm\":\"" << json_escape(s.vm) << "\""
            << ",\"vm_instance\":\"" << json_escape(s.vm_instance) << "\""
            << ",\"phase\":\"" << json_escape(s.phase) << "\""
            << ",\"loader\":\"" << json_escape(s.loader) << "\""
            << ",\"role\":\"" << role_name(s.role) << "\""
            << ",\"root_id\":\"" << json_escape(s.root_id) << "\""
            << ",\"requested\":\"" << json_escape(s.requested) << "\""
            << ",\"resolved\":\"" << json_escape(s.resolved) << "\""
            << ",\"provider\":\"" << json_escape(s.provider) << "\""
            << ",\"candidate_providers\":[";
        for (std::size_t i = 0; i < s.candidates.size(); ++i)
            out << (i ? "," : "") << "\"" << json_escape(s.candidates[i]) << "\"";
        out << "]"
            << ",\"distinct_providers\":" << s.candidates.size()
            << ",\"candidate_mount_instances\":" << s.candidate_mount_instances
            << ",\"content_sha\":\"" << json_escape(s.content_sha) << "\""
            << ",\"caller_kind\":\"" << json_escape(s.caller_kind) << "\""
            << ",\"caller_source\":\"" << json_escape(s.caller_source) << "\""
            << ",\"caller_line\":" << s.caller_line
            << ",\"call_site_id\":\"" << json_escape(s.call_site_id) << "\""
            << ",\"env_kind\":\"" << json_escape(s.env_kind) << "\""
            << ",\"env_id\":\"" << json_escape(s.env_id) << "\""
            << ",\"outcome\":\"" << json_escape(s.outcome) << "\""
            << ",\"error\":\"" << json_escape(s.error) << "\""
            << "}\n";
    }
    out.flush();
    out.close();
    if (log_result)
        spdlog::info("[LOADER-MANIFEST] {} spans written to {}",
                     snapshot.size(), path);
    return static_cast<int>(snapshot.size());
}

} // namespace osc::lua
