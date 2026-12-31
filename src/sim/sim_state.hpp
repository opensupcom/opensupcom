#pragma once

#include "core/sound_orders.hpp"
#include "map/footprint.hpp"
#include "sim/armor_definition.hpp"
#include "sim/army_brain.hpp"
#include "sim/beam_trace.hpp"
#include "sim/command_scheduler.hpp"
#include "sim/economy_event.hpp"
#include "sim/entity_registry.hpp"
#include "sim/ieffect.hpp"
#include "sim/match_recorder.hpp"
#include "sim/sim_input.hpp"
#include "sim/thread_manager.hpp"

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

struct lua_State;

namespace osc::blueprints {
class BlueprintStore;
}

namespace osc::map {
class Terrain;
class PathfindingGrid;
class Pathfinder;
class VisibilityGrid;
}

namespace osc::vfs {
class VirtualFileSystem;
}

namespace osc::sim {

class AnimCache;
class BoneCache;
class SimState;
class Unit;
struct GroundRect;
struct PaintedIntel;

/// Hashes of parts of the state, so that two runs can be compared part by part.
struct SyncDigest {
    u64 clock_rng_ids = 0;
    u64 armies = 0;
    u64 scheduler = 0;
    u64 entities = 0;
    u64 unit_orders = 0;
    u64 weapons = 0;
    u64 economy_events = 0;
    u64 lua_state = 0;

    u64 aggregate() const;
    const char* first_difference(const SyncDigest& other) const;
};

enum class FogMode : i32 {
    Explored = 0,   // FA "explored": the whole map is EverSeen (dimmed)
    None = 1,       // no fog: the whole map and all units are always revealed
    Unexplored = 2, // normal fog: hidden until scouted, dimmed once seen
};

FogMode parse_fog_mode(const std::string& value);

/// Camera shake event queued by ShakeCamera moho method.
struct CameraShakeEvent {
    f32 x = 0, z = 0;       // world position of shake source
    f32 radius = 30;         // max radius of effect
    f32 max_shake = 1;       // intensity at epicenter
    f32 min_shake = 0;       // intensity at edge of radius
    f32 duration = 0.5f;     // seconds
};

/// A circle of sight, for the renderer only.
struct VisionVolumeCircle {
    f32 x = 0.0f;
    f32 z = 0.0f;
    f32 radius = 0.0f;
};

/// What DrawCircle, DrawLine and DrawLinePop have drawn. For the picture only; it lasts one
/// tick.
struct SimDebugDrawPrimitive {
    enum class Kind : u8 { Line, Circle };
    Kind kind = Kind::Line;
    Vector3 from{};
    Vector3 to{};
    f32 radius = 0.0f;
    std::array<f32, 4> color{1.0f, 1.0f, 1.0f, 1.0f};
};

/// What one army knows about one unit (retail's EReconFlags, registered at
/// exe 0x0056b020).
enum ReconFlag : u8 {
    kReconRadar = 0x01,
    kReconSonar = 0x02,
    kReconOmni = 0x04,
    kReconLosNow = 0x08,
    kReconLosEver = 0x10,  // stays once set
    kReconKnownFake = 0x20,
    kReconMaybeDead = 0x40, // gone, and nobody has looked since
    kReconBlip = 0x80,      // ours: the army has a blip of the unit
};
/// The four that say how it is detected at this moment.
inline constexpr u8 kReconNow =
    kReconRadar | kReconSonar | kReconOmni | kReconLosNow;

/// One army's blip of one unit: what it knows (ReconFlag bits) and how the unit
/// looked when it was last in sight. An army has a blip while it detects the
/// unit. A building it has seen keeps one until somebody looks at an empty
/// place; the blip of a mobile unit goes as soon as nothing detects it
/// (exe 0x005c7710).
struct BlipSnapshot {
    enum class Presentation : u8 {
        None,            // in sight: the unit itself is shown
        GenericContact,  // detected, and nobody has looked at it yet
        KnownContact,    // a mobile unit that has been seen, and is only detected now
        FrozenStructure, // a building that has been seen, as it was then
    };
    u32 entity_id = 0;
    Vector3 last_known_position;
    Quaternion last_known_orientation;
    std::string blueprint_id;
    std::string mesh_override;
    CategorySet categories;
    i32 entity_army = -1; // 0-based
    f32 health = 0.0f;
    f32 max_health = 0.0f;
    f32 fraction_complete = 1.0f;
    f32 scale_x = 1.0f;
    f32 scale_y = 1.0f;
    f32 scale_z = 1.0f;
    f32 footprint_x = 1.0f;
    f32 footprint_z = 1.0f;
    f32 mesh_extent_y = 1.0f;
    std::vector<std::array<f32, 16>> bone_matrices;
    u32 pose_revision = 0; // Unit::pose_revision() that bone_matrices is from
    std::string source_blueprint; // of the unit, seen or not; for scripts
    u8 flags = 0;
    bool mobile = false;
    bool submerged = false;
    u8 layer = 0; // the bit of layer_to_bit
    /// It was killed while something of the army detected it, so the army knows (exe
    /// 0x005c8790, into what UserUnit:IsDead reads). Killed where nothing did, it is
    /// MaybeDead once it has gone, and this stays false.
    bool dead = false;

    bool seen_in_vision() const { return (flags & kReconLosEver) != 0; }

