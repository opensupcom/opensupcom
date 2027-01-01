#pragma once

#include "core/types.hpp"
#include "map/footprint.hpp"
#include "sim/entity.hpp" // Vector3
#include "sim/air_destination.hpp"
#include "sim/air_combat.hpp"
#include "sim/air_flight.hpp"
#include "sim/surface_spline.hpp"
#include "sim/surface_steering.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace osc::map {
class Terrain;
}

namespace osc::sim {
class Route;
class SimState;
class Unit;

class Navigator {
public:
    explicit Navigator(const Unit* owner = nullptr);
    ~Navigator();
    enum class Status : u8 { Idle, Moving };

    /// Go there: by a route over the map, or straight for whatever flies and
    /// where there is no map. Asked again for the place it is on its way to, it
    /// goes on; for another one, it goes on by the old route until the new one
    /// is there.
    ///
    /// A place where it cannot stand is exchanged for the nearest ogrid where it
    /// can. Behind a leader: see route.hpp.
    void set_goal(const Vector3& pos) { set_goal(pos, 0u); }
    /// For a unit on the ground the ogrid (0,0) is no goal: the original does not take it
    /// (0x005aaa0d, FAF the same code). Whose order leads there stands where it is until
    /// it gets another.
    bool takes(const Vector3& pos) const;

    void abort_move();
    // A step aside without a search and without looking for others.
    bool begin_idle_sidestep(Vector3 target);
    bool is_sidestep() const { return sidestep_; }
    bool is_yielding() const { return sidestep_ || local_stop_type_ == 4; }

    const Vector3& goal() const { return goal_; }
    /// Where it will stop: the middle of its footprint on the ogrid its route
    /// leads to, which is another place than the goal if nobody can stand there.
    Vector3 path_endpoint() const;
    const Route* route() const { return route_.get(); }
    Status status() const { return status_; }
    bool is_moving() const { return status_ == Status::Moving || sidestep_ || local_stop_type_ != 0; }
    /// On the way to its goal. A unit that only brakes, or steps aside, still
    /// remembers the goal of the order it has lost, and is not on the way to it.
    bool is_under_way() const { return status_ == Status::Moving; }
    /// It has come to the end of its last way, and nobody has called that off or sent it on since.
    bool arrived() const { return arrived_; }
    /// Its last way ended somewhere else than where it was sent.
    bool ended_short() const { return problem_flagged_; }
    void begin_motion_tick() { updated_this_tick_ = false; }
    bool updated_this_tick() const { return updated_this_tick_; }
    void note_contact_interruption() {
        contact_interrupted_ = contact_interrupted_ || is_moving();
    }

    /// True while it still moves. Sets the height to the surface and turns the unit.
    bool update(Unit& unit, f32 max_speed, f64 dt,
                const map::Terrain* terrain = nullptr);

    /// The same for aircraft.
    bool update_air(Unit& unit, f64 dt, const map::Terrain* terrain = nullptr);

    /// One tick of an aircraft that has a target (air_combat): `way` is the displacement it
    /// wants, `phase` the phase of a winged one, `facing` where one without wings looks. The
    /// goal stays what the attack order made it.
    void update_air_combat(Unit& unit, const Vector3& way, AirCombatPhase phase,
                           const Vector3& facing, f64 dt, const map::Terrain* terrain);

    /// Where an aircraft may come down near a point; nothing when there is no room.
    using LandingPlace = std::function<std::optional<Vector3>(const Vector3&)>;
    void update_air_idle(Unit& unit, f64 dt,
                         const map::Terrain* terrain = nullptr, bool allow_autoland = true,
                         const LandingPlace& find_place = {});

    /// Fly there and come down (a goal on the ground, DLL 0x10192c00): onto it or,
    /// a transport that carries or is about to, to just above it. It stays down
    /// until it is sent elsewhere. `facing` nothing: as it flies in. `height`: the
    /// place is not on the ground but this high, on a pad (0x00621c4c).
    void land_at(const Vector3& place, const Vector3& facing = {}, std::optional<f32> height = {});
    /// Up again, over the place where it is (DLL 0x10210381).
    void rise();
    /// It was sent to the ground, and is on its way there or has arrived.
    bool sent_down() const { return air_down_; }
    /// The point it steers for at the moment (NavigatorGetCurrentTargetPos).
    Vector3 current_target() const;

    const AirFlightState& air_flight_state() const { return flight_state_; }
    bool air_landed() const { return air_landed_; }
    /// It is in the air at once, at the speed it has (SetImmediateVelocity).
    void thrown_into_the_air() {
        flight_state_ = {};
        air_down_ = air_landed_ = air_moving_down_ = false;
    }
    /// One that is let go gets a destination, not an order.
    void release_air_attachment(const Unit& unit, Quaternion parent_orientation);
    Vector3 air_hold_target() const { return air_hold_target_; }

