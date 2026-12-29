#include "lua/smoke_test.hpp"
#include <spdlog/spdlog.h>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_set>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::lua {

SmokeTestHarness* SmokeTestHarness::s_active_ = nullptr;

void SmokeTestHarness::record(SmokeCategory category, const std::string& name,
                               const std::string& location) {
    EntryKey key{category, name, current_phase_};
    auto it = entries_.find(key);
    if (it != entries_.end()) {
        it->second.count++;
        return;
    }
    u32& phase_count = phase_unique_counts_[current_phase_];
    if (phase_count >= MAX_ISSUES_PER_PHASE) {
        return;
    }
    phase_count++;
    auto& entry = entries_[key];
    entry.first_location = location;
    entry.count = 1;
}

std::vector<SmokeReportEntry> SmokeTestHarness::generate_report() const {
    std::vector<SmokeReportEntry> result;
    result.reserve(entries_.size());
    for (auto& [key, data] : entries_) {
        result.push_back({key.category, key.name, data.first_location,
                          key.phase, data.count});
    }
    // The most frequent first.
    std::sort(result.begin(), result.end(),
              [](const auto& a, const auto& b) { return a.count > b.count; });
    return result;
}

u32 SmokeTestHarness::total_count() const {
    u32 total = 0;
    for (auto& [key, data] : entries_) total += data.count;
    return total;
}

static const char* category_name(SmokeCategory cat) {
    static const char* names[] = {
        "MISSING_GLOBAL", "MISSING_METHOD", "PCALL_ERROR", "WRONG_RETURN"};
    return names[static_cast<int>(cat)];
}

static void format_report(std::ostream& out,
                           const std::vector<SmokeReportEntry>& report,
                           u32 total, bool group_by_phase) {
    out << "=== Smoke Test Report (" << report.size() << " unique issues, "
        << total << " total occurrences) ===\n";

    if (!group_by_phase) {
        for (auto& e : report) {
            out << "  [" << category_name(e.category) << "] " << e.name
                << " x" << e.count << "  (first: " << e.first_location << ")\n";
        }
        return;
    }

    // In the order of their first appearance.
    std::vector<std::string> phases;
    std::unordered_set<std::string> seen;
    for (auto& e : report) {
        if (seen.insert(e.phase).second) {
            phases.push_back(e.phase);
        }
    }

    for (auto& phase : phases) {
        out << "\n--- Phase: " << (phase.empty() ? "(none)" : phase) << " ---\n";
        for (auto& e : report) {
            if (e.phase != phase) continue;
            out << "  [" << category_name(e.category) << "] " << e.name
                << " x" << e.count << "  (first: " << e.first_location << ")\n";
        }
    }
}

void SmokeTestHarness::print_report(bool group_by_phase) const {
    auto report = generate_report();
    std::ostringstream oss;
    format_report(oss, report, total_count(), group_by_phase);
    std::string line;
    std::istringstream iss(oss.str());
    while (std::getline(iss, line)) {
        spdlog::info("{}", line);
    }
}

void SmokeTestHarness::write_report_to_file(const std::string& path,
                                              bool group_by_phase) const {
    auto report = generate_report();
    std::ofstream out(path);
    if (!out.good()) {
        spdlog::error("Failed to open report file: {}", path);
        return;
    }
    format_report(out, report, total_count(), group_by_phase);
}

} // namespace osc::lua

// For an error outside of a protected call. Lua ends the process after this; the registry must
// not be touched.
static int smoke_panic(lua_State* L) {
    const char* msg = lua_tostring(L, -1);
    spdlog::error("SMOKE PANIC (unrecoverable): {}", msg ? msg : "(no message)");
    // The others are caught.
    return 0;
}

// __index of a metatable. Upvalue 1 is the old __index, 2 the name of the type. It stays when
// the harness has gone, so it asks which one is active.
static int smoke_method_index(lua_State* L) {
    lua_pushvalue(L, 2);                    // push key
    lua_rawget(L, lua_upvalueindex(1));     // rawget from original metatable
    if (!lua_isnil(L, -1)) {
        return 1; // Found — return it
    }
    lua_pop(L, 1);

    const char* key = lua_tostring(L, 2);
    if (!key) {
        lua_pushnil(L);
        return 1;
    }

    auto* harness = osc::lua::SmokeTestHarness::active_instance();
    const char* type_name = lua_tostring(L, lua_upvalueindex(2));

    if (harness && type_name) {
        std::string full_name = std::string(type_name) + "." + key;
        lua_Debug ar;
        std::string location = "?";
        if (lua_getstack(L, 1, &ar) && lua_getinfo(L, "Sl", &ar)) {
            location = std::string(ar.source ? ar.source : "?") + ":" + std::to_string(ar.currentline);
        }
        harness->record(osc::lua::SmokeCategory::MissingMethod, full_name, location);
    }

    // A function that does nothing, so that the call goes on.
    lua_pushcfunction(L, [](lua_State*) -> int { return 0; });
    return 1;
}

// __index of the globals.
static int smoke_global_index(lua_State* L) {
    // Only called for a name that is not there.
    const char* key = lua_tostring(L, 2);
    if (!key) {
        lua_pushnil(L);
        return 1;
    }

    auto* harness = osc::lua::SmokeTestHarness::active_instance();

    if (harness) {
        lua_Debug ar;
        std::string location = "?";
        if (lua_getstack(L, 1, &ar) && lua_getinfo(L, "Sl", &ar)) {
            location = std::string(ar.source ? ar.source : "?") +
                       ":" + std::to_string(ar.currentline);
        }
        harness->record(osc::lua::SmokeCategory::MissingGlobal, key, location);
    }

    lua_pushnil(L);
    return 1;
}

