#pragma once

#include "sim/army_color.hpp"
#include "sim/influence_map.hpp"
#include "core/types.hpp"
#include "sim/build_restrictions.hpp"
#include "sim/entity.hpp"
#include "sim/platoon.hpp"
#include "sim/resource_request.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <memory>
#include <span>
#include <string>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct lua_State;

namespace osc::sim {

struct UnitEconomy;

class EntityRegistry;
class SimState;

enum class Alliance : i32 {
    Enemy = 0,
    Neutral = 1,
    Ally = 2,
};

/// How the game went for an army, in the scripts' own words.
enum class BrainState : i32 {
    InProgress = 0,
    Victory = 1,
    Defeat = 2,
    Draw = 3,
};

struct ResourceState {
    f64 income = 0.0; // before the handicap
    f64 requested = 0.0;
    f64 used = 0.0; // as the original says it, see allocate_resource_requests
    f64 stored = 0.0;
    f64 max_storage = 0.0;
    /// What GiveStorage gave the army itself, apart from its units.
    f64 given_storage = 0.0;
    f64 overflow = 0.0; // what there was no room for in this tick
    f64 shared = 0.0;   // from allies, a part of the income of the next turn
    /// What a script gave and what units gave back, all of it income of the next turn
    /// (exe 0x0058ee74, 0x006b1484).
    f64 given = 0.0;
    /// Since the match began (CEconomy +0x28, exe 0x00626b14). It goes up in the tick of the
    /// reclaim, the income a tick later: FAF's resource bar reckons with that.
    f64 reclaimed = 0.0;
};

struct EconomyState {
    ResourceState mass;
    ResourceState energy;
};

/// One army: what moho.aibrain_methods work on.
class ArmyBrain {
public:
    i32 index() const { return index_; }
    void set_index(i32 i) { index_ = i; }

    const std::string& name() const { return name_; }
    void set_name(const std::string& n) { name_ = n; }

    const std::string& nickname() const { return nickname_; }
    void set_nickname(const std::string& n) { nickname_ = n; }

    /// From 1, as brain:GetFactionIndex answers.
    i32 faction() const { return faction_; }
    void set_faction(i32 f) { faction_ = f; }

    /// Whether a person plays it: `Human` in its ArmySetup (exe 0x0070539c). A civilian is none.
    bool is_human() const { return is_human_; }
    void set_human(bool h) { is_human_ = h; }

    /// Which AI plays it, by the scripts' key ("adaptive"); empty for a human.
    const std::string& ai_personality() const { return ai_personality_; }
    void set_ai_personality(std::string key) { ai_personality_ = std::move(key); }

    bool is_civilian() const { return is_civilian_; }
    void set_civilian(bool c) { is_civilian_ = c; }

    /// Whether the score has a row for it (SetArmyShowScore, exe 0x0071114e).
    bool shows_score() const { return shows_score_; }
    void set_shows_score(bool shown) { shows_score_ = shown; }

    // The result the scripts have announced for this army (Sync.GameResult).
    BrainState state() const { return state_; }
    void set_state(BrainState s) { state_ = s; }

    /// Raised by `SetArmyOutOfGame` and by nothing else: a defeated army, and in FAF the
    /// winners as well when the game is over.
    bool is_out_of_game() const { return out_of_game_; }
    void set_out_of_game() { out_of_game_ = true; }

    /// Whose orders it takes: bit n is the player with the number n (SimInput::source, retail's
    /// valid command sources). The first player's until the session says more.
    u32 command_sources() const { return command_sources_; }
    void set_command_sources(u32 sources) { command_sources_ = sources; }
    bool obeys(u32 source) const { return source < 32 && (command_sources_ >> source & 1) != 0; }
    void set_obeys(u32 source, bool on) {
        if (source >= 32) return;
        const u32 bit = 1u << source;
        command_sources_ = on ? command_sources_ | bit : command_sources_ & ~bit;
    }

