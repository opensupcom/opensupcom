#include "lua/engine_bindings.hpp"

#include <chrono>
#include "lua/loader_trace.hpp"
#include "lua/category_utils.hpp"
#include "blueprints/blueprint_store.hpp"
#include "sim/entity.hpp"
#include "sim/thread_manager.hpp"
#include "sim/unit.hpp"
#include "lua/lua_handles.hpp"
#include "lua/lua_state.hpp"
#include "lua/string_bindings.hpp"
#include "core/color.hpp"
#include "core/log.hpp"
#include "renderer/renderer.hpp"
#include "vfs/virtual_file_system.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <random>
#include <spdlog/spdlog.h>

#ifdef _WIN32
#include <ShlObj.h>
#pragma comment(lib, "shell32.lib")
#endif

extern "C" {
#include <lua.h>
#include <lualib.h>
#include <lauxlib.h>
}

namespace osc::lua {

namespace fs = std::filesystem;

/// io.dir(pattern): the files of a folder. The pattern is a path that ends in * or *.scd.
static int l_io_dir(lua_State* L) {
    const char* pattern = luaL_checkstring(L, 1);
    std::string pat(pattern);

    auto last_sep = pat.find_last_of("/\\");
    std::string dir_str, file_pat;
    if (last_sep != std::string::npos) {
        dir_str = pat.substr(0, last_sep);
        file_pat = pat.substr(last_sep + 1);
    } else {
        dir_str = ".";
        file_pat = pat;
    }

    std::string suffix;
    if (!file_pat.empty() && file_pat[0] == '*') {
        suffix = file_pat.substr(1);
    }
    bool match_all = (file_pat == "*" || file_pat == "*.*");

    lua_newtable(L);
    int idx = 1;

    std::error_code ec;
    fs::path dir_path(dir_str);
    if (fs::exists(dir_path, ec) && fs::is_directory(dir_path, ec)) {
        for (auto& entry : fs::directory_iterator(dir_path, ec)) {
            std::string name = entry.path().filename().string();

            bool match = match_all;
            if (!match && !suffix.empty()) {
                std::string name_lower = name;
                std::transform(name_lower.begin(), name_lower.end(),
                               name_lower.begin(),
                               [](unsigned char c) { return std::tolower(c); });
                std::string suffix_lower = suffix;
                std::transform(suffix_lower.begin(), suffix_lower.end(),
                               suffix_lower.begin(),
                               [](unsigned char c) { return std::tolower(c); });
                if (name_lower.size() >= suffix_lower.size()) {
                    match = name_lower.compare(
                        name_lower.size() - suffix_lower.size(),
                        suffix_lower.size(), suffix_lower) == 0;
                }
            }

            if (match) {
                lua_pushnumber(L, idx++);
                lua_pushstring(L, name.c_str());
                lua_settable(L, -3);
            }
        }
    }

    return 1;
}

/// The Windows folders by name.
static int l_SHGetFolderPath(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    std::string result;

#ifdef _WIN32
    wchar_t path[MAX_PATH];
    if (std::strcmp(name, "LOCAL_APPDATA") == 0) {
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr,
                                        0, path))) {
            int len = WideCharToMultiByte(CP_UTF8, 0, path, -1, nullptr, 0, nullptr, nullptr);
            result.resize(len - 1);
            WideCharToMultiByte(CP_UTF8, 0, path, -1, result.data(), len, nullptr, nullptr);
            result += "/";
        }
    } else if (std::strcmp(name, "PERSONAL") == 0) {
        if (SUCCEEDED(
                SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, 0, path))) {
            int len = WideCharToMultiByte(CP_UTF8, 0, path, -1, nullptr, 0, nullptr, nullptr);
            result.resize(len - 1);
            WideCharToMultiByte(CP_UTF8, 0, path, -1, result.data(), len, nullptr, nullptr);
            result += "/";
        }
    }
#else
    const char* home = std::getenv("HOME");
    if (!home) home = "/tmp";
    if (std::strcmp(name, "LOCAL_APPDATA") == 0) {
        result = std::string(home) + "/.local/share/";
    } else if (std::strcmp(name, "PERSONAL") == 0) {
        result = std::string(home) + "/Documents/";
    }
