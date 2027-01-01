#pragma once

#include "core/maths.h"
#include "map/footprint.hpp"
#include "sim/build_restrictions.hpp"
#include "sim/air_destination.hpp"
#include "sim/air_combat.hpp"
#include "sim/entity.hpp"
#include "sim/navigator.hpp"
#include "sim/resource_request.hpp"
#include "sim/surface_contact.hpp"
#include "sim/transport_order.hpp"
#include "sim/skirt.hpp"
#include "sim/unit_command.hpp"
#include "sim/weapon.hpp"

#include <limits>
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <memory>
#include <optional>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace osc::sim {

/// What became of the AI's orders to build, for the log.
struct BuildOrderFate {
    u64 issued = 0;          ///< brain:BuildStructure pushed a BuildMobile
    u64 reached_range = 0;   ///< builder got within build range of the site
    u64 start_failed = 0;    ///< start_build refused (site taken, rules, ...)
    u64 progress_failed = 0; ///< progress_build gave up mid-construction
    u64 completed = 0;       ///< a structure actually finished
    u64 cancelled = 0;       ///< the order was cleared out of the queue
    u64 died_holding = 0;    ///< builder destroyed with a build order queued
    std::map<std::string, u64> cancel_by_source;
};
BuildOrderFate& build_order_fate();
BuildOrderFate& build_order_fate(i32 army);

/// For the log: how often a builder went on with an unfinished building, and how often it was
/// refused.
struct BuildResumeCensus {
    u64 succeeded = 0; ///< adopted an existing half-built structure
    u64 refused = 0;   ///< refused: no usable build time in its blueprint
};
BuildResumeCensus& build_resume_census();

/// For the tests: how many builds began, and how many of them out of the builder's reach.
struct BuildStartRangeCensus {
    u64 starts = 0;         ///< BuildMobile start_build calls that created a unit
    u64 out_of_range = 0;   ///< ...where builder-to-site distance exceeded reach
    f64 worst_excess = 0.0; ///< largest (distance - reach), ogrids
    f64 worst_distance = 0.0;
    f64 worst_reach = 0.0;
    u32 worst_builder = 0;
    std::string worst_builder_bp;
    std::string worst_target_bp;
};
BuildStartRangeCensus& build_start_range_census();

/// For the log: what became of the places the AI asked for. A probe is one call of
/// can_build_at.
struct AiBuildSiteCensus {
    u64 accepted_as_asked = 0;
    u64 snapped = 0;
    u64 refused = 0;
    u64 no_slot = 0;
    u64 slot_probes = 0;  ///< can_build_at calls from FindPlaceToBuild
    u64 snap_probes = 0;  ///< can_build_at calls from find_valid_build_site
    std::map<std::string, u64> refused_by_rule;
};
AiBuildSiteCensus& ai_build_site_census();

class Unit;
/// How far a builder may stand to begin.
f32 max_build_distance(lua_State* L, const Unit& builder);

/// For the tests: how many units heard OnKilled and how many were destroyed, those among them
/// that had not been killed, and what became of aircraft that died in the air: told of the
/// impact, or gone before that.
struct DeathCensus {
    u64 on_killed = 0;
    u64 units_destroyed = 0;
    u64 destroyed_unkilled = 0;
    u64 air_deaths = 0;
    u64 air_deaths_impact = 0;
    u64 air_deaths_nofall = 0;
};
DeathCensus& death_census();

/// Attachments refused because a transport would have been inside itself.
u64& transport_cycles_refused();

/// Attachments refused because no bone of the cargo's class was free.
u64& transport_slots_refused();

} // namespace osc::sim

namespace osc::sim { class Manipulator; }

struct lua_State;

namespace osc::map {
class PathfindingGrid;
class Terrain;
}

namespace osc::sim {

struct SimContext;
class EntityRegistry;
class SimState;
class Unit;

/// How place_beside looks: for a body that is not the unit's own, and how many
/// ogrids lie between two tries.
struct PlaceSearch {
    std::optional<map::Footprint> body{};
    int step = 1;
};
/// A free place at `site` or on the first ring round it that has one.
std::optional<Vector3> place_beside(const Unit& unit, const Vector3& site, const GroundRect& keep_out,
                                    const SimContext& ctx, const PlaceSearch& how = {});

struct BuildQueueEntry {
    std::string blueprint_id;
    int count = 1;
};

/// The four words of retail's OnMotionHorzEventChange, with its own numbers (Moho 0x108995d4).
enum class MotionHorzState : u8 { Cruise = 0, TopSpeed = 1, Stopping = 2, Stopped = 3 };

inline const char* motion_state_name(MotionHorzState s) {
    switch (s) {
    case MotionHorzState::Cruise:   return "Cruise";
    case MotionHorzState::TopSpeed: return "TopSpeed";
    case MotionHorzState::Stopping: return "Stopping";
    case MotionHorzState::Stopped:  return "Stopped";
    }
    return "Stopped";
}

struct UnitEconomy {
    f64 production_mass = 0.0;
    f64 production_energy = 0.0;
    // The engine's: what this unit reclaimed on this tick, per second.
    f64 reclaim_mass = 0.0;
    f64 reclaim_energy = 0.0;
    f64 consumption_mass = 0.0;
    f64 consumption_energy = 0.0;
    bool production_active = false;
    bool consumption_active = false;
    bool maintenance_active = false;
    f64 energy_maintenance_override = -1.0; // negative = not set
    f64 storage_mass = 0.0;
    f64 storage_energy = 0.0;
    bool natural_producer = false; // Economy.NaturalProducer: what it makes does not go by its share
    // The engine's: what it asks for on a beat, energy and mass, what it was granted of
    // that and has not used (CUnit+0x534), and the share it works with (+0x53c).
    ResourceRequest request;
    f32 share = 0.0f;
    ResourcePair silo_spent{}; // and what went into its missile in its last turn

    /// The end of a beat, before the next grants (exe 0x006b1550): its share is the smallest
    /// part it has of the things it asks for, and all if it asks for nothing (0x0077ad00).
    /// That much of what it asks for is used up. What it was granted stays with it while it
    /// asks for nothing, and serves the next job on its first beat: so a unit's first job is
    /// worked on from the third beat, the others from the second.
    void settle_share(bool may_work, f64 dt) {
        share = 0.0f;
        const bool asks = consumption_active && may_work;
        request.desired = asks ? rounded({consumption_energy * dt, consumption_mass * dt}) : GrantPair{};
        if (!asks) return;
        f32 part = 1.0f;
        for (int r = 0; r < 2; ++r)
            if (request.desired[r] > 0) part = std::min(part, request.credit[r] / request.desired[r]);
        for (int r = 0; r < 2; ++r)
            request.credit[r] = std::max(0.0f, request.credit[r] - part * request.desired[r]);
        share = part;
    }

    /// What comes of it when it is to make `rate`: that goes by its share as well, mass and
    /// energy, but for what the blueprint calls a natural producer, the commanders (exe
    /// 0x006b1592, 0x006b1769). A fabricator without energy makes less, and so does an
    /// extractor whose upgrade is short of mass. The scripts of both games count on that and
    /// divide what such an extractor makes by the same share (WatchUpgradeConsumption); by a
    /// share of nothing they get no number, and it makes nothing until they have one again.
    f64 made(f64 rate) const {
        const f64 part = natural_producer || !consumption_active ? 1.0 : share;
        return part > 0 && std::isfinite(rate) ? rate * part : 0.0;
    }
};

class Unit : public Entity {
public:
    Unit() = default;
    Unit(const Unit&) = delete;
    Unit& operator=(const Unit&) = delete;
    Unit(Unit&&) = delete;
    Unit& operator=(Unit&&) = delete;
    bool is_unit() const override { return true; }
    std::string activity() const override;

    const std::string& unit_id() const { return unit_id_; }
    void set_unit_id(const std::string& id) { unit_id_ = id; }

    i32 weapon_count() const {
        return static_cast<i32>(weapons_.size());
    }
    f32 build_rate() const { return build_rate_; }
    void set_build_rate(f32 r) { build_rate_ = r; }

    const std::string& layer() const { return layer_; }
    void set_layer(const std::string& l) { layer_ = l; }

    const std::string& armor_type() const { return armor_type_; }
    void set_armor_type(const std::string& t) { armor_type_ = t; }
    /// AlterArmor: for this unit alone, over the blueprint's table.
    void alter_armor(const std::string& damage_type, f32 multiplier) {
        armor_multipliers_[damage_type] = multiplier;
    }
    f32 armor_multiplier(const std::string& damage_type, f32 fallback) const {
        const auto it = armor_multipliers_.find(damage_type);
        return it == armor_multipliers_.end() ? fallback : it->second;
    }

    /// In which of the army's counters this unit is. Its end takes back exactly that. None also
    /// for a unit without CapCost.
    enum class StatMembership : u8 { None, BeingBuilt, Active };
    StatMembership stat_membership() const { return stat_membership_; }
    void set_stat_membership(StatMembership m) { stat_membership_ = m; }

    /// General.CapCost, 1 if the blueprint says nothing. Kept, because it is asked for when the
    /// unit is gone, too.
    f32 cap_cost() const { return cap_cost_; }
    void set_cap_cost(f32 c) { cap_cost_ = c; }
    /// Written like that because of NaN, which does not count either.
    bool counts_towards_army_stats() const { return !(cap_cost_ <= 0.0f); }

    /// What this unit itself costs. build_cost_mass() is about what it is building.
    f64 own_build_cost_mass() const { return own_build_cost_mass_; }
    void set_own_build_cost_mass(f64 c) { own_build_cost_mass_ = c; }
    f64 own_build_cost_energy() const { return own_build_cost_energy_; }
    void set_own_build_cost_energy(f64 c) { own_build_cost_energy_ = c; }

    bool is_being_built() const { return is_being_built_; }
    void set_is_being_built(bool b) { is_being_built_ = b; }
    /// Somebody is at work on this unit, which is not finished yet.
    void worked_on(u32 tick) { last_work_tick_ = tick; }

    f32 max_speed() const { return max_speed_; }
    void set_max_speed(f32 s) { max_speed_ = s; }

    Navigator& navigator() { return navigator_; }
    const Navigator& navigator() const { return navigator_; }
    bool is_moving() const { return navigator_.is_moving(); }

    UnitEconomy& economy() { return economy_; }
    const UnitEconomy& economy() const { return economy_; }

    void add_weapon(std::unique_ptr<Weapon> w);
    Weapon* get_weapon(i32 index);
    const Weapon* get_weapon(i32 index) const;
    const std::vector<std::unique_ptr<Weapon>>& weapons() const {
        return weapons_;
    }

    /// What a factory tells everything it builds to do, in the order given
    /// (CAiBuilderImpl+0x28). Its rally point is where the first of them goes. A factory that
    /// is upgraded passes them on.
    const std::vector<UnitCommand>& factory_orders() const { return factory_orders_; }
    void add_factory_order(UnitCommand order) {
        order.from_factory = true;
        factory_orders_.push_back(std::move(order));
    }
    void clear_factory_orders() { factory_orders_.clear(); }

    // What this unit is building.
    u32 build_target_id() const { return is_building() ? task_.target : 0; }
    void set_build_target_id(u32 id) { set_task(Work::Build, id); }
    bool is_building() const {
        return (task_.work == Work::Build || task_.work == Work::Assist) && task_.target != 0;
    }
    /// The state that scripts ask for as Building: a building put up alone or together with its
    /// builder (exe 0x005fe39e) and a factory's work (0x0060142f), and nothing else sets it. An
    /// upgrade is Upgrading instead (0x005fef54), and all other help Repairing (0x0060069c). Who
    /// is at the site and waits, for its arm or for others to leave, has it already.
    bool in_building_state() const {
        return (is_building() || (task_.work == Work::Build && arm_aim_)) &&
               task_.type != CommandType::Upgrade;
    }

    f64 build_time() const { return build_time_; }
    void set_build_time(f64 t) { build_time_ = t; }
    f64 build_cost_mass() const { return build_cost_mass_; }
    void set_build_cost_mass(f64 c) { build_cost_mass_ = c; }
    f64 build_cost_energy() const { return build_cost_energy_; }
    void set_build_cost_energy(f64 c) { build_cost_energy_ = c; }

    f32 work_progress() const { return work_progress_; }
    void set_work_progress(f32 p) { work_progress_ = p; }

    bool is_paused() const { return paused_; }
    /// Tells the script of a change; what a pause costs is decided there. Does nothing to a
    /// unit that cannot be paused.
    void set_paused(bool p);

    bool repeat_build_queue() const { return repeat_build_queue_; }
    /// Tells the script OnStartRepeatQueue or OnStopRepeatQueue when it changes
    /// (exe 0x006adee0).
    void switch_repeat_build_queue(bool on, lua_State* L);
    void hand_over_to(Unit& next, SimState& sim, lua_State* L);

