#pragma once

// Records how often guns hit, by weapon, speed of the target, range and direction. A shot is
// counted when it is made and ends once: a direct hit, a hit by area damage, a miss by its kind
// of impact, or still open. Off unless OSC_AA_STATS is set or a test asks for it.

#include "core/types.hpp"
#include "core/math_types.hpp"

#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace osc::sim {

class AaStats {
public:
    static AaStats& instance();

    /// True when OSC_AA_STATS is set or a test has asked for it.
    bool enabled();
    void set_enabled();

    /// `target_speed` in ogrids a second, `range` in ogrids over the ground, `approach` the
    /// cosine between the line to the target and its velocity (-1 head-on, 0 crossing).
    /// `target_half` is the half-extent of the target's body, and `air` says which of the two
    /// populations the shot belongs to.
    void record_shot(u32 proj_id, std::string owner_bp, std::string label,
                     f32 target_speed, f32 range, f32 approach,
                     const Vector3& muzzle, const Vector3& aim,
                     f32 launch_speed, const Vector3& target_pos,
                     const Vector3& target_vel, std::string target_bp,
                     bool air = true, f32 target_half = 1.0f,
                     bool use_gravity = false);

    /// `entity_hit`: it touched a unit, a shield or a prop. `impact_type` is a
    /// Projectile::ImpactType.
    void record_impact(u32 proj_id, bool entity_hit, int impact_type);

    /// Turns a recorded miss into a splash hit. The scripts pass the launcher as the
    /// instigator, so with id 0 it is the projectile whose impact scope is open.
    void record_damage_credit(u32 proj_id);

    /// Damage dealt while a projectile's OnImpact runs is that projectile's.
    void begin_impact_scope(u32 proj_id) { active_impact_ = proj_id; }
    void end_impact_scope() { active_impact_ = 0; }

    /// Health actually lost inside OnImpact, counted apart from the hits.
    void record_health_loss(f32 before, f32 after);
    // Health that bodies lost, whatever the shot: damage over time counts, shield absorption
    // and overkill do not. A crashing aircraft stays registered after its kill, so removals are
    // counted apart.
    struct Engagement {
        u32 target = 0, start_tick = 0, end_tick = 0;
        f32 initial_hp = 0, final_hp = 0;
        double hp_lost = 0, hp_gained = 0;
        u64 loss_writes = 0;
        bool killed = false, removed = false;
        u32 kill_tick = 0, removal_tick = 0;
    };
    void begin_engagement(u32 target, u32 tick, f32 hp);
    void observe_target_health(u32 id, f32 before, f32 after);
    void observe_target_kill(u32 id, u32 tick);
    void observe_target_removal(u32 id, u32 tick);
    Engagement end_engagement(u32 tick);
    void record_fire_check(const std::string& owner, const std::string& label,
                           const char* refusal);
    struct CombatCounts {
        u64 launched = 0, resolved = 0, health_loss = 0;
        u64 contact_without_health_loss = 0, no_contact_or_health_loss = 0;
    };
    const CombatCounts& combat_counts() const { return combat_; }

    /// The projectile left the registry; without an impact it is a miss of its own kind.
    void finalize(u32 proj_id);

    /// Logs the whole breakdown, shots still flying as open.
    void report();

    /// Aggregate totals, for a gate's assertions.
    u64 fired() const { return fired_; }
    u64 hits() const { return hits_; }
    /// Hits by area damage, which is how flak hits.
    u64 splash() const { return splash_; }

    /// (fired, hits) for one speed band, floor(speed / 5) and at most 7. Valid after report().
    std::pair<u64, u64> speed_band_counts(int speed_band) const {
        u64 f = 0, h = 0;
        for (const auto& [k, b] : bands_) {
            if (k.speed_band != speed_band) continue;
            f += b.fired;
            h += b.hits;
        }
        return {f, h};
    }