#endif

    std::replace(result.begin(), result.end(), '\\', '/');
    lua_pushstring(L, result.c_str());
    return 1;
}

// -- With the game's files mounted --

// The folder of hook files. After a file at path P the original also runs /schook + P in the
// same environment, so that a hook can change what the file has defined. Our own init files do
// not name the folder, so it is written here.
static constexpr const char* kSchookHookRoot = "/schook";

/// Runs the hook of a file that has just run. As a piece of its own and not appended to the
/// file, so that errors name the right line and a `return` at the end of the file does no harm.
/// `env_index` is the environment on the stack, 0 for the globals. A broken hook is logged and
/// does not stop the file.
bool run_schook_hooks(lua_State* L, const char* base_vpath, int env_index,
                      unsigned parent_span) {
    if (!base_vpath || !*base_vpath) return false;
    auto* vfs = LuaState::get_vfs(L);
    if (!vfs) return false;

    // With one slash between them.
    std::string hook_path = kSchookHookRoot;
    if (base_vpath[0] != '/') hook_path += '/';
    hook_path += base_vpath;

    auto data = vfs->read_file(hook_path);
    if (!data) return false; // no hook for this base path — the common case

    const unsigned span = begin_load(
        L, "hook", hook_path, vfs->normalize(hook_path), LoadRole::Hook, "",
        env_index != 0 ? "explicit-env" : "caller-env", vfs,
        data->data(), data->size());
    (void)parent_span;   // parentage comes from the open-span stack

    const char* buf = data->data();
    size_t len = data->size();
    if (len >= 3 && static_cast<unsigned char>(buf[0]) == 0xEF &&
        static_cast<unsigned char>(buf[1]) == 0xBB &&
        static_cast<unsigned char>(buf[2]) == 0xBF) {
        buf += 3;
        len -= 3;
    }

    std::string chunk_name = std::string("@") + hook_path;
    if (luaL_loadbuffer(L, buf, len, chunk_name.c_str()) != 0) {
        const char* msg = lua_tostring(L, -1);
        finalize_load(span, "compile-error", msg ? msg : "?");
        spdlog::warn("schook: failed to compile hook {}: {}", hook_path, msg);
        lua_pop(L, 1);
        return false;
    }

    // The same environment as the file's.
    if (env_index != 0) {
        lua_pushvalue(L, env_index);
        lua_setfenv(L, -2);
    }

    if (lua_pcall(L, 0, 0, 0) != 0) {
        const char* msg = lua_tostring(L, -1);
        finalize_load(span, "runtime-error", msg ? msg : "?");
        spdlog::warn("schook: error running hook {}: {}", hook_path, msg);
        lua_pop(L, 1);
        return false;
    }
    finalize_load(span, "success", "");
    spdlog::debug("schook: applied hook {}", hook_path);
    return true;
}