    // Ticks for which the unit is stunned (CUnit+0x29c; the scripts give seconds, exe
    // 0x006cd360). A new stun replaces the old one, a shorter one too. Meanwhile it neither
    // moves nor aims nor fires (0x006db700, 0x005dead0, 0x005d96d0).
    i32 stun_ticks() const { return stun_ticks_; }
    bool is_stunned() const { return stun_ticks_ != 0; }
    void set_stunned_seconds(f32 seconds) {
        stun_ticks_ = static_cast<i32>(seconds * 10.0f);
    }
    void tick_stun() { if (stun_ticks_ > 0) --stun_ticks_; }

    u32 shield_entity_id() const { return shield_entity_id_; }
    void set_shield_entity_id(u32 id) { shield_entity_id_ = id; }

    bool busy() const { return busy_; }
    void set_busy(bool b) { busy_ = b; }

    bool block_command_queue() const { return block_command_queue_; }
    void set_block_command_queue(bool b) { block_command_queue_ = b; }

    i32 fire_state() const { return fire_state_; }
    void set_fire_state(i32 s) {
        fire_state_ = s;
        request_ui_refresh();
    }
    /// EFireState by name or number, the two spellings the scripts use:
    /// 'HoldFire' from the orders panel, 1 from the AI. Every caller hands a
    /// string to one parser (exe 0x006ce810, 0x008c17c0, 0x00750110).
    static std::optional<i32> parse_fire_state(std::string_view text);

    bool get_script_bit(i32 bit) const {
        return (bit >= 0 && bit <= 8) ? ((script_bits_ >> bit) & 1) != 0 : false;
    }
    void set_script_bit(i32 bit, bool value) {
        if (bit < 0 || bit > 8 || get_script_bit(bit) == value) return;
        if (value) script_bits_ |= static_cast<u16>(1u << bit);
        else       script_bits_ &= static_cast<u16>(~(1u << bit));
        request_ui_refresh();
    }
    void toggle_script_bit(i32 bit) {
        set_script_bit(bit, !get_script_bit(bit));
    }

    bool has_toggle_cap(const std::string& cap) const {
        return toggle_caps_.count(cap) > 0;
    }
    void add_toggle_cap(const std::string& cap) {
        toggle_caps_.insert(cap);
        request_ui_refresh();
    }
    void remove_toggle_cap(const std::string& cap) {
        toggle_caps_.erase(cap);
        request_ui_refresh();
    }
    void restore_toggle_caps() {
        toggle_caps_ = original_toggle_caps_;
        request_ui_refresh();
    }
    void snapshot_toggle_caps() { original_toggle_caps_ = toggle_caps_; }

    // Tells the script OnLayerChange(new, old).
    void set_layer_with_callback(const std::string& new_layer, lua_State* L);

    /// The height this body rests at on (x, z), by its layer. EVERY position a
    /// surface unit is given goes through here: moving, pushed, stepping aside,
    /// just placed. Not const: a boat over a shoal is lifted, and keeps the
    /// depth that left it (SnapToWater writes CUnitMotion+0x5c back).
    f32 standing_height(const map::Terrain& terrain, f32 x, f32 z);

    /// Its orientation without the slope it lies on: what it steers with. Another
    /// one that a script or a carrier gave it is as it is.
    const Quaternion& level_orientation() const {
        return laid_ && orientation() == *laid_ ? level_orientation_ : orientation();
    }
    /// Turn on the ground it lies on.
    void set_level_orientation(const Quaternion& level);
    /// The height and the slope of the place where it is (CUnitMotion::SnapToGround,
    /// exe 0x006c8090). Every tick, for what drives, walks or hovers.
    void lie_on_ground(const map::Terrain& terrain);

    /// What drives, walks or hovers is on the sea floor or on the water where the ground is
    /// under water, and on land where it is not. `edge` moves that line: on its way a unit
    /// changes at Physics.LayerChangeOffsetHeight, where a script puts it at the water itself.
    void take_layer_of_place(const map::Terrain& terrain, lua_State* L, f32 edge = 0);
    /// The kind of ground under it; its script hears OnTerrainTypeChange(new,
    /// old) with the two tables of TerrainTypes.lua when that is another one
    /// (Unit::UpdateTerrainType, exe 0x006b05e0).
    void take_terrain_type_of_place(const map::Terrain& terrain, lua_State* L);
    /// A script has put it somewhere else (Warp): it takes the layer and the
    /// height of that place.
    void put_by_script(const map::Terrain& terrain, lua_State* L);
    /// The ground under a building is another one now (FlattenMapRect): it takes the layer and
    /// the height of its place as it did when it was made, and keeps its angle.
    void stand_on_new_ground(const map::Terrain& terrain, lua_State* L);

    /// The Dive order (SetNewTargetLayer): begin to dive on the surface, to
    /// come up when submerged. The order is over at once; the way there takes
    /// time, and the layer changes at the end of it.
    void begin_dive_or_surface(lua_State* L);
    /// One tick of that way, and the height of a boat that lies still.
    void tick_depth(const map::Terrain& terrain, lua_State* L);
    /// Put a new unit on its layer. A boat created on Sub is down from the start.
    void start_on_layer(const std::string& layer);
    /// What the script is told of that, once it has a class: 'Bottom', 'Top'.
    void hear_depth(lua_State* L);
    /// Below the water plane, 0 or less (CUnitMotion+0x5c).
    f32 sub_elevation() const { return sub_elevation_; }

    // From the blueprint's Defense.
    f32 surface_threat() const { return surface_threat_; }
    f32 air_threat() const { return air_threat_; }
    f32 sub_threat() const { return sub_threat_; }
    f32 economy_threat() const { return economy_threat_; }
    void set_surface_threat(f32 t) { surface_threat_ = t; }
    void set_air_threat(f32 t) { air_threat_ = t; }
    void set_sub_threat(f32 t) { sub_threat_ = t; }
    void set_economy_threat(f32 t) { economy_threat_ = t; }

    // The production queue as the order panel shows it: consecutive orders for the same
    // blueprint are one row with a count. Made from command_queue_, the only queue there is.
    std::vector<BuildQueueEntry> display_build_queue() const;

    /// The builds of display row `row` (1-based) in their order: the command_id of the
    /// order each is from, and its own queue_serial.
    struct RowBuild { u32 order, serial; };
    std::vector<RowBuild> builds_of_row(int row) const;

    /// That many builds more of an order in the queue, or fewer (CommandType::ChangeBuilds).
    void change_builds(RowBuild of, i32 more, EntityRegistry& registry, lua_State* L,
                       map::PathfindingGrid* grid);

    /// The order with this number (UnitCommand::made), in the queue or for its products.
    const UnitCommand* order_of_number(u64 number) const;
    /// That order goes where `to` goes from now on, and so does whoever is carrying it out
    /// (CUnitCommand::SetTarget, exe 0x006ef2a0). Its place, number and count stay.
    void set_order_target(u64 number, const UnitCommand& to, lua_State* L,
                          EntityRegistry& registry, map::PathfindingGrid* grid);
    /// That order is taken out (exe 0x00750dd4 to 0x00750e1f).
    void withdraw_order(u64 number, lua_State* L, EntityRegistry& registry,
                        map::PathfindingGrid* grid);

    void follow_blips(const SimState& sim);
    bool goes_to_look(const UnitCommand& cmd, bool begins, const EntityRegistry& registry) const;
    /// What it does no longer asks after the target's blip: work that has begun is on
    /// the unit itself, and a missile that is on its way goes.
    bool works_at_its_order() const {
        return is_reclaiming() || is_capturing() ||
               (task_.work == Work::Launch && launch_.step >= LaunchTask::Step::Opening);
    }

    const std::deque<UnitCommand>& command_queue() const {
        return command_queue_;
    }
    void push_command(const UnitCommand& cmd, bool clear_existing);
    bool old_enough_for_orders() const;

    /// Drops all orders and ends the work under way first, so the scripts hear of it
    /// (CUnitCommandQueue::ClearCommandQueue). Scripts must always come this way and not
    /// through clear_commands().
    void drop_commands(EntityRegistry& registry, lua_State* L,
                       map::PathfindingGrid* grid, const char* source);

    /// builder:OnFailedToBuild(), also for a build that never began.
    void dispatch_on_failed_to_build(lua_State* L);

    /// Tells no script. Only when the work has been ended already.
    void clear_commands(const char* source = "?");

    // Physics.MeshExtents: the size of the visible body, for the mouse. 0 when the blueprint
    // says nothing; the footprint serves then.
    f32 mesh_extent_x() const { return mesh_extent_x_; }
    f32 mesh_extent_y() const { return mesh_extent_y_; }
    f32 mesh_extent_z() const { return mesh_extent_z_; }
    void set_mesh_extents(f32 ex, f32 ey, f32 ez) {
        mesh_extent_x_ = ex; mesh_extent_y_ = ey; mesh_extent_z_ = ez;
    }

    /// Once a tick: claims the ground where it is going to stop.
    void sync_reservation(map::PathfindingGrid* grid);
    void release_reservation(map::PathfindingGrid* grid);
    const std::optional<map::OgridRect>& path_reservation() const { return reservation_; }
    /// Has somebody else claimed an ogrid of this one's footprint at `place`?
    bool claimed_by_another(const map::PathfindingGrid& grid, Vector3 place) const;
    bool claimed_by_another(const map::PathfindingGrid& grid, Vector3 place,
                            const map::Footprint& body) const;
    /// May it stand with its middle there?
    bool formation_terrain_available(const map::PathfindingGrid& grid, Vector3 point) const;

    /// What this body needs of the ground, for may_stand. A submarine on the surface cannot use
    /// the layer below it (exe 0x0063164a).
    map::Footprint footprint() const;
    /// Footprint.OccupancyCaps, MaxSlope, MinWaterDepth, MaxWaterDepth.
    void set_ground_needs(u8 caps, f32 max_slope, f32 min_water_depth, f32 max_water_depth) {
        ground_caps_ = caps;
        ground_max_slope_ = max_slope;
        ground_min_depth_ = min_water_depth;
        ground_max_depth_ = max_water_depth;
    }
    /// AltFootprint, for a unit whose blueprint has one, and whether it stands on
    /// that. FAF's patch gives the scripts the switch (EntityGetFootprint.cpp): its
    /// Salem keeps to the water with it.
    void set_alt_footprint(const map::Footprint& body) { alt_footprint_ = body; }
    void use_alt_footprint(bool use) { on_alt_footprint_ = use; }
    /// It floats: the layer under the surface is not one it can use.
    bool afloat() const { return layer_ == "Water"; }

    f32 footprint_size_x() const { return footprint_size_x_; }
    f32 footprint_size_z() const { return footprint_size_z_; }
    void set_footprint_size(f32 sx, f32 sz) {
        footprint_size_x_ = sx; footprint_size_z_ = sz;
        site_changed();
    }
    /// As far as Skirt::at can lie from the position: half the footprint, half an ogrid
    /// for the cell it begins in, the shift, and the whole width.
    f32 site_reach() const override {
        const auto side = [](f32 cells, f32 width, f32 shift) {
            return cells * 0.5f + 1.0f + std::abs(shift) + std::max(width, cells);
        };
        return std::max(side(footprint_size_x_, skirt_size_x_, skirt_offset_x_),
                        side(footprint_size_z_, skirt_size_z_, skirt_offset_z_));
    }

    /// The three parts of a tick. First the weapons of all have their turn, then the orders of all,
    /// and then everything moves (exe 0x007514c3, 0x007514d0, 0x007514e6).
    void use_weapons(f64 dt, SimContext& ctx);
    void take_orders(f64 dt, SimContext& ctx);
    void move(f64 dt, SimContext& ctx);
    /// Take the place where it hangs on something. False if it hangs on nothing.
    bool follow_parent(const SimContext& ctx);

    void call_lua_method(lua_State* L, const char* method_name);
    /// Asks its script. No such function is a no (0x005f29a0).
    bool script_says(lua_State* L, const char* question) const;
    void call_lua_method_with_entity(lua_State* L, const char* method_name,
                                      Entity* arg_entity);

    /// self:method(boneName, x, y, z), for the collision detector. The name and not the number:
    /// the script compares it with the blueprint's FootBone.
    void call_lua_method_bone_xyz(lua_State* L, const char* method_name,
                                   const std::string& bone_name, f32 x, f32 y,
                                   f32 z);

    /// An unfinished building of this army that the order would go on with.
    Unit* unfinished_at(EntityRegistry& registry, const UnitCommand& cmd) const;
    bool start_build(const UnitCommand& cmd, EntityRegistry& registry,
                     lua_State* L);
    bool progress_build(f64 dt, EntityRegistry& registry, lua_State* L,
                         map::PathfindingGrid* grid = nullptr,
                         f32 efficiency = 1.0f);
    void finish_build(EntityRegistry& registry, lua_State* L, bool success,
                      map::PathfindingGrid* grid = nullptr);