    /// (fired, hits) for 0 head-on, 1 crossing, 2 receding. Valid after report().
    std::pair<u64, u64> approach_counts(int band) const {
        u64 f = 0, h = 0;
        for (const auto& [k, w] : weapons_) {
            f += w.approach_fired[band];
            h += w.approach_hits[band];
        }
        return {f, h};
    }

    // The same against targets on the ground, kept apart because the limits of the tests are
    // for the air alone.
    u64 ground_fired() const { return g_fired_; }
    u64 ground_hits() const { return g_hits_; }

    /// 0: the target stands still, 1: it moves, -1: not part of the test, such as the aircraft
    /// that strafe the ground meanwhile.
    void set_ground_phase(int p) {
        ground_phase_ = (p == 0 || p == 1) ? p : -1;
    }
    std::pair<u64, u64> ground_phase_counts(int phase) const {
        u64 f = 0, h = 0;
        const int p = (phase == 1 ? 1 : 0);
        for (const auto& [k, w] : g_weapons_) {
            (void)k;
            f += w.phase_fired[p];
            h += w.phase_hits[p];
        }
        return {f, h};
    }
    std::pair<u64, u64> ground_speed_band_counts(int speed_band) const {
        u64 f = 0, h = 0;
        for (const auto& [k, b] : g_bands_) {
            if (k.speed_band != speed_band) continue;
            f += b.fired;
            h += b.hits;
        }
        return {f, h};
    }

    // One sample for every tick in which a weapon has a target, whether it fires or not:
    // `demand` is the yaw rate the target asks for and `authored` the blueprint's
    // TurretYawSpeed, both in degrees a second. `on_target` is retail's fire check of the
    // barrel.
    void record_track(const std::string& owner_bp, const std::string& label,
                      f32 demand, f32 authored, bool on_target, int approach,
                      bool air);

    /// (samples, those where the target asked for more than the turret can turn).
    std::pair<u64, u64> track_over_counts(bool air) const;
    std::pair<u64, u64> track_refused_counts(bool air) const;
    std::pair<u64, u64> track_over_counts_band(bool air, int approach) const;

    // Hits by how far a shot without lead should miss, in half-extents of the target. A curve
    // that falls says the aim is right and the target moved away; a flat one says the shot does
    // not go where it is aimed.
    static constexpr int kUnledBins = 7; // 0.5 half-width steps, last is ">=3"
    std::pair<u64, u64> unled_counts(bool air, int bin) const;

    void reset();

    // The aim of real shots, for guns with LeadTarget = false and for the rest.
    struct AimRelation {
        u64 checked = 0, mismatched = 0;
        f32 max_error = 0;
    };
    void observe_unled_aim(const Vector3& actual, const Vector3& bone,
                          const Vector3& movement, bool add_tick, bool air);
    const AimRelation& aim_relation(bool air) const { return aim_relation_[air ? 1 : 0]; }

    /// A led shot aims at `unled` plus some time of the target's velocity, and that is the time
    /// the shot takes to get there. Worked out from the shot itself, not by asking the solver
    /// again.
    struct LedShot {
        Vector3 aim, unled, velocity, from, forward;
        f32 speed = 0;
        bool ballistic = false;
    };
    void observe_led_aim(const LedShot& shot, bool air);
    const AimRelation& led_relation(bool air) const { return led_relation_[air ? 1 : 0]; }

private:
    AimRelation aim_relation_[2], led_relation_[2];
    Engagement engagement_{};
    bool watching_engagement_ = false;
    enum Outcome : int {
        PENDING = 0,
        HIT_DIRECT,
        HIT_SPLASH,
        MISS_AIR,      // expired in flight / flak airburst with no damage
        MISS_TERRAIN,
        MISS_WATER,
        MISS_NOIMPACT, // left the registry with no recorded impact at all
    };