    int lua_table_ref() const { return lua_table_ref_; }
    void set_lua_table_ref(int ref) { lua_table_ref_ = ref; }

    EconomyState& economy() { return economy_; }
    const EconomyState& economy() const { return economy_; }

    void set_stored_resources(f64 mass, f64 energy);
    /// `GiveResource`: income of the army's next turn, which puts away what there is
    /// room for and has the rest as excess (exe 0x0058ee74).
    void give_resources(f64 mass, f64 energy);
    /// `GiveStorage`. The army has one storage of its own, for both resources,
    /// and each call says anew what is in it (exe 0x0058f069-0x0058f089): an
    /// amount of energy replaces one of mass given before.
    void give_storage(f64 mass, f64 energy);
    /// A unit that is told to ask for nothing any more gives back what it was granted and has
    /// not used, each time that it is told (exe 0x006b146f). It keeps it as well. Only while
    /// SimState::grants_in_hand(): what the interface says comes between two beats, and by
    /// then the unit's own tick has taken out what it used (0x006b1620). Ours does that on the
    /// next beat, so the credit still shows a beat that is gone.
    void take_back(const UnitEconomy& econ);
    /// Orders the units have accepted, and the last one's type: shows whether the AI still
    /// plays.
    u64 commands_issued() const { return commands_issued_; }
    const std::string& last_command() const { return last_command_; }
    u32 last_command_tick() const { return last_command_tick_; }
    void note_command(const char* name, u32 tick) {
        ++commands_issued_;
        last_command_ = name ? name : "?";
        last_command_tick_ = tick;
    }

    f64 get_economy_income(const std::string& resource_type) const;
    f64 get_economy_requested(const std::string& resource_type) const;
    f64 get_economy_stored(const std::string& resource_type) const;
    f64 get_economy_stored_ratio(const std::string& resource_type) const;
    f64 get_economy_usage(const std::string& resource_type) const;
    /// Income without what was used (exe 0x005968b6), so an army that is short and spends
    /// all it gets stands still. The stat Economy_Trend_* is another number: what is made,
    /// without what is asked for.
    f64 get_economy_trend(const std::string& resource_type) const;

    /// Units are summed by ascending id, since the sum of floats depends on the order. `events`
    /// are this army's economy events.
    void update_economy(const EntityRegistry& registry, f64 dt,
                        std::span<ResourceRequest* const> events = {});
    f64 mass_efficiency() const { return mass_efficiency_; }
    f64 energy_efficiency() const { return energy_efficiency_; }

    i32 unit_cap() const { return unit_cap_; }
    void set_unit_cap(i32 cap) { unit_cap_ = cap; }
    /// While set, has_room_for says yes. The scripts set it for the moment of a transfer of
    /// units.
    bool ignore_unit_cap() const { return ignore_unit_cap_; }
    void set_ignore_unit_cap(bool b) { ignore_unit_cap_ = b; }

    // The part of this army's income that is taken off, 0 to 1. Set in the lobby.
    f64 handicap() const { return handicap_; }
    void set_handicap(f64 h) {
        handicap_ = h < 0.0 ? 0.0 : (h > 0.95 ? 0.95 : h);
    }

    /// A headcount, not what is held against the unit cap.
    i32 live_unit_count(const EntityRegistry& registry) const;

    /// Sum of General.CapCost over the army's units: a wall section charges a
    /// tenth, a drone nothing. A building that is becoming another is free
    /// (state NoCost, exe 0x00704806), for the new one counts.
    f32 army_cap_cost_total(const EntityRegistry& registry) const;
    /// Whether one more unit of this cost stays within the cap (exe 0x0074fda0).
    bool has_room_for(f32 cap_cost, const EntityRegistry& registry) const;

    std::vector<Entity*> get_units(EntityRegistry& registry) const;

