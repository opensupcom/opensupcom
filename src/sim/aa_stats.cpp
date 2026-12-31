#include "sim/aa_stats.hpp"

#include <spdlog/spdlog.h>

#include <cmath>
#include <algorithm>
#include <cstdlib>
#include <numbers>
#include <utility>

namespace osc::sim {

AaStats& AaStats::instance() {
    static AaStats inst;
    return inst;
}

bool AaStats::enabled() {
    static const bool env = std::getenv("OSC_AA_STATS") != nullptr;
    return env || forced_;
}

void AaStats::set_enabled() { forced_ = true; }

namespace {

constexpr int SPEED_BAND_WIDTH = 5;  // ogrids/s
constexpr int RANGE_BAND_WIDTH = 10; // ogrids
constexpr int BAND_CAP = 7;          // last band is ">= width*cap"

int speed_band_of(f32 speed) {
    int b = static_cast<int>(speed / SPEED_BAND_WIDTH);
    return b < 0 ? 0 : (b > BAND_CAP ? BAND_CAP : b);
}
int range_band_of(f32 range) {
    int b = static_cast<int>(range / RANGE_BAND_WIDTH);
    return b < 0 ? 0 : (b > BAND_CAP ? BAND_CAP : b);
}

// Within 60 degrees of head-on or of receding; between them it is a crossing shot.
int approach_band_of(f32 approach) {
    if (approach < -0.5f) return 0;
    if (approach > 0.5f) return 2;
    return 1;
}

} // namespace

void AaStats::record_shot(u32 proj_id, std::string owner_bp,
                          std::string label, f32 target_speed, f32 range,
                          f32 approach, const Vector3& muzzle,
                          const Vector3& aim, f32 launch_speed,
                          const Vector3& target_pos,
                          const Vector3& target_vel, std::string target_bp,
                          bool air, f32 target_half, bool use_gravity) {
    Shot s;
    s.owner_bp = std::move(owner_bp);
    s.label = std::move(label);
    s.speed = target_speed;
    s.range = range;
    s.approach = approach_band_of(approach);
    s.air = air;
    s.phase = ground_phase_;
    s.muzzle = muzzle;
    s.aim = aim;
    s.launch_speed = launch_speed;
    s.target_pos = target_pos;
    s.target_vel = target_vel;
    s.target_half = target_half > 0.05f ? target_half : 0.05f;
    s.target_bp = std::move(target_bp);
    s.use_gravity = use_gravity;
    ++combat_weapons_[s.owner_bp + "/" + s.label + "/phase=" +
                      std::to_string(s.phase)].launched;
    open_[proj_id] = std::move(s);
    ++combat_.launched;
}

void AaStats::record_impact(u32 proj_id, bool entity_hit, int impact_type) {
    auto it = open_.find(proj_id);
    if (it == open_.end()) return;
    Shot& s = it->second;
    if (s.outcome != PENDING) return; // first terminal state wins
    s.impact_type = impact_type;
    if (entity_hit) {
        s.entity_contact = true;
        s.outcome = HIT_DIRECT;
        return;
    }
    // Projectile::ImpactType: Terrain=1, Water=2, Air=3, Underwater=4.
    switch (impact_type) {
    case 1: s.outcome = MISS_TERRAIN; break;
    case 2: s.outcome = MISS_WATER; break;
    default: s.outcome = MISS_AIR; break;
    }
}

void AaStats::record_damage_credit(u32 proj_id) {
    auto it = open_.find(proj_id);
    if (it == open_.end() && active_impact_ != 0)
        it = open_.find(active_impact_);
    if (it == open_.end()) return;
    Shot& s = it->second;
    // A flak burst is recorded as MISS_AIR before Lua applies its area damage, so splash credit
    // upgrades it. A direct hit that also splashes stays direct.
    if (s.outcome == PENDING || s.outcome == MISS_AIR ||
        s.outcome == MISS_TERRAIN || s.outcome == MISS_WATER)
        s.outcome = HIT_SPLASH;
}

void AaStats::finalize(u32 proj_id) {
    auto it = open_.find(proj_id);
    if (it == open_.end()) return;
    Shot s = std::move(it->second);
    open_.erase(it);
    auto resolve = [&](CombatCounts& counts) {
        ++counts.resolved;
        if (s.health_loss) ++counts.health_loss;
        else if (s.entity_contact) ++counts.contact_without_health_loss;
        else ++counts.no_contact_or_health_loss;
    };
    resolve(combat_);
    resolve(combat_weapons_[s.owner_bp + "/" + s.label + "/phase=" +
                            std::to_string(s.phase)]);
    if (s.entity_contact && !s.health_loss)
        ++contacts_without_loss_[s.impact_type];
    if (s.outcome == PENDING) s.outcome = MISS_NOIMPACT;
    absorb(s);
}

void AaStats::record_health_loss(f32 before, f32 after) {
    auto it = open_.find(active_impact_);
    if (it != open_.end() && after < before)
        it->second.health_loss = true;
}

void AaStats::begin_engagement(u32 target, u32 tick, f32 hp) {
    engagement_ = {};
    engagement_.target = target;
    engagement_.start_tick = tick;
    engagement_.initial_hp = engagement_.final_hp = hp;
    watching_engagement_ = target != 0;
}

void AaStats::observe_target_health(u32 id, f32 before, f32 after) {
    if (!watching_engagement_ || id != engagement_.target ||
        engagement_.killed || engagement_.removed) return;
    engagement_.final_hp = after;
    if (after < before) {
        engagement_.hp_lost += static_cast<double>(before) - after;
        ++engagement_.loss_writes;
    } else {
        engagement_.hp_gained += static_cast<double>(after) - before;
    }
}

void AaStats::observe_target_kill(u32 id, u32 tick) {
    if (!watching_engagement_ || id != engagement_.target ||
        engagement_.killed || engagement_.removed) return;
    engagement_.killed = true;
    engagement_.kill_tick = tick;
}

void AaStats::observe_target_removal(u32 id, u32 tick) {
    if (!watching_engagement_ || id != engagement_.target || engagement_.removed)
        return;
    engagement_.removed = true;
    engagement_.removal_tick = tick;
}

AaStats::Engagement AaStats::end_engagement(u32 tick) {
    engagement_.end_tick = tick;
    watching_engagement_ = false;
    return engagement_;
}

void AaStats::record_fire_check(const std::string& owner,
                               const std::string& label, const char* refusal) {
    ++fire_checks_[owner + "/" + label][refusal];
}

void AaStats::absorb(const Shot& s) {
    u64& fired_ref = s.air ? fired_ : g_fired_;
    u64& hits_ref = s.air ? hits_ : g_hits_;
    u64& splash_ref = s.air ? splash_ : g_splash_;
    auto& bands_ref = s.air ? bands_ : g_bands_;
    auto& weapons_ref = s.air ? weapons_ : g_weapons_;

    ++fired_ref;
    const bool hit = (s.outcome == HIT_DIRECT || s.outcome == HIT_SPLASH);
    if (hit) ++hits_ref;
    if (s.outcome == HIT_SPLASH) ++splash_ref;

    BandKey bk{s.owner_bp, s.label, speed_band_of(s.speed),
               range_band_of(s.range)};
    auto& b = bands_ref[bk];
    ++b.fired;
    if (hit) ++b.hits;

    auto& w = weapons_ref[WeaponKey{s.owner_bp, s.label}];
    ++w.fired;
    ++w.approach_fired[s.approach];
    if (hit) ++w.approach_hits[s.approach];
    if (!s.air && s.phase >= 0) {
        ++w.phase_fired[s.phase];
        if (hit) ++w.phase_hits[s.phase];
    }

    // How far the shell and the target are apart when the shell arrives, if the target keeps
    // its velocity (ogrids a tick), in units of the target's half-extent. Targets that stand
    // still would only fill bin 0.
    {
        const f32 vlen2 = s.target_vel.x * s.target_vel.x +
                          s.target_vel.z * s.target_vel.z;
        if (vlen2 > 1e-8f && s.launch_speed > 0) {
            const f32 dx = s.aim.x - s.muzzle.x, dy = s.aim.y - s.muzzle.y,
                      dz = s.aim.z - s.muzzle.z;
            const f32 d = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (d > 1e-3f) {
                const f32 t = d / s.launch_speed;
                const f32 px = s.target_pos.x + s.target_vel.x * 10.0f * t;
                const f32 pz = s.target_pos.z + s.target_vel.z * 10.0f * t;
                const f32 mx = px - s.aim.x, mz = pz - s.aim.z;
                const f32 miss = std::sqrt(mx * mx + mz * mz) / s.target_half;
                int bin = static_cast<int>(miss / 0.5f);
                if (bin < 0) bin = 0;
                if (bin >= kUnledBins) bin = kUnledBins - 1;
                const int pop = s.air ? 0 : 1;
                ++unled_fired_[pop][bin];
                if (hit) ++unled_hits_[pop][bin];
            }
        }
    }

    switch (s.outcome) {
    case HIT_DIRECT: ++w.hit_direct; break;
    case HIT_SPLASH: ++w.hit_splash; break;
    case MISS_AIR: ++w.miss_air; break;
    case MISS_TERRAIN: ++w.miss_terrain; break;
    case MISS_WATER: ++w.miss_water; break;
    case MISS_NOIMPACT: ++w.miss_noimpact; break;
    default: break;
    }
}

void AaStats::record_track(const std::string& owner_bp,
                           const std::string& label, f32 demand, f32 authored,
                           bool on_target, int approach, bool air) {
    if (approach < 0 || approach > 2) approach = 1;
    auto& t = (air ? track_air_ : track_ground_)[WeaponKey{owner_bp, label}];
    t.authored = authored;
    ++t.samples;
    ++t.band_samples[approach];
    t.demand_sum += static_cast<f64>(demand);
    if (demand > t.demand_max) t.demand_max = demand;
    // No authored speed means no traverse limit, which cannot be exceeded.
    if (authored > 0 && demand > authored) {
        ++t.over;
        ++t.band_over[approach];
    }
    if (!on_target) {
        ++t.refused;
        ++t.band_refused[approach];
    }
}

std::pair<u64, u64> AaStats::track_over_counts(bool air) const {
    u64 n = 0, o = 0;
    for (const auto& [k, t] : (air ? track_air_ : track_ground_)) {
        (void)k;
        n += t.samples;
        o += t.over;
    }
    return {n, o};
}

std::pair<u64, u64> AaStats::track_refused_counts(bool air) const {
    u64 n = 0, r = 0;
    for (const auto& [k, t] : (air ? track_air_ : track_ground_)) {
        (void)k;
        n += t.samples;
        r += t.refused;
    }
    return {n, r};
}

std::pair<u64, u64> AaStats::unled_counts(bool air, int bin) const {
    if (bin < 0 || bin >= kUnledBins) return {0, 0};
    const int pop = air ? 0 : 1;
    return {unled_fired_[pop][bin], unled_hits_[pop][bin]};
}

std::pair<u64, u64> AaStats::track_over_counts_band(bool air,
                                                    int approach) const {
    if (approach < 0 || approach > 2) return {0, 0};
    u64 n = 0, o = 0;
    for (const auto& [k, t] : (air ? track_air_ : track_ground_)) {
        (void)k;
        n += t.band_samples[approach];
        o += t.band_over[approach];
    }
    return {n, o};
}

void AaStats::report_population(const char* tag,
                                const std::map<WeaponKey, WeaponCount>& weapons,
                                const std::map<BandKey, BandCount>& bands,
                                u64 fired, u64 hits, u64 open_n) const {
    if (fired == 0) return;
    spdlog::info("[{}] TOTAL fired={} hits={} open={} rate={:.3f}", tag, fired,
                 hits, open_n,
                 fired ? static_cast<double>(hits) / fired : 0.0);
    for (const auto& [k, w] : weapons) {
        spdlog::info("[{}] WEAPON {} | {} fired={} hit(direct={} "
                     "splash={}) miss(air={} terrain={} water={} noimpact={})",
                     tag, k.owner_bp, k.label, w.fired, w.hit_direct,
                     w.hit_splash, w.miss_air, w.miss_terrain, w.miss_water,
                     w.miss_noimpact);
        spdlog::info("[{}] ANGLE {} | {} headOn={}/{} crossing={}/{} "
                     "receding={}/{}", tag, k.owner_bp, k.label,
                     w.approach_hits[0], w.approach_fired[0],
                     w.approach_hits[1], w.approach_fired[1],
                     w.approach_hits[2], w.approach_fired[2]);
        if (w.phase_fired[0] || w.phase_fired[1])
            spdlog::info("[{}] PHASE {} | {} stationary={}/{} moving={}/{}",
                         tag, k.owner_bp, k.label, w.phase_hits[0],
                         w.phase_fired[0], w.phase_hits[1], w.phase_fired[1]);
    }
    {
        const char* names[3] = {"headOn", "crossing", "receding"};
        for (int a = 0; a < 3; ++a) {
            u64 f = 0, h = 0;
            for (const auto& [k, w] : weapons) {
                (void)k;
                f += w.approach_fired[a];
                h += w.approach_hits[a];
            }
            spdlog::info("[{}] ANGLE-TOTAL {} fired={} hits={} rate={:.3f}",
                         tag, names[a], f, h,
                         f ? static_cast<double>(h) / f : 0.0);
        }
    }
    {
        const char* names[2] = {"stationary", "moving"};
        for (int p = 0; p < 2; ++p) {
            u64 f = 0, h = 0;
            for (const auto& [k, w] : weapons) {
                (void)k;
                f += w.phase_fired[p];
                h += w.phase_hits[p];
            }
            if (f == 0) continue;
            spdlog::info("[{}] PHASE-TOTAL {} fired={} hits={} rate={:.3f}",
                         tag, names[p], f, h,
                         static_cast<double>(h) / static_cast<double>(f));
        }
    }
    for (const auto& [k, b] : bands) {
        if (b.fired == 0) continue;
        spdlog::info("[{}] BAND {} | {} spd={}-{} rng={}-{} fired={} "
                     "hits={} rate={:.3f}", tag, k.owner_bp, k.label,
                     k.speed_band * SPEED_BAND_WIDTH,
                     k.speed_band == BAND_CAP
                         ? 999
                         : (k.speed_band + 1) * SPEED_BAND_WIDTH,
                     k.range_band * RANGE_BAND_WIDTH,
                     k.range_band == BAND_CAP
                         ? 9999
                         : (k.range_band + 1) * RANGE_BAND_WIDTH,
                     b.fired, b.hits,
                     static_cast<double>(b.hits) / b.fired);
    }
}

void AaStats::report_tracking(const char* tag,
                              const std::map<WeaponKey, TrackCount>& t) const {
    u64 n = 0, over = 0, refused = 0;
    for (const auto& [k, c] : t) {
        if (c.samples == 0) continue;
        spdlog::info("[{}] TRACK {} | {} samples={} authoredYaw={:.0f} "
                     "demand(mean={:.1f} max={:.1f}) over={} refused={} "
                     "crossing(samples={} over={} refused={})",
                     tag, k.owner_bp, k.label, c.samples, c.authored,
                     c.demand_sum / static_cast<f64>(c.samples), c.demand_max,
                     c.over, c.refused, c.band_samples[1], c.band_over[1],
                     c.band_refused[1]);
        n += c.samples;
        over += c.over;
        refused += c.refused;
    }
    if (n == 0) return;
    spdlog::info("[{}] TRACK-TOTAL samples={} over_authored={} ({:.4f}) "
                 "refused_by_condition5={} ({:.4f})", tag, n, over,
                 static_cast<double>(over) / static_cast<double>(n), refused,
                 static_cast<double>(refused) / static_cast<double>(n));
    for (int a = 0; a < 3; ++a) {
        const char* names[3] = {"headOn", "crossing", "receding"};
        u64 bn = 0, bo = 0, br = 0;
        for (const auto& [k, c] : t) {
            (void)k;
            bn += c.band_samples[a];
            bo += c.band_over[a];
            br += c.band_refused[a];
        }
        if (bn == 0) continue;
        spdlog::info("[{}] TRACK-ANGLE {} samples={} over_authored={} "
                     "({:.4f}) refused={} ({:.4f})", tag, names[a], bn, bo,
                     static_cast<double>(bo) / static_cast<double>(bn), br,
                     static_cast<double>(br) / static_cast<double>(bn));
    }
}

void AaStats::report_unled(const char* tag, bool air) const {
    const int pop = air ? 0 : 1;
    u64 n = 0;
    for (int b = 0; b < kUnledBins; ++b) n += unled_fired_[pop][b];
    if (n == 0) return;
    for (int b = 0; b < kUnledBins; ++b) {
        const u64 f = unled_fired_[pop][b], h = unled_hits_[pop][b];
        if (f == 0) continue;
        if (b == kUnledBins - 1)
            spdlog::info("[{}] UNLED miss>= {:.1f} half-widths: {}/{} = "
                         "{:.3f}", tag, 0.5 * (kUnledBins - 1), h, f,
                         static_cast<double>(h) / static_cast<double>(f));
        else
            spdlog::info("[{}] UNLED miss {:.1f}-{:.1f} half-widths: {}/{} = "
                         "{:.3f}", tag, 0.5 * b, 0.5 * (b + 1), h, f,
                         static_cast<double>(h) / static_cast<double>(f));
    }
}

void AaStats::report() {
    spdlog::info("[combat-census] projectiles launched={} resolved={} open={} "
                 "resolved-health-loss={} contact-without-health-loss={} "
                 "no-contact-or-health-loss={} (all unit-targeted projectiles; "
                 "health writes within synchronous OnImpact only)",
                 combat_.launched, combat_.resolved, open_.size(),
                 combat_.health_loss, combat_.contact_without_health_loss,
                 combat_.no_contact_or_health_loss);
    for (const auto& [weapon, c] : combat_weapons_)
        spdlog::info("[combat-census] weapon={} launched={} resolved={} "
                     "health-loss={} contact-without-loss={} no-contact-or-loss={}",
                     weapon, c.launched, c.resolved, c.health_loss,
                     c.contact_without_health_loss, c.no_contact_or_health_loss);
    for (const auto& [type, count] : contacts_without_loss_)
        spdlog::info("[combat-census] contact-without-loss impact-type={} count={}/{}",
                     type, count, combat_.contact_without_health_loss);
    for (const auto& [weapon, reasons] : fire_checks_) {
        u64 total = 0;
        for (const auto& [reason, count] : reasons) total += count;
        for (const auto& [reason, count] : reasons)
            spdlog::info("[combat-census] weapon={} fire-check={} count={}/{}",
                         weapon, reason, count, total);
    }
    // Still flying: counted as open, not as a miss.
    u64 open_air = 0, open_ground = 0;
    for (auto& [id, s] : open_) {
        (void)id;
        auto& bands_ref = s.air ? bands_ : g_bands_;
        auto& weapons_ref = s.air ? weapons_ : g_weapons_;
        ++(s.air ? fired_ : g_fired_);
        ++(s.air ? open_air : open_ground);
        BandKey bk{s.owner_bp, s.label, speed_band_of(s.speed),
                   range_band_of(s.range)};
        ++bands_ref[bk].fired;
        auto& w = weapons_ref[WeaponKey{s.owner_bp, s.label}];
        ++w.fired;
        ++w.approach_fired[s.approach];
        if (!s.air && s.phase >= 0) ++w.phase_fired[s.phase];
    }
    open_.clear();

    report_population("aa-stats", weapons_, bands_, fired_, hits_, open_air);
    report_tracking("aa-stats", track_air_);
    report_unled("aa-stats", true);
    report_population("gnd-stats", g_weapons_, g_bands_, g_fired_, g_hits_,
                      open_ground);
    report_tracking("gnd-stats", track_ground_);
    report_unled("gnd-stats", false);
}

void AaStats::observe_unled_aim(const Vector3& actual, const Vector3& bone,
                               const Vector3& movement, bool add_tick, bool air) {
    auto& r = aim_relation_[air ? 1 : 0];
    ++r.checked;
    const Vector3 expected{bone.x + (add_tick ? movement.x : 0),
                           bone.y + (add_tick ? movement.y : 0),
                           bone.z + (add_tick ? movement.z : 0)};
    const f32 error = std::max({std::abs(actual.x - expected.x),
                              std::abs(actual.y - expected.y),
                              std::abs(actual.z - expected.z)});
    r.max_error = std::max(r.max_error, error);
    if (!std::isfinite(actual.x) || !std::isfinite(actual.y) || !std::isfinite(actual.z) ||
        !std::isfinite(expected.x) || !std::isfinite(expected.y) || !std::isfinite(expected.z) ||
        error > 1e-4f) ++r.mismatched;
}

void AaStats::observe_led_aim(const LedShot& s, bool air) {
    auto& r = led_relation_[air ? 1 : 0];
    ++r.checked;
    const auto dot = [](const Vector3& a, const Vector3& b) {
        return double(a.x) * b.x + double(a.y) * b.y + double(a.z) * b.z;
    };
    const auto less = [](const Vector3& a, const Vector3& b) {
        return Vector3{a.x - b.x, a.y - b.y, a.z - b.z};
    };
    const Vector3& v = s.velocity;
    const Vector3 lead = less(s.aim, s.unled), d = less(s.from, s.unled);
    const double v2 = dot(v, v), d2 = dot(d, d), speed = s.speed;
    double t = 0, wrong = 0; // seconds of lead, and by how many it is wrong
    if (v2 > 1e-6) {
        t = dot(lead, v) / v2;
        const Vector3 off{float(lead.x - v.x * t), float(lead.y - v.y * t),
                          float(lead.z - v.z * t)};
        r.max_error = std::max(r.max_error, f32(std::sqrt(dot(off, off))));
        if (t < 0 || dot(off, off) > 1e-4) { ++r.mismatched; return; }
    } else if (dot(lead, lead) > 1e-4) {
        ++r.mismatched;
        return;
    }
    if (s.ballistic) {
        // The distance to the aim over the mean speed of a shell that flies for
        // t is how long the shell takes. The solver stops at a tenth.
        const Vector3 way = less(s.from, s.aim);
        const Vector3 mean{s.forward.x * s.speed,
                           float(s.forward.y * speed - 4.9 * t / 2),
                           s.forward.z * s.speed};
        if (v2 > 1e-6 && dot(mean, mean) > 0)
            wrong = std::max(0.0, std::abs(std::sqrt(dot(way, way) / dot(mean, mean)) - t) - 0.1);
    } else if (v2 > 1e-6 && d2 > 1e-4) {
        // Retail's quadratic, (v2-s2)t2 - 2Bt + d2 = 0 (Moho 0x1021aef5). Its B is a sine of a
        // dot product where a cosine law has the product itself, so its guns fall a little
        // short of a fast crossing target.
        const double angle = std::numbers::pi / 2 - dot(d, v) / std::sqrt(d2 * v2), square = angle * angle;
        const double b = angle * (1 - 0.16605 * square + 0.00761 * square * square) *
                         std::sqrt(d2 * v2);
        const double a = v2 - speed * speed;
        const bool solvable = a * a > 1e-4 && b * b - a * d2 >= 0;
        // The seconds come out of a difference between two float positions; for
        // a target that hardly moves one step of a float is worth many of them.
        const f32 far = std::max({std::abs(s.aim.x), std::abs(s.aim.y), std::abs(s.aim.z)});
        const double rounding = 2 * double(std::nextafter(far, 1e9f) - far) / std::sqrt(v2);
        const double slope = std::abs(2 * a * t - 2 * b);
        wrong = solvable ? std::max(0.0, std::abs(a * t * t - 2 * b * t + d2) - slope * rounding) / d2
                         : t;
    }
    r.max_error = std::max(r.max_error, f32(wrong));
    if (std::isfinite(wrong) && wrong <= 1e-2) return;
    ++r.mismatched;
    if (r.mismatched > 5) return;
    spdlog::warn("[aa] AIM MISMATCH {} {} wrong by {:.3f} after {:.3f} s of lead: "
                 "speed {:.2f}, target at {:.1f} away doing ({:.2f},{:.2f},{:.2f}), "
                 "barrel ({:.3f},{:.3f},{:.3f}), way ({:.1f},{:.1f},{:.1f})",
                 air ? "air" : "ground", s.ballistic ? "ballistic" : "straight",
                 wrong, t, s.speed, std::sqrt(d2), v.x, v.y, v.z, s.forward.x,
                 s.forward.y, s.forward.z, -d.x, -d.y, -d.z);
}

void AaStats::reset() {
    aim_relation_[0] = {};
    aim_relation_[1] = {};
    led_relation_[0] = {};
    led_relation_[1] = {};
    watching_engagement_ = false;
    engagement_ = {};
    active_impact_ = 0;
    combat_ = {};
    combat_weapons_.clear();
    contacts_without_loss_.clear();
    fire_checks_.clear();
    open_.clear();
    bands_.clear();
    weapons_.clear();
    fired_ = 0;
    hits_ = 0;
    splash_ = 0;
    g_bands_.clear();
    g_weapons_.clear();
    g_fired_ = 0;
    g_hits_ = 0;
    g_splash_ = 0;
    track_air_.clear();
    track_ground_.clear();
    for (int p = 0; p < 2; ++p)
        for (int b = 0; b < kUnledBins; ++b) {
            unled_fired_[p][b] = 0;
            unled_hits_[p][b] = 0;
        }
    ground_phase_ = -1;
}

} // namespace osc::sim