    /// What the player's own screen shows. Who has been seen stays known for as long as the
    /// blip lives, on radar as well (exe 0x00863563, 0x008c6799); a new blip begins anew.
    Presentation presentation() const {
        if (flags & kReconKnownFake) return Presentation::None;
        // A blip that outlives its unit stays as the army last knew it.
        if ((flags & kReconLosNow) && !(flags & kReconMaybeDead)) return Presentation::None;
        if (!seen_in_vision())
            return flags & (kReconNow | kReconMaybeDead) ? Presentation::GenericContact
                                                         : Presentation::None;
        return mobile ? Presentation::KnownContact : Presentation::FrozenStructure;
    }
};

/// Resource deposit (mass/hydrocarbon point on map).
struct ResourceDeposit {
    f32 x = 0, y = 0, z = 0;
    f32 size = 1.0f;
    enum Type : u8 { Mass = 0, Hydrocarbon = 1 } type = Mass;
};

struct SimContext {
    EntityRegistry& registry;
    lua_State* L;
    const map::Terrain* terrain;
    const map::Pathfinder* pathfinder;
    map::PathfindingGrid* pathfinding_grid; // non-const for obstacle marking
    const map::VisibilityGrid* visibility_grid;
    SimState* sim;
};

/// The entity has left: clears the pointer in its own table and in those of its weapons and
/// manipulators, and gives the references back. Safe to call twice.
void sever_lua_handles(lua_State* L, Entity& e);

/// An order that has been given, and the units that have it, in their queue or for what
/// they build. Null when nobody has it.
struct GivenOrder {
    const UnitCommand* order = nullptr;
    std::vector<u32> units;
};

class SimState {
public:
    SimState(lua_State* L, blueprints::BlueprintStore* store);
    ~SimState();

    EntityRegistry& entity_registry() { return entity_registry_; }
    const EntityRegistry& entity_registry() const { return entity_registry_; }

    /// Entity::Destroy (exe 0x00680580): the engine is done with it now, and when the
    /// tick is over its OnDestroy runs and it goes, in the order they were
    /// destroyed (Moho 0x103194a7). Once for each.
    void queue_destroy(Entity& e);
    /// Prop:AddBoundedProp: at most 1000 such props stand on the map. For one more the least
    /// important goes, and of equals the oldest (exe 0x0068b6c0).
    void add_bounded_prop(const Entity& prop, i32 priority);
    size_t destructions_pending() const { return pending_destruction_.size(); }
    /// The end of a beat: what has been destroyed goes, until nothing is left. A tick
    /// ends with it, and so do the player's callbacks between two ticks.
    void end_beat();

    /// The original has 70 beats between two collections, and a thread for them that no picture
    /// waits for. Here each stops the match, for 60 to 120 ms late in it, so there are fewer.
    static constexpr u32 TICKS_BETWEEN_COLLECTIONS = 300;
    /// Another distance makes another match of FAF's, so a replay has that of its recording.
    void set_ticks_between_collections(u32 ticks) { ticks_between_collections_ = ticks; }
    u32 ticks_between_collections() const { return ticks_between_collections_; }
    /// All garbage of the scripts goes. FAF counts dead units in weak tables until then, so it is
    /// done at fixed moments and never by Lua itself, whose own moment is one of the heap's size.
    void collect_garbage();

    /// This order has a beacon, which goes when nobody has the order any more.
    void remember_ferry(const std::shared_ptr<SharedOrder>& order);

    ThreadManager& thread_manager() { return thread_manager_; }

    blueprints::BlueprintStore* blueprint_store() { return blueprint_store_; }
    blueprints::BlueprintStore* blueprint_store() const { return blueprint_store_; }

    void set_terrain(std::unique_ptr<map::Terrain> terrain);
    map::Terrain* terrain() const { return terrain_.get(); }
    /// The height of the water plane; far below everything on a map without
    /// water (STIMap::GetWaterElevation).
    f32 water_level() const;
    /// The ground, or the water where that is higher. 0 without a map. Here so that the interface
    /// needs nothing of `map`.
    f32 surface_height(f32 x, f32 z) const;
    void build_pathfinding_grid();

    /// FlattenMapRect: levels the ground from x, z to x + sizex, z + sizez for good and brings
    /// the path tables up to date (exe 0x007607a0, 0x007524e0). A rectangle outside the map
    /// does nothing and logs a warning.
    void flatten_map_rect(f32 x, f32 z, f32 sizex, f32 sizez, f32 elevation);

    /// How often the elevation was not a number. Retail then writes the highest value, and so
    /// do we.
    u32 nan_flatten_calls() const { return nan_flatten_calls_; }

    /// Which types of ground nobody can enter (STIMap+0x1434). Apart from
    /// build_pathfinding_grid, because the table can only be read when the scripts run.
    void set_terrain_blocking(const std::array<bool, 256>& blocking);

    /// The ground that something immovable stands on, from its creation to its end: nobody
    /// walks there meanwhile, unless its footprint ignores structures. `caps` are the LayerBits
    /// it takes. One claim for each owner.
    struct GroundClaim {
        std::vector<map::OgridRect> rects;
        u8 caps = 0;
    };
    void claim_ground(u32 owner, GroundClaim claim);
    void release_ground(u32 owner);

    /// Its claim, or nothing.
    const GroundClaim* ground_claim(u32 owner) const {
        const auto it = ground_claims_.find(owner);
        return it == ground_claims_.end() ? nullptr : &it->second;
    }

    /// The buildings a unit can stand on (Physics.RaisedPlatforms), in the order they came.
    /// Where each stands is looked up once a tick: every unit under way asks.
    struct Platform { u32 building; f32 x = 0, z = 0, reach = 0; };
    void note_platforms(u32 building) {
        platforms_.push_back({building});
        platforms_of_tick_.reset();
    }
    const std::vector<Platform>& platforms();