    // Nobody begins as an enemy: a new army has itself for an ally and stands in no relation to
    // the rest until a script says so (exe 0x0070553a). Asked what such an army is, the original
    // answers neutral (0x0057ff54), but IsNeutral is false for it (0x0070e670). The missions
    // count on it: the first one's UEF and civilians are named in neither's list.
    void set_alliance(i32 other_army, Alliance alliance);
    Alliance get_alliance(i32 other_army) const;
    bool is_ally(i32 other_army) const;
    bool is_enemy(i32 other_army) const;
    bool is_neutral(i32 other_army) const;

    const Vector3& start_position() const { return start_position_; }
    void set_start_position(const Vector3& pos) { start_position_ = pos; }
    /// The middle of the ground that No Rush leaves the army: its start, and what the
    /// map moves it by (EXE 0x6f67ba).
    Vector3 no_rush_centre() const {
        return {start_position_.x + no_rush_offset_x_, start_position_.y,
                start_position_.z + no_rush_offset_z_};
    }
    void set_no_rush_offset(f32 x, f32 z) {
        no_rush_offset_x_ = x;
        no_rush_offset_z_ = z;
    }

    i32 current_enemy_index() const { return current_enemy_index_; }
    void set_current_enemy_index(i32 idx) { current_enemy_index_ = idx; }

    /// What this army's AI believes of the threats on the map.
    InfluenceMap& influence() { return influence_; }

    /// SetIgnorePlayableRect: the army knows of what is outside the playable part
    /// of the map as well (exe 0x005c83d2).
    bool ignores_playable_rect() const { return ignores_playable_rect_; }
    void set_ignores_playable_rect(bool v) { ignores_playable_rect_ = v; }

    /// CAiBrain+0x5c, written only by SetUpAttackVectorsToArmy (exe 0x00582880). The map is
    /// divided into cells of 32 ogrids. Each empty cell beside one that holds an enemy of the
    /// wanted category gives a record: its centre, and the way to that neighbour. Without a
    /// current enemy the old records stay.
    struct AttackVector {
        Vector3 p{}; // empty-cell centre (y is 0 in retail's records)
        Vector3 v{}; // offset to the occupied neighbour (components in {0,±32})
    };
    const std::vector<AttackVector>& attack_vectors() const {
        return attack_vectors_;
    }
    std::vector<AttackVector>& attack_vectors() { return attack_vectors_; }
    void clear_attack_vectors() { attack_vectors_.clear(); }

    // --- Platoons ---
    Platoon* create_platoon(const std::string& name);
    Platoon* find_platoon_by_name(const std::string& name);
    /// Destroyed ones included; null once it is freed. A binary search, because ids only grow.
    Platoon* find_platoon(u32 id) const;
    void destroy_platoon(Platoon* p);
    /// Frees the platoons that are destroyed and whose Lua handle has been severed.
    void compact_platoons();

    /// What every type of unit has counted for this army: a row for each blueprint, which
    /// GetCurrentUnits and GetBlueprintStat sum by category. A unit changes it when it is
    /// created, finished and gone (Moho 0x10285e37, 0x1028604d, 0x1028970d, 0x102865f6), and
    /// only one whose General.CapCost is above 0 counts as active or in the history.
    /// Units_BeingBuilt goes up without that condition but comes down with it, a leak that is
    /// retail's.
    /// Units_Active, Units_History, Units_Killed and Enemies_Killed are kept for the blueprint
    /// and for the army; Units_BeingBuilt for the blueprint only; the mass and energy values
    /// for the army only.
    struct BlueprintStats {
        CategorySet categories; ///< copied once per type
        /// Ordered, because queries iterate it.
        std::map<std::string, f64> values;
        f64 get(const std::string& stat) const {
            auto it = values.find(stat);
            return it != values.end() ? it->second : 0.0;
        }
    };
    /// Ordered, because queries iterate it.
    const std::map<std::string, BlueprintStats>& blueprint_stats() const {
        return blueprint_stats_;
    }
    /// `army_total` also adds it to the stat that GetArmyStat reads.
    void add_blueprint_stat(const class Unit& u, const std::string& stat,
                            f64 delta, bool army_total);
    /// Over every blueprint. The form with a category is in the binding.
    f64 blueprint_stat_total(const std::string& stat) const;