    /// What the unit is doing for the order in front; there is only one such thing. Work that
    /// is carried out ends itself, all other work in end_task(), which tells the script. In
    /// retail the destructor of the task does that (Moho 0x10189599).
    enum class Work : u8 {
        None,
        Build,     // CUnitMobileBuildTask, CFactoryBuildTask, CUnitUpgradeTask
        Assist,    // another unit's order to build, for a Guard order: the same task as the builder's
        Repair, Reclaim, Capture, Teleport, Script, Sacrifice,
        Launch,    // CUnitFireAtTask, a missile out of a silo
        Load,      // an aircraft on its way to a carrier
        Transport, // everything transports and their cargo do together (transport_order_)
    };
    struct ActiveTask {
        Work work = Work::None;
        CommandType type = CommandType::BuildFactory; // the order it is done for
        u64 order = 0;         // and that order's queue_serial
        u32 command_id = 0;
        u32 target = 0;        // what it works on, once it does
        /// The script has heard OnStartBuild and is owed OnStopBuild (Moho 0x101e16e0).
        bool engaged = false;
        const char* build_order = ""; // MobileBuild, FactoryBuild, Upgrade, Repair
        bool ending = false;   // the script is hearing of the end just now
    };
    const ActiveTask& task() const { return task_; }

    /// Begin work for the order in front. Whatever was under way ends first.
    void begin_task(Work work, u32 target, lua_State* L, EntityRegistry& registry,
                    map::PathfindingGrid* grid = nullptr);
    /// The work under way ends before it is done.
    void end_task(lua_State* L, EntityRegistry& registry, map::PathfindingGrid* grid = nullptr);
    /// The same, if the order it was done for is no longer in front. Asked once
    /// a tick, and wherever an order leaves the queue.
    void settle_task(lua_State* L, EntityRegistry& registry, map::PathfindingGrid* grid = nullptr);
    void front_order_ends();
    void drop_front_order();

    /// The arm is sent to the work, and the script hears OnPrepareArmToBuild.
    void prepare_arm(lua_State* L, const Vector3& at);
    /// Does the arm point there? Who has none is always ready. One that is switched off is as
    /// ready as it was last: a commander's after its first work, and an engineer's before it
    /// (CAiBuilderImpl +9, exe 0x005a65ae).
    void set_builder_ready(bool ready) { builder_ready_ = ready; }
    /// SetFocus: builder:OnStartBuild(target, order).
    void engage(lua_State* L, Entity& target, const char* order);
    /// builder:OnStopBuild(target, order), once, if the script heard the start. A dead worker
    /// says nothing.
    void disengage(lua_State* L, EntityRegistry& registry);
    void dispatch_on_stop_build(lua_State* L, Entity* target);

    /// Take up another builder's work, at that builder's price.
    void begin_assist(Entity& target, f64 time, f64 mass, f64 energy, lua_State* L,
                      EntityRegistry& registry);
    bool progress_build_assist(f64 dt, EntityRegistry& registry,
                                lua_State* L, f32 efficiency = 1.0f);

    /// The missile that is being built, the first of silo_builds_ (CAiSiloBuildImpl). It is
    /// made of 10 * BuildTime / BuildRate blocks, and the silo asks its army for one block at a
    /// time.
    struct SiloBuildImpl {
        enum class Step : u8 { Idle, Begin, Build, Done } step = Step::Idle;
        f32 segments = 0;     // blocks per missile, not always a whole number
        f32 cur_segments = 0; // those that are there; parts of one in FAF only
        /// For one block. It outlives its missile, until the next one begins.
        std::optional<ResourceRequest> request;
        GrantPair bank{}; // from helpers, and not enough yet for a block
    };
    SiloBuildImpl silo_build_impl_;
    std::vector<bool> silo_builds_;

    /// What its script has been told of the missile: OnSiloBuildStart when one is begun,
    /// OnSiloBuildEnd when it is ready, and nothing when it is stopped or the unit is gone.
    struct SiloBuildDispatch {
        i32 weapon_index = -1;  // weapons_ slot the script was told about
        bool engaged = false;   // OnSiloBuildStart said
    };
    SiloBuildDispatch silo_build_dispatch_;

    /// OnSiloBuildStart(self, weapon), unless that is the weapon already.
    void begin_silo_build(lua_State* L, i32 weapon_index);
    /// OnSiloBuildEnd(self, weapon), if there was a start. Nothing for a unit that is gone.
    void end_silo_build(lua_State* L);
    bool begin_missile(bool nuke, lua_State* L);
    void take_missile_grant();
    void finish_missile(lua_State* L);
    /// Resources for the missile that is being built, of somebody who helps.
    void fund_silo(f64 energy, f64 mass);
    /// FAF: so much of the present or of the next missile is there already.
    void set_silo_blocks(i32 blocks) { silo_build_impl_.cur_segments = static_cast<f32>(blocks); }
    f32 silo_blocks() const { return silo_build_impl_.cur_segments; }
    /// The silo's own tick, beside the unit's orders.
    void tick_silo(const SimContext& ctx);
    /// Build one missile more. False if there is no room for it.
    bool add_silo_build(bool nuke, lua_State* L);
    /// How many are still to build.
    int silo_builds(bool nuke) const;
    /// StopSiloBuild: none of them, and no auto mode either.
    void stop_silo_build(lua_State* L);

    /// The weapon's MaxProjectileStorage, 0 without such a weapon.
    i32 nuke_silo_max() const;
    i32 tactical_silo_max() const;

    // What a unit does, one tick of it, from the walk to the end: for an order,
    // or as the errand of a guard or a patrol. False when it is over.
    // `enough` says that it ended because the place had its share of shots.
    bool attack(u32 target_id, const Vector3& place, const Vector3* offset, SimContext& ctx,
                bool* enough = nullptr);
    bool reclaim(u32 target_id, SimContext& ctx);
    bool repair(u32 target_id, f64 dt, f32 efficiency, SimContext& ctx);
    bool capture(u32 target_id, SimContext& ctx);
    bool assist(u32 target_id, f64 dt, f32 efficiency, SimContext& ctx);

    bool launch(const UnitCommand& order, SimContext& ctx);

    /// How far round it a unit asks what there is (Moho 0x1028c1b6): bp
    /// AI.GuardScanRadius, or as far as its guns look.
    f32 lookout(lua_State* L) const;

    /// What it is attacking, by order or on an errand.
    std::optional<WeaponTarget> attacked() const;
    /// Has the weapon that leads the attack had this in range (an aircraft: or
    /// its EngageDistance)? From then on all of them get it for a target (exe
    /// 0x005f9f20, called at 0x005fa1f4 and 0x005fa4fe only).
    bool has_closed_in_on(const WeaponTarget& target) const;

    u32 reclaim_target_id() const { return is_reclaiming() ? task_.target : 0; }
    void set_reclaim_target_id(u32 id) { set_task(Work::Reclaim, id); }
    bool is_reclaiming() const { return task_.work == Work::Reclaim; }
    bool may_reclaim(const Entity& target) const;
    bool progress_reclaim(SimContext& ctx, lua_State* L);

    /// What a sacrifice is worth to its target.
    void sacrifice_to(Unit& target, EntityRegistry& registry, lua_State* L,
                      map::PathfindingGrid* grid);

    bool is_teleporting() const { return task_.work == Work::Teleport; }

    u32 repair_target_id() const { return is_repairing() ? task_.target : 0; }
    void set_repair_target_id(u32 id) { set_task(Work::Repair, id); }
    /// Not before its arm points there (exe 0x0060069c).
    bool is_repairing() const { return task_.work == Work::Repair && task_.engaged; }
    /// Is there anything a repairer could do for this unit?
    bool needs_work(const Unit& unit, const EntityRegistry& registry, lua_State* L) const;
    /// What a tank takes in a tick of somebody's repair (FuelRechargeRate / FuelUseTime of the blueprint,
    /// exe 0x005fcbf6), nothing if it is full or there is none.
    std::optional<f32> takes_fuel(lua_State* L) const;
    /// The shield of what has the category SHIELD, on or off, if it is not whole; else null. The original
    /// takes the unit's focus for it (exe 0x005ffe06), which the scripts point at the shield they make.
    Entity* hurt_shield(const EntityRegistry& registry) const;
    /// A tick of this one's work for the shield of what it repairs. False when there is nothing left to do.
    /// `work` for the unit itself is only half when both are hurt.
    bool mend_shield(Unit& target, f32 efficiency, f32& work, EntityRegistry& registry, lua_State* L);
    bool start_repair(const UnitCommand& cmd, EntityRegistry& registry, lua_State* L);
    bool progress_repair(f64 dt, EntityRegistry& registry, lua_State* L,
                          f32 efficiency = 1.0f, map::PathfindingGrid* grid = nullptr);

    u32 capture_target_id() const { return is_capturing() ? task_.target : 0; }
    void set_capture_target_id(u32 id) { set_task(Work::Capture, id); }
    bool is_capturing() const { return task_.work == Work::Capture; }
    bool is_being_captured() const { return captors_ > 0; }
    bool capturable() const { return capturable_; }
    void set_capturable(bool c) { capturable_ = c; }
    bool start_capture(u32 target_id, EntityRegistry& registry, lua_State* L);
    bool progress_capture(EntityRegistry& registry, lua_State* L);
    /// What this tick of the capture asks the army for, or null.
    ResourceRequest* capture_request() { return capture_ ? &capture_->request : nullptr; }
    /// What the silo asks the army for, or null.
    ResourceRequest* silo_request() {
        return silo_build_impl_.request ? &*silo_build_impl_.request : nullptr;
    }

    /// For the panels, energy and mass per second: what the unit asks for (CUnit+0x2f8), a
    /// silo at work for its block, and what it takes (+0x2f0).
    ResourcePair shown_requested() const {
        if (silo_build_impl_.step < SiloBuildImpl::Step::Build)
            return {economy_.consumption_energy, economy_.consumption_mass};
        const auto& block = silo_build_impl_.request->desired;
        return {block[0] * 10.0, block[1] * 10.0};
    }
    ResourcePair shown_consumed() const {
        return {economy_.consumption_energy + economy_.silo_spent[0] * 10,
                economy_.consumption_mass + economy_.silo_spent[1] * 10};
    }

    /// self:GetCaptureCosts(target) or self:GetReclaimCosts(target).
    struct WorkCosts { f64 seconds = 0, energy = 0, mass = 0; };
    bool ask_costs(lua_State* L, const char* method, Entity& target, WorkCosts& costs);

    /// EnhanceTask.lua says so, for as long as it runs.
    bool is_enhancing() const { return has_unit_state("Enhancing"); }

    // Something is pushing it (CUnitMotion+0x8d). Until it has nearly stopped it does not
    // follow its way, or the two would work against each other.
    bool pushed() const { return pushed_; }
    u32 pushed_ticks() const { return pushed_ticks_; }

    /// What the script was last told; the walk animation follows from it.
    MotionHorzState motion_state() const { return motion_state_; }
    void set_pushed(bool p) {
        pushed_ = p;
        if (!p) pushed_ticks_ = 0;
    }
    void tick_pushed() { ++pushed_ticks_; }

    // In ogrids a second. On the ground the way it went, or what is left of a push; in the air
    // all three axes.

    /// In ogrids a second. On the ground the way it went, or what is left of a push; in the air
    /// all three axes.
    const Vector3& velocity() const { return velocity_; }
    void set_velocity(const Vector3& v) { velocity_ = v; }
    f32 speed() const {
        return std::sqrt(velocity_.x * velocity_.x + velocity_.z * velocity_.z);
    }

    /// How far it moved in the last tick, in ogrids a tick (Unit::GetVelocity). What aims at it
    /// uses this and not velocity(), which may hold a push that has not moved it yet.
    const Vector3& tick_velocity() const { return tick_velocity_; }
    /// Is it on a bomb run? The weapons ask before the bodies move (Moho 0x1031911e, 0x10319134), so
    /// they know the run and the speed of the same tick, the last. A bomb that goes with the run's
    /// first tick has the speed from before it: none over the ground, for a bomber that climbs from
    /// where it was parked.
    bool on_attack_run() const { return making_attack_run(air_combat_.phase); }
    /// What anything at all moved in the last tick: retail's Entity::GetVelocity
    /// (Moho 0x1025d7d0), which a unit answers with its own (0x102892d0). A gun
    /// leads a missile with it as it leads a tank (exe 0x006384c8..eb).
    static Vector3 tick_velocity_of(const Entity& e) {
        return e.is_unit() ? static_cast<const Unit&>(e).tick_velocity()
                           : e.published_movement();
    }