    map::PathfindingGrid* pathfinding_grid() { return pathfinding_grid_.get(); }
    const map::PathfindingGrid* pathfinding_grid() const {
        return pathfinding_grid_.get();
    }
    /// The path tables and each army's queue. A request is answered in the next
    /// tick at the earliest, before anything moves.
    map::Pathfinder* pathfinder() { return pathfinder_.get(); }
    const map::Pathfinder* pathfinder() const { return pathfinder_.get(); }
    void build_visibility_grid();
    void build_spatial_grid();
    map::VisibilityGrid* visibility_grid() { return visibility_grid_.get(); }
    const map::VisibilityGrid* visibility_grid() const {
        return visibility_grid_.get();
    }
    /// The circles of direct sight that `army` and its allies have. Radar, sonar and omni light
    /// nothing.
    void collect_vision_volume_circles(
        u32 army, std::vector<VisionVolumeCircle>& out) const;

    /// Is there anybody for whom a sound is worth looking up? Whoever says so has to come for
    /// them (take_sounds).
    void set_listener(bool on) { has_listener_ = on; }
    bool has_listener() const { return has_listener_; }
    /// What there was to hear since the last time.
    SoundOrders take_sounds() { return std::exchange(sounds_, {}); }
    /// Does the player hear what sounds where this is?
    bool hears(const Entity& e) const;
    /// Entity:PlaySound: once, where it is now.
    void play_sound(const Entity& e, const std::string& bank, const std::string& cue,
                    const std::string& cutoff);
    /// Entity:SetAmbientSound: its loop from now on, or none.
    void set_ambient_sound(Entity& e, std::shared_ptr<const SoundCue> sound);

    void set_bone_cache(std::unique_ptr<BoneCache> cache);
    BoneCache* bone_cache() const { return bone_cache_.get(); }

    void set_anim_cache(std::unique_ptr<AnimCache> cache);
    AnimCache* anim_cache() { return anim_cache_.get(); }

    // Ends the platoons without units.
    void reap_finished_platoons();
    /// Tells the brain's OnStatsTrigger. A trigger is taken out first, because the handler arms
    /// it again.
    void dispatch_stats_triggers();
    /// The platoon's OnDestroy, which gives back the place it took at its builder.
    void dispatch_platoon_on_destroy(Platoon* p);
    /// So that the platoon can be freed.
    void neutralize_platoon_handle(Platoon* p);

    /// `civilian` is the setup table's field, never taken from the name (exe 0x00705368).
    ArmyBrain& add_army(const std::string& name, const std::string& nickname,
                        bool civilian = false);
    /// Drops the armies from index n on. Only at the start of a match, before they have brains
    /// or units.
    void truncate_armies(size_t n);
    ArmyBrain* get_army(i32 index);
    const ArmyBrain* get_army(i32 index) const {
        return index < 0 ? nullptr : army_at(static_cast<size_t>(index));
    }
    ArmyBrain* get_army_by_name(const std::string& name);
    size_t army_count() const { return armies_.size(); }

    ArmyBrain* army_at(size_t i) {
        return i < armies_.size() ? armies_[i].get() : nullptr;
    }
    const ArmyBrain* army_at(size_t i) const {
        return i < armies_.size() ? armies_[i].get() : nullptr;
    }

    // Each army has its own row: is_ally(a, b) asks whether a takes b for an ally (exe
    // 0x007104c0). SetAlliance writes both rows (0x00710090), SetAllianceOneWay only that of
    // army1 (0x00710220).
    void set_alliance(i32 army1, i32 army2, Alliance alliance);
    void set_alliance_one_way(i32 army1, i32 army2, Alliance alliance);
    bool is_ally(i32 army1, i32 army2) const;
    bool is_enemy(i32 army1, i32 army2) const;
    bool is_neutral(i32 army1, i32 army2) const;

    const ArmorDefinition& armor_definition() const { return armor_def_; }
    ArmorDefinition& armor_definition() { return armor_def_; }

    lua_State* lua_state() const { return L_; }

    /// Counted from 0, -1 for an observer. One for both Lua states, as in retail. Not part of
    /// the checksum, for who watches is no part of the simulation.
    i32 focus_army() const { return focus_army_; }
    void set_focus_army(i32 army) { focus_army_ = army; }

    void tick();
    u32 tick_count() const { return tick_count_; }
    /// The scripts' threads and the units are having their turn: what a unit was granted for
    /// this beat is not used yet. Before that, and between two beats, it is (see take_back).
    bool grants_in_hand() const { return grants_in_hand_; }
    f64 game_time() const { return game_time_; }

    /// For the log: how long platoons live and how they end.
    struct PlatoonLifeCensus {
        u64 made = 0;
        u64 reaped_empty = 0;    ///< died via SimState::reap_finished_platoons
        u64 disbanded_lua = 0;   ///< died via brain_DisbandPlatoon (retail path)
        u64 never_filled = 0;    ///< reaped without ever holding a unit
        /// Lifetime in ticks.
        u64 life_le_10 = 0, life_le_50 = 0, life_le_200 = 0,
            life_le_1000 = 0, life_gt_1000 = 0;
        u64 life_sum = 0;
        /// Lifetime in ticks, 0 to 10.
        u64 life_exact[11] = {}; ///< index == lifetime in ticks, 0..10
    };
    const PlatoonLifeCensus& platoon_life_census() const { return plat_life_; }
    void note_platoon_made() { plat_life_.made++; }
    /// Called wherever a platoon ends.
    void note_platoon_died(const Platoon& p, bool by_lua) {
        const u32 life = tick_count_ >= p.created_tick()
                             ? tick_count_ - p.created_tick() : 0;
        if (by_lua) plat_life_.disbanded_lua++;
        else        plat_life_.reaped_empty++;
        if (!p.had_units()) plat_life_.never_filled++;
        plat_life_.life_sum += life;
        if (life <= 10) plat_life_.life_exact[life]++;
        if (life <= 10)        plat_life_.life_le_10++;
        else if (life <= 50)   plat_life_.life_le_50++;
        else if (life <= 200)  plat_life_.life_le_200++;
        else if (life <= 1000) plat_life_.life_le_1000++;
        else                   plat_life_.life_gt_1000++;
    }