    // These four are called once each at the event. The unit's membership state keeps a second
    // call from counting.

    /// Call after OnStopBeingBuilt.
    void on_unit_created_complete(class Unit& u);
    /// Call before OnStartBeingBuilt.
    void on_unit_created_incomplete(class Unit& u);
    /// Call after OnStopBeingBuilt.
    void on_unit_materialized(class Unit& u);
    /// However it left: killed, reclaimed, captured or destroyed by a script.
    void on_unit_released(class Unit& u);

    /// Unit::Kill, once OnKilled has been heard (exe 0x006aeeca to 0x006aeff4): the
    /// army has lost it and what it cost, of an unfinished one what was built of it.
    /// Only the killed are lost: not who was reclaimed, upgraded, given away or
    /// destroyed by a script.
    void on_unit_killed(const class Unit& u);
    /// The army of whoever killed it, if the dead one's holds that for an enemy
    /// (0x006af025 to 0x006af1d8).
    void on_enemy_killed(const class Unit& u);

    u32 units_active_total() const;
    /// Cumulative platoons actually freed, for the census.
    u64 freed_platoons() const { return freed_platoons_; }

    /// Removes the unit from every other platoon first. Returns the platoon that has lost its
    /// last unit by it and will end, or null.
    Platoon* move_unit_to_platoon(Platoon* target, u32 entity_id);
    size_t platoon_count() const { return platoons_.size(); }
    u32 next_platoon_id() const { return next_platoon_id_; }
    Platoon* platoon_at(size_t i) const {
        return i < platoons_.size() ? platoons_[i].get() : nullptr;
    }

    // Which deposits this army has ordered a building for, so that it does not send two
    // engineers. Keyed by the index of the deposit, since positions that have been through Lua
    // do not compare equal. Retail has a map at CAiBrain+0x98.
    void reserve_deposit(i32 idx, u32 builder_id) {
        if (idx >= 0) reserved_deposits_[idx] = builder_id;
    }
    void release_deposit(i32 idx) {
        if (idx >= 0) reserved_deposits_.erase(idx);
    }
    /// The builder that holds this deposit, or 0. The caller checks that it is still alive.
    u32 deposit_reserved_by(i32 idx) const {
        auto it = reserved_deposits_.find(idx);
        return it == reserved_deposits_.end() ? 0 : it->second;
    }
    size_t reserved_deposit_count() const { return reserved_deposits_.size(); }

    const std::string& current_plan() const { return current_plan_; }
    void set_current_plan(const std::string& p) { current_plan_ = p; }

    // What this army has no room for goes to its allies, if the scripts say so.
    bool resource_sharing() const { return resource_sharing_; }
    void set_resource_sharing(bool b) { resource_sharing_ = b; }

    const std::string& skin_name() const { return skin_name_; }
    void set_skin_name(const std::string& s) { skin_name_ = s; }

    // CAiBrain::SetArmyStatsTrigger. Firing removes it: the scripts arm the opposite trigger
    // from inside the handler.
    struct StatsTrigger {
        std::string stat;          // e.g. "Economy_Ratio_Energy"
        std::string trigger_name;  // e.g. "EnergyDepleted" — passed to Lua
        std::string comparator;    // LessThanOrEqual / GreaterThanOrEqual / ...
        f64 value = 0.0;
        // Empty for the stat of the whole army, else the blueprints whose rows are summed.
        std::string category;
    };
    void set_stats_trigger(const StatsTrigger& t) { stats_triggers_.push_back(t); }
    /// Retail compares names without case (Moho 0x102e51a0).
    void remove_stats_trigger(const std::string& trigger_name) {
        auto ieq = [](const std::string& a, const std::string& b) {
            return a.size() == b.size() &&
                   std::equal(a.begin(), a.end(), b.begin(),
                              [](unsigned char x, unsigned char y) {
                                  return std::tolower(x) == std::tolower(y);
                              });
        };
        stats_triggers_.erase(
            std::remove_if(stats_triggers_.begin(), stats_triggers_.end(),
                           [&](const StatsTrigger& t) {
                               return ieq(t.trigger_name, trigger_name);
                           }),
            stats_triggers_.end());
    }
    /// Those whose comparison holds, taken out before their handlers run, because a handler
    /// arms them again.
    std::vector<StatsTrigger> take_fired_stats_triggers(lua_State* L = nullptr);