    bool speed_through_goal() const { return speed_through_goal_; }
    void set_speed_through_goal(bool b) { speed_through_goal_ = b; }

    /// On the ground or the water, in ogrids a second.
    f32 current_speed() const { return current_speed_; }

    // In formation (exe 0x005b4da0): stand for so many ticks before setting out, for the rows
    // leave one after the other (exe 0x005b4670).
    void wait_first(u32 ticks);
    /// Go to `goal` behind a leader. No search is made for it: the unit waits
    /// until the leader has its way, and then goes to where its slot is.
    void set_goal_behind_leader(const Vector3& goal, u32 leader) { set_goal(goal, leader); }
    /// The goal it was given is one of a formation that it leads itself.
    void lead_formation();
    /// Once a tick, for as long as it goes in formation. `leader` is who leads
    /// now, 0 for nobody (exe 0x005b51af); `slot` where the unit's own slot is;
    /// `leader_waits` that the leader has no way yet.
    void follow(u32 leader, const std::optional<Vector3>& slot, bool leader_waits);
    /// It goes in formation, first or behind.
    bool follows() const;
    /// It goes to its slot, not a way of its own.
    bool in_slot() const;
    /// It has not set out yet, or the way it was asked for is not found yet.
    bool waits_for_path() const;
    /// The point it is heading for at the moment, if it is under way.
    std::optional<Vector3> heading_for() const;

    void set_sim_state(SimState* sim) { sim_ = sim; }
    SimState* sim_state() const { return sim_; }

    /// The unit was put somewhere rather than moved there (Warp). Like a new
    /// unit it looks for contacts on its next tick even at rest.
    void note_placed() { just_placed_ = true; }

    /// The nearest place to `target` where the unit's footprint can stand, or
    /// nothing within 400 tries or outside the map (DLL 0x10214f40, exe
    /// 0x00631cd0). `margin` is how far from the map's edge it must stay.
    /// `free`: and nobody stands there or has claimed it.
    std::optional<Vector3> standing_place(const Unit& unit, Vector3 target, f32 margin,
                                          bool free = false) const;

    /// How far ahead of itself a unit looks for what would stop it.
    static f32 look_ahead(const Unit& unit);

    /// Half the footprint, for keeping units apart, in ogrids.
    static f32 separation_radius(const Unit& u);

    /// Moho 0x102980c0: winged max(0.25, MaxAirspeed * SpeedMult), others a quarter of that
    /// speed.
    static f32 air_arrival_tolerance(const Unit& u);

private:
    void set_goal(const Vector3& pos, u32 behind); // whom, or 0
    friend class SimState;
    const Unit* owner_ = nullptr; // stable owning entity, never serialized
    bool sidestep_ = false;
    bool arrived_ = false;
    bool just_placed_ = true;
    Vector3 local_target_{};
    unsigned local_stop_type_ = 0;
    bool stop_requested_ = false;
    bool updated_this_tick_ = false; // intra-tick dispatch guard, not persistent state
    AirFlightState flight_state_;
    Vector3 air_hold_target_{}, air_final_forward_{0,0,1};
    bool air_hold_initialized_ = false;
    bool air_moving_down_ = false;
    bool air_landed_ = false;
    bool air_down_ = false; // the layer it is sent to is the ground (CUnitMotion +0x74)
    std::optional<f32> air_place_height_; // of a place on a pad (CUnitMotion +0x64)
    struct AirPattern { Vector3 way, facing; AirCombatPhase phase; };
    bool integrate_air(Unit&, Vector3 target, bool landing,
                       f64 dt, const map::Terrain*,
                       const AirPattern* pattern = nullptr);
    SurfacePredictionState prediction_{};
    void begin_local_sidestep(Vector3 target);
    void begin_local_stop(unsigned type);
    void generate_trajectory(Unit& unit, f32 max_speed, Vector3 target,
                             unsigned type, const map::Terrain* terrain, bool fresh);
    bool update_local_steering(Unit& unit, f32 max_speed, f64 dt,
                               const map::Terrain* terrain);
    void resolve_prediction(Unit& unit);
    bool sidestep_reachable(const Unit& unit, Vector3 target) const {
        return standing_place(unit, target, 1).has_value();
    }
    std::vector<SurfaceSplinePoint> surface_spline_;
    SurfaceSplinePoint spline_continuation_{};
    Vector3 spline_target_{};
    Vector3 spline_committed_position_{};
    size_t spline_index_ = 0;
    unsigned spline_path_type_ = 0;
    void clear_surface_spline() {
        surface_spline_.clear();
        spline_index_ = 0;
        spline_continuation_ = {};
    }
    /// The sim's, or a counter of its own without one.
    u32 now() const;
    /// It goes by a route: not in the air, and there is a map to make one on.
    bool routed() const;
    /// Nothing of the last journey's motion is left.
    void begin_travel();
    /// Stop here: clear the route and report "no longer moving" so the command
    /// layer retires the order.
    void arrive();
    /// Its way is over and it is not there. The log says so once for each spot where that
    /// happens again and again.
    void gave_up(const Unit& unit);