/// doscript(path, env?) — load a file from VFS and execute it.
static int l_doscript(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);

    auto* vfs = LuaState::get_vfs(L);
    if (!vfs) {
        return luaL_error(L, "doscript: VFS not initialized");
    }

    auto data = vfs->read_file(path);
    if (!data) {
        // For the record of loads, a failure to read counts too.
        const unsigned miss = begin_load(
            L, "doscript", path, vfs->normalize(path), LoadRole::Script, "",
            lua_istable(L, 2) ? "explicit-env" : "caller-env", vfs, nullptr, 0);
        finalize_load(miss, "read-error", "file not found");
        return luaL_error(L, "doscript: file not found: %s", path);
    }

    const char* buf = data->data();
    size_t len = data->size();
    if (len >= 3 && static_cast<unsigned char>(buf[0]) == 0xEF &&
        static_cast<unsigned char>(buf[1]) == 0xBB &&
        static_cast<unsigned char>(buf[2]) == 0xBF) {
        buf += 3;
        len -= 3;
    }

    // Opened before it is compiled, so that an error there is recorded.
    const bool has_env = lua_istable(L, 2);
    const unsigned span = begin_load(
        L, "doscript", path, vfs->normalize(path), LoadRole::Script, "",
        has_env ? "explicit-env" : "caller-env", vfs, buf, len);

    std::string chunk_name = std::string("@") + path;
    int status = luaL_loadbuffer(L, buf, len, chunk_name.c_str());
    if (status != 0) {
        const char* msg = lua_tostring(L, -1);
        finalize_load(span, "compile-error", msg ? msg : "?");
        return lua_error(L);
    }

    if (lua_istable(L, 2)) {
        lua_pushvalue(L, 2);
        lua_setfenv(L, -2);
    }

    status = lua_pcall(L, 0, 0, 0);
    if (status != 0) {
        const char* msg = lua_tostring(L, -1);
        finalize_load(span, "runtime-error", msg ? msg : "?");
        return lua_error(L);
    }
    // Every load of import.lua brings the plain function back.
    if (loader_trace_enabled()) {
        const std::string norm = vfs->normalize(path);
        if (norm.size() >= 22 &&
            norm.compare(norm.size() - 22, 22, "/lua/system/import.lua") == 0)
            install_import_trace(L);
    }

    // import() loads everything through here, so this covers all modules. The hook is recorded
    // as a child of the file.
    run_schook_hooks(L, path, has_env ? 2 : 0, span);

    // The file itself ran; a fault in the hook is recorded with the hook.
    finalize_load(span, "success", "");

    return 0;
}

/// dofile(path): from the mounted files, whatever the case, and returns what the file returns.
static int l_dofile(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);

    auto* vfs = LuaState::get_vfs(L);
    if (!vfs) {
        return luaL_error(L, "dofile: VFS not initialized");
    }

    auto data = vfs->read_file(path);
    if (!data) {
        return luaL_error(L, "dofile: cannot read %s (not in VFS)", path);
    }

    const char* buf = data->data();
    size_t len = data->size();
    if (len >= 3 && static_cast<unsigned char>(buf[0]) == 0xEF &&
        static_cast<unsigned char>(buf[1]) == 0xBB &&
        static_cast<unsigned char>(buf[2]) == 0xBF) {
        buf += 3;
        len -= 3;
    }

    std::string chunk_name = std::string("@") + path;
    if (luaL_loadbuffer(L, buf, len, chunk_name.c_str()) != 0) {
        return lua_error(L);
    }

    // The path is still on the stack below the results.
    if (lua_pcall(L, 0, LUA_MULTRET, 0) != 0) {
        return lua_error(L);
    }
    return lua_gettop(L) - 1;
}

/// A file of a mod's computer player. Matches are played without mods, but FAF's lobby would
/// offer these players, and they would stand there and never build.
static bool computer_player_of_a_mod(const std::string& path) {
    std::string lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (!lower.starts_with("/mods/")) return false;
    const size_t inside = lower.find('/', 6); // behind the mod's name
    return inside != std::string::npos && lower.compare(inside, 8, "/lua/ai/") == 0;
}

/// DiskFindFiles(directory, pattern) — search VFS for matching files.
static int l_DiskFindFiles(lua_State* L) {
    const char* directory = luaL_checkstring(L, 1);
    const char* pattern = luaL_checkstring(L, 2);

    auto* vfs = LuaState::get_vfs(L);
    if (!vfs) {
        lua_newtable(L);
        return 1;
    }

    auto files = vfs->find_files(directory, pattern);
    std::erase_if(files, computer_player_of_a_mod);

    lua_newtable(L);
    for (size_t i = 0; i < files.size(); i++) {
        lua_pushnumber(L, static_cast<double>(i + 1));
        lua_pushstring(L, files[i].c_str());
        lua_settable(L, -3);
    }

    return 1;
}