namespace osc::lua {

void SmokeTestHarness::install_global_interceptor(lua_State* L) {
    activate();

    lua_newtable(L);
    lua_pushstring(L, "__index");
    lua_pushcfunction(L, smoke_global_index);
    lua_rawset(L, -3);

    // Takes it off the stack.
    lua_setmetatable(L, LUA_GLOBALSINDEX);
}

void SmokeTestHarness::install_method_interceptor(
    lua_State* L, const char* registry_key, const char* type_name) {
    activate();
    lua_pushstring(L, registry_key);
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return; // Metatable not yet created — skip
    }
    int mt = lua_gettop(L);

    // The metatable itself, or a table of methods.
    lua_pushstring(L, "__index");
    lua_rawget(L, mt);
    int old_index = lua_gettop(L);

    // Upvalues: the old __index and the name of the type.
    lua_pushstring(L, "__index");
    lua_pushvalue(L, old_index);                   // upvalue 1: old __index
    lua_pushstring(L, type_name);                  // upvalue 2: type name
    lua_pushcclosure(L, smoke_method_index, 2);
    lua_rawset(L, mt);  // mt.__index = closure

    lua_pop(L, 2); // pop old_index + mt
}

void SmokeTestHarness::install_all_method_interceptors(lua_State* L) {
    struct MtEntry { const char* key; const char* name; };
    static const MtEntry entries[] = {
        {"__osc_proj_mt",      "Projectile"},
        {"__osc_nav_mt",       "Navigator"},
        {"__osc_blip_mt",      "Blip"},
        {"__osc_weapon_mt",    "Weapon"},
        {"__osc_platoon_mt",   "Platoon"},
        {"__osc_ui_unit_mt",   "UIUnit"},
        {"__osc_ieffect_mt",   "IEffect"},
        {"__osc_rotate_mt",    "RotateManipulator"},
        {"__osc_anim_mt",      "AnimManipulator"},
        {"__osc_slide_mt",     "SlideManipulator"},
        {"__osc_aim_mt",       "AimManipulator"},
        {"__osc_coldet_mt",    "CollisionDetector"},
        {"__osc_footplant_mt", "FootPlant"},
        {"__osc_slaver_mt",    "Slaver"},
        {"__osc_storage_mt",   "Storage"},
        {"__osc_thrust_mt",    "Thrust"},
        {"__osc_vector_mt",    "Vector"},
    };
    for (auto& e : entries) {
        install_method_interceptor(L, e.key, e.name);
    }

    // unit_methods and entity_methods are targets of __index themselves, so they get a
    // metatable of their own.
    lua_pushstring(L, "moho");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        struct MohoEntry { const char* field; const char* name; };
        static const MohoEntry moho_entries[] = {
            {"unit_methods",   "Unit"},
            {"entity_methods", "Entity"},
            {"army_methods",   "ArmyBrain"},
        };
        int moho_idx = lua_gettop(L);
        for (auto& me : moho_entries) {
            lua_pushstring(L, me.field);
            lua_rawget(L, moho_idx);
            if (lua_istable(L, -1)) {
                // For names that it does not have.
                lua_newtable(L); // meta-metatable for the methods table
                lua_pushstring(L, "__index");
                lua_newtable(L);                      // upvalue 1 (unused dummy)
                lua_pushstring(L, me.name);           // upvalue 2
                lua_pushcclosure(L, smoke_method_index, 2);
                lua_rawset(L, -3); // meta_mt.__index = closure
                lua_setmetatable(L, -2); // set meta-metatable on moho.X_methods
            }
            lua_pop(L, 1); // pop the field value
        }
    }
    lua_pop(L, 1); // pop moho
}

void SmokeTestHarness::install_panic_handler(lua_State* L) {
    activate();
    lua_atpanic(L, smoke_panic);
}

bool SmokeTestHarness::do_string_logged(lua_State* L, const char* code) {
    int status = luaL_loadbuffer(L, code, strlen(code), "=(string)");
    if (status != 0) {
        const char* err = lua_tostring(L, -1);
        record(SmokeCategory::PcallError, err ? err : "(load error)", "do_string");
        lua_pop(L, 1);
        return false;
    }
    status = lua_pcall(L, 0, 0, 0);
    if (status != 0) {
        const char* err = lua_tostring(L, -1);
        record(SmokeCategory::PcallError, err ? err : "(runtime error)", "do_string");
        lua_pop(L, 1);
        return false;
    }
    return true;
}

bool SmokeTestHarness::do_buffer_logged(lua_State* L, const char* buffer,
                                         size_t len, const char* name) {
    int status = luaL_loadbuffer(L, buffer, len, name);
    if (status != 0) {
        const char* err = lua_tostring(L, -1);
        record(SmokeCategory::PcallError, err ? err : "(load error)", name);
        lua_pop(L, 1);
        return false;
    }
    status = lua_pcall(L, 0, 0, 0);
    if (status != 0) {
        const char* err = lua_tostring(L, -1);
        record(SmokeCategory::PcallError, err ? err : "(runtime error)", name);
        lua_pop(L, 1);
        return false;
    }
    return true;
}

} // namespace osc::lua