    // Orders that go this way run on a certain tick, in the same order on every machine.
    CommandScheduler& command_scheduler() { return command_scheduler_; }
    const CommandScheduler& command_scheduler() const { return command_scheduler_; }

    /// Ticks between giving an order and carrying it out. A network match raises it.
    void set_command_delay(u32 ticks) { command_delay_ = ticks; }
    u32 command_delay() const { return command_delay_; }

    /// Returns the tick it will run on.
    u32 schedule_command(u32 source, const std::vector<u32>& unit_ids,
                         const UnitCommand& command, bool clear_existing);

    bool ready_to_run_next_tick() const {
        return command_scheduler_.ready_to_run(tick_count_ + 1);
    }

    /// The gate: does at once, for input.source, what a player has sent. Units that the source
    /// may not command are left out of an order and of a mode (exe 0x00750650, 0x00750110); a
    /// callback gets all of them, and its script asks OkayToMessWithArmy.
    void take_input(const SimInput& input);
    /// The way there from the interface of this machine, which need not know whose it is.
    void send_input(SimInput input);

    /// The number of the player at this machine. kNoSource for one who only watches.
    u32 local_source() const { return local_source_; }
    void set_local_source(u32 source) { local_source_ = source; }
    /// How many play, each at their own machine. Before the scripts run.
    void set_players(u32 count);

    /// Whose input is being done. Between two, and so in a tick, the last player's, as in the
    /// original, whose messages end with theirs: FAF's GiveTask.lua asks then whether it may.
    u32 current_source() const { return current_source_; }
    /// May the current source command this army? An army that is out of the game nobody, and
    /// every other one anybody when cheats are on (exe 0x00711420, 0x0074e6c0).
    bool source_commands(i32 army) const;
    /// May whoever sits here have this army on the screen, or with -1 all of them? Who plays only
    /// their own, until the game is over or with cheats; who only watches, any (exe 0x0089c450).
    /// The original also lets a player look round who has lost, if the lobby allows observers. Ours
    /// has no such option (SessionIsObservingAllowed).
    bool may_watch(i32 army) const;

    /// In a network match what the player here has ordered goes to this sink, which sends it to
    /// everybody for a common tick.
    using NetworkSink = std::function<void(const SimInput& order)>;
    void set_network_sink(NetworkSink sink) { network_sink_ = std::move(sink); }
    void clear_network_sink() { network_sink_ = nullptr; }
    /// A network match.
    bool multiplayer() const { return static_cast<bool>(network_sink_); }

    /// An order that the simulation itself gives: the AI's and the scripts'. Nobody asks whose
    /// the units are (what calls 0x006f7d40, but for 0x0075082b).
    void route_command(const std::vector<u32>& unit_ids,
                       const UnitCommand& command, bool clear_existing);

    /// Is told of every input and every tick from now on. Its end is that of the match.
    void set_recorder(std::unique_ptr<MatchRecorder> recorder) { recorder_ = std::move(recorder); }
    /// Null in a match that is not written down.
    const MatchRecorder* recorder() const { return recorder_.get(); }
    /// The player leaves the match (SessionEndGame): it is over for the scripts, and one tick is left
    /// for them to see it.
    void leave();
    /// The match is played from a recording, and nobody commands anything (SessionIsReplay).
    void set_replay(bool on) { replay_ = on; }
    bool replay() const { return replay_; }

    // The scripts decide who has lost: each game has a module for it, which calls `EndGame()`
    // at the end. The engine has no opinion of its own, as in retail.

    /// The scripts have called `EndGame()`.
    bool game_ended() const { return game_ended_; }
    void set_game_ended(bool v) { game_ended_ = v; }
    /// The `Victory` and `Share` options, for the interface.
    const std::string& victory_condition() const { return victory_condition_; }
    void set_victory_condition(std::string mode) { victory_condition_ = std::move(mode); }
    const std::string& share_condition() const { return share_condition_; }
    void set_share_condition(std::string mode) { share_condition_ = std::move(mode); }
    void set_fog_of_war(std::string mode);
    FogMode fog_mode() const { return fog_mode_; }

    /// For the first `seconds` units stay within `radius` of their army's no_rush_centre(). A
    /// radius of 0 leaves the one there is.
    void set_no_rush(f32 seconds, f32 radius = 0);
    f32 no_rush_seconds() const { return no_rush_seconds_; }
    f32 no_rush_radius() const { return no_rush_radius_; }
    bool no_rush_active() const {
        return no_rush_seconds_ > 0.0f &&
               static_cast<f32>(game_time_) < no_rush_seconds_;
    }

    /// How `army` did, once the scripts have ended the game: 0 = still playing,
    /// 1 = it won, 2 = another won, 3 = nobody won. The player is not always the
    /// first army: ask for the one whose interface it is.
    i32 result_of(i32 army) const;
    /// "ARMY_1 WINS", "ARMY_1, ARMY_3 WINS" or "DRAW", for a game nobody plays.
    std::string winners() const;

    /// Nobody is left to command this army: its player has gone. Its brain is
    /// told, as in retail (exe 0x00707a60), and knows what follows.
    void abandon_army(i32 army);

    /// Of every entity and army, of how often chance was asked, and of the next numbers. Two
    /// simulations with the same inputs have the same: the peers of a network match compare it, and
    /// a replay with its recording.
    u32 compute_sync_checksum() const;