    /// Taken once a tick, before anything reads it. A jump, by a script or off a transport, is
    /// no motion: more than kTeleportOgridsPerTick counts as nothing.
    void sample_tick_velocity() {
        constexpr f32 kTeleportOgridsPerTick = 5.0f;
        const auto& p = position();
        if (!tick_velocity_valid_) {
            tick_velocity_valid_ = true;
            tick_velocity_ = {0, 0, 0};
        } else {
            const f32 dx = p.x - prev_tick_position_.x;
            const f32 dy = p.y - prev_tick_position_.y;
            const f32 dz = p.z - prev_tick_position_.z;
            if (dx * dx + dy * dy + dz * dz >
                kTeleportOgridsPerTick * kTeleportOgridsPerTick) {
                tick_velocity_ = {0, 0, 0};
            } else {
                tick_velocity_ = {dx, dy, dz};
            }
        }
        prev_tick_position_ = p;
    }

    /// The blueprint's SizeZ. Neither the visible size nor the footprint.
    f32 blueprint_size_z() const { return blueprint_size_z_; }
    Vector3 blueprint_size() const {
        return {blueprint_size_x_, blueprint_size_y_, blueprint_size_z_};
    }
    void set_blueprint_size(f32 x, f32 y, f32 z) {
        blueprint_size_x_ = x;
        blueprint_size_y_ = y;
        blueprint_size_z_ = z;
    }

    /// SizeX * SizeY * SizeZ * AverageDensity (0.49 if not stated). Never zero.
    f32 collision_mass() const { return collision_mass_; }
    void set_collision_mass(f32 m) { collision_mass_ = m > 0 ? m : 1.0f; }
    void set_blueprint_size_z(f32 sz) { blueprint_size_z_ = sz; }

    Vector3 blueprint_collision_offset() const { return blueprint_collision_offset_; }
    void set_blueprint_collision_offset(Vector3 offset) { blueprint_collision_offset_ = offset; }

    /// AI.TargetBones: a weapon draws one of them when it takes the unit for a target (Moho
    /// 0x1028a5b0). Empty for its middle.
    const std::vector<std::string>& target_bones() const { return target_bones_; }
    void set_target_bones(std::vector<std::string> b) {
        target_bones_ = std::move(b);
    }

    /// A push by another unit, in ogrids a tick; `max_speed` in ogrids a second.
    void add_surface_impulse(f32 ix, f32 iz, f32 max_speed);

    /// In ogrids a second, for AreaImpulse. Pushes between units go through
    /// add_surface_impulse.
    void add_impulse(f32 ix, f32 iz, f32 max_speed) {
        velocity_.x = velocity_.x * 0.5f + ix;
        velocity_.z = velocity_.z * 0.5f + iz;
        const f32 cap = max_speed * 0.2f;
        if (cap > 0) {
            const f32 s = speed();
            if (s > cap) {
                const f32 k = cap / s;
                velocity_.x *= k;
                velocity_.z *= k;
            }
        }
        pushed_ = true;
    }

    /// A dying aircraft falls: nothing steers it (SetMotionState(2)).
    bool motion_ballistic() const { return motion_ballistic_; }
    void set_motion_ballistic(bool b) { motion_ballistic_ = b; }

    /// It has met the ground, and the script has been told.
    bool ground_impact_dispatched() const { return ground_impact_dispatched_; }

    /// The tumbling of an aircraft that falls, in radians a second.
    const Vector3& angular_velocity() const { return angular_velocity_; }
    void set_angular_velocity(f32 x, f32 y, f32 z) {
        angular_velocity_ = {x, y, z};
    }

    const std::vector<std::pair<u32, f32>>& damage_contributions() const { return damage_contributions_; }
    void record_damage(u32 attacker_id, f32 amount);
    void clear_damage_contributions() { damage_contributions_.clear(); }

    void set_stat(const std::string& key, f64 value);
    f64 get_stat(const std::string& key, f64 default_val = 0) const;
    bool has_stat(const std::string& key) const;

    i32 nuke_silo_ammo() const { return nuke_silo_ammo_; }
    i32 tactical_silo_ammo() const { return tactical_silo_ammo_; }
    void give_nuke_silo_ammo(i32 amount) { nuke_silo_ammo_ += amount; if (nuke_silo_ammo_ < 0) nuke_silo_ammo_ = 0; }
    void give_tactical_silo_ammo(i32 amount) { tactical_silo_ammo_ += amount; if (tactical_silo_ammo_ < 0) tactical_silo_ammo_ = 0; }
    void remove_nuke_silo_ammo(i32 amount) {
        nuke_silo_ammo_ = std::max(0, nuke_silo_ammo_ - amount);
        launch_.fired = true;
    }
    void remove_tactical_silo_ammo(i32 amount) {
        tactical_silo_ammo_ = std::max(0, tactical_silo_ammo_ - amount);
        launch_.fired = true;
    }

    // Physics.TurnFacingRate, degrees a second: how fast a hovering unit turns to face
    // something. Every other kind uses TurnRate (exe 0x006c8ffd).
    f32 turn_facing_rate() const { return turn_facing_rate_; }
    void set_turn_facing_rate(f32 degrees) { turn_facing_rate_ = degrees; }
    /// bp AI.AttackAngle, degrees: how far off the bow it keeps its target.
    f32 attack_angle() const { return attack_angle_; }
    void set_attack_angle(f32 degrees) { attack_angle_ = degrees; }
    /// bp AI.NeedUnpack: it stands still to shoot and packs to go.
    bool need_unpack() const { return need_unpack_; }
    void set_need_unpack(bool b) { need_unpack_ = b; }
    bool immobile() const { return immobile_; }
    void set_immobile(bool b) { immobile_ = b; }

    bool has_unit_state(const std::string& state) const {
        return !unit_states_.empty() && unit_states_.count(state) > 0;
    }
    void set_unit_state(const std::string& state, bool v) {
        if (v) unit_states_.insert(state);
        else   unit_states_.erase(state);
        if (state == "Attached") attached_ = v;
        else if (state == "WaitingForTransport") waits_for_transport_ = v;
        else if (state == "Upgrading") upgrading_ = v;
    }
    /// Three of them again: whoever steers asks them of everybody round him.
    bool attached() const { return attached_; }
    bool waits_for_transport() const { return waits_for_transport_; }
    bool upgrading() const { return upgrading_; }

    f32 shield_ratio() const { return shield_ratio_; }
    void set_shield_ratio(f32 r) { shield_ratio_ = r; }

    const std::vector<u32>& cargo_ids() const { return cargo_ids_; }
    void add_cargo(u32 id) { cargo_ids_.push_back(id); }
    void remove_cargo(u32 id);

    u32 transport_id() const { return transport_id_; }
    /// On a transport, or fixed to something: a factory's pad, a tower. What retail's
    /// interface asks of a unit at UserUnit+0x1a2 (written by exe 0x006afb8d); SetBusy
    /// is another matter, weapons use it while they unpack.
    bool carried() const { return transport_id_ != 0 || parent_entity_id() != 0; }
    /// It is in a carrier's storage and has heard OnAddToStorage, so OnRemoveFromStorage is
    /// owed.
    bool storage_engaged() const { return storage_engaged_; }
    void leave_storage(Unit& carrier, lua_State* L);
    /// The bone it hangs on, by its real name: attaching and detaching must name the same.
    const std::string& attach_bone() const { return attach_bone_; }
    /// With the bones that were reserved for it.
    void clear_attach_bone() {
        attach_bone_.clear();
        transport_slot_bones_.clear();
    }
    /// The transport's bones that it takes up: more than one for larger cargo.
    const std::vector<i32>& transport_slot_bones() const {
        return transport_slot_bones_;
    }
    void set_transport_id(u32 id) { transport_id_ = id; }
    bool is_loaded() const { return transport_id_ != 0; }

    /// Air.TransportHoverHeight: a transport picks up and drops from so high.
    f32 transport_hover_height() const { return transport_hover_height_; }
    void set_transport_hover_height(f32 v) { transport_hover_height_ = v; }
    /// It stops above the ground instead of landing on it: with something aboard,
    /// or about to take something (ShouldHoverInsteadOfLand, exe 0x006c32b0).
    bool hovers_to_land() const {
        return transport_hover_height_ > 0 &&
               (!cargo_ids_.empty() || has_unit_state("TransportLoading"));
    }
    /// An aircraft that carries others on its bones: no carrier, no staging pad.
    bool is_air_transport() const {
        return is_air_unit() && has_transport_controller() &&
               !has_category("CARRIER") && !has_category("AIRSTAGINGPLATFORM") &&
               !has_category("PODSTAGINGPLATFORM");
    }
    /// A carrier or a pad: aircraft leave it where it is, it goes nowhere for them
    /// (CAiTransportImpl::TransportIsAirStagingPlatform, exe 0x005ecbc0).
    bool is_staging_platform() const {
        return has_category("AIRSTAGINGPLATFORM") || has_category("PODSTAGINGPLATFORM");
    }
    /// What it weighs with its cargo against what it weighs alone: that much slower it
    /// turns and climbs (Unit::CalcTransportLoadFactor, 0x006a8b30; FAF patches it to 1).
    f32 transport_load(const EntityRegistry& registry) const;
    f32 guard_scan_radius() const { return guard_scan_radius_; }
    void set_guard_scan_radius(f32 v) { guard_scan_radius_ = v; }
    /// AI.BeaconName: what marks the start of its ferry route.
    void set_beacon_name(std::string id) { beacon_name_ = std::move(id); }
    /// Not somebody's commander on a transport that is not made for one
    /// (TransportCanCarryUnit, DLL 0x101d3140), and a bone free for its class.
    bool could_carry(const Unit& cargo, const EntityRegistry& registry) const;

    /// One tick of an order to load, board, unload or ferry. False when it is over.
    bool progress_transport_order(const UnitCommand& cmd, SimContext& ctx);
    /// A beam lifts it onto its transport; it does not move by itself.
    bool is_lifted() const {
        return transport_order_.board && transport_order_.board->step == BoardTask::Step::Lift;
    }

    /// Let one go, if it can stand below when we are in the air (TransportDetachUnit,
    /// DLL 0x101d3a80). It falls, and the scripts hear OnTransportDetach.
    bool let_go(u32 cargo_id, SimState& sim, lua_State* L);
    /// Off whatever held it, with the speed it had, and down (CUnitMotion::NotifyDetached,
    /// exe 0x006bfff0).
    void begin_fall(lua_State* L);
    /// All of them (TransportDetachAllUnits, DLL 0x101d3d00, exe 0x005edeb0). `destroy`:
    /// the transport is dying and takes 99 of a hundred with it. What is stored in a
    /// carrier is destroyed either way.
    void let_all_go(bool destroy, SimState& sim, lua_State* L);
    /// Whoever is still aboard when it is gone falls: the dead, and those that cannot
    /// stand below (Entity::OnDestroy, DLL 0x1025e551).
    void drop_the_rest(EntityRegistry& registry, lua_State* L);
    /// Off its transport without a word to that (Entity::DetachFrom, DLL
    /// 0x1028aaf0). It keeps its speed and falls (NotifyDetached, 0x10297f40).
    void drop_from_transport(EntityRegistry& registry, lua_State* L);

    f32 speed_mult() const { return speed_mult_; }
    void set_speed_mult(f32 m) { speed_mult_ = m; }
    f32 effective_speed() const { return max_speed_ * speed_mult_; }
    f32 max_acceleration() const { return max_acceleration_; }
    void set_max_acceleration(f32 value) { max_acceleration_ = value; }
    f32 max_steer_force() const { return max_steer_force_; }
    void set_max_steer_force(f32 value) { max_steer_force_ = value; }
    f32 max_brake() const { return max_brake_; }
    void set_max_brake(f32 value) { max_brake_ = value; }
    f32 reverse_speed() const { return reverse_speed_; }
    u8 footprint_flags() const { return footprint_flags_; }
    void set_footprint_flags(u8 flags) { footprint_flags_ = flags; }
    void set_reverse_speed(f32 value) { reverse_speed_ = value; }
    f32 backup_distance() const { return backup_distance_; }
    void set_backup_distance(f32 value) { backup_distance_ = value; }
    f32 surface_turn_rate_degrees() const { return surface_turn_rate_degrees_; }
    void set_surface_turn_rate_degrees(f32 value) {
        surface_turn_rate_degrees_ = value;
        turn_rate_rad_ = value * 3.14159265f / 180.f;
    }
    f32 turn_radius() const { return turn_radius_; }
    void set_turn_radius(f32 value) { turn_radius_ = value; }
    bool rotate_on_spot() const { return rotate_on_spot_; }
    void set_rotate_on_spot(bool value) { rotate_on_spot_ = value; }
    f32 rotate_on_spot_threshold() const { return rotate_on_spot_threshold_; }
    void set_rotate_on_spot_threshold(f32 value) { rotate_on_spot_threshold_ = value; }
    f32 layer_change_offset_height() const {
        return layer_change_offset_height_;
    }
    void set_layer_transition_duration(f32 seconds) { layer_transition_duration_ = seconds; }
    void set_layer_change_offset_height(f32 value) {
        layer_change_offset_height_ = value;
    }

