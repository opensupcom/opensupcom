#pragma once

#include "core/types.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct lua_State;

namespace osc::blueprints {

enum class BlueprintType {
    Unit,
    Projectile,
    Prop,
    Mesh,
    Beam,
    Emitter,
    TrailEmitter,
};

const char* blueprint_type_name(BlueprintType type);

/// Checks with every push_lua_table that the table is the blueprint that was asked for. For a
/// test; off otherwise.
void set_blueprint_lookup_audit(bool on);
u64 blueprint_lookup_audit_failures();
u64 blueprint_lookup_audit_calls();

/// Entity:GetBlueprint has not found it in its own state and has used the store's reference.
/// Always counted, and logged while the check above is on.
void note_blueprint_lookup_fallback(const char* blueprint_id,
                                    const char* reason);
u64 blueprint_lookup_fallbacks();

struct BlueprintEntry {
    BlueprintType type;
    std::string id;     ///< Lowercase blueprint ID (e.g., "uel0001")
    std::string source; ///< Source file path
    int lua_ref = -1;   ///< Lua registry ref in the primary state (L_)
    /// The reference of a second state, the interface's, which loads all blueprints as well. A
    /// reference is only good in its own state.
    lua_State* aux_state = nullptr;
    int aux_lua_ref = -1;
};

/// All blueprints, as references to their Lua tables.
class BlueprintStore {
public:
    explicit BlueprintStore(lua_State* L);
    ~BlueprintStore();

    /// By the Register*Blueprint functions. The name is the table's BlueprintId.
    void register_blueprint(lua_State* L, BlueprintType type, int stack_index);

    const BlueprintEntry* find(std::string_view id) const;

    std::vector<const BlueprintEntry*> get_all(BlueprintType type) const;

    size_t count(BlueprintType type) const;

    size_t total_count() const { return blueprints_.size(); }

    /// In the state of the store.
    void push_lua_table(const BlueprintEntry& entry) const;

    /// For a coroutine.
    void push_lua_table(const BlueprintEntry& entry, lua_State* L) const;

    /// In the state of the store.
    std::optional<std::string> get_string_field(
        const BlueprintEntry& entry, const char* field) const;
    /// For a coroutine.
    std::optional<std::string> get_string_field(
        const BlueprintEntry& entry, const char* field, lua_State* L) const;

    /// In the state of the store.
    std::optional<double> get_number_field(
        const BlueprintEntry& entry, const char* field) const;
    /// For a coroutine.
    std::optional<double> get_number_field(
        const BlueprintEntry& entry, const char* field, lua_State* L) const;

    void log_statistics() const;

    /// The global `__blueprints`. After all of them are there.
    void expose_to_lua(lua_State* L) const;

    /// For the state of a new match. The old one is gone, so its references are only forgotten;
    /// those of the interface stay. load_blueprints() has to run again.
    void rebind(lua_State* new_L);

    /// How often two kinds had the same name.
    u64 id_collisions() const { return collisions_; }

private:
    /// See set_blueprint_lookup_audit.
    void audit_pushed_table(const BlueprintEntry& entry, lua_State* L) const;

    lua_State* L_;
    std::unordered_map<std::string, BlueprintEntry> blueprints_;
    u64 collisions_ = 0;
};

} // namespace osc::blueprints