    /// For comparing two runs: with the random numbers, orders, weapons and the scripts' tables
    /// as well. Slow, so not for every tick.
    SyncDigest compute_sync_digest() const;

    void set_seed(u64 s) { sim_random_.seed(s); seeded_ = true; }
    bool seeded() const { return seeded_; }
    u32 seed() const { return sim_random_.seed_value(); }
    SimRandom& sim_random() { return sim_random_; }
    u32 sim_rand() { return sim_random_.next_u32(); }
    f32 sim_rand_range(f32 lo, f32 hi) { return sim_random_.range(lo, hi); }

    static constexpr f64 SECONDS_PER_TICK = 0.1;

    /// Counts the simulations, so that a handle from an earlier one is recognised.
    static u32 sim_generation() { return s_sim_generation_; }
    static void increment_sim_generation() { ++s_sim_generation_; }

    /// For IsCommandsActive.
    u32 next_command_id() { return ++next_command_id_; }

    IEffectRegistry& effect_registry() { return effect_registry_; }
    BeamTrace& beam_trace() { return beam_trace_; }
    const IEffectRegistry& effect_registry() const { return effect_registry_; }

    /// How often the scripts' OnStartBuild and OnStopBuild were called. They must pair, or a
    /// beam stays.
    struct BuildCallbackCounts {
        u64 on_start_build = 0;
        u64 on_stop_build = 0;
        u64 of_the_dead = 0; ///< work that ended with its builder, which is told nothing
    };
    BuildCallbackCounts& build_callback_counts() { return build_callback_counts_; }
    const BuildCallbackCounts& build_callback_counts() const { return build_callback_counts_; }

    // Economy events. The handle and progress references are given back, and
    // whoever waits on the event is woken, when it is removed.
    const EconomyEvents& economy_events() const { return economy_events_; }
    EconomyEvent& create_economy_event(u32 unit_id, f64 mass, f64 energy, f64 seconds);
    void remove_economy_event(const EconomyEvent* event);
    void remove_economy_events_of(u32 unit_id);

    // Resource deposits
    void add_resource_deposit(const ResourceDeposit& d) { resource_deposits_.push_back(d); }
    const std::vector<ResourceDeposit>& resource_deposits() const { return resource_deposits_; }

    /// The index of the deposit at a place, or -1. A deposit is one place, taken or free:
    /// compare indices, not positions.
    i32 deposit_index_at(f32 x, f32 z) const;
    /// For snapping: a building goes on the middle.
    const ResourceDeposit* deposit_at(f32 x, f32 z) const {
        const i32 i = deposit_index_at(x, z);
        return i < 0 ? nullptr : &resource_deposits_[static_cast<size_t>(i)];
    }
    /// Does nothing for a building that needs no deposit, or away from one.
    void snap_to_deposit(const std::string& blueprint_id, f32& x, f32& z) const;

    void add_camera_shake(const CameraShakeEvent& e) { camera_shake_events_.push_back(e); }
    const std::vector<CameraShakeEvent>& camera_shake_events() const { return camera_shake_events_; }
    void clear_camera_shake_events() { camera_shake_events_.clear(); }

    void queue_debug_line(const Vector3& from, const Vector3& to,
                          const std::array<f32, 4>& color) {
        debug_draw_primitives_.push_back(
            {SimDebugDrawPrimitive::Kind::Line, from, to, 0.0f, color});
    }
    void queue_debug_circle(const Vector3& center, f32 radius,
                            const std::array<f32, 4>& color) {
        debug_draw_primitives_.push_back(
            {SimDebugDrawPrimitive::Kind::Circle, center, {}, radius, color});
    }
    const std::vector<SimDebugDrawPrimitive>& debug_draw_primitives() const {
        return debug_draw_primitives_;
    }

    /// What the lobby's numbers for colours stand for in this match.
    const GameColors& game_colors() const { return game_colors_; }
    void set_game_colors(GameColors colors) { game_colors_ = std::move(colors); }
    bool cheats_enabled() const { return cheats_enabled_; }
    void set_cheats_enabled(bool enabled) { cheats_enabled_ = enabled; }

    bool xml_army_stats_submission_requested() const {
        return xml_army_stats_submission_requested_;
    }
    void request_xml_army_stats_submission() {
        xml_army_stats_submission_requested_ = true;
    }

    // Nothing feeds this: retail's Entity:Destroy makes no effect (exe 0x00680580). It stays so
    // that a test can see that it is empty.
    struct DeathEvent {
        f32 x, y, z;    // world position
        f32 scale;       // explosion scale (from unit footprint)
        i32 army;        // army index (for army-colored flash)
    };
    void add_death_event(f32 x, f32 y, f32 z, f32 scale, i32 army) {
        death_events_.push_back({x, y, z, scale, army});
    }
    const std::vector<DeathEvent>& death_events() const { return death_events_; }