static int l_DiskGetFileInfo(lua_State* L) {
    const char* filename = luaL_checkstring(L, 1);

    auto* vfs = LuaState::get_vfs(L);
    if (!vfs) {
        lua_pushboolean(L, 0);
        return 1;
    }

    auto info = vfs->get_file_info(filename);
    if (!info) {
        lua_pushboolean(L, 0);
        return 1;
    }

    lua_newtable(L);
    lua_pushstring(L, "SizeBytes");
    lua_pushnumber(L, static_cast<double>(info->size_bytes));
    lua_settable(L, -3);
    lua_pushstring(L, "IsFolder");
    lua_pushboolean(L, info->is_folder ? 1 : 0);
    lua_settable(L, -3);

    return 1;
}

static int l_exists(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    auto* vfs = LuaState::get_vfs(L);
    lua_pushboolean(L, (vfs && vfs->file_exists(name)) ? 1 : 0);
    return 1;
}

static int l_DiskToLocal(lua_State* L) {
    lua_pushvalue(L, 1);
    return 1;
}

/// Basename(path, stripExtension): the last part of a path.
static int l_Basename(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);
    bool strip_ext = lua_toboolean(L, 2) != 0;

    std::string p(path);
    auto last_sep = p.find_last_of("/\\");
    std::string basename =
        (last_sep != std::string::npos) ? p.substr(last_sep + 1) : p;

    if (strip_ext) {
        auto dot = basename.find_last_of('.');
        if (dot != std::string::npos) {
            basename = basename.substr(0, dot);
        }
    }

    lua_pushstring(L, basename.c_str());
    return 1;
}

/// Dirname(path)
static int l_Dirname(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);
    std::string p(path);
    auto last_sep = p.find_last_of("/\\");
    if (last_sep != std::string::npos) {
        lua_pushstring(L, p.substr(0, last_sep).c_str());
    } else {
        lua_pushstring(L, "");
    }
    return 1;
}

/// FileCollapsePath(path): without "." and "..".
static int l_FileCollapsePath(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);
    auto normalized = vfs::VirtualFileSystem::normalize(path);
    lua_pushstring(L, normalized.c_str());
    return 1;
}

/// Returns the table as it is.
static int l_Sound(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_pushvalue(L, 1);
    return 1;
}

/// EntityCategoryContains(category, unit) → bool
static int l_EntityCategoryContains(lua_State* L) {
    bool match = false;
    if (osc::lua::is_category(L, 1)) {
        if (auto* e = check_entity(L, 2)) {
            // Any entity with a blueprint. A projectile's categories are in its blueprint.
            match = osc::lua::entity_matches_category(L, 1, *e);
        }
    }
    lua_pushboolean(L, match ? 1 : 0);
    return 1;
}

/// EntityCategoryEmpty — stub returning true.
static int l_EntityCategoryEmpty(lua_State* L) {
    lua_pushboolean(L, 1);
    return 1;
}

