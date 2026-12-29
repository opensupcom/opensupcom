#include "blueprints/blueprint_store.hpp"

#include <algorithm>
#include <vector>
#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::blueprints {

const char* blueprint_type_name(BlueprintType type) {
    switch (type) {
    case BlueprintType::Unit: return "Unit";
    case BlueprintType::Projectile: return "Projectile";
    case BlueprintType::Prop: return "Prop";
    case BlueprintType::Mesh: return "Mesh";
    case BlueprintType::Beam: return "Beam";
    case BlueprintType::Emitter: return "Emitter";
    case BlueprintType::TrailEmitter: return "TrailEmitter";
    }
    return "Unknown";
}

// -- A check of what is handed out --
// A reference is only good in the Lua state that made it, and all kinds of blueprints share one
// list of names. Either can give a wrong table, so the table itself is asked for its
// BlueprintId.
static bool g_audit_enabled = false;
static u64 g_audit_calls = 0;
static u64 g_audit_bad = 0;
static u64 g_audit_fallbacks = 0;

void set_blueprint_lookup_audit(bool on) { g_audit_enabled = on; }
u64 blueprint_lookup_audit_failures() { return g_audit_bad; }
u64 blueprint_lookup_audit_calls() { return g_audit_calls; }
u64 blueprint_lookup_fallbacks() { return g_audit_fallbacks; }

void note_blueprint_lookup_fallback(const char* blueprint_id,
                                    const char* reason) {
    if (g_audit_fallbacks++ < 20 && g_audit_enabled) {
        spdlog::warn("[BP-AUDIT] GetBlueprint('{}') fell back to the store: {}",
                     blueprint_id ? blueprint_id : "?",
                     reason ? reason : "?");
    }
}

BlueprintStore::BlueprintStore(lua_State* L) : L_(L) {}

BlueprintStore::~BlueprintStore() {
    // Unless the state is gone already.
    for (auto& [id, entry] : blueprints_) {
        if (L_ && entry.lua_ref != -1) {
            luaL_unref(L_, LUA_REGISTRYINDEX, entry.lua_ref);
        }
        if (entry.aux_state && entry.aux_lua_ref != -1) {
            luaL_unref(entry.aux_state, LUA_REGISTRYINDEX,
                       entry.aux_lua_ref);
        }
    }
}

void BlueprintStore::register_blueprint(lua_State* L, BlueprintType type,
                                          int stack_index) {
    // Copied, because the text is only there while it is on the stack.
    std::string id;
    lua_pushstring(L, "BlueprintId");
    lua_gettable(L, stack_index);
    if (lua_isstring(L, -1) && lua_strlen(L, -1) > 0) {
        id = lua_tostring(L, -1);
    }
    lua_pop(L, 1);

    if (id.empty()) {
        lua_pushstring(L, "Source");
        lua_gettable(L, stack_index);
        if (lua_isstring(L, -1)) {
            id = lua_tostring(L, -1);
        }
        lua_pop(L, 1);
    }

    if (id.empty()) {
        spdlog::debug("Blueprint with no BlueprintId or Source, skipping");
        return;
    }

    std::string source;
    lua_pushstring(L, "Source");
    lua_gettable(L, stack_index);
    if (lua_isstring(L, -1)) {
        source = lua_tostring(L, -1);
    }
    lua_pop(L, 1);
    std::transform(id.begin(), id.end(), id.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    lua_pushvalue(L, stack_index);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);

    // The same name for two kinds: counted, because one replaces the other.
    {
        auto it = blueprints_.find(id);
        if (it != blueprints_.end() && it->second.type != type) {
            collisions_++;
            if (collisions_ <= 20) {
                spdlog::warn("[BP-AUDIT] blueprint ID collision: '{}' "
                             "registered as {} ({}) then as {} ({})",
                             id, blueprint_type_name(it->second.type),
                             it->second.source, blueprint_type_name(type),
                             source);
            }
        }
    }

    auto& entry = blueprints_[id];
    entry.type = type;
    entry.id = id;
    if (entry.source.empty()) entry.source = std::move(source);

    if (L == L_) {
        if (entry.lua_ref != -1)
            luaL_unref(L_, LUA_REGISTRYINDEX, entry.lua_ref);
        entry.lua_ref = ref;
    } else {
        // For a second state, the interface's. Another one takes its place.
        if (entry.aux_state == L && entry.aux_lua_ref != -1)
            luaL_unref(L, LUA_REGISTRYINDEX, entry.aux_lua_ref);
        entry.aux_state = L;
        entry.aux_lua_ref = ref;
    }
}