    /// May a step end there? Never where the unit may not stand, unless it stands on such
    /// ground already.
    bool may_step(const Unit& self, const Vector3& from, const Vector3& to) const;
    /// The step came to a position that is not a number. It is refused, and the unit sets off
    /// anew from where it is.
    void drop_step(Unit& unit, const Vector3& position);
    void drop_flight(Unit& unit);
    /// What becomes of a body whose step to `desired` was not allowed.
    void rebound(Unit& unit, Vector3 desired);

    // Finds units that overlap and pushes both, by mass (Moho 0x10187790).
    void apply_separation_impulses(Unit& self, f32 max_speed);

    // Two lists by priority, for samples ahead of the unit (Moho 0x101c0c90).
    void predictive_avoidance(Unit& self);

    SimState* sim_ = nullptr;
    Vector3 goal_;
    Status status_ = Status::Idle;
    bool speed_through_goal_ = false;
    f32 current_speed_ = 0.0f;
    std::unique_ptr<Route> route_;
    map::Ogrid asked_for_{}; // the goal as it was ordered
    static constexpr f32 ARRIVAL_TOLERANCE = 0.5f; // of a body without a footprint
    bool contact_interrupted_ = false;
    mutable u32 local_clock_ = 0;
    u32 off_map_ticks_ = 0;  // consecutive ticks this unit has been off the map
    bool off_map_reported_ = false;
    /// UNITSTATE_ProblemGettingToGoal.
    bool problem_flagged_ = false;
    /// For the log alone: where it gave up last, since when and how often there, and the
    /// spots that were named already.
    struct { Vector3 at; u32 since = 0, times = 0; } gave_up_{};
    std::vector<map::Ogrid> named_spots_;

    /// Aircraft may leave the map for a while, others never.
    void check_map_bounds(const Unit& unit, const Vector3& pos,
                          const Vector3& wp, const map::Terrain* terrain);

    /// See PUSHED_DECAY_PER_TICK.
    static void damp_velocity(Unit& unit, f64 dt);

    /// The largest half-extent that can matter: that of the T3 factories and experimentals.
    static constexpr f32 MAX_NEIGHBOUR_EXTENT = 10.0f;

    // Overlaps less deep than this are ignored.
    static constexpr f32 IMPULSE_MIN_DEPTH = 0.001f;
    /// One that would take less than this share is not moved at all.
    static constexpr f32 IMPULSE_MIN_SHARE = 0.1f;
    /// Of the top speed, in ogrids a tick.
    static constexpr f32 PUSHED_SPEED_FRACTION = 0.2f;
    /// A push ends below this part of the top speed. Retail's number is 0.01 of MaxSpeed for a
    /// velocity in ogrids a tick (Moho 0x101c0216), and ours is in ogrids a second.
    static constexpr f32 PUSHED_RELEASE_FRACTION = 0.1f;
    /// Limits the part of the speed in the strength of a push.
    static constexpr f32 IMPULSE_SPEED_FRACTION = 0.1f;
    /// Moho 0x1076c81c, used at 0x102a0862.
    static constexpr f32 PUSHED_DECAY_PER_TICK = 0.8f;
    static constexpr f32 PUSHED_COLLAPSE_FACTOR = -0.2f;
    static constexpr f32 PUSHED_LIMIT_FRACTION = 0.01f;

public:
    // Counters for the tests, never reset.
    struct SeparationCounters {
        u64 checks = 0;      // pair observations that reached the solver loop
        u64 sameorder = 0;   // pairs exempted by the same-command rule
        u64 impulses = 0;    // impulses applied (one per moved body)
        u64 pushed_overlap = 0; // overlapping pairs with a pushed body, NOT skips
        u64 sphere_legacy = 0;  // unimplemented retail sphere-query pairs
    };
    const SeparationCounters& separation_counts() const { return sep_counts_; }
    void reset_separation_counts() { sep_counts_ = {}; }

private:
    SeparationCounters sep_counts_;
};

} // namespace osc::sim