    // The part of the map that is played on. False when nothing of it is on the map; the old
    // one stays then (exe 0x0057e8c0).
    bool set_playable_rect(f32 x0, f32 z0, f32 x1, f32 z1);
    bool has_playable_rect() const { return has_playable_rect_; }
    /// For a place of a formation.
    Vector3 clamp_to_no_rush(const Unit& unit, const Vector3& target) const;
    /// The part of the map that is played on; nothing without a map.
    std::optional<GroundRect> ground_in_play() const;
    bool on_playable_ground(const Vector3& at) const;
    /// Whether the army has to stay on the ground in play. A mission lets its armies leave it
    /// (SetIgnorePlayableRect).
    bool confined_to_play(i32 army) const;
    /// Where the army may go: the ground in play or all of the map; nothing without a map.
    std::optional<GroundRect> army_ground(i32 army) const;
    /// Whether the place is there, `margin` from its edge at least (exe 0x00633530).
    bool on_army_ground(i32 army, const Vector3& at, f32 margin = 0) const;
    /// The nearest place that is.
    Vector3 clamp_to_army_ground(i32 army, Vector3 at) const;
    /// Whether No Rush keeps an order from naming this place (exe 0x006f6789).
    bool beyond_no_rush(const Unit& unit, const Vector3& target) const;
    void carry_out(const std::vector<u32>& unit_ids, const UnitCommand& command,
                   bool clear_existing);
    /// The same for one unit and an order of the AI's, behind the others.
    void give_order(Unit& unit, const UnitCommand& order);
    /// The order with this number (UnitCommand::made), and who of the army has it.
    GivenOrder find_order(u64 number, i32 army) const;
    /// An order for what factories build goes to their lists.
    void give_factory_order(const std::vector<u32>& unit_ids,
                            const UnitCommand& order, bool clear_existing);
    f32 playable_x0() const { return playable_x0_; }
    f32 playable_z0() const { return playable_z0_; }
    f32 playable_x1() const { return playable_x1_; }
    f32 playable_z1() const { return playable_z1_; }

    // How far off an entry of its path a unit makes for: 50 in vanilla (exe 0x005b63a5), 9999
    // in FAF, whose script says so.
    f32 navigator_personal_pos_max_distance() const {
        return navigator_personal_pos_max_distance_;
    }
    void set_navigator_personal_pos_max_distance(f32 d) {
        navigator_personal_pos_max_distance_ = d;
    }

    /// Army of the first live unit in the list, or -1.
    i32 army_of_first_unit(const std::vector<u32>& unit_ids) const;

    /// Is this a place for the building, or for what can move and is built in the field
    /// (build_site.cpp)? `army` is one that looks for a place and counts what it has on
    /// order as built; without one it is a builder about to begin. `refusal` receives a short name for the first
    /// rule that refused: "off-map", "ground", "on-deposit", "needs-deposit",
    /// "building", "occupied" or "pending-build".
    bool can_build_at(const std::string& blueprint_id, f32 x, f32 z,
                      u32 exclude_entity_id = 0, i32 army = -1,
                      std::string* refusal = nullptr) const;
    /// May the player of this army order it there: the question behind the green
    /// or red building at the cursor (exe 0x008c7620). It knows only what the
    /// player knows, and keeps two ogrids off the edge of the ground in play ("edge").
    /// `but_for_order` is an order that is to be put there itself: it claims no place.
    bool can_order_build_at(const std::string& blueprint_id, f32 x, f32 z, i32 army,
                            std::string* refusal = nullptr, u64 but_for_order = 0) const;
    /// How far apart the buildings of a row stand that the player drags out: the longer
    /// side of the skirt (exe 0x0082931e and 0x00858e19). 0 for what is not in the category
    /// DRAGBUILD, of which a drag places one (0x00828c91). With a skirt of nothing the
    /// original places none; ours stand a footprint apart.
    f32 build_row_step(const std::string& blueprint_id) const;
    /// The middle of the whole ogrids that this building takes at a place, at build_height.
    Vector3 build_place(const std::string& blueprint_id, f32 x, f32 z) const;
    /// How high it stands there, and its preview and its order with it: on the ground, also
    /// under water, if one of its layers is the sea floor, else on whichever is higher, the
    /// ground or the water (exe 0x00511bf0).
    f32 build_height(const std::string& blueprint_id, f32 x, f32 z) const;
    /// The middle of the nearest deposit within `reach` ogrids that this building goes on,
    /// taken or free, for the player's mouse at a place (exe 0x0054d230). None for what
    /// goes on no deposit, and with `mass_only` for what goes on hydrocarbon.
    std::optional<Vector3> deposit_for_site(const std::string& blueprint_id, f32 x, f32 z,
                                            f32 reach, bool mass_only = false) const;

    /// Reads what every blueprint says about its ground, once. The interface asks with every
    /// picture and must not touch the scripts' heap, which would change when they collect.
    /// Called at the end of the boot.
    void read_site_rules() const;

    /// The nearest place it can have: what `brain:BuildStructure` does with a place that is
    /// taken (exe 0x00592160). `IssueBuildMobile` does not. The place itself first, then
    /// outward in rings, each by true distance, so the answer is the same on every machine.
    /// False when there is none within `max_radius`.
    /// For what can move it is the original's search: rings `step` ogrids apart, fifteen of
    /// them, that far from the edge of the ground in play. BuildStructure steps by the
    /// footprint, or by 8 if that is more (0), CreateUnitNearSpot by 1.
    bool find_valid_build_site(const std::string& blueprint_id, f32 x, f32 z,
                               i32 army, u32 exclude_entity_id, f32* out_x,
                               f32* out_z, f32 max_radius = 8.0f, i32 step = 0) const;

    /// Of `places`, the first where the army can put this building (exe
    /// 0x00583680, 0x00591bd3). -1 when there is none.
    i32 first_free_place(const std::string& blueprint_id, i32 army,
                         const std::vector<Vector3>& places) const;

private:
    std::vector<std::shared_ptr<SharedOrder>> ferries_;
    void end_ferries();
    void drain_destruction();
    void update_economies();
    void share_overflow(ArmyBrain& giver);
    void update_entities();
    void update_visibility();
    void paint_intel(Entity& entity);
    void take_away_intel(Entity& entity);
    void raster_intel(const PaintedIntel& painted, size_t layer, bool add);
    void dispatch_due_commands();
    void change_order(const std::vector<u32>& ids, const UnitCommand& given);
    // sim_input.cpp
    void do_input(const SimInput& input, const SimInput::Order& order);
    void do_input(const SimInput& input, const SimInput::Callback& callback);
    void do_input(const SimInput& input, const SimInput::ProcessInfo& info);
    void do_input(const SimInput& input, const SimInput::Departure&);
    std::vector<u32> commanded_by(u32 source, const std::vector<u32>& unit_ids) const;
    bool obeys(i32 army, u32 source) const;
    u32 last_player() const;
    void note_order(const std::vector<u32>& ids, const UnitCommand& command, bool clear_existing);
    void enforce_no_rush();
    void note_results();
    void tick_economy_events();
    void fire_on_intel_change(u32 entity_id, u32 army_idx,
                              const char* recon_type, bool val);