    struct Shot {
        std::string owner_bp;
        std::string label;
        f32 speed = 0; // target, ogrids/s
        f32 range = 0; // ogrids, XZ at fire time
        int approach = 1; // 0 = head-on, 1 = crossing, 2 = receding
        bool air = true;  // against the air or the ground
        int phase = -1;   // ground only: 0 stationary, 1 moving, -1 not staged
        Outcome outcome = PENDING;
        Vector3 muzzle{}, aim{}, target_pos{}, target_vel{};
        f32 launch_speed = 0;
        f32 target_half = 1.0f;
        std::string target_bp;
        /// Physics.UseGravity of the projectile.
        bool use_gravity = false;
        bool health_loss = false; // observed health decrease, not Damage() call
        bool entity_contact = false;
        int impact_type = 0;
    };

    struct BandKey {
        std::string owner_bp;
        std::string label;
        int speed_band = 0; // floor(speed/5), capped — ogrids/s
        int range_band = 0; // floor(range/10), capped — ogrids
        bool operator<(const BandKey& o) const {
            if (owner_bp != o.owner_bp) return owner_bp < o.owner_bp;
            if (label != o.label) return label < o.label;
            if (speed_band != o.speed_band) return speed_band < o.speed_band;
            return range_band < o.range_band;
        }
    };
    struct BandCount {
        u64 fired = 0;
        u64 hits = 0;
    };

    struct WeaponKey {
        std::string owner_bp;
        std::string label;
        bool operator<(const WeaponKey& o) const {
            if (owner_bp != o.owner_bp) return owner_bp < o.owner_bp;
            return label < o.label;
        }
    };
    struct WeaponCount {
        u64 fired = 0, hit_direct = 0, hit_splash = 0;
        u64 miss_air = 0, miss_terrain = 0, miss_water = 0,
            miss_noimpact = 0;
        /// Head-on, crossing, receding.
        u64 approach_fired[3] = {0, 0, 0};
        u64 approach_hits[3] = {0, 0, 0};
        /// Ground targets: [0] standing still, [1] moving.
        u64 phase_fired[2] = {0, 0};
        u64 phase_hits[2] = {0, 0};
    };

    /// `over` counts the ticks in which the target moved faster than the turret can turn,
    /// `refused` those in which the barrel had not arrived.
    struct TrackCount {
        u64 samples = 0;
        u64 over = 0;
        u64 refused = 0;
        f64 demand_sum = 0;
        f32 demand_max = 0;
        f32 authored = 0;
        u64 band_samples[3] = {0, 0, 0};
        u64 band_over[3] = {0, 0, 0};
        u64 band_refused[3] = {0, 0, 0};
    };

    void absorb(const Shot& s);
    void report_population(const char* tag,
                           const std::map<WeaponKey, WeaponCount>& weapons,
                           const std::map<BandKey, BandCount>& bands,
                           u64 fired, u64 hits, u64 open_n) const;
    void report_tracking(const char* tag,
                         const std::map<WeaponKey, TrackCount>& t) const;
    void report_unled(const char* tag, bool air) const;

    std::unordered_map<u32, Shot> open_;
    std::map<BandKey, BandCount> bands_;
    std::map<WeaponKey, WeaponCount> weapons_;
    u64 fired_ = 0;
    u64 hits_ = 0;
    u64 splash_ = 0;
    std::map<BandKey, BandCount> g_bands_;
    std::map<WeaponKey, WeaponCount> g_weapons_;
    u64 g_fired_ = 0;
    u64 g_hits_ = 0;
    u64 g_splash_ = 0;
    std::map<WeaponKey, TrackCount> track_air_;
    std::map<WeaponKey, TrackCount> track_ground_;
    /// [population][bin], for moving targets only.
    u64 unled_fired_[2][kUnledBins] = {};
    u64 unled_hits_[2][kUnledBins] = {};
    int ground_phase_ = -1;
    bool forced_ = false;
    u32 active_impact_ = 0;
    CombatCounts combat_;
    std::map<std::string, CombatCounts> combat_weapons_;
    std::map<int, u64> contacts_without_loss_;
    std::map<std::string, std::map<std::string, u64>> fire_checks_;
};

} // namespace osc::sim
