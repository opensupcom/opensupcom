#pragma once

// Lists every unit and weapon in the blueprints and says which of them a long run has used.
// Living units are sampled, so one that was made and lost between two samples is missed: read
// "never seen" as "look at it".

#include "core/types.hpp"

#include <map>
#include <set>
#include <string>
#include <vector>

struct lua_State;

namespace osc::sim {

class EntityRegistry;

class CoverageAudit {
public:
    static CoverageAudit& instance();

    bool enabled = false;

    struct WeaponEntry {
        std::string unit_bp;
        std::string label;
        std::string category;   // blueprint WeaponCategory, verbatim
        std::string projectile; // ProjectileId, verbatim ('' if none)
        bool nuke = false;
        bool beam = false;
        f32 damage = 0;
    };

    /// Reads __blueprints. A later call replaces the lists.
    void build_catalogue(lua_State* L);

    /// Adds the blueprints of the living units to those that have been seen.
    void sample_living_units(const EntityRegistry& registry);

    void record_fire(const std::string& unit_bp, const std::string& label);

    /// Whether projectiles had their DamageData when their OnImpact ran.
    struct ImpactCensus {
        u64 total = 0;
        u64 with_lua_table = 0;
        u64 with_onimpact = 0;      // a callable OnImpact was found
        u64 onimpact_error = 0;     // it was called and raised
        u64 damagedata_table = 0;   // self.DamageData is a table
        u64 damagedata_nil = 0;     // ...and here it is not
        u64 damagedata_empty = 0;   // a table, but with no DamageAmount
        /// No script handled the impact, so the shot did no damage.
        u64 shots_lost = 0;
    };

    void record_impact(const std::string& proj_bp, bool has_lua_table,
                       bool has_onimpact, int damagedata_state);

    /// Where the OnImpact that ran is defined.
    void record_impact_source(const std::string& source, int linedefined);

    void record_damagedata_type(const char* type_name);

    /// self.Impacts after OnImpact, -1 without it.
    void record_impacts_field(int value);
    void record_impact_outcome(bool onimpact_errored, bool shot_lost);

    enum : int { DD_NIL = 0, DD_TABLE = 1, DD_EMPTY = 2 };

    void report() const;

    size_t catalogue_units() const { return unit_catalogue_.size(); }
    size_t catalogue_weapons() const { return weapons_.size(); }

private:
    static std::string key(const std::string& bp, const std::string& label) {
        return bp + "|" + label;
    }

    std::vector<WeaponEntry> weapons_;
    std::set<std::string> unit_catalogue_;
    std::map<std::string, std::string> unit_tier_;
    std::set<std::string> units_seen_;
    std::map<std::string, u64> fired_;

    ImpactCensus impacts_;
    std::map<std::string, u64> dd_nil_by_proj_;
    /// Impacts of projectiles whose table has no OnImpact, by blueprint.
    std::map<std::string, u64> no_onimpact_by_proj_;
    /// "source:linedefined" of the OnImpact actually invoked -> count.
    std::map<std::string, u64> onimpact_source_;
    std::map<std::string, u64> dd_type_;
    std::map<int, u64> impacts_field_;
};

} // namespace osc::sim