/// From CategoriesHash if there is one, else from Categories.
static void collect_bp_categories(lua_State* L, int bp_tbl,
                                  std::unordered_set<std::string>& out) {
    if (bp_tbl < 0) bp_tbl = lua_gettop(L) + bp_tbl + 1;
    lua_pushstring(L, "CategoriesHash");
    lua_rawget(L, bp_tbl);
    if (lua_istable(L, -1)) {
        int hash_tbl = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, hash_tbl) != 0) {
            if (lua_isstring(L, -2)) out.insert(lua_tostring(L, -2));
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
    if (out.empty()) {
        lua_pushstring(L, "Categories");
        lua_rawget(L, bp_tbl);
        if (lua_istable(L, -1)) {
            int n = luaL_getn(L, -1);
            for (int i = 1; i <= n; i++) {
                lua_rawgeti(L, -1, i);
                if (lua_type(L, -1) == LUA_TSTRING)
                    out.insert(lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
    }
}

static int l_EntityCategoryFilterDown(lua_State* L) {
    lua_newtable(L);
    int result = lua_gettop(L);
    int out_idx = 1;
    if (!osc::lua::is_category(L, 1) || !lua_istable(L, 2)) return 1;

    auto* store = osc::lua::LuaState::get_blueprint_store(L);

    for (int i = 1; ; i++) {
        lua_rawgeti(L, 2, i);
        if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
        int entry_idx = lua_gettop(L);
        bool matches = false;

        if (lua_type(L, entry_idx) == LUA_TSTRING && store) {
            // A blueprint's name.
            const char* id = lua_tostring(L, entry_idx);
            if (const auto* be = store->find(id)) {
                store->push_lua_table(*be, L);
                std::unordered_set<std::string> bp_cats;
                collect_bp_categories(L, -1, bp_cats);
                if (!bp_cats.empty())
                    matches = osc::lua::categories_match(L, 1, bp_cats);
                lua_pop(L, 1); // bp table
            }
        } else if (lua_istable(L, entry_idx)) {
            // A unit.
            if (auto* e = check_entity(L, entry_idx)) {
                if (e->is_unit()) {
                    auto* u = static_cast<sim::Unit*>(e);
                    matches =
                        osc::lua::unit_matches_category(L, 1, u->categories());
                }
            }
        }
        if (matches) {
            lua_pushnumber(L, out_idx++);
            lua_pushvalue(L, entry_idx);
            lua_rawset(L, result);
        }
        lua_pop(L, 1); // entry
    }
    return 1;
}

/// EntityCategoryGetUnitList(category) -> the blueprints of the category. Also takes a list of
/// categories, of which any will do.
static int l_EntityCategoryGetUnitList(lua_State* L) {
    lua_newtable(L);
    int result = lua_gettop(L);

    if (!osc::lua::is_category(L, 1)) return 1;
    auto* store = osc::lua::LuaState::get_blueprint_store(L);
    if (!store) return 1;

    bool is_array = false;
    if (lua_istable(L, 1)) {
        osc::lua::push_category_field(L, 1, "__name");
        bool has_name = !lua_isnil(L, -1);
        lua_pop(L, 1);
        osc::lua::push_category_field(L, 1, "__op");
        bool has_op = !lua_isnil(L, -1);
        lua_pop(L, 1);
        if (!has_name && !has_op) {
            lua_rawgeti(L, 1, 1);
            is_array = osc::lua::is_category(L, -1);
            lua_pop(L, 1);
        }
    }

    auto entries = store->get_all(blueprints::BlueprintType::Unit);
    int out_idx = 1;
    for (const auto* entry : entries) {
        store->push_lua_table(*entry, L);
        int bp_tbl = lua_gettop(L);

        // From CategoriesHash if there is one.
        std::unordered_set<std::string> bp_cats;
        lua_pushstring(L, "CategoriesHash");
        lua_rawget(L, bp_tbl);
        if (lua_istable(L, -1)) {
            int hash_tbl = lua_gettop(L);
            lua_pushnil(L);
            while (lua_next(L, hash_tbl) != 0) {
                if (lua_isstring(L, -2))
                    bp_cats.insert(lua_tostring(L, -2));
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
        if (bp_cats.empty()) {
            lua_pushstring(L, "Categories");
            lua_rawget(L, bp_tbl);
            if (lua_istable(L, -1)) {
                int n = luaL_getn(L, -1);
                for (int i = 1; i <= n; i++) {
                    lua_rawgeti(L, -1, i);
                    if (lua_type(L, -1) == LUA_TSTRING)
                        bp_cats.insert(lua_tostring(L, -1));
                    lua_pop(L, 1);
                }
            }
            lua_pop(L, 1);
        }

        if (!bp_cats.empty()) {
            bool m = false;
            if (!is_array) {
                m = osc::lua::categories_match(L, 1, bp_cats);
            } else {
                int n = luaL_getn(L, 1);
                for (int i = 1; i <= n && !m; i++) {
                    lua_rawgeti(L, 1, i);
                    if (osc::lua::is_category(L, -1))
                        m = osc::lua::categories_match(L, -1, bp_cats);
                    lua_pop(L, 1);
                }
            }
            if (m) {
                lua_pushnumber(L, out_idx++);
                lua_pushstring(L, entry->id.c_str());
                lua_rawset(L, result);
            }
        }
        lua_pop(L, 1); // bp_table
    }
    return 1;
}

/// GetVersion(): a number such as "1.6.6", as retail has it (exe 0x004daa20).
static int l_GetVersion(lua_State* L) {
    lua_pushstring(L, osc::log::version());
    return 1;
}

/// Random([min,] max)
static int l_Random(lua_State* L) {
    static std::mt19937 gen(renderer::is_headless() || renderer::hidden_window()
                                ? std::mt19937::default_seed : std::random_device{}());
    int n = lua_gettop(L);
    if (n == 0) {
        std::uniform_real_distribution<double> dist(0.0, 1.0);
        lua_pushnumber(L, dist(gen));
    } else if (n == 1) {
        int max = static_cast<int>(luaL_checknumber(L, 1));
        std::uniform_int_distribution<int> dist(1, max);
        lua_pushnumber(L, dist(gen));
    } else {
        int min = static_cast<int>(luaL_checknumber(L, 1));
        int max = static_cast<int>(luaL_checknumber(L, 2));
        std::uniform_int_distribution<int> dist(min, max);
        lua_pushnumber(L, dist(gen));
    }
    return 1;
}

/// For the loading screen. Null without a window.
static void (*g_blueprint_progress_hook)() = nullptr;

void set_blueprint_progress_hook(void (*hook)()) {
    g_blueprint_progress_hook = hook;
}

static int l_BlueprintLoaderUpdateProgress(lua_State*) {
    if (!g_blueprint_progress_hook) return 0;

    // Called about 6,500 times, once for each blueprint, so a picture is drawn 15 times a
    // second at most.
    using clock = std::chrono::steady_clock;
    static clock::time_point last{};
    const auto now = clock::now();
    if (now - last < std::chrono::milliseconds(66)) return 0;
    last = now;

    g_blueprint_progress_hook();
    return 0;
}

/// No match, no time.
static int l_GetGameTimeSeconds(lua_State* L) {
    lua_pushnumber(L, 0);
    return 1;
}

/// -1 is an observer.
static int l_GetFocusArmy(lua_State* L) {
    lua_pushnumber(L, -1);
    return 1;
}

static int l_SessionIsReplay(lua_State* L) {
    lua_pushboolean(L, 0);
    return 1;
}

/// MATH_IRound(n): to the nearest, halves to even.
static int l_MATH_IRound(lua_State* L) {
    double n = luaL_checknumber(L, 1);
    lua_pushnumber(L, std::nearbyint(n));
    return 1;
}

/// Rect(x0, y0, x1, y1) — return a table.
static int l_Rect(lua_State* L) {
    lua_newtable(L);
    lua_pushstring(L, "x0"); lua_pushvalue(L, 1); lua_settable(L, -3);
    lua_pushstring(L, "y0"); lua_pushvalue(L, 2); lua_settable(L, -3);
    lua_pushstring(L, "x1"); lua_pushvalue(L, 3); lua_settable(L, -3);
    lua_pushstring(L, "y1"); lua_pushvalue(L, 4); lua_settable(L, -3);
    return 1;
}

static const char* REG_VECTOR_MT = "__osc_vector_mt";

static void push_vector_metatable(lua_State* L) {
    lua_pushstring(L, REG_VECTOR_MT);
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushstring(L, REG_VECTOR_MT);
        lua_pushvalue(L, -2);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
}

/// Vector(x, y, z) — return a table with shared metatable.
static int l_Vector(lua_State* L) {
    double x = luaL_checknumber(L, 1);
    double y = luaL_checknumber(L, 2);
    double z = luaL_checknumber(L, 3);
    lua_newtable(L);
    lua_pushnumber(L, 1); lua_pushnumber(L, x); lua_settable(L, -3);
    lua_pushnumber(L, 2); lua_pushnumber(L, y); lua_settable(L, -3);
    lua_pushnumber(L, 3); lua_pushnumber(L, z); lua_settable(L, -3);
    push_vector_metatable(L);
    lua_setmetatable(L, -2);
    return 1;
}

/// Vector2(x, y) — return a 2-component table with shared metatable.
static int l_Vector2(lua_State* L) {
    double x = luaL_checknumber(L, 1);
    double y = luaL_checknumber(L, 2);
    lua_newtable(L);
    lua_pushnumber(L, 1); lua_pushnumber(L, x); lua_settable(L, -3);
    lua_pushnumber(L, 2); lua_pushnumber(L, y); lua_settable(L, -3);
    push_vector_metatable(L);
    lua_setmetatable(L, -2);
    return 1;
}

static int l_ForkThread(lua_State* L) { lua_pushnil(L); return 1; }
static int l_KillThread(lua_State*) { return 0; }

// Each state has its own ThreadManager in its registry.
static sim::ThreadManager* thread_manager_of(lua_State* L) {
    lua_pushstring(L, "osc_thread_mgr");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* mgr = static_cast<sim::ThreadManager*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return mgr;
}

static int l_CurrentThread(lua_State* L) {
    lua_pushthread(L);
    return 1;
}

/// SuspendCurrentThread(): sleep until ResumeThread (0x004d1610)
static int l_SuspendCurrentThread(lua_State* L) {
    auto* mgr = thread_manager_of(L);
    if (!mgr || !mgr->suspend_current(L))
        return luaL_error(L, "SuspendCurrentThread works in a thread of ForkThread only");
    lua_pushnumber(L, 1);
    return lua_yield(L, 1);
}

/// ResumeThread(thread) (0x004d1730). Also ends a wait for a time, which FAF's Recall.lua
/// counts on.
static int l_ResumeThread(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTHREAD);
    auto* mgr = thread_manager_of(L);
    if (!mgr || !mgr->resume_thread(lua_tothread(L, 1)))
        spdlog::warn("ResumeThread: that thread has ended");
    return 0;
}

static int l_Trace(lua_State*) { return 0; }
static int l_BeginLoggingStats(lua_State*) { return 0; }
static int l_EndLoggingStats(lua_State*) { return 0; }
static int l_AITarget(lua_State*) { return 0; }
static int l_SecondsPerTick(lua_State* L) { lua_pushnumber(L, 0.1); return 1; }

static int l_STR_GetTokens(lua_State* L) {
    const char* str = luaL_checkstring(L, 1);
    const char* delim = luaL_checkstring(L, 2);

    lua_newtable(L);
    int idx = 1;
    std::string s(str);
    std::string d(delim);

    size_t pos = 0;
    while (true) {
        auto found = s.find(d, pos);
        std::string token = s.substr(pos, found - pos);
        if (!token.empty()) {
            lua_pushnumber(L, idx++);
            lua_pushstring(L, token.c_str());
            lua_settable(L, -3);
        }
        if (found == std::string::npos) break;
        pos = found + d.size();
    }

    return 1;
}

/// STR_itox and STR_xtoi: hexadecimal.
static int l_STR_itox(lua_State* L) {
    int n = static_cast<int>(luaL_checknumber(L, 1));
    char buf[32];
    snprintf(buf, sizeof(buf), "%x", n);
    lua_pushstring(L, buf);
    return 1;
}

static int l_STR_xtoi(lua_State* L) {
    const char* str = luaL_checkstring(L, 1);
    unsigned int val = 0;
    sscanf(str, "%x", &val);
    lua_pushnumber(L, val);
    return 1;
}

/// EnumColorNames() -> the names a colour string may be
static int l_EnumColorNames(lua_State* L) {
    lua_newtable(L);
    int i = 0;
    for (const auto name : core::color_names()) {
        lua_pushlstring(L, name.data(), name.size());
        lua_rawseti(L, -2, ++i);
    }
    return 1;
}

/// True for whatever has no object of the engine behind it. The interface's own version also
/// asks whether a control is destroyed.
static int l_IsDestroyed(lua_State* L) {
    if (!lua_istable(L, 1)) {
        lua_pushboolean(L, 1);
        return 1;
    }
    lua_pushstring(L, "Dead");
    lua_rawget(L, 1);
    bool dead = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    if (dead) {
        lua_pushboolean(L, 1);
        return 1;
    }
    lua_pushstring(L, "_c_object");
    lua_rawget(L, 1);
    bool live = lua_isuserdata(L, -1) && lua_touserdata(L, -1) != nullptr;
    lua_pop(L, 1);
    lua_pushboolean(L, live ? 0 : 1);
    return 1;
}

/// In every state, the init file's included.
static void register_core_bindings(LuaState& state) {
    state.register_function("LOG", log::l_LOG);
    state.register_function("print", log::l_print);
    state.register_function("WARN", log::l_WARN);
    state.register_function("SPEW", log::l_SPEW);
    state.register_function("_ALERT", log::l_ALERT);
    state.register_function("AddConsoleOutputReciever", log::l_AddConsoleOutputReciever);
    state.register_function("RemoveConsoleOutputReciever", log::l_RemoveConsoleOutputReciever);

    state.register_function("SHGetFolderPath", l_SHGetFolderPath);
}

void register_init_bindings(LuaState& state) {
    register_core_bindings(state);

    state.register_table_function("io", "dir", l_io_dir);

}

void register_blueprint_bindings(LuaState& state) {
    // The sim and user states never run the init file.
    register_core_bindings(state);

    state.register_function("doscript", l_doscript);
    state.register_function("dofile", l_dofile);
    state.register_function("DiskFindFiles", l_DiskFindFiles);
    state.register_function("DiskGetFileInfo", l_DiskGetFileInfo);
    state.register_function("exists", l_exists);
    state.register_function("DiskToLocal", l_DiskToLocal);

    state.register_function("Basename", l_Basename);
    state.register_function("Dirname", l_Dirname);
    state.register_function("FileCollapsePath", l_FileCollapsePath);

    state.register_function("Sound", l_Sound);
    state.register_function("ParseEntityCategory", osc::lua::parse_entity_category);
    state.register_function("EntityCategoryContains", l_EntityCategoryContains);
    state.register_function("EntityCategoryEmpty", l_EntityCategoryEmpty);
    state.register_function("EntityCategoryFilterDown", l_EntityCategoryFilterDown);
    state.register_function("EntityCategoryGetUnitList", l_EntityCategoryGetUnitList);
    state.register_function("BlueprintLoaderUpdateProgress", l_BlueprintLoaderUpdateProgress);
    state.register_function("GetVersion", l_GetVersion);
    state.register_function("Random", l_Random);

    state.register_function("MATH_IRound", l_MATH_IRound);
    state.register_function("Rect", l_Rect);
    state.register_function("Vector", l_Vector);
    state.register_function("Vector2", l_Vector2);

    state.register_function("GetGameTimeSeconds", l_GetGameTimeSeconds);
    state.register_function("GetFocusArmy", l_GetFocusArmy);
    state.register_function("SessionIsReplay", l_SessionIsReplay);
    state.register_function("SecondsPerTick", l_SecondsPerTick);
    state.register_function("IsDestroyed", l_IsDestroyed);

    state.register_function("ForkThread", l_ForkThread);
    state.register_function("KillThread", l_KillThread);
    state.register_function("CurrentThread", l_CurrentThread);
    state.register_function("SuspendCurrentThread", l_SuspendCurrentThread);
    state.register_function("ResumeThread", l_ResumeThread);

    state.register_function("STR_GetTokens", l_STR_GetTokens);
    state.register_function("STR_Utf8Len", l_STR_Utf8Len);
    state.register_function("STR_Utf8SubString", l_STR_Utf8SubString);
    state.register_function("STR_itox", l_STR_itox);
    state.register_function("STR_xtoi", l_STR_xtoi);
    state.register_function("EnumColorNames", l_EnumColorNames);

    state.register_function("Trace", l_Trace);
    state.register_function("BeginLoggingStats", l_BeginLoggingStats);
    state.register_function("EndLoggingStats", l_EndLoggingStats);
    state.register_function("AITarget", l_AITarget);

    // Globals that the scripts expect to find.
    state.set_global_table("__diskwatch");
    state.set_global_table("__modules");
    state.set_global_table("__active_mods");
}

} // namespace osc::lua