    /// What the detection rule needs to know about a unit, or about the place
    /// one was last seen at.
    struct ReconSubject {
        Vector3 at;
        i32 army = -1;
        bool submerged = false; // on the Seabed or Sub layer
        bool afloat = false;    // on the Water layer
        bool cloak = false;
        bool radar_stealth = false;
        bool sonar_stealth = false;
    };
    u8 detect(const ReconSubject& subject, u32 army) const;
    void update_blip(u32 army, Unit& unit, u8 now);
    void drop_blip(u32 army, u32 entity_id);
    void end_blip(u32 entity_id);
    void retire_blip(int ref);
    void update_decoys(u32 army, u32 unit_id);
    void update_decoy(u32 army, u32 id);
    void drop_decoys(u32 army, u32 unit_id);
    u32 make_decoy(const Unit& unit);
    void refresh_blips(u32 army);
    void fire_recon_events(u32 army, u32 entity_id, u8 before, u8 after);
    void tell_detected(u32 entity_id, u32 army);

    lua_State* L_;
    mutable std::shared_ptr<const struct SiteRuleBook> site_rules_; // build_site.cpp
    i32 focus_army_ = 0;
    // Before entity_registry_, which points to it and must go first.
    SimRandom sim_random_;                    // deterministic, seeded per game
    bool seeded_ = false;                     // set_seed was called
    EntityRegistry entity_registry_;
    std::vector<u32> pending_destruction_;
    ThreadManager thread_manager_;
    blueprints::BlueprintStore* blueprint_store_;
    std::unique_ptr<map::Terrain> terrain_;
    std::unique_ptr<map::PathfindingGrid> pathfinding_grid_;
    std::vector<Platform> platforms_;
    std::optional<u32> platforms_of_tick_;
    std::unordered_map<u32, GroundClaim> ground_claims_; // by owner; never walked
    u32 nan_flatten_calls_ = 0;
    std::unique_ptr<map::Pathfinder> pathfinder_;
    std::unique_ptr<map::VisibilityGrid> visibility_grid_;
    bool has_listener_ = false;
    SoundOrders sounds_;
    std::unordered_set<std::string> cues_this_tick_;
    void update_sounds();
    std::unique_ptr<BoneCache> bone_cache_;
    std::unique_ptr<AnimCache> anim_cache_;
    ArmorDefinition armor_def_;
    IEffectRegistry effect_registry_;
    BeamTrace beam_trace_;
    EconomyEvents economy_events_;
    u64 last_economy_event_ = 0;
    EconomyEvents::iterator erase_economy_event(EconomyEvents::iterator it);
    BuildCallbackCounts build_callback_counts_;
    std::vector<std::unique_ptr<ArmyBrain>> armies_;
    u32 tick_count_ = 0;
    bool grants_in_hand_ = false; // true only inside tick(): no state to hash
    PlatoonLifeCensus plat_life_;
    f64 game_time_ = 0.0;
    CommandScheduler command_scheduler_;
    u32 command_delay_ = 0;
    NetworkSink network_sink_;
    u32 local_source_ = 0;
    u32 current_source_ = 0;
    u32 players_ = 1; // bit n: the player with the number n is there
    bool relaying_ = false; // see send_input
    bool ticking_ = false;
    bool fog_presentation_ = false;  // see selectable_by
    std::unique_ptr<MatchRecorder> recorder_;
    bool replay_ = false;
    u32 ticks_between_collections_ = TICKS_BETWEEN_COLLECTIONS;

    u32 next_command_id_ = 0;
    u64 orders_made_ = 0; // UnitCommand::made
    bool game_ended_ = false;
    std::string victory_condition_ = "demoralization";
    std::string share_condition_ = "ShareUntilDeath";
    FogMode fog_mode_ = FogMode::Explored;
    f32 no_rush_seconds_ = 0.0f;   // 0 = No Rush disabled
    f32 no_rush_radius_ = 100.0f;  // of a map that names none (EXE 0xea2afc)
    std::vector<CameraShakeEvent> camera_shake_events_;
    std::vector<SimDebugDrawPrimitive> debug_draw_primitives_;
    std::vector<ResourceDeposit> resource_deposits_;
    std::vector<DeathEvent> death_events_;
    std::string build_ghost_bp_;
    f32 build_ghost_foot_x_ = 1.0f;
    f32 build_ghost_foot_z_ = 1.0f;
    bool build_ghost_in_reach_ = false;
    Vector3 build_drag_anchor_{};
    bool build_drag_active_ = false;
    f32 playable_x0_ = 0, playable_z0_ = 0;
    f32 playable_x1_ = 0, playable_z1_ = 0;
    bool has_playable_rect_ = false;
    GameColors game_colors_;
    bool cheats_enabled_ = false;
    bool xml_army_stats_submission_requested_ = false;
    f32 navigator_personal_pos_max_distance_ = 50.0f;

    static u32 s_sim_generation_;

