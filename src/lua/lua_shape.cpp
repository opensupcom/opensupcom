#include "lua/lua_shape.hpp"

#include <mutex>
#include <set>
#include <string>

#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>

/// In third_party/lua-5.0/lvm.c.
extern void (*osc_lua_nil_foreach_hook)(lua_State *L);
}

namespace osc::lua {

namespace {

std::mutex g_mutex;
std::set<std::string> g_warned;

} // namespace

bool warn_unreadable_table(const char* binding, int arg, const char* expected) {
    std::string key = std::string(binding) + "#" + std::to_string(arg);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_warned.insert(std::move(key)).second) return false;
    }
    // "[shape]" is there to be searched for.
    spdlog::warn("[shape] {}(arg {}): table has entries but none of the keys "
                 "we read ({}). Returning a degraded/empty answer. This is the "
                 "GetUnitsInRect-vs-Rect class of bug; see "
                 "tools/boundary_shapes.py.",
                 binding, arg, expected);
    return true;
}

std::string lua_caller_location(lua_State* L) {
    lua_Debug ar;
    // Level 1 is the script that called, level 0 this function.
    if (lua_getstack(L, 1, &ar) && lua_getinfo(L, "Sl", &ar))
        return std::string(ar.short_src) + ":" + std::to_string(ar.currentline);
    return "?";
}

bool warn_bad_arg_at(lua_State* L, const char* what, const char* expected) {
    const std::string where = lua_caller_location(L);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_warned.insert(std::string(what) + "@" + where).second)
            return false;
    }
    spdlog::warn("[shape] {} at {}: {}. Returning a degraded/empty answer.",
                 what, where, expected);
    return true;
}

bool table_has_entries(lua_State* L, int idx) {
    if (!lua_istable(L, idx)) return false;
    if (idx < 0) idx = lua_gettop(L) + idx + 1;
    lua_pushnil(L);
    if (lua_next(L, idx) == 0) return false;
    lua_pop(L, 2);  // key + value
    return true;
}

std::size_t shape_warning_count() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_warned.size();
}

void reset_shape_warnings() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_warned.clear();
}

namespace {

/// By the VM, whenever it lets a `for ... in nil` pass.
void report_nil_foreach(lua_State* L) {
    // Here level 0 is the script itself.
    lua_Debug ar;
    std::string where = "?";
    if (lua_getstack(L, 0, &ar) && lua_getinfo(L, "Sl", &ar))
        where = std::string(ar.short_src) + ":" + std::to_string(ar.currentline);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_warned.insert("nil-foreach@" + where).second) return;
    }
    spdlog::debug("[shape] for-in over a nil value at {} — iterating zero "
                  "times, which is what retail's LuaPlus does. Harmless if the "
                  "field is optional; a lead if something downstream is empty.",
                  where);
}

} // namespace

void install_vm_shape_hooks() {
    osc_lua_nil_foreach_hook = &report_nil_foreach;
}

} // namespace osc::lua