const BlueprintEntry* BlueprintStore::find(std::string_view id) const {
    std::string key(id);
    std::transform(key.begin(), key.end(), key.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    auto it = blueprints_.find(key);
    return (it != blueprints_.end()) ? &it->second : nullptr;
}

std::vector<const BlueprintEntry*> BlueprintStore::get_all(
    BlueprintType type) const {
    std::vector<const BlueprintEntry*> result;
    for (const auto& [id, entry] : blueprints_) {
        if (entry.type == type) {
            result.push_back(&entry);
        }
    }
    // In the order of names, because scripts go through the list and must not depend on the
    // order of a hash table.
    std::sort(result.begin(), result.end(),
              [](const BlueprintEntry* a, const BlueprintEntry* b) {
                  return a->id < b->id;
              });
    return result;
}

size_t BlueprintStore::count(BlueprintType type) const {
    size_t c = 0;
    for (const auto& [id, entry] : blueprints_) {
        if (entry.type == type) c++;
    }
    return c;
}

void BlueprintStore::push_lua_table(const BlueprintEntry& entry) const {
    if (entry.lua_ref == -1) { lua_pushnil(L_); return; }
    lua_rawgeti(L_, LUA_REGISTRYINDEX, entry.lua_ref);
}

void BlueprintStore::push_lua_table(const BlueprintEntry& entry, lua_State* L) const {
    // The second state has its own reference. All others, coroutines too, use the first.
    int ref = entry.lua_ref;
    if (L == entry.aux_state && entry.aux_lua_ref != -1)
        ref = entry.aux_lua_ref;
    if (ref == -1) { lua_pushnil(L); return; }
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    if (g_audit_enabled) audit_pushed_table(entry, L);
}

void BlueprintStore::audit_pushed_table(const BlueprintEntry& entry,
                                        lua_State* L) const {
    g_audit_calls++;
    int ref = (L == entry.aux_state && entry.aux_lua_ref != -1)
                  ? entry.aux_lua_ref : entry.lua_ref;
    if (!lua_istable(L, -1)) {
        if (g_audit_bad++ < 40) {
            spdlog::error("[BP-AUDIT] '{}' ({}) resolved to a {} — ref {} is "
                          "not a blueprint table in this Lua state",
                          entry.id, blueprint_type_name(entry.type),
                          lua_typename(L, lua_type(L, -1)), ref);
        }
        return;
    }
    lua_pushstring(L, "BlueprintId");
    lua_rawget(L, -2);
    std::string got = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    std::transform(got.begin(), got.end(), got.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    if (got != entry.id) {
        if (g_audit_bad++ < 40) {
            spdlog::error("[BP-AUDIT] asked for '{}' ({}) but got a table whose "
                          "BlueprintId is '{}' (ref {})",
                          entry.id, blueprint_type_name(entry.type),
                          got.empty() ? "<none>" : got.c_str(), ref);
        }
    }
}

std::optional<std::string> BlueprintStore::get_string_field(
    const BlueprintEntry& entry, const char* field) const {
    return get_string_field(entry, field, L_);
}

std::optional<std::string> BlueprintStore::get_string_field(
    const BlueprintEntry& entry, const char* field, lua_State* L) const {
    push_lua_table(entry, L);
    lua_pushstring(L, field);
    lua_gettable(L, -2);
    std::optional<std::string> result;
    if (lua_isstring(L, -1)) {
        result = lua_tostring(L, -1);
    }
    lua_pop(L, 2); // pop value and table
    return result;
}

std::optional<double> BlueprintStore::get_number_field(
    const BlueprintEntry& entry, const char* field) const {
    return get_number_field(entry, field, L_);
}

std::optional<double> BlueprintStore::get_number_field(
    const BlueprintEntry& entry, const char* field, lua_State* L) const {
    push_lua_table(entry, L);
    lua_pushstring(L, field);
    lua_gettable(L, -2);
    std::optional<double> result;
    if (lua_isnumber(L, -1)) {
        result = lua_tonumber(L, -1);
    }
    lua_pop(L, 2);
    return result;
}

void BlueprintStore::log_statistics() const {
    spdlog::info("Blueprint loading complete:");
    spdlog::info("  Units:        {}",
                 count(BlueprintType::Unit));
    spdlog::info("  Projectiles:  {}",
                 count(BlueprintType::Projectile));
    spdlog::info("  Meshes:       {}",
                 count(BlueprintType::Mesh));
    spdlog::info("  Props:        {}",
                 count(BlueprintType::Prop));
    spdlog::info("  Emitters:     {}",
                 count(BlueprintType::Emitter));
    spdlog::info("  Beams:        {}",
                 count(BlueprintType::Beam));
    spdlog::info("  Trails:       {}",
                 count(BlueprintType::TrailEmitter));
    spdlog::info("  Total:        {}", total_count());
}

void BlueprintStore::expose_to_lua(lua_State* L) const {
    // In the order of names: the order in which they are put in shapes the Lua table, and
    // scripts go through it with pairs().
    std::vector<const std::string*> ids;
    ids.reserve(blueprints_.size());
    for (const auto& [id, entry] : blueprints_) ids.push_back(&id);
    std::sort(ids.begin(), ids.end(),
              [](const std::string* a, const std::string* b) { return *a < *b; });

    lua_newtable(L);
    for (const std::string* id : ids) {
        const auto& entry = blueprints_.at(*id);
        lua_pushstring(L, id->c_str());
        lua_rawgeti(L, LUA_REGISTRYINDEX, entry.lua_ref);
        lua_settable(L, -3);
    }
    lua_pushstring(L, "__blueprints");
    lua_pushvalue(L, -2);
    lua_rawset(L, LUA_GLOBALSINDEX);
    lua_pop(L, 1); // pop table
    spdlog::info("Exposed {} blueprints as __blueprints global", blueprints_.size());
}

void BlueprintStore::rebind(lua_State* new_L) {
    L_ = new_L;
    // That state is gone, so nothing is given back.
    for (auto& [id, entry] : blueprints_) {
        entry.lua_ref = -1;
    }
    spdlog::info("BlueprintStore rebound to new Lua state ({} blueprints, refs cleared)",
                 blueprints_.size());
}

} // namespace osc::blueprints