    void set_stat(const std::string& key, f64 value) { stats_[key] = value; }
    f64 get_stat(const std::string& key, f64 default_val = 0.0) const {
        auto it = stats_.find(key);
        return it != stats_.end() ? it->second : default_val;
    }
    void add_stat(const std::string& key, f64 delta) { stats_[key] += delta; }

    // A category expression in retail's grammar, such as "(TECH3 + TECH2) * SUPPORTFACTORY".
    // The order of the calls matters, see sim/build_restrictions.hpp.
    void add_build_restriction(const std::string& expression) {
        build_restrictions_.add(expression);
    }
    void remove_build_restriction(const std::string& expression) {
        build_restrictions_.remove(expression);
    }
    const BuildRestrictions& build_restrictions() const {
        return build_restrictions_;
    }
    /// Needs the Lua state to evaluate category expressions.
    bool is_build_restricted(
        lua_State* L,
        const std::unordered_set<std::string>& blueprint_categories) const;

    // Which colours there are: sim/army_color.hpp.
    void set_color(const ArmyColor& color) {
        color_ = icon_color_ = color; // exe 0x00710a11: SetArmyColorIndex and SetArmyColor set both
    }
    /// The second one of an army. Nothing is drawn with it: GetArmiesTable gives it out.
    void set_icon_color(const ArmyColor& color) { icon_color_ = color; }
    const ArmyColor& icon_color() const { return icon_color_; }
    const ArmyColor& color() const { return color_; }

private:
    friend class SimState;  // its digest reads the private state

    i32 index_ = 0;
    std::string name_;
    std::string nickname_;
    std::string ai_personality_;
    i32 faction_ = 1;
    bool is_human_ = true;
    bool is_civilian_ = false;

    BrainState state_ = BrainState::InProgress;
    bool out_of_game_ = false;
    u32 command_sources_ = 1;
    int lua_table_ref_ = -2; // LUA_NOREF

    EconomyState economy_;
    f64 mass_efficiency_ = 1.0;
    f64 energy_efficiency_ = 1.0;
    i32 unit_cap_ = 1000;
    bool ignore_unit_cap_ = false;
    f64 handicap_ = 0.0;

    std::unordered_map<i32, Alliance> alliances_;
    Vector3 start_position_;
    f32 no_rush_offset_x_ = 0, no_rush_offset_z_ = 0;
    i32 current_enemy_index_ = -1; // -1 = no current enemy
    ArmyColor color_ = {255, 255, 255};
    ArmyColor icon_color_ = {255, 255, 255};

    std::string current_plan_;
    bool resource_sharing_ = false;
    std::string skin_name_;
    BuildRestrictions build_restrictions_;
    u64 commands_issued_ = 0;
    std::string last_command_;
    u32 last_command_tick_ = 0;
    std::unordered_map<std::string, f64> stats_;
    std::vector<StatsTrigger> stats_triggers_;
    InfluenceMap influence_;
    bool ignores_playable_rect_ = false;
    bool shows_score_ = true;
    std::vector<AttackVector> attack_vectors_;

    std::vector<std::unique_ptr<Platoon>> platoons_;
    u64 freed_platoons_ = 0;
    std::map<std::string, BlueprintStats> blueprint_stats_;
    std::unordered_map<i32, u32> reserved_deposits_; // deposit index -> builder
    u32 next_platoon_id_ = 1;
};

} // namespace osc::sim
