#include "lua/deprecated_bindings.hpp"

#include <map>
#include <fstream>
#include <mutex>
#include <string>

#include <spdlog/spdlog.h>

extern "C" {
#include <lauxlib.h>
}

namespace osc::lua {
namespace {

/// Made with `tools/binding_ledger.py --query shadowed`; a test compares the two.
const std::vector<DeprecatedBinding> kDeprecated = {
    {"weapon_methods", "OnMotionVertEventChange"},
};

/// Who called: a script of the game, C++ itself, or a piece of Lua out of a test. Only the
/// first shows that a game needs the binding.
enum class Provenance { ShippedLua, Native, SyntheticChunk, Unknown };

const char* provenance_name(Provenance p) {
    switch (p) {
    case Provenance::ShippedLua:     return "shipped-lua";
    case Provenance::Native:         return "native";
    case Provenance::SyntheticChunk: return "synthetic-chunk";
    default:                         return "unknown";
    }
}

/// Whether a call from C++ is one that retail makes too can only be said by whoever makes it
/// (ScopedEngineCallback).
constexpr const char* kRouteSelfCall = "exported-binding-self-call";
constexpr const char* kRouteNotApplicable = "-";

/// From lua_getinfo, not from the text of a traceback.
struct CallerRecord {
    std::string source;   // chunk source as Lua records it ("@/lua/x.lua", "=tag")
    std::string what;     // "Lua" | "main" | "C" | "tail"
    std::string name;     // function name, when Lua can name it
    int currentline = -1;
};

/// Frame 0 is report_deprecated, frame 1 the wrapper; the caller is above them.
Provenance classify_caller(lua_State* L, CallerRecord& out) {
    lua_Debug ar;
    for (int level = 1; lua_getstack(L, level, &ar); ++level) {
        if (lua_getinfo(L, "Sln", &ar) == 0) continue;
        const std::string source = ar.source ? ar.source : "";
        const std::string what = ar.what ? ar.what : "";

        if (source == "=deprecation-wrapper") continue;
        if (what == "C") continue;  // an intermediate C frame is not the caller

        out.source = source;
        out.what = what;
        out.name = ar.name ? ar.name : "";
        out.currentline = ar.currentline;

        // "@path" is a file of the game or a mod, "=tag" a piece of Lua made in C++.
        if (!source.empty() && source[0] == '@') return Provenance::ShippedLua;
        return Provenance::SyntheticChunk;
    }
    // No Lua above the wrapper, so C++ called.
    out.what = "C";
    out.source = "[C]";
    return Provenance::Native;
}

struct Evidence {
    unsigned count = 0;
    CallerRecord first_caller;
};

/// A tab or a line break in a name must not shift the columns.
std::string tsv_escape(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (char c : in) {
        switch (c) {
        case '\t': out += "\\t"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\\': out += "\\\\"; break;
        default:   out += c;
        }
    }
    return out.empty() ? "-" : out;
}

/// By more than the name, or a call in a test would hide a later one in a game.
std::mutex g_evidence_mutex;
std::map<std::string, Evidence> g_evidence;

/// In the state's own registry, since the two states may be in different phases.
std::string registry_string(lua_State* L, const char* key, const char* fallback) {
    lua_pushstring(L, key);
    lua_rawget(L, LUA_REGISTRYINDEX);
    const char* v = lua_tostring(L, -1);
    std::string out = v ? v : fallback;   // COPY before the pop; Lua owns `v`
    lua_pop(L, 1);
    return out;
}

void registry_set_string(lua_State* L, const char* key, const char* value) {
    lua_pushstring(L, key);
    lua_pushstring(L, value ? value : "?");
    lua_rawset(L, LUA_REGISTRYINDEX);
}

/// Called by the wrapper before the binding itself. Everything about Lua is done before the
/// lock and the logging after it, because either may come back here.
int report_deprecated(lua_State* L) {
    const char* raw_label = lua_tostring(L, 1);
    const std::string label = raw_label ? raw_label : "?";

    CallerRecord caller;
    const Provenance prov = classify_caller(L, caller);
    const std::string vm = registry_string(L, "__osc_vm_name", "?");
    const std::string phase = registry_string(L, "__osc_deprecation_phase", "boot");
    const std::string scenario =
        registry_string(L, "__osc_deprecation_scenario", "-");
    // A retail callback only if whoever made the call has said so.
    const std::string route =
        prov == Provenance::Native
            ? registry_string(L, "__osc_native_route", kRouteSelfCall)
            : kRouteNotApplicable;
    const std::string key = label + "\t" + vm + "\t" + scenario + "\t" + phase +
                            "\t" + provenance_name(prov) + "\t" + route;

    bool first;
    {
        std::lock_guard<std::mutex> lock(g_evidence_mutex);
        Evidence& e = g_evidence[key];
        first = (e.count == 0);
        e.count++;
        if (first) e.first_caller = caller;
    }
    if (first) {
        spdlog::warn("[DEPRECATED-BINDING] {} called | vm={} scenario={} phase={} "
                     "provenance={} route={} caller={}:{}{}",
                     label, vm, scenario, phase, provenance_name(prov), route,
                     caller.source.empty() ? "?" : caller.source,
                     caller.currentline,
                     prov == Provenance::ShippedLua
                         ? " <-- the shipped Lua reached it: `shadowed` is WRONG "
                           "for this name"
                         : (prov == Provenance::SyntheticChunk
                                ? " <-- a chunk WE built reached it; the phase "
                                  "says which harness. Not the shipped game"
                                : " <-- native origin; see the route column for "
                                  "whether that was a retail contract"));
    }
    return 0;
}

/// In Lua and not in C, because a binding may yield, and a yield cannot cross a C frame. The
/// chunk returns a function that makes the wrapper; `arg` is the list of arguments in Lua 5.0.
const char kWrapperSrc[] =
    "return function(report, orig, name)\n"
    "  return function(...)\n"
    "    report(name)\n"
    "    return orig(unpack(arg))\n"
    "  end\n"
    "end\n";

/// Puts the wrapper in place of the function on the stack. On failure the original stays.
bool push_lua_wrapper(lua_State* L, const std::string& label) {
    if (luaL_loadbuffer(L, kWrapperSrc, sizeof(kWrapperSrc) - 1,
                        "=deprecation-wrapper") != 0) {
        spdlog::error("deprecation wrapper failed to compile: {}",
                      lua_tostring(L, -1) ? lua_tostring(L, -1) : "?");
        lua_pop(L, 2); // error message + original
        return false;
    }
    if (lua_pcall(L, 0, 1, 0) != 0) {
        spdlog::error("deprecation wrapper chunk failed: {}",
                      lua_tostring(L, -1) ? lua_tostring(L, -1) : "?");
        lua_pop(L, 2); // error message + original
        return false;
    }
    lua_pushcfunction(L, report_deprecated);  // builder, report
    lua_pushvalue(L, -3);                     // builder, report, orig
    lua_pushstring(L, label.c_str());         // builder, report, orig, name
    if (lua_pcall(L, 3, 1, 0) != 0) {
        spdlog::error("deprecation wrapper failed to build for {}: {}", label,
                      lua_tostring(L, -1) ? lua_tostring(L, -1) : "?");
        lua_pop(L, 1);
        return false;
    }
    lua_remove(L, -2); // drop the original; the wrapper holds it as an upvalue
    return true;
}

/// False if there is no function by that name.
bool wrap_in_table(lua_State* L, int table_idx, const char* name,
                   const std::string& label) {
    lua_pushstring(L, name);
    lua_rawget(L, table_idx);
    if (lua_type(L, -1) != LUA_TFUNCTION) {
        lua_pop(L, 1);
        return false;
    }
    // A Lua function there is a wrapper already.
    if (lua_tocfunction(L, -1) == nullptr) {
        lua_pop(L, 1);
        return false;
    }
    if (!push_lua_wrapper(L, label)) return false;
    lua_pushstring(L, name);
    lua_insert(L, -2);
    lua_rawset(L, table_idx);
    return true;
}

/// Off for --ownership-report, which has to see the bindings themselves.
bool g_wrappers_enabled = true;

/// Set once at the start; each state then has its own copy.
std::string g_scenario_default = "-";

} // namespace

void set_deprecation_wrappers_enabled(bool enabled) { g_wrappers_enabled = enabled; }

void set_deprecation_phase(lua_State* L, const char* phase) {
    if (L) registry_set_string(L, "__osc_deprecation_phase", phase);
}

void set_deprecation_scenario(lua_State* L, const char* scenario) {
    if (L) registry_set_string(L, "__osc_deprecation_scenario", scenario);
}

ScopedEngineCallback::ScopedEngineCallback(lua_State* L, const char* callback_id)
    : L_(L) {
    if (!L_) return;
    prev_ = registry_string(L_, "__osc_native_route", kRouteSelfCall);
    registry_set_string(L_, "__osc_native_route",
                        (std::string("retail-callback:") +
                         (callback_id ? callback_id : "?")).c_str());
}

ScopedEngineCallback::~ScopedEngineCallback() {
    if (L_) registry_set_string(L_, "__osc_native_route", prev_.c_str());
}

void set_vm_name(lua_State* L, const char* vm_name) {
    if (!L) return;
    registry_set_string(L, "__osc_vm_name", vm_name);
}

void set_deprecation_scenario_default(const char* scenario) {
    g_scenario_default = scenario ? scenario : "-";
}

void reset_deprecation_evidence() {
    std::lock_guard<std::mutex> lock(g_evidence_mutex);
    g_evidence.clear();
}

int dump_deprecation_evidence() {
    std::map<std::string, Evidence> snapshot;
    {
        std::lock_guard<std::mutex> lock(g_evidence_mutex);
        snapshot = g_evidence;
    }
    if (snapshot.empty()) {
        spdlog::info("[DEPRECATED-EVIDENCE] no deprecated binding was reached. "
                     "That is NOT deletion proof by itself — it means the "
                     "scenarios actually exercised did not reach one.");
        return 0;
    }
    spdlog::info("[DEPRECATED-EVIDENCE] binding\tvm\tscenario\tphase\t"
                 "provenance\tnative_route\thits\tfirst-caller");
    for (const auto& [key, e] : snapshot) {
        spdlog::info("[DEPRECATED-EVIDENCE] {}\t{}\t{}:{}", key, e.count,
                     e.first_caller.source.empty() ? "?" : e.first_caller.source,
                     e.first_caller.currentline);
    }
    return static_cast<int>(snapshot.size());
}

int write_deprecation_evidence(const char* path, bool log_result) {
    std::map<std::string, Evidence> snapshot;
    {
        std::lock_guard<std::mutex> lock(g_evidence_mutex);
        snapshot = g_evidence;
    }
    std::ofstream out(path);
    if (!out) {
        if (log_result)
            spdlog::error("[DEPRECATED-EVIDENCE] could not write {}", path);
        return -1;
    }
    // For whoever reads the file later: a missing row does not prove that nothing calls the
    // binding.
    out << "# deprecated-binding evidence, one row per "
           "(binding, vm, scenario, phase, provenance).\n"
           "# A MISSING row means the scenarios actually exercised here did not "
           "reach that binding.\n"
           "# It is not proof the shipped game cannot. Only `shipped-lua` rows "
           "disprove a `shadowed` classification;\n"
           "# `synthetic-chunk` rows are chunks WE built. `native` rows are "
           "C++ origin; read native_route:\\n"
           "#   exported-binding-self-call = our bootstrap reached our own "
           "exported global. NOT compatibility evidence.\\n"
           "#   retail-callback:<id>       = a dispatcher declared it is "
           "implementing that retail contract.\\n"
           "binding\tvm\tscenario\tphase\tprovenance\tnative_route\thits\t"
           "caller_source\tcaller_line\tcaller_what\tcaller_name\n";
    for (const auto& [key, e] : snapshot) {
        const auto& c = e.first_caller;
        out << key << '\t' << e.count << '\t' << tsv_escape(c.source) << '\t'
            << c.currentline << '\t' << tsv_escape(c.what) << '\t'
            << tsv_escape(c.name) << '\n';
    }
    // Closed first, because logging may fail at the end of the program.
    out.flush();
    out.close();
    if (log_result)
        spdlog::info("[DEPRECATED-EVIDENCE] {} rows written to {}",
                     snapshot.size(), path);
    return static_cast<int>(snapshot.size());
}

const std::vector<DeprecatedBinding>& deprecated_bindings() { return kDeprecated; }

bool is_deprecation_wrapper(lua_State* L, int idx) {
    if (lua_type(L, idx) != LUA_TFUNCTION) return false;
    if (lua_tocfunction(L, idx) != nullptr) return false;  // a C function
    // By the address of our function, which no script can imitate.
    const char* n = lua_getupvalue(L, idx, 1);
    if (!n) return false;
    const bool match = lua_tocfunction(L, -1) == report_deprecated;
    lua_pop(L, 1);
    return match;
}

bool push_deprecation_original(lua_State* L, int idx) {
    if (!is_deprecation_wrapper(L, idx)) return false;
    // Searched, since Lua numbers these by their first use and not by the order of the
    // parameters.
    for (int i = 1;; ++i) {
        if (!lua_getupvalue(L, idx, i)) return false;
        if (lua_isfunction(L, -1) &&
            lua_tocfunction(L, -1) != report_deprecated)
            return true;   // leave it on the stack
        lua_pop(L, 1);
    }
}

int install_deprecation_wrappers(lua_State* L, const char* vm_name_in,
                                 const std::vector<DeprecatedBinding>& list) {
    if (!g_wrappers_enabled) return 0;
    // Which of the two Lua states.
    lua_pushstring(L, "__osc_vm_name");
    lua_pushstring(L, vm_name_in ? vm_name_in : "?");
    lua_rawset(L, LUA_REGISTRYINDEX);
    // Which run this was.
    registry_set_string(L, "__osc_deprecation_scenario", g_scenario_default.c_str());
    int wrapped = 0;
    for (const DeprecatedBinding& d : list) {
        if (d.table == nullptr) {
            const int top = lua_gettop(L);
            lua_pushvalue(L, LUA_GLOBALSINDEX);
            if (wrap_in_table(L, lua_gettop(L), d.name, d.name)) ++wrapped;
            lua_settop(L, top);
            continue;
        }
        const int top = lua_gettop(L);
        lua_getglobal(L, "moho");
        if (lua_istable(L, -1)) {
            lua_pushstring(L, d.table);
            lua_rawget(L, -2);
            if (lua_istable(L, -1)) {
                const std::string label = std::string(d.table) + "." + d.name;
                if (wrap_in_table(L, lua_gettop(L), d.name, label)) ++wrapped;
            }
        }
        lua_settop(L, top);
    }
    return wrapped;
}

} // namespace osc::lua
