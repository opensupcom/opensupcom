#include "lua/lua_state.hpp"
#include "lua/lua_shape.hpp"
#include "lua/loader_trace.hpp"
#include "lua/lua_profiler.hpp"   // note_cfunction_name
#include "lua/start_script_files.hpp"
#include "core/match_thread.hpp"
#include "vfs/virtual_file_system.hpp"
#include "blueprints/blueprint_store.hpp"

#include <cstdlib>
#include <fstream>
#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lualib.h>
#include <lauxlib.h>
}

namespace osc::lua {

sim::SimState* match_of(lua_State* L) {
    MatchThread::ask("The interface");
    lua_pushstring(L, REG_SIM_STATE);
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* sim = static_cast<sim::SimState*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return sim;
}

namespace {

/// The error that Lua's own `require` raises when a package is not there.
int l_require_unavailable(lua_State* L) {
    return luaL_error(L, "could not load package `%s': game scripts are loaded "
                         "with import or doscript",
                      luaL_checkstring(L, 1));
}

/// Takes away the ways to the computer's files that the base library opens. Retail leaves them
/// (exe 0x00d95e40); this is on purpose, since maps and mods are downloads. `dofile` comes back
/// for the mounted files. `require` keeps its name, because a script of FAF reads it, and an
/// unknown global raises an error.
void close_host_file_access(lua_State* L) {
    for (const char* name : {"loadfile", "dofile"}) {
        lua_pushnil(L);
        lua_setglobal(L, name);
    }
    lua_register(L, "require", l_require_unavailable);
}

/// Lua 5.0 ends the process after this returns, and would do so without a word.
int log_unprotected_error(lua_State* L) {
    const char* message = lua_tostring(L, -1);
    spdlog::critical("Lua error outside a protected call, the engine cannot go "
                     "on: {}", message ? message : "(no message)");
    spdlog::default_logger()->flush();
    // What ends with the program is still in use by the thread that draws.
    if (MatchThread::here()) std::_Exit(EXIT_FAILURE);
    return 0;
}

} // namespace

LuaState::LuaState(StandardLibraries libs) {
    // In every state, also those that tests make.
    install_vm_shape_hooks();

    L_ = lua_open();
    if (!L_) {
        spdlog::error("Failed to create Lua state");
        return;
    }
    lua_atpanic(L_, log_unprotected_error);

    luaopen_base(L_);
    luaopen_table(L_);
    // luaopen_io registers `os` as well as `io` (liolib.c).
    if (libs == StandardLibraries::OsIo) {
        luaopen_io(L_);
        guard_start_script_files(L_);
    }
    luaopen_string(L_);
    luaopen_math(L_);
    luaopen_debug(L_);
    if (libs == StandardLibraries::Base) close_host_file_access(L_);

    // The scripts expect it.
    lua_getglobal(L_, "debug");
    if (lua_istable(L_, -1)) {
        lua_pushstring(L_, "allocatedsize");
        lua_pushcfunction(L_, [](lua_State* L) -> int {
            lua_pushnumber(L, 0);
            return 1;
        });
        lua_rawset(L_, -3);
    }
    lua_pop(L_, 1);

    // LuaPlus: the table that all strings share is the library (exe 0x009924c0), so
    // "str":method() finds its functions there. See luaT_shared in the vendored ltm.c.
    lua_pushstring(L_, "");
    lua_getglobal(L_, "string");
    lua_setmetatable(L_, -2);
    lua_pop(L_, 1);

    // Plain tables share a table as well, and that one is empty and stays so: the library of
    // tables does not set it as that of strings does (exe 0x00993940 beside 0x009924c0, FAF
    // 0x009283a0 and what it adds, 0x0128c2c0). A name of the library is nothing on a plain
    // table, and a script may keep something of its own by it (FAF's profiler: how often each
    // function was called, `next` and `unpack` among them).
}

LuaState::~LuaState() {
    if (L_) {
        lua_close(L_);
    }
}

LuaState::LuaState(LuaState&& other) noexcept : L_(other.L_) {
    other.L_ = nullptr;
}

LuaState& LuaState::operator=(LuaState&& other) noexcept {
    if (this != &other) {
        if (L_) lua_close(L_);
        L_ = other.L_;
        other.L_ = nullptr;
    }
    return *this;
}

void LuaState::register_function(const char* name, int (*fn)(lua_State*)) {
    note_cfunction_name(fn, name);
    lua_register(L_, name, fn);
}

void LuaState::register_table_function(const char* table_name,
                                         const char* func_name,
                                         int (*fn)(lua_State*)) {
    lua_getglobal(L_, table_name);
    if (!lua_istable(L_, -1)) {
        lua_pop(L_, 1);
        lua_newtable(L_);
        lua_setglobal(L_, table_name);
        lua_getglobal(L_, table_name);
    }
    note_cfunction_name(fn, (std::string(table_name) + "." + func_name).c_str());
    lua_pushstring(L_, func_name);
    lua_pushcfunction(L_, fn);
    lua_settable(L_, -3);
    lua_pop(L_, 1);
}

void LuaState::set_global_string(const char* name, const char* value) {
    lua_pushstring(L_, value);
    lua_setglobal(L_, name);
}

void LuaState::set_global_bool(const char* name, bool value) {
    lua_pushboolean(L_, value ? 1 : 0);
    lua_setglobal(L_, name);
}

void LuaState::set_global_table(const char* name) {
    lua_newtable(L_);
    lua_setglobal(L_, name);
}

/// lua_tostring returns null for an error that is neither text nor number, so that is reported
/// by its type.
static std::string pop_lua_error(lua_State* L) {
    const char* msg = lua_tostring(L, -1);
    std::string out = msg ? msg
                          : std::string("(non-string error object: ") +
                                lua_typename(L, lua_type(L, -1)) + ")";
    lua_pop(L, 1);
    return out;
}

Result<void> LuaState::do_string(std::string_view code) {
    int status = luaL_loadbuffer(L_, code.data(), code.size(), "=string");
    if (status != 0) {
        return Error(pop_lua_error(L_));
    }

    status = lua_pcall(L_, 0, LUA_MULTRET, 0);
    if (status != 0) {
        return Error(pop_lua_error(L_));
    }

    return {};
}

Result<void> LuaState::do_file(const fs::path& path) {
    // Opening a folder or a pipe can succeed, and then has no size to read.
    std::error_code ec;
    if (!fs::is_regular_file(path, ec))
        return Error("Not a file: " + path.string());
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return Error("Failed to open file: " + path.string());
    }