    /// Each army's blips by entity id (retail's CAiReconDBImpl). The flags of
    /// a unit that is still there are also on the unit, see Unit::recon.
    static constexpr u32 MAX_VIS_ARMIES = 32;
    std::array<std::map<u32, BlipSnapshot>, MAX_VIS_ARMIES> blips_;
    std::map<u32, int> blip_tables_; ///< push_blip's, by entity
    std::vector<int> ended_blips_;   ///< those that are to hear OnDestroy when the tick is over
    /// The Decoy entities of each unit that has any.
    std::map<u32, std::vector<u32>> decoys_;
    struct BoundedProp {
        i32 priority;
        u32 tick, id;
        auto operator<=>(const BoundedProp&) const = default;
    };
    std::vector<BoundedProp> bounded_props_;

public:
    // Build preview ghost (set by UI, consumed by renderer). `in_reach`: only within
    // reach of all who are to build it, the mode 'buildanchored'.
    void set_build_ghost(const std::string& bp_id, f32 foot_x, f32 foot_z, bool in_reach = false) {
        build_ghost_bp_ = bp_id;
        build_ghost_foot_x_ = foot_x;
        build_ghost_foot_z_ = foot_z;
        build_ghost_in_reach_ = in_reach;
    }
    bool build_ghost_in_reach() const { return build_ghost_in_reach_; }
    void clear_build_ghost() { build_ghost_bp_.clear(); }
    const std::string& build_ghost_bp() const { return build_ghost_bp_; }
    f32 build_ghost_foot_x() const { return build_ghost_foot_x_; }
    f32 build_ghost_foot_z() const { return build_ghost_foot_z_; }

    // Where the button went down when a row of buildings is dragged out. Here because the
    // picture and the orders must come from the same place.
    void set_build_drag_anchor(f32 x, f32 y, f32 z) {
        build_drag_anchor_ = {x, y, z};
        build_drag_active_ = true;
    }
    void clear_build_drag_anchor() { build_drag_active_ = false; }
    bool build_drag_active() const { return build_drag_active_; }
    const Vector3& build_drag_anchor() const { return build_drag_anchor_; }

    /// The army's blip of an entity, or nullptr while it has none.
    const BlipSnapshot* get_blip_snapshot(u32 entity_id, u32 army) const;
    /// That of the first army which has one; null when none has.
    const BlipSnapshot* any_blip_snapshot(u32 entity_id) const;
    /// Pushes the table that the scripts know a unit's blip by, or a jammer's false one: of the
    /// class in /lua/sim/Blip.lua, and the same for all armies and for as long as the blip lives
    /// (exe 0x005c5303, 0x005c7450). `L`: the thread that asks.
    void push_blip(lua_State* L, u32 entity_id);

    /// Is there anything `army` knows of this unit? What scripts and weapons
    /// find must pass here: detected now, or a building it remembers. Before
    /// there is a map to look at, whatever could have a blip has one. A decoy
    /// counts until the army has seen through it.
    bool knows_of(const Entity& thing, u32 army) const;

    /// How `army` detects `entity` at this moment by the grids: the whole
    /// detection rule in one place, as ReconFlag bits (exe 0x005c83c0). Its
    /// answer about a unit is taken when it is the army's turn (tick_recon);
    /// everything else asks the blip.
    u8 recon_can_detect(const Entity& entity, u32 army) const;

    /// Bring one army's blips up to date and tell its scripts what changed
    /// (exe 0x005c7710). Each tick it is one army's turn.
    void tick_recon(u32 army);

    /// Drop the blips in the rectangle, of every army.
    void flush_intel_in_rect(f32 x0, f32 z0, f32 x1, f32 z1);

    /// For the picture only, by ascending id; not part of the digest.
    std::vector<const BlipSnapshot*> remembered_structures(u32 army) const;

    /// By ascending id. Values, not entities.
    std::vector<const BlipSnapshot*> recon_presentations(u32 army) const;
    const BlipSnapshot* recon_presentation_for(u32 entity_id,
                                               i32 focus) const;

    /// Whether the interface of `focus` has this unit at all: its own and its allies',
    /// and of the others what it has a blip of. In the original a stranger's unit is never
    /// shown to it, only the blip (exe 0x006b26c0).
    bool interface_has(const Entity& unit, i32 focus) const;

    /// What the interface shows of a hostile unit that is not in sight. On radar its place is
    /// current, but health and the rest are as last seen.
    const BlipSnapshot* interface_snapshot_for(const Entity& entity,
                                               i32 focus) const;

    /// What stands in for the unit in the picture, or null when it is in sight.
    const BlipSnapshot* frozen_presentation_for(const Entity& entity,
                                                i32 focus) const;

    /// What the army knows now: ReconFlag bits. For a unit they are those of
    /// its blip; an army knows everything about its own. Anything else, a
    /// projectile say, has no blip and is looked up in the grids.
    u8 recon_flags(const Entity* entity, u32 army) const;
    /// The army's map of threats, made for this map when it is first needed.
    InfluenceMap& influence(ArmyBrain& brain);
    /// In sight. Radar and sonar do not make a mesh or live state observable.
    bool has_visual_intel(const Entity* entity, u32 req_army) const {
        return (recon_flags(entity, req_army) & kReconLosNow) != 0;
    }
    /// Detected in any way.
    bool has_any_intel(const Entity* entity, u32 req_army) const {
        return (recon_flags(entity, req_army) & kReconNow) != 0;
    }

    /// May the player of `focus` select it? Retail asks for sight and not for ownership; the
    /// rule is the one by which units are drawn.
    bool selectable_by(const Entity& e, i32 focus) const;
    bool selectable_by_id(u32 entity_id, i32 focus) const;

    /// For selectable_by, which must agree with the picture.
    void set_fog_presentation_enabled(bool on) { fog_presentation_ = on; }
    bool fog_presentation_enabled() const { return fog_presentation_; }
};

} // namespace osc::sim