    f32 accel_mult() const { return accel_mult_; }
    void set_accel_mult(f32 m) { accel_mult_ = m; }
    f32 turn_mult() const { return turn_mult_; }
    void set_turn_mult(f32 m) { turn_mult_ = m; }
    f32 break_off_distance_mult() const { return break_off_distance_mult_; }
    void set_break_off_distance_mult(f32 m) { break_off_distance_mult_ = m; }
    f32 break_off_trigger_mult() const { return break_off_trigger_mult_; }
    void set_break_off_trigger_mult(f32 m) { break_off_trigger_mult_ = m; }
    void reset_speed_and_accel() { speed_mult_ = 1.0f; accel_mult_ = 1.0f; turn_mult_ = 1.0f; }

    f32 fuel_ratio() const { return fuel_ratio_; }
    void set_fuel_ratio(f32 r) { fuel_ratio_ = r; }
    f32 fuel_use_time() const { return fuel_use_time_; }
    void set_fuel_use_time(f32 t) { fuel_use_time_ = t; }
    f32 fuel_recharge_rate() const { return fuel_recharge_rate_; }
    void set_fuel_recharge_rate(f32 r) { fuel_recharge_rate_ = r; }
    f32 refueling_multiplier() const { return refueling_multiplier_; }
    void set_refueling_multiplier(f32 m) { refueling_multiplier_ = m; }
    AirDestinationParameters& air_destination_parameters() { return air_destination_parameters_; }
    const AirDestinationParameters& air_destination_parameters() const { return air_destination_parameters_; }
    enum class StagingPhase : u8 { None, Approach, Docked, Depart };
    StagingPhase staging_phase() const { return staging_phase_; }
    u32 staging_platform() const { return staging_platform_; }
    f32 staging_scan_radius() const { return staging_scan_radius_; }
    void set_staging_scan_radius(f32 v) { staging_scan_radius_ = v; }
    void set_staging_repair(f32 amount, f32 energy, f32 mass) {
        staging_repair_amount_=amount;
        staging_repair_cost_={energy,mass};
    }
    ResourceRequest* staging_repair_request(const EntityRegistry&);

    // The way it looks, in radians from +Z toward +X. On a slope that of the unit before it was
    // laid on it.
    f32 heading() const {
        const Vector3 f = quat_rotate(level_orientation(), {0, 0, 1});
        return maths::atan2(f.x, f.z);
    }
    f32 pitch_angle() const { return pitch_; }
    void set_pitch_angle(f32 p) { pitch_ = p; }
    f32 bank_angle() const { return bank_angle_; }
    void set_bank_angle(f32 b) { bank_angle_ = b; }
    f32 current_airspeed() const { return current_airspeed_; }
    void set_current_airspeed(f32 s) { current_airspeed_ = s; }
    f32 current_altitude() const { return current_altitude_; }
    void set_current_altitude(f32 a) { current_altitude_ = a; }
    f32 max_airspeed() const { return max_airspeed_; }
    void set_max_airspeed(f32 s) { max_airspeed_ = s; }
    f32 turn_rate_rad() const { return turn_rate_rad_; }
    void set_turn_rate_rad(f32 r) {
        turn_rate_rad_ = r;
        surface_turn_rate_degrees_ = r * 180.f / 3.14159265f;
    }
    f32 accel_rate() const { return accel_rate_; }
    void set_accel_rate(f32 r) { accel_rate_ = r; }
    f32 climb_rate() const { return climb_rate_; }
    void set_climb_rate(f32 r) { climb_rate_ = r; }
    f32 elevation_target() const { return elevation_target_; }
    void set_elevation_target(f32 e) { elevation_target_ = e; }
    bool air_winged() const { return air_winged_; }
    void set_air_winged(bool winged) { air_winged_ = winged; }
    bool air_can_fly_low() const { return air_can_fly_low_; }
    void set_air_can_fly_low(bool b) { air_can_fly_low_ = b; }
    f32 ground_collision_offset() const { return ground_collision_offset_; }
    void set_ground_collision_offset(f32 v) { ground_collision_offset_ = v; }
    f32 auto_land_time() const { return auto_land_time_; }
    void set_auto_land_time(f32 seconds) { auto_land_time_ = seconds; }
    f32 air_idle_time() const { return air_idle_time_; }
    void reset_air_idle_time() { air_idle_time_ = 0.0f; }
    void advance_air_idle_time(f32 seconds) { air_idle_time_ += seconds; }
    f32 min_airspeed() const { return min_airspeed_; }
    void set_min_airspeed(f32 speed) { min_airspeed_ = speed; }
    f32 combat_turn_speed() const { return combat_turn_speed_; }
    void set_combat_turn_speed(f32 speed) { combat_turn_speed_ = speed; }
    f32 bank_factor() const { return bank_factor_; }
    void set_bank_factor(f32 factor) { bank_factor_ = factor; }
    f32 engage_distance() const { return engage_distance_; }
    void set_engage_distance(f32 distance) { engage_distance_ = distance; }
    f32 break_off_trigger() const { return break_off_trigger_; }
    void set_break_off_trigger(f32 distance) { break_off_trigger_ = distance; }
    f32 break_off_distance() const { return break_off_distance_; }
    void set_break_off_distance(f32 distance) { break_off_distance_ = distance; }
    AirCombatBlueprint& air_combat_blueprint() { return air_combat_blueprint_; }
    const AirCombatBlueprint& air_combat_blueprint() const { return air_combat_blueprint_; }
    void set_attack_elevation(f32 e) { attack_elevation_ = e; }
    void set_hover_over_attack(bool b) { hover_over_attack_ = b; }
    f32 circling_turn_mult() const { return circling_turn_mult_; }
    void set_circling_turn_mult(f32 mult) { circling_turn_mult_ = mult; }
    f32 circling_radius_min_ratio() const { return circling_radius_min_ratio_; }
    void set_circling_radius_min_ratio(f32 ratio) {
        circling_radius_min_ratio_ = ratio;
    }
    f32 circling_radius_max_ratio() const { return circling_radius_max_ratio_; }
    void set_circling_radius_max_ratio(f32 ratio) {
        circling_radius_max_ratio_ = ratio;
    }
    /// An aircraft also when it stands on the ground. The layer is another matter: a tank on a
    /// transport is in the Air layer.
    bool is_air_unit() const { return motion_type_ == "RULEUMT_Air"; }

    const std::string& motion_type() const { return motion_type_; }
    void set_motion_type(const std::string& mt) { motion_type_ = mt; }
    bool is_amphibious() const {
        return motion_type_ == "RULEUMT_Amphibious" || motion_type_ == "RULEUMT_AmphibiousFloating";
    }
    /// Has the unit an engine of its own (exe Unit vtable +0x30)? Not whether it
    /// may move now.
    bool is_mobile() const {
        return !motion_type_.empty() && motion_type_ != "RULEUMT_None";
    }
    /// UNITSTATE_Moving: a move task is under way. An order to move is one, and the walk
    /// of a builder or a reclaimer is; nobody else says so (exe 0x0061ec9f and 0x0061fdb1
    /// are all that set it). A patrol, an attack-move, an attack and a guard that has
    /// walked up lead the navigator themselves.
    bool has_move_task() const;
    bool is_hover() const { return motion_type_ == "RULEUMT_Hover"; }
    /// Physics.StandUpright: it does not lie on a slope. Physics.SinkLower: it does, and
    /// both stand a little lower where the ground is uneven.
    void set_raised_platforms(std::vector<f32> corners) {
        raised_platforms_ = std::make_shared<const std::vector<f32>>(std::move(corners));
    }
    bool has_raised_platforms() const { return raised_platforms_ != nullptr; }
    void set_stance(bool upright, bool lower) { stands_upright_ = upright; sinks_lower_ = lower; }
    bool is_naval() const {
        return motion_type_ == "RULEUMT_Water" || motion_type_ == "RULEUMT_SurfacingSub";
    }

    // Who began to build it, or whom a script named with SetCreator (exe unit+0x4b8). 0:
    // nobody.
    u32 creator_id() const { return creator_id_; }
    void set_creator_id(u32 id) { creator_id_ = id; }
    bool overcharge_paused() const { return overcharge_paused_; }
    void set_overcharge_paused(bool b) { overcharge_paused_ = b; }
    /// What each army knows about this unit: ReconFlag bits, 0 while the army
    /// has no blip of it. Written by SimState::tick_recon alone.
    u8 recon(u32 army) const { return army < recon_.size() ? recon_[army] : 0; }
    void set_recon(u32 army, u8 flags) {
        if (army < recon_.size()) recon_[army] = flags;
    }
    /// bp Intel.JammerBlips and JamRadius, whole ogrids: its decoys, while the
    /// intel "Jammer" is on (exe unit bp +0x354, +0x358, +0x35c).
    struct Jammer { u8 blips = 0; i32 min_radius = 0, max_radius = 0; };
    const Jammer& jammer() const { return jammer_; }
    void set_jammer(const Jammer& jammer) { jammer_ = jammer; }

    bool is_cloaked() const { return cloaked_; }
    void set_cloaked(bool v) { cloaked_ = v; }
    bool has_radar_stealth() const { return radar_stealth_; }
    void set_radar_stealth(bool v) { radar_stealth_ = v; }
    bool has_sonar_stealth() const { return sonar_stealth_; }
    void set_sonar_stealth(bool v) { sonar_stealth_ = v; }
    bool auto_mode() const { return auto_mode_; }
    /// Auto-build: a silo keeps its magazines full by itself. The script hears
    /// OnAutoModeOn or OnAutoModeOff every time (exe 0x006ade30).
    void switch_auto_mode(bool on, lua_State* L);
    /// Gives a drone or an engineering station that has no orders its own.
    void help_of_itself(SimState& sim);
    /// What the blueprint says it begins with (AI.InitialAutoMode). Its script hears of it
    /// from the constructor.
    void set_initial_auto_mode(bool on) { auto_mode_ = on; }
    u32 focus_entity_id() const { return focus_entity_id_; }
    void set_focus_entity_id(u32 id) { focus_entity_id_ = id; }

    // Who did it last. Whether it can be damaged or killed at all, only the scripts know.
    u32 last_attacker_id() const { return last_attacker_id_; }
    void set_last_attacker_id(u32 id) { last_attacker_id_ = id; }

    void add_command_cap(const std::string& cap) {
        command_caps_.insert(cap);
        request_ui_refresh();
    }
    void remove_command_cap(const std::string& cap) {
        command_caps_.erase(cap);
        request_ui_refresh();
    }
    void restore_command_caps() {
        command_caps_ = original_command_caps_;
        request_ui_refresh();
    }
    void snapshot_command_caps() { original_command_caps_ = command_caps_; }
    bool has_command_cap(const std::string& cap) const { return command_caps_.count(cap) > 0; }
    // A transport by its command, or a staging pad for drones (Moho 0x10285a49).
    bool has_transport_controller() const {
        return original_command_caps_.count("RULEUCC_Transport") != 0 ||
               has_category("PODSTAGINGPLATFORM");
    }

    // The unit's own list, which works like the army's (sim/build_restrictions.hpp). A
    // commander restricts all higher tiers when it is made, and an upgrade lifts one of them.
    void add_build_restriction(const std::string& expression) {
        build_restrictions_.add(expression);
        request_ui_refresh();
    }
    void remove_build_restriction(const std::string& expression) {
        build_restrictions_.remove(expression);
        request_ui_refresh();
    }
    /// Everything the blueprint allows.
    void restore_build_restrictions() {
        build_restrictions_.clear();
        request_ui_refresh();
    }
    const BuildRestrictions& build_restrictions() const {
        return build_restrictions_;
    }
    /// Needs the Lua state to evaluate category expressions.
    bool is_build_restricted(
        lua_State* L,
        const std::unordered_set<std::string>& blueprint_categories) const;

    f32 elevation_override() const { return elevation_override_; }
    void set_elevation_override(f32 e) { elevation_override_ = e; laid_.reset(); }
    bool has_elevation_override() const { return elevation_override_ >= 0; }
    void clear_elevation_override() { set_elevation_override(-1.0f); }

    i32 transport_class() const { return transport_class_; }
    void set_transport_class(i32 c) { transport_class_ = c; }
    i32 transport_capacity() const { return transport_capacity_; }
    void set_transport_capacity(i32 c) { transport_capacity_ = c; }

    /// Transport.StorageSlots: how many units a carrier stores. 0 for all but carriers and the
    /// CZAR.
    i32 storage_slots() const { return storage_slots_; }
    void set_storage_slots(i32 v) { storage_slots_ = v; }
    /// Transport.DockingSlots: how many aircraft the player's order to dock sends here.
    i32 docking_slots() const { return docking_slots_; }
    void set_docking_slots(i32 v) { docking_slots_ = v; }

    /// Moho 0x101d46c0: one place for each unit, whatever its class.
    bool has_available_storage() const {
        return static_cast<i32>(cargo_ids_.size()) < storage_slots_;
    }

