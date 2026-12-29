#pragma once

#include "core/types.hpp"
#include "sim/entity.hpp"

#include <string>
#include <map>
#include <unordered_map>
#include <vector>

namespace osc::sim {

class EntityRegistry;

class Platoon {
public:
    u32 platoon_id() const { return platoon_id_; }
    void set_platoon_id(u32 id) { platoon_id_ = id; }

    i32 army_index() const { return army_index_; }
    void set_army_index(i32 a) { army_index_ = a; }

    const std::string& name() const { return name_; }
    void set_name(const std::string& n) { name_ = n; }

    /// Named with UniquelyNamePlatoon, as ArmyPool is. The first argument of MakePlatoon is
    /// only a template's name. Retail frees an empty platoon unless it has such a name (Moho
    /// 0x102da3c0).
    bool uniquely_named() const { return uniquely_named_; }
    void set_uniquely_named(const std::string& n) {
        name_ = n;
        uniquely_named_ = true;
    }

    int lua_table_ref() const { return lua_table_ref_; }
    void set_lua_table_ref(int ref) { lua_table_ref_ = ref; }

    bool destroyed() const { return destroyed_; }
    void mark_destroyed() { destroyed_ = true; }

    /// For the log.
    u32 created_tick() const { return created_tick_; }
    void set_created_tick(u32 t) { created_tick_ = t; }

    void add_unit(u32 entity_id);
    /// True once this platoon has ever held a unit.
    bool had_units() const { return had_units_; }
    void remove_unit(u32 entity_id);
    bool has_unit(u32 entity_id) const;
    const std::vector<u32>& unit_ids() const { return unit_ids_; }

    Vector3 get_position(const EntityRegistry& registry) const;

    const std::string& plan_name() const { return plan_name_; }
    void set_plan_name(const std::string& p) { plan_name_ = p; }

    // Native squads retain the formation chosen when the squad is created.
    void set_unit_squad(u32 entity_id, const std::string& squad);
    const std::string& get_unit_squad(u32 entity_id) const;
    void ensure_squad(const std::string& squad, const std::string& formation);
    const std::string& squad_formation(const std::string& squad) const;
    const std::map<std::string, std::string>& squad_formations() const {
        return squad_formations_;
    }

    // SetPlatoonFormationOverride (CPlatoon+0xc4): with one, all squads get a single order in
    // formation.
    const std::string& formation_override() const { return formation_override_; }
    void set_formation_override(const std::string& value) {
        formation_override_ = value;
    }

    // For each squad its own list: SetPrioritizedTargetList writes it and FindPrioritizedUnit
    // reads it.
    int priority_targets_ref(const std::string& squad) const;
    void set_priority_targets_ref(const std::string& squad, int ref);

private:
    u32 platoon_id_ = 0;
    i32 army_index_ = -1;
    std::string name_;
    int lua_table_ref_ = -2; // LUA_NOREF
    bool destroyed_ = false;
    std::string plan_name_;
    std::vector<u32> unit_ids_;
    bool had_units_ = false;
    u32 created_tick_ = 0;
    bool uniquely_named_ = false;
    std::unordered_map<u32, std::string> squad_map_;
    std::map<std::string, std::string> squad_formations_;
    std::string formation_override_;
    std::unordered_map<std::string, int> priority_targets_refs_;
};

/// FAF's PlatoonDisband holds a builder back only if the platoon ends at its CreationTime.
/// Counts how often that is so.
struct PlatoonDisbandThrottle {
    u64 disbands = 0;        ///< times this hook saw a Lua-driven disband
    /// A script asked for the end of a platoon that was freed already.
    u64 already_destroyed = 0;
    /// A script asked for the end of the army pool, which is refused.
    u64 army_pool_disbands = 0;
    u64 creation_missing = 0;///< self.CreationTime was nil (OnCreate never ran)
    u64 matched = 0;         ///< CreationTime == GetGameTimeSeconds()
    u64 age_1_tick = 0;      ///< disbanded exactly one tick after creation
    u64 age_older = 0;       ///< disbanded more than one tick after creation
};
PlatoonDisbandThrottle& platoon_disband_throttle();

/// How platoons lose units to others, and how many lose their last one that way.
struct PlatoonReassignCensus {
    u64 moves = 0;            ///< move_unit_to_platoon calls
    u64 pulled_from_live = 0; ///< the unit was still in another live platoon
    u64 emptied_source = 0;   ///< ...and that removal took its last unit
    /// The unit was still in the army pool when a work platoon got it.
    u64 target_not_pool_but_pooled = 0;
};
PlatoonReassignCensus& platoon_reassign_census();

} // namespace osc::sim
