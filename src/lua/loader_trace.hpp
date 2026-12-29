#pragma once
/// Records what is loaded, for comparison with the static list of loads. Every load is a span:
/// begin_load() opens it and finalize_load() closes it once with the outcome. A hook is a span
/// of its own below its file. Whether a module was there already is observed at import() and
/// never inferred. What kind of load C++ makes is declared by the caller.
#include <string>
#include <vector>

extern "C" {
#include <lua.h>
}

namespace osc::vfs { class VirtualFileSystem; }

namespace osc::lua {

/// What C++ loads; only the caller knows.
enum class LoadRole {
    Root,          ///< a declared entry point
    EnginePreload, ///< a system file the engine loads before any script asks
    ScenarioData,  ///< map/scenario/save data
    Hook,          ///< a /schook overlay
    OtherNative,   ///< native, unclassified. NEVER promoted to Root
    Script,        ///< a Lua caller, not native at all
};

const char* role_name(LoadRole r);

struct LoadSpan {
    unsigned id = 0;
    unsigned parent_id = 0;      ///< 0 = no parent
    unsigned sequence = 0;
    std::string run_id;
    std::string scenario;
    std::string variant;         ///< retail | faf | ?
    std::string vm;              ///< sim | user
    std::string vm_instance;     ///< distinguishes two sim states in one run
    std::string phase;
    std::string loader;          ///< import | doscript | do_buffer | hook
    LoadRole role = LoadRole::Script;
    std::string root_id;         ///< set only when role == Root
    std::string requested;
    std::string resolved;
    std::string provider;                 ///< the winning provider
    std::vector<std::string> candidates;  ///< ordered, DEDUPLICATED provider ids
    int candidate_mount_instances = 0;    ///< raw mount hits, duplicates included
    std::string content_sha;     ///< hash of the bytes actually executed
    std::string caller_source;
    int caller_line = -1;
    std::string call_site_id;
    std::string caller_kind;     ///< native | lua
    std::string env_kind;        ///< caller-env | explicit-env | module-env
    std::string env_id;          ///< correlates repeated use of one environment
    std::string outcome;         ///< pending until finalized
    std::string error;
};

void set_loader_trace(bool enabled, const char* scenario, const char* variant);
bool loader_trace_enabled();

/// Two states of one run have different modules, so they need different names.
void set_vm_instance(lua_State* L, const char* instance_id);

/// For the next load only. Without it that is `other-native`.
void set_next_load_role(LoadRole role, const char* root_id);
LoadRole take_next_load_role();
std::string take_next_root_id();

/// Returns its id, or 0 when nothing is recorded.
unsigned begin_load(lua_State* L, const std::string& loader,
                    const std::string& requested, const std::string& resolved,
                    LoadRole role, const std::string& root_id,
                    const std::string& env_kind,
                    const osc::vfs::VirtualFileSystem* vfs,
                    const char* content, std::size_t content_len);

/// Once for each begin_load.
void finalize_load(unsigned id, const char* outcome, const std::string& error);

/// For a hook that runs after its file has been closed.
unsigned last_finalized_span();

/// For the next load only.
void set_next_parent_span(unsigned parent_id);

/// And whether the module was there already.
unsigned record_import_attempt(lua_State* L, const std::string& module,
                               bool cache_hit);

/// Wraps `import` to see whether a module was there already. Once for each state, after
/// import.lua.
void install_import_trace(lua_State* L);

/// One JSON object a line. `log_result` false when the log may be closed already.
int write_loader_manifest(const char* path, bool log_result = true);

const std::vector<LoadSpan>& loader_spans();

} // namespace osc::lua