    // Transport blueprint (Moho 0x1010e1d0). If not stated: TransportClass 1, ClassGenericUpTo
    // 0, Class2AttachSize 2, Class3AttachSize 6, Class4AttachSize 1, ClassSAttachSize 0.
    i32 class_generic_up_to() const { return class_generic_up_to_; }
    void set_class_generic_up_to(i32 v) { class_generic_up_to_ = v; }
    /// Class-1 bones a cargo of class `cls` consumes. Class 1 costs 1.
    i32 class_attach_size(i32 cls) const;
    void set_class_attach_size(i32 cls, i32 v);

    /// The bone the cargo hangs on, and the small bones that it takes up.
    struct TransportSlot {
        i32 anchor = -1;          ///< bone index the cargo attaches to
        std::vector<i32> reserved; ///< class-1 bone indices it takes out of play
    };

    /// False when the model could not be loaded. A carrier's storage has nothing to do with
    /// bones.
    bool has_attach_point_bones() const;
    /// Over all classes. For the tests.
    i32 attach_point_bone_count() const;

    /// The place this unit would get on `transport` as it is laden now (Moho 0x101d3730). False
    /// when there is none for its class.
    bool find_transport_slot(const Unit& transport,
                             const EntityRegistry& registry,
                             TransportSlot& out) const;
    // Before it sets out (FAF 0x00621ad0), so that nobody else takes the place.
    bool reserve_transport_slot(Unit& transport, EntityRegistry& registry);
    void release_transport_reservation(EntityRegistry& registry);
    u32 reserved_transport() const { return reserved_transport_; }
    const TransportSlot& reserved_transport_slot() const { return reserved_slot_; }

    /// `storage`: into a carrier's store, which has a count of its own, so the bones have no
    /// say (Moho 0x101d4420).
    void attach_to_transport(Unit* transport, EntityRegistry& registry,
                             lua_State* L, bool storage = false);
    void detach_cargo(u32 cargo_id, EntityRegistry& registry, lua_State* L);

    /// Back to the layer it had before. Safe to call when it had not taken another.
    void restore_layer_after_transport(lua_State* L);

    bool is_bone_hidden(i32 idx) const { return hidden_bones_.count(idx) > 0; }
    /// A bit for each of the first 64, which is as many as are drawn.
    u64 hidden_bone_bits() const { return hidden_bone_bits_; }
    void show_bone(i32 idx) { note_hidden(idx, false); }
    void hide_bone(i32 idx) { note_hidden(idx, true); }

    // The matrices for drawing. Made from the pose when somebody asks, since the simulation
    // does not need them.
    const std::vector<std::array<f32, 16>>& animated_bone_matrices() const {
        if (palette_stale_) make_palette();
        return animated_bone_matrices_;
    }
    std::vector<std::array<f32, 16>>& animated_bone_matrices() {
        if (palette_stale_) make_palette();
        return animated_bone_matrices_;
    }
    u32 animated_bone_count() const {
        return static_cast<u32>(animated_bone_matrices_.size());
    }
    void init_animated_bones();

    // Each bone relative to its parent. Set back to rest on every tick; then the manipulators
    // write into it and compose_pose() puts it together.
    std::vector<std::array<f32, 16>>& pose_local() { return pose_local_; }
    const std::vector<std::array<f32, 16>>& pose_local() const {
        return pose_local_;
    }
    const std::vector<std::array<f32, 16>>& rest_local() const { return rest_local_; }
    // The bones relative to the unit after compose_pose(), for effects and beams.
    const std::vector<std::array<f32, 16>>& world_pose() const { return world_pose_; }
    /// A world direction as a bone sees it, posed as far as pose_local() has
    /// got this tick (Moho 0x1021a450: the inverse of the composite transform).
    Vector3 direction_in_bone(const Vector3& world_dir, i32 bone) const;
    /// Whether a bone's forward is nearer the vertical than the horizontal at
    /// rest (exe 0x006370ef..0x0063712a).
    bool bone_points_up_or_down(i32 bone) const;
    /// pose_local_ into world_pose_.
    void compose_pose();
    /// Counts the poses that were composed: the same number, the same pose.
    u32 pose_revision() const { return pose_revision_; }
    i32 first_jumped_bone() const { return first_jumped_bone_; }
    void pose_jumps_at(i32 bone) { first_jumped_bone_ = std::min(first_jumped_bone_, bone); }

    // They run by ascending precedence, equals in the order they came (Moho 0x10224170,
    // 0x10223f50): the walk, then the turret on top of it, then the recoil. The help text of
    // SetPrecedence has it the other way round.
    Manipulator* add_manipulator(std::unique_ptr<Manipulator> m);
    /// Moves it behind those of the same precedence, as a new one would go.
    void set_manipulator_precedence(Manipulator* m, i32 precedence);
    void remove_manipulator(Manipulator* m);
    void tick_manipulators(f32 dt, lua_State* L);
    /// Sends the builder's arm to the work, or home.
    void drive_builder_arm();
    void destroy_all_manipulators();
    /// Called before a manipulator is freed, since weapons point to it.
    void forget_manipulator_in_weapons(const Manipulator* m);

    /// Tells the script that it hit the ground, once. `with` is 'Terrain' or 'Water', and by
    /// that the script decides whether the wreck sinks.
    void dispatch_on_impact(lua_State* L, EntityRegistry& registry,
                            const char* with);

    /// By the script's Destroy, so that everything it has is given back.
    void destroy_through_lua(lua_State* L, EntityRegistry& registry);
    const std::vector<std::unique_ptr<Manipulator>>& manipulators() const {
        return manipulators_;
    }

    // The intel itself is Entity's; a unit adds cloak and stealth.
    void init_intel(const std::string& type, f32 radius) override;
    void enable_intel(const std::string& type) override;
    void disable_intel(const std::string& type) override;

    const std::unordered_set<u32>& adjacent_unit_ids() const { return adjacent_unit_ids_; }
    void add_adjacent(u32 id) { adjacent_unit_ids_.insert(id); }
    void remove_adjacent(u32 id) { adjacent_unit_ids_.erase(id); }
    void clear_adjacents() { adjacent_unit_ids_.clear(); }

    f32 skirt_size_x() const { return skirt_size_x_; }
    f32 skirt_size_z() const { return skirt_size_z_; }
    f32 skirt_offset_x() const { return skirt_offset_x_; }
    f32 skirt_offset_z() const { return skirt_offset_z_; }
    void set_skirt(f32 sx, f32 sz, f32 ox, f32 oz) {
        skirt_size_x_ = sx; skirt_size_z_ = sz;
        skirt_offset_x_ = ox; skirt_offset_z_ = oz;
        site_changed();
    }

    void fire_adjacency_callbacks(EntityRegistry& registry, lua_State* L);

    void release_script_task(lua_State* L);

private:
    void complete_build_target(u32 target_id, EntityRegistry& registry,
                               lua_State* L, map::PathfindingGrid* grid);
    /// Work done on this unit by whoever builds, assists or repairs it, as a
    /// share of the whole. False if its script did away with it.
    bool take_work(f32 work, lua_State* L);
    bool decay(u32 tick, lua_State* L);
    /// The product gets the factory's orders. After OnStopBuild, never before.
    void hand_over_factory_orders(EntityRegistry& registry);
    // The parts of a tick.
    void fall(f64 dt, SimContext& ctx);
    void lie_dead(f64 dt, SimContext& ctx);
    void be_carried(f64 dt, SimContext& ctx);
    void carry_out_orders(f64 dt, bool on_its_way_to_a_pad, SimContext& ctx);
    void move_body(f64 dt, SimContext& ctx);
    bool hangs_on(const EntityRegistry& registry) const; ///< something that is there
    void fall_if_flying(SimContext& ctx);
    void update_fuel(f32 dt, EntityRegistry& registry, lua_State* L);
    bool update_staging(SimContext& ctx);
    bool start_staging(SimContext& ctx);
    /// To that pad, if it has a place for us.
    bool start_staging_on(Unit& pad, SimContext& ctx);
    /// One tick of an order to dock. False when it is over.
    bool progress_dock(const UnitCommand& cmd, SimContext& ctx);
    void cancel_staging(SimContext& ctx);
    friend class SimState;  // its digest reads the private state

    void call_on_reclaimed(u32 target_id, EntityRegistry& registry, lua_State* L);
    /// Tells the script how the unit moves. `step_alive`: the navigator still has somewhere to
    /// go.
    void dispatch_motion_state(lua_State* L, bool step_alive);
    void set_motion_state(MotionHorzState next, lua_State* L);
    /// What its orders want of its motion. They only say it; the body moves once they are done, as
    /// in the original (exe 0x007514d0, 0x007514e6), and an order hears in the tick after that
    /// its way is at an end. Stands until they have their turn again.
    struct Motion {
        enum class Way : u8 { None, Travel, Combat } way = Way::None;
        Vector3 towards{}, facing{}; // of an aircraft at an enemy, see update_air_combat
        AirCombatPhase phase = AirCombatPhase::None;
    } motion_;
    /// It is to go on to where its navigator was sent. False when it is there.
    bool go_on();
    /// Where a guard stands while there is nothing to help with. An engineer takes a place
    /// beside what it guards, and another one only when it is twice its MaxBuildDistance away
    /// (Moho 0x101fe58e). Everybody else has a slot in the ring round it, the script's
    /// GuardFormation, which goes and turns with it (0x101fcbc0).
    void stand_guard(Unit& guarded, const UnitCommand& cmd, const SimContext& ctx);
    /// The ring of those who guard this unit, `guard` among them; nothing on the
    /// first tick.
    FormationInstance* guard_ring(const Unit& guard, const SimContext& ctx);
    /// The way of a Move or Patrol order, in formation if it is given in one.
    void go_to(const Vector3& goal, const UnitCommand& cmd, const SimContext& ctx);
    /// How fast it goes now: what it can do, or what its formation lets it.
    f32 travel_speed() const;
    void begin_work_walk(u64 order, u32 subject, std::optional<Vector3> to, const SimContext& ctx);
    bool work_walk_decided(u64 order, u32 subject) const {
        return work_walk_.order == order && work_walk_.subject == subject;
    }
    bool walking_to_work();
    bool has_room(const UnitCommand& cmd, const SimContext& ctx);
    /// The order in front is not to begin again yet.
    bool waits_to_begin(const UnitCommand& cmd, const SimContext& ctx) const;
    /// What it was building is dead or gone: the build has failed, and the order
    /// begins again after 9 ticks (a factory 0x00601447, an upgrade 0x005ff5f3).
    bool lost_product(const UnitCommand& cmd, const SimContext& ctx);
    /// One tick of an aircraft's attack order: it flies to the target until its
    /// weapon reaches it or it is within EngageDistance (Moho 0x101dfbbb), and
    /// from there on the combat controllers have it.
    u64 closed_in_order_ = 0; // queue_serial of the attack that has
    WeaponTarget closed_in_target_;
    void fly_attack(u64 order, const Entity* target, const Vector3& aim,
                    const Weapon& lead, const SimContext& ctx);
    /// Round something it guards or works on.
    void fly_round(const Vector3& at, f32 range);
    /// The navigator's step for everything that does not fly.
    bool advance_on_surface(f32 speed, f64 dt, const map::Terrain* terrain);
    /// The first SlavedToBody weapon that has a target, a unit or a place, and
    /// where that is.
    const Weapon* slaved_gun(const EntityRegistry& registry, Vector3& there) const;
    bool turn_body(f32 bearing, f64 dt);
    /// The body of a hovering unit under way.
    void turn_on_the_way(f64 dt, const EntityRegistry& registry);
    /// Turn on the spot to bring a SlavedToBody weapon to bear; true while the
    /// body turns.
    bool turn_to_aim(f64 dt, const EntityRegistry& registry);