    const auto size = file.tellg();
    if (size < 0) return Error("Failed to read file: " + path.string());
    file.seekg(0, std::ios::beg);

    std::vector<char> buffer(static_cast<size_t>(size));
    if (!file.read(buffer.data(), size)) {
        return Error("Failed to read file: " + path.string());
    }

    return do_buffer(buffer.data(), buffer.size(),
                     ("@" + path.string()).c_str());
}

Result<void> LuaState::do_buffer(const char* buf, size_t len,
                                   const char* name) {
    if (len >= 3 && static_cast<unsigned char>(buf[0]) == 0xEF &&
        static_cast<unsigned char>(buf[1]) == 0xBB &&
        static_cast<unsigned char>(buf[2]) == 0xBF) {
        buf += 3;
        len -= 3;
    }

    // Files that the engine runs itself, recorded like the others. What kind of load it is the
    // caller says (set_next_load_role).
    const bool traceable = loader_trace_enabled() && name && name[0] == '@';
    unsigned span = 0;
    if (traceable) {
        span = begin_load(L_, "do_buffer", name + 1,
                          vfs::VirtualFileSystem::normalize(name + 1),
                          take_next_load_role(), take_next_root_id(),
                          "caller-env", get_vfs(L_), buf, len);
    }

    int status = luaL_loadbuffer(L_, buf, len, name);
    if (status != 0) {
        auto err = pop_lua_error(L_);
        finalize_load(span, "compile-error", err);
        return Error(err);
    }

    status = lua_pcall(L_, 0, 0, 0);
    if (status != 0) {
        auto err = pop_lua_error(L_);
        finalize_load(span, "runtime-error", err);
        return Error(err);
    }
    finalize_load(span, "success", "");

    return {};
}

void LuaState::set_vfs(vfs::VirtualFileSystem* vfs) {
    lua_pushlightuserdata(L_, vfs);
    lua_setglobal(L_, REG_VFS);
}

void LuaState::set_blueprint_store(blueprints::BlueprintStore* store) {
    lua_pushlightuserdata(L_, store);
    lua_setglobal(L_, REG_BLUEPRINT_STORE);
}

vfs::VirtualFileSystem* LuaState::get_vfs(lua_State* L) {
    lua_getglobal(L, REG_VFS);
    auto* vfs = static_cast<vfs::VirtualFileSystem*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return vfs;
}

blueprints::BlueprintStore* LuaState::get_blueprint_store(lua_State* L) {
    lua_getglobal(L, REG_BLUEPRINT_STORE);
    auto* store = static_cast<blueprints::BlueprintStore*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return store;
}

} // namespace osc::lua