    std::string unit_id_;
    std::string armor_type_ = "Default";
    std::map<std::string, f32> armor_multipliers_;
    f32 build_rate_ = 1.0f;
    std::string layer_ = "Land";
    /// The layer it had before it was loaded, empty when it is not carried. A carried unit
    /// takes its carrier's layer.
    std::string pre_transport_layer_;
    std::string motion_type_;       // raw MotionType from blueprint
    bool is_being_built_ = false;
    u32 last_work_tick_ = 0; // retail entity+0x520
    StatMembership stat_membership_ = StatMembership::None;
    f32 cap_cost_ = 1.0f;
    f64 own_build_cost_mass_ = 0;     // own Economy.BuildCostMass
    f64 own_build_cost_energy_ = 0;   // own Economy.BuildCostEnergy
    f32 max_speed_ = 0;
    // For the ground and the water; aircraft have their own in Air.
    f32 max_acceleration_ = 0;
    f32 max_steer_force_ = 0;
    f32 max_brake_ = 0;
    f32 reverse_speed_ = 0;
    u8 footprint_flags_ = 0;
    u8 ground_caps_ = 0; // 0: the blueprint did not say, see footprint()
    f32 ground_max_slope_ = 0, ground_min_depth_ = 0, ground_max_depth_ = 0;
    std::optional<map::Footprint> alt_footprint_;
    bool on_alt_footprint_ = false;
    f32 backup_distance_ = 0;
    f32 surface_turn_rate_degrees_ = 0;
    f32 turn_radius_ = 0;
    bool rotate_on_spot_ = false;
    f32 rotate_on_spot_threshold_ = 0;
    f32 layer_change_offset_height_ = 0;
    /// What floats comes ashore, or goes afloat, in so many seconds (Physics.
    /// LayerTransitionDuration): from how it lay to how it will lie.
    f32 layer_transition_duration_ = 0;
    struct {
        i32 tick = 0; ///< 0: none
        u32 done_on = 0;
        Vector3 from{}, to{};
        Quaternion from_turn{}, to_turn{};
    } layer_change_;
    void begin_layer_change(const map::Terrain& terrain, bool ashore);
    bool step_layer_change();
    Navigator navigator_{this};
    UnitEconomy economy_;
    std::deque<UnitCommand> command_queue_;
    u64 last_queue_serial_ = 0;
    u64 begun_order_ = 0; // queue_serial of the order that is under way
    /// Every entry goes in through here, to get its serial.
    void enqueue(UnitCommand cmd, size_t at = static_cast<size_t>(-1)) {
        cmd.queue_serial = ++last_queue_serial_;
        command_queue_.insert(at < command_queue_.size()
                                  ? command_queue_.begin() + static_cast<std::ptrdiff_t>(at)
                                  : command_queue_.end(),
                              std::move(cmd));
    }
    /// Is `order`, copied from the front of the queue earlier, still the order there? Any
    /// script may have changed that.
    bool is_current_order(const UnitCommand& order) const {
        return !command_queue_.empty() &&
               command_queue_.front().queue_serial == order.queue_serial;
    }
    /// Where the order under way went when it began, for the tasks that do not hear of
    /// another target: they have their own copy, and carry that out.
    struct HeldAim {
        u64 order = 0; // its queue_serial
        Vector3 place{};
        u32 target = 0, blip = 0;
    } held_aim_;
    std::vector<std::unique_ptr<Weapon>> weapons_;
    std::vector<UnitCommand> factory_orders_;
    ActiveTask task_;
    void clear_task();
    void set_task(Work work, u32 target) {
        if (target == 0 && task_.work != work) return;
        task_ = {};
        if (target == 0) return;
        task_.work = work;
        task_.target = target;
        task_.engaged = work == Work::Build;
    }
    f64 build_time_ = 0;          // target's Economy.BuildTime
    f64 build_cost_mass_ = 0;     // target's Economy.BuildCostMass
    f64 build_cost_energy_ = 0;   // target's Economy.BuildCostEnergy
    f32 work_progress_ = 0.0f;
    struct ReclaimWork {
        enum class Step : u8 { Begin, TakeApart, Price, Take } step = Step::Begin;
        f32 rate = 0;             // how much of it goes in a tick
        f64 energy = 0, mass = 0; // what the whole of it is worth
    } reclaim_;
    i32 sacrifice_ticks_ = 0;
    struct WorkWalk {
        u64 order = 0;            // queue_serial of the order it was decided for
        u32 subject = 0;          // and what it works on, when that exists already
        bool under_way = false;
        u32 asked = 0;            // times it had the site cleared
        u32 look_again = 0;       // tick on which it looks again whether it is
    } work_walk_;
    /// What lies where it is to build (unit_site.cpp).
    struct Site {
        u64 order = 0;    // queue_serial of the order to build
        u32 clearing = 0; // what it reclaims before it begins
        u32 wreck = 0;    // of the same kind: goes when the building is begun (exe task +0xc0)
        f32 share = 0;    // which the building then has already (+0x5c)
    } site_;
    bool clears_site(const UnitCommand& cmd, SimContext& ctx);
    Entity* lies_on_site(const UnitCommand& cmd, const SimContext& ctx) const;
    void take_wreck(const UnitCommand& cmd, SimState& sim);
    struct OwnPlace {
        u64 order = 0; // queue_serial of the order it was chosen for
        Vector3 asked{}, at{};
    } own_place_; // see go_to
    struct GuardPost {
        u64 order = 0;                 // queue_serial of the Guard order
        std::optional<Vector3> place;  // where an engineer went to stand
        bool walks_up = false;         // the first walk, which is a move task (exe 0x0061b019)
    } post_;
    struct Guards {
        std::vector<u32> now;          // who has said on this tick that it guards
        u32 counted_on = 0;
        std::shared_ptr<FormationInstance> ring;
    } guards_;
    /// What a guard or a patrol found to do: a task of its own beside the order, which runs to
    /// its own end (exe 0x0061ac70, 0x00622c00).
    struct Errand {
        u64 order = 0;       // queue_serial of the order it is part of
        CommandType type = CommandType::Stop;
        u32 target = 0;      // nothing to do without one
        u32 look_again = 0;  // the tick of its next look round
        Vector3 from{};      // where it was when it set out
    } errand_;
    /// What a drone or an engineering station does of itself (unit_pod_assist.cpp).
    struct PodAssist {
        enum class Step : u8 { Begin, Reserve, Approach, Attach, Home };
        u64 order = 0;  // queue_serial of its AssistCommander order
        u32 home = 0;   // whoever made it, if that has places for drones
        Step step = Step::Begin;
        u32 wake = 0;   // the tick on which it goes on
    } pod_;
    bool assist_commander(f64 dt, f32 efficiency, SimContext& ctx);
    bool find_station_work(SimContext& ctx);
    bool find_commander_work(const Unit& commander, SimContext& ctx);
    void leave_home(SimContext& ctx);
    void settle_pod(SimContext& ctx);
    /// Its order is to help another: such work is a helper's (exe 0x005ff8a5, 0x005ff8b5).
    static bool helps(CommandType order) {
        return order == CommandType::Guard || order == CommandType::AssistCommander;
    }
    struct PatrolLeg {
        u64 order = 0;
        std::optional<ContactBox> leg; // where it looks for something to do
        std::vector<u32> tried;        // what it has gone to reclaim already
        bool under_way = false;        // told where to go since it last did something (exe +0x80)
        bool at_end = false;           // its way is over, and the next look decides
        Vector3 to{};                  // both of the way there; an order may be given another goal
    } patrol_;
    bool patrols_on(const UnitCommand& cmd, const Vector3& to, f64 dt, f32 efficiency, SimContext& ctx);
    /// Where it waits in its place for the rest of its group, and by which order.
    struct {
        u64 order = 0;
        Vector3 at{};
    } in_place_;
    std::optional<bool> group_arrived(const UnitCommand& cmd, const SimContext& ctx) const;
    void arrive_with_group();
    /// Where an order to move has sent it, and which one that was.
    struct {
        u64 order = 0;
        Vector3 to{};
    } sent_;
    bool travels_on(const UnitCommand& cmd, const Vector3& to, const SimContext& ctx);
    bool looks_round(u64 order, u32 every, const SimContext& ctx);
    void set_out(CommandType type, u32 target);
    bool run_errand(f64 dt, f32 efficiency, SimContext& ctx);
    void find_guard_work(Unit& guarded, bool helper, const SimContext& ctx);
    const Unit* leading_builder(const Unit& guarded, const SimContext& ctx) const;
    bool puts_up(const std::string& blueprint, lua_State* L) const;
    u32 shared_building(const Unit& guarded, const SimContext& ctx) const;
    void guard_begins(const UnitCommand& guard, const EntityRegistry& registry);
    bool guard_may_end(const Unit* guarded) const;
    bool guard_is_over(const UnitCommand& guard, const Unit* guarded, const SimContext& ctx) const;
    bool guards_for_one_job_ = false; // of the guard that began last
    /// What a factory that helps another is building.
    struct FactoryHelp {
        u64 guard = 0;    // queue_serial of the order to help
        UnitCommand build;
        u64 own = 0;      // its entry in the own list,
        u32 of = 0;       // or the factory from whose list it is
        bool rolls_out = false;
    } factory_help_;
    bool help_factory(const UnitCommand& guard, bool there, f64 dt, f32 efficiency, SimContext& ctx);
    bool find_factory_work(const UnitCommand& guard, const SimContext& ctx);
    Unit* factory_to_help(const EntityRegistry& registry);
    void strike_off(size_t at);
    void find_patrol_work(const UnitCommand& cmd, const SimContext& ctx);
    u32 find_enemy(const ContactBox* within, const SimContext& ctx);
    std::optional<bool> walk_up(const Unit& target, const SimContext& ctx);
    const Unit& work_place(const Unit& target, const EntityRegistry& registry) const;

    enum class Help : u8 { Mend, Enhance, Missile } helps_ = Help::Mend; // what its repair is
    f64 repair_build_time_ = 0;   // target's Economy.BuildTime
    f64 repair_cost_mass_ = 0;    // target's Economy.BuildCostMass
    f64 repair_cost_energy_ = 0;  // target's Economy.BuildCostEnergy
    struct CaptureWork {
        ResourceRequest request; // one tick's part of the price
        i32 ticks = 0, done = 0;
    };
    std::optional<CaptureWork> capture_;
    bool capturable_ = true;      // can this unit be captured?
    i32 captors_ = 0;             // how many are capturing it
    f32 mesh_extent_x_ = 0;       // from blueprint Physics.MeshExtentsX
    f32 mesh_extent_y_ = 0;       // ...Y — the height the footprint cannot give
    f32 mesh_extent_z_ = 0;       // ...Z
    // The place that was claimed. Kept, because the unit has moved when it is given back.
    std::optional<map::OgridRect> reservation_; // on the ground it will stop on
    f32 footprint_size_x_ = 0;    // from blueprint Footprint.SizeX
    f32 footprint_size_z_ = 0;    // from blueprint Footprint.SizeZ
    bool paused_ = false;
    /// The task object of the Script order in front (lua/script_task.hpp).
    struct ScriptTask {
        int ref = -2;   // LUA_NOREF
        i32 wait = 0;   // ticks until the next TaskTick
    };
    ScriptTask script_task_;
    struct LaunchTask {
        enum class Step : u8 { Approach, Wait, Launch, Opening, Closing };
        Step step = Step::Approach;
        bool fired = false; // the script has taken the missile
        u32 again = 0;  // the tick it looks again
    };
    LaunchTask launch_;
    /// One tick of it. False when the order is done.
    bool progress_script_task(const UnitCommand& cmd, EntityRegistry& registry, lua_State* L);

    bool repeat_build_queue_ = false;
    /// How many of each build order that is begun are finished. An order for five is five
    /// entries here and one with a count in retail.
    struct FinishedProducts {
        u32 command_id = 0;
        std::string blueprint_id;
        int count = 0;
    };
    std::vector<FinishedProducts> finished_products_;
    void one_made(const UnitCommand& finished, bool more);
    i32 stun_ticks_ = 0;         // retail CUnit+0x29c — see stun_ticks() above
    /// What the script was last told, not the state of the last tick.
    MotionHorzState motion_state_ = MotionHorzState::Stopped;

    // How an aircraft turns (exe 0x00fb8248). FAF's exe never tells the scripts.
    enum class AirTurnEvent : u8 { Straight = 0, Turn = 1, SharpTurn = 2 };
    AirTurnEvent air_turn_event_ = AirTurnEvent::Straight;
    /// The direction over the ground in the last tick, normalized. Invalid until it has flown
    /// one tick.
    Vector3 prev_air_dir_{0.0f, 0.0f, 0.0f};
    bool prev_air_dir_valid_ = false;

    /// Tells the script when it changes. Vanilla only.
    void update_air_turn_event(lua_State* L);
    u32 shield_entity_id_ = 0;       // entity ID of shield (set by _c_CreateShield)
    bool busy_ = false;
    bool block_command_queue_ = false;
    i32 fire_state_ = 0;         // 0=ReturnFire, 1=HoldFire, 2=HoldGround
    u16 script_bits_ = 0;        // 9 toggle bits (0-8)
    std::unordered_set<std::string> toggle_caps_; // RULEUTC_* toggle capabilities
    std::unordered_set<std::string> original_toggle_caps_;
    f32 surface_threat_ = 0;
    f32 air_threat_ = 0;
    f32 sub_threat_ = 0;
    f32 economy_threat_ = 0;
    bool immobile_ = false;
    bool travelled_ = false; ///< it was on its way somewhere at the end of the last tick
    bool need_unpack_ = false;
    f32 turn_facing_rate_ = 0;
    f32 attack_angle_ = 0;
    /// The body is on its way round to bring a slaved gun to bear.
    bool turning_to_aim_ = false;
    /// The heading a hovering unit's path is on, while it has one.
    Quaternion course_{};
    bool on_course_ = false;
    std::unordered_set<std::string> unit_states_; // generic string-based states
    bool attached_ = false, waits_for_transport_ = false, upgrading_ = false;
    f32 shield_ratio_ = 0.0f;    // of its shield's health; 0 without one (unitview.lua:51)
    void note_hidden(i32 idx, bool hidden) {
        if (hidden) hidden_bones_.insert(idx);
        else hidden_bones_.erase(idx);
        const u64 bit = idx >= 0 && idx < 64 ? u64{1} << idx : 0;
        hidden_bone_bits_ = hidden ? hidden_bone_bits_ | bit : hidden_bone_bits_ & ~bit;
        pose_dirty_ = recompose_ = true;
    }
    std::unordered_set<i32> hidden_bones_;
    u64 hidden_bone_bits_ = 0;
    mutable std::vector<std::array<f32, 16>> animated_bone_matrices_;
    mutable bool palette_stale_ = false;
    void make_palette() const;
    // rest_local_ comes from the bind pose.
    std::vector<std::array<f32, 16>> rest_local_;  // default local pose (from bind)
    std::vector<std::array<f32, 16>> pose_local_;  // per-tick working local pose
    std::vector<std::array<f32, 16>> world_pose_;  // compose scratch (world xforms)
    bool pose_dirty_ = false;                      // recompose needed next tick
    bool recompose_ = false; // ... even if no manipulator has moved a bone
    u32 pose_revision_ = 0;
    static constexpr i32 kNoBoneJumped = std::numeric_limits<i32>::max();
    i32 first_jumped_bone_ = kNoBoneJumped;
    std::vector<std::unique_ptr<Manipulator>> manipulators_;
    /// Set by prepare_arm, until the work ends.
    std::optional<Vector3> arm_aim_;
    bool builder_ready_ = true;
    std::vector<u32> cargo_ids_;      // entity IDs of units loaded on this transport
    u32 transport_id_ = 0;           // entity ID of transport this unit is on (0 = not loaded)
    bool storage_engaged_ = false;
    std::string attach_bone_;  // the bone it hangs on
    std::vector<i32> transport_slot_bones_;  // the small bones it takes up
    u32 reserved_transport_ = 0;
    TransportSlot reserved_slot_;
    std::vector<u32> approaching_cargo_;
    f32 transport_hover_height_ = 0;
    std::string beacon_name_;
    i32 docking_slots_ = 0;
    f32 guard_scan_radius_ = 25; // RUnitBlueprintAI's own default (DLL 0x1010e234)
    Pickup pickup_;
    TransportOrder transport_order_;
    std::optional<map::OgridRect> landing_claim_; // where it is about to come down
    void begin_transport_order(const UnitCommand& cmd, SimContext& ctx);
    /// What end_task does for Work::Transport: what the order had set is taken back and
    /// the scripts are told, whether it is done or was taken away.
    void end_transport_order(lua_State* L, EntityRegistry& registry);
    /// What one step answers, as retail's TaskTick: ticks until the next, 0 to go
    /// on at once, less than that when it is over.
    int load_step(LoadTask& task, const UnitCommand& cmd, SimContext& ctx);
    int board_step(BoardTask& task, const UnitCommand& cmd, SimContext& ctx);
    int unload_step(UnloadTask& task, SimContext& ctx);
    void launch_aircraft(u32 id, i32 nth, SimContext& ctx);
    static void send(SimState& sim, const std::vector<u32>& units, CommandType type, const Vector3& at);
    std::vector<i32> launch_points() const;
    int ferry_step(FerryTask& task, const UnitCommand& cmd, SimContext& ctx);
    int ferry_queue_step(FerryQueueTask& task, SimContext& ctx);
    int assist_step(AssistTask& task, const UnitCommand& cmd, SimContext& ctx);
    void begin_ferry(const UnitCommand& cmd, SimContext& ctx);
    void begin_ferry_queue(u32 beacon, SimContext& ctx);
    std::vector<u32> waiting_for_ferry(u32 beacon, SimContext& ctx) const;
    std::vector<u32> late_on_foot(const UnitCommand& cmd, SimContext& ctx, bool& ask_again) const;
    void begin_load(std::vector<u32> units, SimContext& ctx);
    void end_load(lua_State* L, EntityRegistry& registry);
    void begin_board(u32 transport, SimContext& ctx);
    void end_board(lua_State* L, EntityRegistry& registry);
    void begin_unload(const Vector3& at, const std::vector<u32>& units, SimContext& ctx);
    void end_unload();
    void give_places(LoadTask& task, SimContext& ctx);
    bool can_leave_here(const Unit& cargo, const map::PathfindingGrid* grid) const;
    void go_down_at(const Vector3& place, const Vector3& facing, SimContext& ctx);
    std::optional<Vector3> place_to_land(const Vector3& near, const SimContext& ctx) const;
    /// Where and how it hangs on its transport (CalculateAttachedTransform, DLL 0x1025e960).
    std::pair<Vector3, Quaternion> carried_pose(const Unit& transport) const;
    void ride(const Unit& transport, SimContext& ctx);
    void touch_down(bool over_water, SimContext& ctx);
    f32 speed_mult_ = 1.0f;          // speed multiplier (reduced when carrying cargo)
    // 1 small, 2 medium, 3 large, 4 "Spr", 5 special, 10 cannot be carried. 1 if the blueprint
    // says nothing.
    i32 transport_class_ = 1;
    i32 transport_capacity_ = 0;     // transport Class1Capacity (max small slots)
    i32 storage_slots_ = 0;
    // By class: index 2 to 5 for Class2, Class3, Class4 and ClassS. Class 1 always takes one.
    i32 class_generic_up_to_ = 0;
    std::array<i32, 6> class_attach_size_ = {0, 1, 2, 6, 1, 0};
    bool pushed_ = false;
    u32 pushed_ticks_ = 0;
    Vector3 velocity_;              // controller velocity, world units / second
    /// In ogrids a tick, see tick_velocity().
    Vector3 tick_velocity_{};
    Vector3 prev_tick_position_{};
    bool tick_velocity_valid_ = false;
    bool motion_ballistic_ = false;
    // The engine tells it once. The script's own check is for the shield collider, which may
    // come first.
    bool ground_impact_dispatched_ = false;
    Vector3 angular_velocity_;
    f32 collision_mass_ = 1.0f;     // SizeX*SizeY*SizeZ*AverageDensity
    /// The platforms of the building it is on or beside, and where that stands. Four
    /// corners each (Physics.RaisedPlatforms): x, z and height, back left, back right,
    /// front left, front right.
    struct {
        u32 of = 0;
        Vector3 at{};
        std::shared_ptr<const std::vector<f32>> corners;
    } platform_;
    std::shared_ptr<const std::vector<f32>> raised_platforms_; ///< its own, of a factory
    void find_platform();
    f32 platform_height(f32 x, f32 z) const;
    struct Ground {
        f32 height = 0;
        Vector3 normal{0, 1, 0};
    };
    Ground ground_at(const map::Terrain& terrain, f32 x, f32 z) const;
    Vector3 ground_normal_{0, 1, 0};
    Quaternion level_orientation_{};
    std::optional<Quaternion> laid_; ///< the orientation that came out of it,
    Vector3 laid_at_{};              ///< here,
    Quaternion laid_level_{};        ///< turned like this,
    u64 laid_revision_ = 0;          ///< on this ground
    u32 laid_platform_ = 0;          ///< and on the platform of this building
    bool stands_upright_ = false;
    bool sinks_lower_ = false;
    f32 blueprint_size_z_ = 0;      // bp SizeZ (REntityBlueprint+0xb4)
    f32 blueprint_size_x_ = 0;      // bp SizeX, not Footprint.SizeX
    f32 blueprint_size_y_ = 0;      // bp SizeY; movement query uses full height
    Vector3 blueprint_collision_offset_{}; // immutable BP offset, not Lua's mutable body
    std::vector<std::string> target_bones_;  // bp AI.TargetBones
    std::vector<std::pair<u32, f32>> damage_contributions_; // (attacker_id, cumulative_damage)
    std::unordered_map<std::string, f64> stats_;
    i32 nuke_silo_ammo_ = 0;
    i32 tactical_silo_ammo_ = 0;
    std::unordered_set<u32> adjacent_unit_ids_;
    f32 skirt_size_x_ = 0;
    f32 skirt_size_z_ = 0;
    f32 skirt_offset_x_ = 0;
    f32 skirt_offset_z_ = 0;
    f32 accel_mult_ = 1.0f;
    f32 turn_mult_ = 1.0f;
    f32 break_off_distance_mult_ = 1.0f;
    f32 break_off_trigger_mult_ = 1.0f;
    f32 fuel_ratio_ = -1.0f;     // -1 = no fuel system (sentinel)
    // Which of OnRunOutOfFuel and OnGotFuel came last: each is told once.
    bool fuel_empty_ = false;
    f32 fuel_use_time_ = 0.0f;   // seconds of flight time
    f32 fuel_recharge_rate_ = 0.0f; // Physics.FuelRechargeRate (native default 0)
    f32 refueling_multiplier_ = 1.0f; // platform AI.RefuelingMultiplier
    bool refueling_engaged_ = false; // native motion+0x168 callback edge
    AirDestinationParameters air_destination_parameters_;
    StagingPhase staging_phase_ = StagingPhase::None;
    u32 staging_platform_ = 0;
    u32 staging_command_id_ = 0;
    u64 command_generation_ = 0, staging_command_generation_ = 0;
    i32 staging_army_ = -1;
    f32 staging_scan_radius_ = 0;
    f32 staging_repair_amount_ = 0;
    ResourcePair staging_repair_cost_{};
    std::optional<ResourceRequest> staging_repair_request_;
    u32 repair_platform_ = 0;
    i32 repair_army_ = -1;
    f32 pitch_ = 0;              // pitch in radians (visual only for dive/climb)
    f32 bank_angle_ = 0;         // roll in radians (visual banking on turns)
    f32 current_airspeed_ = 0;   // current speed (ramps toward max_airspeed_)
    f32 current_altitude_ = 0;   // actual Y offset above terrain
    f32 max_airspeed_ = 0;       // from blueprint Air.MaxAirspeed (fallback: max_speed_)
    f32 turn_rate_rad_ = 0;      // yaw rate rad/s, from Air.TurnSpeed / Physics.TurnRate (deg→rad)
    f32 accel_rate_ = 0;  // for tests; aircraft do not use it
    f32 climb_rate_ = 5.0f;      // vertical speed limit (units/sec)
    f32 elevation_target_ = 18.0f; // target altitude above terrain, from Physics.Elevation
    f32 sub_elevation_ = 0;
    u8 terrain_type_ = 0; // TypeCode of the ground under it, Unit+0x57c
    /// What the script last heard (names at exe 0x00fb8234). Boats only here.
    enum class MotionVertEvent : u8 { Top, Bottom, Up, Down, Hover };
    MotionVertEvent vert_event_ = MotionVertEvent::Top;
    void set_vert_event(MotionVertEvent next, lua_State* L);
public:
    /// An aircraft's script hears of take-off and landing.
    void hear_flight(bool landed, bool coming_down, lua_State* L);
    /// It hangs on something now.
    void hear_attached(lua_State* L);
private:
    // Retail RUnitBlueprintAir inputs used by the task-level flight controller.
    bool air_winged_ = false;
    f32 auto_land_time_ = 0.0f;
    f32 air_idle_time_ = 0.0f;
    bool air_can_fly_low_ = false;
    f32 ground_collision_offset_ = 0;
    f32 min_airspeed_ = 0.0f;
    f32 combat_turn_speed_ = 1.0f;
    f32 bank_factor_ = 0.5f;
    f32 engage_distance_ = 0.0f;
    f32 break_off_trigger_ = 0.0f;
    f32 break_off_distance_ = 0.0f;
    f32 circling_turn_mult_ = 3.0f;
    f32 circling_radius_min_ratio_ = 0.6f;
    f32 circling_radius_max_ratio_ = 0.9f;
    /// The rest of the blueprint's Air block that combat reads; the speeds,
    /// heights and break-off distances are filled in when it is used.
    AirCombatBlueprint air_combat_blueprint_;
    f32 attack_elevation_ = 0.0f;
    bool hover_over_attack_ = false;
    // Per attack order.
    AirCombatState air_combat_;
    u64 air_attack_order_ = 0;
    bool air_engaged_ = false;
    void end_air_attack();
    u32 creator_id_ = 0;
    bool overcharge_paused_ = false;
    std::array<u8, 32> recon_{};
    Jammer jammer_;
    bool cloaked_ = false;
    bool radar_stealth_ = false;
    bool sonar_stealth_ = false;
    bool auto_mode_ = false;
    u32 focus_entity_id_ = 0;
    u32 last_attacker_id_ = 0;
    // The higher tiers of a commander are no matter of the engine: its script restricts them
    // when it is made and lifts a restriction with each upgrade.
    std::unordered_set<std::string> command_caps_;
    std::unordered_set<std::string> original_command_caps_;
    BuildRestrictions build_restrictions_;
    // A negative number is no override.
    f32 elevation_override_ = -1.0f; // -1 = no override (sentinel)
};

} // namespace osc::sim
