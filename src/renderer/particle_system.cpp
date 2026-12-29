#include "renderer/particle_system.hpp"
#include "renderer/effect_visibility.hpp"
#include "renderer/frustum.hpp"
#include "renderer/growing_buffer.hpp"
#include "renderer/render_transform.hpp"

#include "map/terrain.hpp"
#include "sim/bone_data.hpp"
#include "sim/entity.hpp"
#include "sim/ieffect.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace osc::renderer {

// The emitter clock, every curve X axis and every particle rate count ticks.
static constexpr f32 kTicksPerSecond = 10.0f;

static std::string particle_texture_path(const std::string& name) {
    if (name.empty()) return {};
    std::string result = name.front() == '/'
        ? name : "/textures/particles/" + name;
    if (!result.ends_with(".dds")) result += ".dds";
    return result;
}

// Where an effect on an entity is: at its bone, as that is posed now, or at the entity. The
// offset is added in the world.
static void resolve_attached_origin(const sim::Entity* ent, const sim::IEffect* fx,
                                    const RenderTransformInterpolator* transforms,
                                    f32& ox, f32& oy, f32& oz) {
    if (transforms) {
        const auto position = transforms->bone_position(*ent, fx->bone_index());
        ox = position.x + fx->offset_x();
        oy = position.y + fx->offset_y();
        oz = position.z + fx->offset_z();
        return;
    }
    i32 bi = fx->bone_index();
    const auto* bd = ent->bone_data();
    if (bi >= 0 && bd && bd->is_valid(bi)) {
        // With the scale of the model.
        auto bw = sim::entity_bone_world_position(*ent, bi);
        ox = bw.x + fx->offset_x();
        oy = bw.y + fx->offset_y();
        oz = bw.z + fx->offset_z();
        return;
    }
    const RenderTransform root{ent->position(), ent->orientation()};
    const auto position = presentation_bone_position(*ent, bi, root);
    ox = position.x + fx->offset_x();
    oy = position.y + fx->offset_y();
    oz = position.z + fx->offset_z();
}

// -- What the scripts have made --

static Vector3 emitter_position_offset(const std::array<f32, 9>& m,
                                       f32 x, f32 y, f32 z) {
    return {m[0] * x + m[3] * y + m[6] * z,
            m[1] * x + m[4] * y + m[7] * z,
            m[2] * x + m[5] * y + m[8] * z};
}

static void resolve_attached_emitter(const sim::Entity* ent,
                                     const sim::IEffect* fx,
                                     const RenderTransformInterpolator* transforms,
                                     EmitterState& es) {
    // A trail is placed in another way.
    if (!transforms || (es.blueprint && es.blueprint->bp_class == EmitterClass::Trail)) {
        resolve_attached_origin(ent, fx, transforms,
                                es.origin_x, es.origin_y, es.origin_z);
        if (es.blueprint && es.blueprint->bp_class == EmitterClass::Trail) return;
    }
    BoneFrame frame;
    if (transforms) {
        frame = transforms->bone_frame(*ent, fx->bone_index());
    } else {
        frame.position = {es.origin_x - fx->offset_x(), es.origin_y - fx->offset_y(),
                          es.origin_z - fx->offset_z()};
        for (size_t axis = 0; axis < 3; ++axis)
            frame.axes[axis] = sim::entity_bone_world_axis(*ent, fx->bone_index(),
                                                           static_cast<int>(axis));
    }
    for (size_t axis = 0; axis < 3; ++axis) {
        es.position_basis[axis * 3] = frame.axes[axis].x;
        es.position_basis[axis * 3 + 1] = frame.axes[axis].y;
        es.position_basis[axis * 3 + 2] = frame.axes[axis].z;
    }
    const auto offset = emitter_position_offset(
        es.position_basis, fx->offset_x(), fx->offset_y(), fx->offset_z());
    es.origin_x = frame.position.x + offset.x;
    es.origin_y = frame.position.y + offset.y;
    es.origin_z = frame.position.z + offset.z;
}

// On no entity: the frame it was made in, and the offset in that.
static void resolve_free_emitter(const sim::IEffect& fx, EmitterState& es) {
    const auto& frame = fx.frame();
    es.position_basis = frame.axes;
    const auto offset = emitter_position_offset(frame.axes, fx.offset_x(), fx.offset_y(),
                                                fx.offset_z());
    es.origin_x = frame.position[0] + offset.x;
    es.origin_y = frame.position[1] + offset.y;
    es.origin_z = frame.position[2] + offset.z;
}

// An effect the player may not see leaves nothing behind, because what it has thrown would
// still show it.
static void forget_hidden(EmitterState& es) {
    es.particles.clear();
    es.next_end = std::numeric_limits<f64>::infinity();
    es.trail_points.clear();
    es.births = {};
}

// It is over and nothing it threw is left.
static bool emitter_is_spent(const EmitterState& es) {
    return !es.active && es.births.born >= es.births.count &&
           es.particles.empty() && es.trail_points.empty();
}

// ScaleEmitter, SetEmitterParam and SetEmitterCurveParam may be called at any time in the
// effect's life; the engine reads its parameter block every tick.
static void copy_script_parameters(const sim::IEffect& fx, EmitterState& es) {
    if (es.param_revision == fx.emitter_revision()) return;
    es.param_revision = fx.emitter_revision();
    es.batch = nullptr;
    for (const auto& [param, value] : fx.emitter_params())
        es.params[static_cast<size_t>(param)] = value;
    es.replaced_curves.clear();
    for (const auto& c : fx.emitter_curves())
        es.replaced_curves.emplace_back(
            c.curve, EmitterCurve{0.0f, {{0.0f, c.height, c.size}}});
}

void ParticleSystem::sync_effects(sim::SimState& sim,
                                  EmitterBlueprintCache& bp_cache,
                                  lua_State* L,
                                  const RenderTransformInterpolator* render_transforms,
                                  f32 presentation_tick,
                                  const map::VisibilityGrid* vis,
                                  i32 player_army) {
    if (presentation_tick < presentation_tick_) {
        // The clock has gone back, so nothing from before belongs to what comes now.
        for (auto& es : emitters_) es.trail_points.clear();
    }
    presentation_tick_ = presentation_tick;
    terrain_ = sim.terrain();
    effect_submission_census_ = {};
    const auto& effects = sim.effect_registry().all();
    // A tick or a script changes effects, and who sees what; most frames are between two.
    const Seen now{sim::SimState::sim_generation(), sim.tick_count(), vis, player_army,
                   sim::IEffect::changes()};
    const bool changed = seen_ != now;
    if (seen_ && seen_->generation != now.generation) { // another match, with ids from one again
        emitters_.clear();
        light_particles_.clear();
        newest_effect_ = 0;
    }
    seen_ = now;

    // Who sees what is already in the world: the entity's own rule while there is one, the
    // place it left it at afterwards.
    const auto visible_after_all = [&](u32 entity_id, u32 target_id,
                                       i32 lua_army, f32 x, f32 z) {
        return entity_id == 0 || sim.entity_registry().find(entity_id)
            ? effect_attachment_visible(sim, vis, player_army, entity_id,
                                        target_id, lua_army, x, z)
            : effect_position_visible(sim, vis, player_army, x, z,
                                      effect_lua_army_to_sim(lua_army));
    };

    // Those that are over, and where the others are now.
    bool any_spent = false;
    for (auto& es : emitters_) {
        const bool as_it_was = !changed && (es.entity_id == 0 || !es.active);
        const auto* fx = as_it_was ? nullptr
                                   : sim.effect_registry().find(es.effect_id); // none when destroyed
        if (as_it_was) {
        } else if (!fx) {
            es.active = false;
            // What it threw is in the world now and outlives both the effect and the unit it
            // was on: the engine retires particles by age alone (Moho 0x1008c933). With the
            // unit gone the place decides who sees them.
            es.visible = visible_after_all(es.entity_id, es.target_entity_id,
                                           es.lua_army, es.origin_x,
                                           es.origin_z);
            if (!es.visible) forget_hidden(es);
        } else if (es.active) {
            // Those on an entity.
            copy_script_parameters(*fx, es);
            if (fx->entity_id() > 0) {
                auto* ent = sim.entity_registry().find(fx->entity_id());
                if (ent) {
                    resolve_attached_emitter(ent, fx, render_transforms, es);
                    const bool was_visible = es.visible;
                    es.visible = effect_visible(sim, vis, player_army, *fx,
                                                es.origin_x, es.origin_z);
                    if (!es.visible) {
                        // What it has thrown goes; its clock goes on.
                        forget_hidden(es);
                    } else if (!was_visible && es.blueprint &&
                               es.blueprint->bp_class == EmitterClass::Trail) {
                        // A trail begins anew, or a line would lead through what was hidden.
                        es.trail_points.clear();
                    }
                    // A ribbon stops growing beyond its LODCutoff (exe 0x006781ec, 0x00677fe0).
                    if (es.visible && es.blueprint &&
                        es.blueprint->bp_class == EmitterClass::Trail &&
                        (!es.flag(sim::EmitterParam::EmitIfVisible) ||
                         within_lod(es))) {
                        sample_trail(es, es.origin_x, es.origin_y, es.origin_z,
                                     presentation_tick_);
                    }
                } else {
                    // Its entity is gone without a word: the effect ends as well.
                    es.active = false;
                    if (auto* mfx = sim.effect_registry().find(fx->id())) {
                        mfx->mark_destroyed();
                    }
                }
            } else {
                resolve_free_emitter(*fx, es);
                es.visible = effect_visible(sim, vis, player_army, *fx,
                                            es.origin_x, es.origin_z);
                if (!es.visible) forget_hidden(es);
            }
        }
        prune_trail(es, presentation_tick_);
        any_spent |= emitter_is_spent(es);
    }

    // A TLight is one particle, not an emitter: CreateLightParticle puts it in the world where
    // the bone is at that moment and keeps no handle (Moho 0x10251680). It neither follows the
    // entity nor ends with it, which a death flash depends on.
    for (auto& light : light_particles_) {
        light.visible = visible_after_all(light.entity_id,
                                          light.target_entity_id,
                                          light.lua_army, light.origin_x,
                                          light.origin_z);
    }

    // Those that are over and have nothing left.
    if (any_spent) std::erase_if(emitters_, emitter_is_spent);
    light_particles_.erase(
        std::remove_if(light_particles_.begin(), light_particles_.end(),
                       [](const LightParticleState& light) {
                           return light.age >= light.lifetime;
                       }),
        light_particles_.end());

    // Create emitters for new effects, in the order the scripts made them. The registry keeps
    // them by their ids, which go up.
    size_t first_new = effects.size();
    while (first_new > 0 && effects[first_new - 1]->id() > newest_effect_) --first_new;
    if (first_new < effects.size()) newest_effect_ = effects.back()->id();
    for (size_t i = first_new; i < effects.size(); ++i) {
        const auto* fx = effects[i].get();
        if (fx->destroyed()) continue;
        const u32 id = fx->id();
        auto t = fx->type();
        if (t == sim::EffectType::LIGHT_PARTICLE) {
            LightParticleState light;
            light.effect_id = id;
            light.entity_id = fx->entity_id();
            light.target_entity_id = fx->target_entity_id();
            light.lua_army = fx->army();
            light.size = std::max(fx->light_size(), 0.0f);
            // The script gives ticks.
            light.lifetime = std::max(fx->light_duration() * 0.1f, 0.0f);
            light.texture_path = particle_texture_path(fx->glow_texture());
            light.ramp_texture_path =
                particle_texture_path(fx->ramp_texture());
            if (fx->entity_id() > 0) {
                auto* ent = sim.entity_registry().find(fx->entity_id());
                if (!ent) continue;
                resolve_attached_origin(ent, fx, render_transforms,
                                        light.origin_x, light.origin_y,
                                        light.origin_z);
            } else {
                light.origin_x = fx->offset_x();
                light.origin_y = fx->offset_y();
                light.origin_z = fx->offset_z();
            }
            light.visible = effect_visible(sim, vis, player_army, *fx,
                                            light.origin_x, light.origin_z);
            if (light.lifetime > 0.0f)
                light_particles_.push_back(std::move(light));
            continue;
        }
        if (t != sim::EffectType::EMITTER_AT_ENTITY &&
            t != sim::EffectType::EMITTER_AT_BONE &&
            t != sim::EffectType::ATTACHED_EMITTER &&
            t != sim::EffectType::TRAIL_EMITTER) {
            continue;
        }

        const auto* bp = bp_cache.get(fx->blueprint_path(), L);
        if (!bp) continue;

        EmitterState es;
        es.blueprint = bp;
        es.params = bp->params();
        copy_script_parameters(*fx, es);
        es.effect_id = id;
        es.entity_id = fx->entity_id();
        es.target_entity_id = fx->target_entity_id();
        es.lua_army = fx->army();
        // At its entity from the first frame on, or it would throw its first particles at the
        // corner of the map.
        if (fx->entity_id() > 0) {
            auto* ent = sim.entity_registry().find(fx->entity_id());
            if (!ent) continue; // entity already gone: don't spawn at origin
            resolve_attached_emitter(ent, fx, render_transforms, es);
        } else {
            resolve_free_emitter(*fx, es);
        }
        es.visible = effect_visible(sim, vis, player_army, *fx,
                                    es.origin_x, es.origin_z);
        if (es.visible && bp->bp_class == EmitterClass::Trail) {
            sample_trail(es, es.origin_x, es.origin_y, es.origin_z,
                         presentation_tick_);
        }
        emitters_.push_back(std::move(es));
    }

    // Counted before any are left out.
    for (const auto& es : emitters_) {
        auto& count = es.blueprint && es.blueprint->bp_class == EmitterClass::Trail
                          ? effect_submission_census_.trail
                          : effect_submission_census_.billboard;
        ++count.matched;
        if (es.visible) ++count.submitted;
        else ++count.hidden;
    }
    for (const auto& light : light_particles_) {
        auto& count = effect_submission_census_.light;
        ++count.matched;
        if (light.visible) ++count.submitted;
        else ++count.hidden;
    }
}

void ParticleSystem::sample_trail(EmitterState& es, f32 x, f32 y, f32 z,
                                  f32 presentation_tick) {
    if (!es.blueprint || es.blueprint->bp_class != EmitterClass::Trail ||
        es.blueprint->trail_length <= 0.0f) {
        return;
    }

    if (!es.trail_points.empty()) {
        auto& last = es.trail_points.back();
        if (presentation_tick < last.presentation_tick) {
            es.trail_points.clear();
        } else if (presentation_tick == last.presentation_tick) {
            // The same moment drawn again.
            last.x = x;
            last.y = y;
            last.z = z;
            return;
        } else {
            const f32 dx = x - last.x;
            const f32 dy = y - last.y;
            const f32 dz = z - last.z;
            const f32 distance = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (distance <= 1.0e-5f) return;

            TrailPoint point;
            point.x = x;
            point.y = y;
            point.z = z;
            point.presentation_tick = presentation_tick;
            point.repeat_v = last.repeat_v +
                distance * es.blueprint->texture_repeat_rate;
            es.trail_points.push_back(point);
        }
    } else {
        es.trail_points.push_back({x, y, z, presentation_tick, 0.0f});
    }

    // Retail makes up for 24 at most. More are kept here, because there are more pictures a
    // second, but not without end.
    constexpr size_t MAX_POINTS_PER_TRAIL = 512;
    if (es.trail_points.size() > MAX_POINTS_PER_TRAIL) {
        es.trail_points.erase(
            es.trail_points.begin(),
            es.trail_points.begin() +
                static_cast<std::ptrdiff_t>(es.trail_points.size() -
                                            MAX_POINTS_PER_TRAIL));
    }
}

void ParticleSystem::prune_trail(EmitterState& es, f32 presentation_tick) {
    if (!es.blueprint || es.blueprint->bp_class != EmitterClass::Trail) return;
    const f32 length = es.blueprint->trail_length;
    if (length <= 0.0f) {
        es.trail_points.clear();
        return;
    }
    const f32 oldest = presentation_tick - length;
    es.trail_points.erase(
        es.trail_points.begin(),
        std::lower_bound(
            es.trail_points.begin(), es.trail_points.end(), oldest,
            [](const TrailPoint& point, f32 threshold) {
                return point.presentation_tick < threshold;
            }));
}

// -- The emitter's ticks --

// Every emitter runs once per tick (exe 0x00664590):
//   1. it is over when its ticks so far, skipped ones too, reach LIFETIME;
//   2. CREATEIFVISIBLE: it is gone for good unless a camera sees it on its first tick;
//   3. EMITIFVISIBLE and no camera sees it: the tick is skipped;
//   4. otherwise it makes up for skipped ticks, at most 24 and no more than a particle can live, and throws those of this tick.
// How many is floor(remainder + EmitRateCurve) (0x006638d0), and InterpolateEmission says
// whether they are born spread over the tick or all at its start. Repeattime is how long a
// curve goes until it begins again. Everything counts ticks.
static constexpr u32 kMaxCatchupTicks = 24; // 0x00664720

static f32 curve_time(const EmitterState& es, f32 time) {
    const f32 repeat = es.param(sim::EmitterParam::RepeatTime);
    const f32 cycle = repeat > 0.0f ? repeat : 1.0f;
    const f32 t = std::fmod(time, cycle);
    return t < 0.0f ? t + cycle : t;
}

// The longest a particle of this emitter can live, in whole ticks (Moho 0x102420c7).
static u32 longest_particle_life(const EmitterState& es) {
    f32 longest = 0.0f;
    for (const auto& key : es.curve(sim::EmitterCurveId::Lifetime).keys)
        longest = std::max(longest, key.y + key.z * 0.5f);
    return static_cast<u32>(std::ceil(longest));
}

bool ParticleSystem::within_lod(const EmitterState& es) const {
    const f32 cutoff = es.param(sim::EmitterParam::LodCutoff);
    if (!view_ || cutoff <= 0.0f) return true;
    const auto& plane = view_->lod_plane;
    return es.origin_x * plane[0] + es.origin_y * plane[1] +
               es.origin_z * plane[2] + plane[3] <= cutoff;
}

bool ParticleSystem::in_view(const EmitterState& es) const {
    if (!es.visible || !within_lod(es)) return false; // fog, distance
    constexpr f32 kEmitterRadius = 5.0f; // 0x10241d99
    return !view_ || view_->frustum.is_sphere_visible(
                         es.origin_x, es.origin_y, es.origin_z, kEmitterRadius);
}

void ParticleSystem::run_emitter(EmitterState& es, f32 ticks,
                                 u32& running_total) {
    using Param = sim::EmitterParam;
    const auto remember_place = [&es] {
        es.last_origin = {es.origin_x, es.origin_y, es.origin_z};
        es.last_basis = es.position_basis;
    };
    if (es.last_clock < 0.0) remember_place();
    es.last_clock = es.clock;
    es.clock += ticks;
    if (!es.blueprint) return;
    const bool particles = es.blueprint->bp_class != EmitterClass::Trail;
    // What a tick decided to throw comes out even if the emitter ends first.
    bear_particles(es, running_total);
    while (es.active && es.next_tick < es.clock) {
        const f64 tick = es.next_tick;
        es.next_tick += 1.0;
        const f32 life = es.param(Param::Lifetime);
        f32& count = es.params[static_cast<size_t>(Param::TickCount)];
        if (life >= 0.0f &&
            static_cast<f32>(es.skipped_ticks) + count >= life) {
            es.active = false;
            break;
        }
        if (!particles) { // ribbons are sampled in sync_effects()
            count += 1.0f;
            continue;
        }
        const bool seen = in_view(es);
        if (es.flag(Param::CreateIfVisible)) {
            if (!seen) {
                es.active = false;
                break;
            }
            es.params[static_cast<size_t>(Param::CreateIfVisible)] = 0.0f;
        }
        if (es.flag(Param::EmitIfVisible) ? !seen : !es.visible) {
            ++es.skipped_ticks;
            if (es.skipped.size() == kMaxCatchupTicks)
                es.skipped.erase(es.skipped.begin());
            es.skipped.push_back({es.origin_x, es.origin_y, es.origin_z});
            continue;
        }
        const u32 late = es.skipped_ticks == 0
            ? 0u
            : std::min({es.skipped_ticks, kMaxCatchupTicks,
                        longest_particle_life(es)});
        for (u32 i = late; i > 0; --i) {
            const auto& past = es.skipped;
            const std::array<f32, 3> now{es.origin_x, es.origin_y, es.origin_z};
            begin_births(es, tick - i, count - static_cast<f32>(i));
            bear_particles(es, running_total, &past[past.size() - i],
                           i > 1 ? &past[past.size() - i + 1] : &now);
        }
        es.skipped.clear();
        es.skipped_ticks = 0;
        begin_births(es, tick, count);
        count += es.param(Param::TickIncrement);
        bear_particles(es, running_total);
    }
    remember_place();
}

void ParticleSystem::begin_births(EmitterState& es, f64 tick, f32 time) {
    using Param = sim::EmitterParam;
    es.emit_remainder += es.curve(sim::EmitterCurveId::EmitRate)
                             .sample_random(curve_time(es, time));
    const f32 whole = std::floor(es.emit_remainder);
    es.emit_remainder -= whole;
    es.births = {tick, time, whole > 0.0f ? static_cast<u32>(whole) : 0u, 0,
                 es.flag(Param::InterpolateEmission)};
}

// Throws every particle of the current tick that is due by now. `older` and `newer` are the
// emitter's places at the start and end of a skipped tick; in the running tick it moved from
// last frame's place to this one's.
void ParticleSystem::bear_particles(EmitterState& es, u32& running_total,
                                    const std::array<f32, 3>* older,
                                    const std::array<f32, 3>* newer) {
    auto& births = es.births;
    while (births.born < births.count) {
        const f32 part = births.spread
            ? static_cast<f32>(births.born) / static_cast<f32>(births.count)
            : 0.0f;
        const f64 birth = births.tick + part;
        if (birth > es.clock) return;
        ++births.born;
        std::array<f32, 3> origin{es.origin_x, es.origin_y, es.origin_z};
        const auto* from = older;
        const auto* basis = &es.position_basis;
        f32 along = part;
        if (!from && es.clock > es.last_clock) {
            from = &es.last_origin;
            along = static_cast<f32>(std::clamp(
                (birth - es.last_clock) / (es.clock - es.last_clock), 0.0, 1.0));
            if (along < 0.5f) basis = &es.last_basis;
        }
        if (newer) origin = *newer;
        if (from)
            for (size_t i = 0; i < 3; ++i)
                origin[i] = (*from)[i] + (origin[i] - (*from)[i]) * along;
        spawn_particle(es, birth, births.time + part, origin, *basis,
                       running_total);
    }
}

// -- One particle --

// Where a particle is follows from its age alone (particle.fx, WorldVS), t = time - birth:
//   alpha = t / lifetime
//   pos   = Pos + Velocity * t + 0.5 * Acceleration * t^2
//   pos   = Pos + (A/k^2 - V/k) * (e^(-k*t) - 1) + (A/k) * t       with DragEnabled
//   angle = Pos.w + Velocity.w * t
//   frame = floor(framerate * t)
// All of it in ticks, also the speeds, whatever the files' notes say (Moho 0x1008e7d2; exe
// 0x00499cf3, 0x00499e24). Only the turning is in degrees (exe 0x00664505).
struct ParticleNow {
    f32 x, y, z;
    f32 kept = 1.0f; // of the speed above the terminal one, by the drag
};
static ParticleNow particle_at(const Particle& p, f32 t) {
    if (p.still) return {p.pos_x, p.pos_y, p.pos_z, std::exp(-p.resistance * t)};
    if (const f32 k = p.resistance; k > 0.0f) {
        // The speed goes towards A/k.
        const f32 kept = std::exp(-k * t);
        const f32 slowed = (1.0f - kept) / k;
        const auto at = [&](f32 pos, f32 vel, f32 accel) {
            const f32 terminal = accel / k;
            return pos + terminal * t + (vel - terminal) * slowed;
        };
        return {at(p.pos_x, p.vel_x, p.accel_x), at(p.pos_y, p.vel_y, p.accel_y),
                at(p.pos_z, p.vel_z, p.accel_z), kept};
    }
    const f32 half = 0.5f * t * t;
    return {p.pos_x + p.vel_x * t + p.accel_x * half, p.pos_y + p.vel_y * t + p.accel_y * half,
            p.pos_z + p.vel_z * t + p.accel_z * half};
}
// The speed at this age, along which WorldVSAlign lays its quad.
static f32 velocity_at(f32 vel, f32 accel, f32 k, f32 t, f32 kept) {
    if (!(k > 0.0f)) return vel + accel * t;
    const f32 terminal = accel / k;
    return terminal + (vel - terminal) * kept;
}

// SortOrder below this goes under the water: SnapToWaterline then holds a particle down instead
// of up, and the whole batch is drawn before the surface (efx_ParticleWaterSurface, exe
// 0x00fb8ca0; efx_WaterOffset, 0x00fb83e0).
static constexpr f32 kParticleWaterSurface = -101.0f;
static constexpr f32 kWaterOffset = 0.01f;

void ParticleSystem::spawn_particle(EmitterState& es, f64 birth, f32 time,
                                    const std::array<f32, 3>& origin,
                                    const std::array<f32, 9>& basis,
                                    u32& running_total) {
    using Param = sim::EmitterParam;
    using Curve = sim::EmitterCurveId;
    const f32 t = curve_time(es, time);
    const auto sample = [&es, t](Curve id) {
        return es.curve(id).sample_random(t);
    };

    // SCALE is for every length: places, directions, accelerations, the radius and both sizes
    // (exe 0x00663d97). Not for the offset from OffsetEmitter, gravity, times and angles.
    const f32 scale = es.param(Param::Scale);

    Particle p;

    // The place always goes by the frame of the bone (Moho 0x10242994), unlike the speed and
    // the acceleration below. SizeCurve is then a radius on the ground by chance (0x10242b60),
    // and no size over the particle's life.
    f32 px = sample(Curve::PositionX) * scale;
    f32 py = sample(Curve::PositionY) * scale;
    f32 pz = sample(Curve::PositionZ) * scale;
    const auto offset = emitter_position_offset(basis, px, py, pz);
    px = origin[0] + offset.x;
    py = origin[1] + offset.y;
    pz = origin[2] + offset.z;

    // SnapToWaterline and OnlyEmitOnWater (exe 0x00663c67). A map without water has its surface
    // at -10000.
    const f32 water = terrain_ && terrain_->has_water()
        ? terrain_->water_elevation() : -10000.0f;
    if (es.flag(Param::SnapToWaterline)) {
        py = es.param(Param::SortOrder) < kParticleWaterSurface
            ? std::min(py, water - kWaterOffset)
            : std::max(py, water + kWaterOffset);
    }
    if (es.flag(Param::OnlyEmitOnWater)) {
        if (!terrain_ || terrain_->get_terrain_height(px, pz) > water) return;
        py = water + kWaterOffset;
    }

    const f32 spawn_radius = sample(Curve::Size) * scale;
    if (std::abs(spawn_radius) > 1.0e-6f) {
        f32 radial_x = random_fraction() - 0.5f;
        f32 radial_z = random_fraction() - 0.5f;
        const f32 radial_len =
            std::sqrt(radial_x * radial_x + radial_z * radial_z);
        if (radial_len > 1.0e-6f) {
            radial_x /= radial_len;
            radial_z /= radial_len;
            const f32 radial_distance =
                (random_fraction() - 0.5f) * spawn_radius;
            px += radial_x * radial_distance;
            pz += radial_z * radial_distance;
        }
    }
    p.pos_x = px;
    p.pos_y = py;
    p.pos_z = pz;

    f32 dx = sample(Curve::DirectionX) * scale;
    f32 dy = sample(Curve::DirectionY) * scale;
    f32 dz = sample(Curve::DirectionZ) * scale;
    f32 vel = sample(Curve::Velocity);

    // Each part of the direction is multiplied by VelocityCurve as it is, and it is not brought
    // to the length one (Moho 0x1024306f). LocalVelocity turns it first, by the same frame as
    // the place (exe 0x006641e8).
    if (es.flag(Param::UseLocalVelocity)) {
        const auto turned = emitter_position_offset(basis, dx, dy, dz);
        dx = turned.x;
        dy = turned.y;
        dz = turned.z;
    }
    p.vel_x = dx * vel;
    p.vel_y = dy * vel;
    p.vel_z = dz * vel;

    p.accel_x = sample(Curve::AccelX) * scale;
    p.accel_y = sample(Curve::AccelY) * scale;
    p.accel_z = sample(Curve::AccelZ) * scale;
    // LocalAcceleration: same frame, and before gravity, which always pulls down the world (exe
    // 0x00664071).
    if (es.flag(Param::UseLocalAcceleration)) {
        const auto turned =
            emitter_position_offset(basis, p.accel_x, p.accel_y, p.accel_z);
        p.accel_x = turned.x;
        p.accel_y = turned.y;
        p.accel_z = turned.z;
    }
    // Gravity: the parameter (1.0 for Gravity=true) times 0.02 ogrids/tick^2 (exe 0x0066413d).
    // FAF's notes say -4.9 ogrids/s^2; that is for projectiles.
    constexpr f32 kParticleGravity = 0.02f;
    p.accel_y -= es.param(Param::UseGravity) * kParticleGravity;

    // ParticleResistance is particle.fx's DragEnabled (exe 0x0066336f), and dragCoeff is (k,
    // 1/k, 1/k^2) (Moho 0x1008cb46).
    if (es.flag(Param::ParticleResistance))
        p.resistance = std::max(sample(Curve::Resistance), 0.0f);

    p.size_start = sample(Curve::BeginSize) * scale;
    p.size_end = sample(Curve::EndSize) * scale;

    // AlignToBone (Moho 0x10243224) takes the bone's forward axis instead: a flat quad is
    // turned to it, any other quad is drawn along it and stays where it was born.
    constexpr f32 kDegreesToRadians = 0.01745329251994329577f;
    if (es.flag(Param::AlignToBone)) {
        const auto* forward = basis.data() + 6;
        if (es.flag(Param::Flat)) {
            p.rotation = std::atan2(-forward[0], forward[2]);
        } else {
            p.vel_x = forward[0];
            p.vel_y = forward[1];
            p.vel_z = forward[2];
            p.still = !es.flag(Param::AlignRotation);
        }
    } else {
        p.rotation = sample(Curve::Rotation) * kDegreesToRadians;
    }
    p.rotation_rate = sample(Curve::RotationRate) * kDegreesToRadians;

    p.lifetime = sample(Curve::Lifetime);

    p.frame_rate = sample(Curve::FrameRate);
    const f32 texture_selection = sample(Curve::TextureSelection);
    p.texture_strip = static_cast<u32>(
        std::max(0.0f, std::floor(texture_selection)));
    p.ramp_selection = sample(Curve::RampSelection);

    const f32 age = static_cast<f32>(es.clock - birth);
    if (!(age < p.lifetime)) return; // over before this frame
    if (running_total >= MAX_PARTICLES) {
        // The particle is lost, not owed: a debt paid out later is a burst nobody authored.
        ++dropped_particles_;
        say_limit_once(said_cap_, "Particles", MAX_PARTICLES);
        return;
    }
    ++running_total;
    p.birth = birth;
    add_particle(es, p);
}

void ParticleSystem::add_particle(EmitterState& es, const Particle& p) {
    es.particles.push_back(p);
    es.next_end = std::min(es.next_end, p.birth + p.lifetime);
}

/// Take out the particles whose time is up. Until the first one's is, there is nothing to look
/// at.
void ParticleSystem::drop_ended(EmitterState& es, f64 now) {
    if (now < es.next_end) return;
    es.next_end = std::numeric_limits<f64>::infinity();
    std::erase_if(es.particles, [&](const Particle& p) {
        const f64 end = p.birth + p.lifetime;
        if (now >= end) return true;
        es.next_end = std::min(es.next_end, end);
        return false;
    });
}

// -- A frame --

void ParticleSystem::update(f32 dt, sim::IEffectRegistry* effects) {
    const f32 ticks = dt * kTicksPerSecond;
    u32 running_total = particle_count(); // compute once, not per-emitter
    const bool seen = seen_ && seen_->changes == sim::IEffect::changes();
    for (auto& es : emitters_) {
        drop_ended(es, es.clock + ticks);
        const bool was_active = es.active;
        run_emitter(es, ticks, running_total);
        if (was_active && !es.active && effects) {
            // The effect ends too, or it would come back with the next frame.
            if (auto* fx = effects->find(es.effect_id)) fx->mark_destroyed();
        }
    }

    // Those that are over and have nothing left.
    emitters_.erase(std::remove_if(emitters_.begin(), emitters_.end(),
                                   emitter_is_spent),
                    emitters_.end());

    for (auto& light : light_particles_) {
        light.age += dt;
        if (light.age >= light.lifetime && effects) {
            if (auto* fx = effects->find(light.effect_id))
                fx->mark_destroyed();
        }
    }
    light_particles_.erase(
        std::remove_if(light_particles_.begin(), light_particles_.end(),
                       [](const LightParticleState& light) {
                           return light.age >= light.lifetime;
                       }),
        light_particles_.end());
    // The effects that ended here are known to be over already.
    if (seen) seen_->changes = sim::IEffect::changes();
}

// -- What is drawn --

// The technique, as the engine names it (exe 0x006632c0): AlignRotation, then Flat, then
// AlignToBone.
static const char* technique_of(const EmitterState& es) {
    using Param = sim::EmitterParam;
    return es.flag(Param::AlignRotation) ? "TRampAlign"
           : es.flag(Param::Flat)        ? "TRampFlat"
           : es.flag(Param::AlignToBone) ? "TRampAlignToBone"
                                         : "TRamp";
}

static ParticleFacing facing_of(const EmitterState& es) {
    using Param = sim::EmitterParam;
    return es.flag(Param::AlignRotation) ? ParticleFacing_Aligned
           : es.flag(Param::Flat)        ? ParticleFacing_Flat
           : es.flag(Param::AlignToBone) ? ParticleFacing_Aligned
                                         : ParticleFacing_Camera;
}

ParticleBatch* ParticleSystem::batch_of(const EmitterState& es) {
    using Param = sim::EmitterParam;
    const f32 sort_order = es.param(Param::SortOrder);
    const f32 order = std::isnan(sort_order) ? 0.0f : sort_order;
    if (const auto& bp = *es.blueprint; bp.bp_class == EmitterClass::Trail)
        return &ribbon_batches_[{order, false, bp.blendmode, bp.repeat_texture_path,
                                 bp.ramp_texture_path, "TPolyTrail"}];
    return &batches_[{order, es.flag(Param::ParticleResistance),
                      static_cast<u32>(std::max(es.param(Param::BlendMode), 0.0f)),
                      es.blueprint->texture_path, es.blueprint->ramp_texture_path,
                      technique_of(es)}];
}

void ParticleSystem::add_instances(const EmitterState& es, const Frustum* frustum) {
    // Left out only when neither it nor anything it has thrown can be on screen. Some particles
    // are hundreds of ogrids from their origin.
    const bool place_seen = !frustum || frustum->is_sphere_visible(es.origin_x, es.origin_y,
                                                                es.origin_z, 0.0f);
    f32 farthest_sq = 0.0f, largest = 0.0f;
    const u32 first = instance_count_;
    using Param = sim::EmitterParam;
    const auto count = [&es](Param param) {
        return static_cast<u32>(std::max(es.param(param), 0.0f));
    };
    u32 frame_count = count(Param::FrameCount);
    u32 strip_count = count(Param::TextureStripCount);
    f32 frame_w = (frame_count > 0) ? (1.0f / static_cast<f32>(frame_count)) : 1.0f;
    f32 frame_h = (strip_count > 0) ? (1.0f / static_cast<f32>(strip_count)) : 1.0f;

    const ParticleFacing facing = facing_of(es);

    for (const auto& p : es.particles) {
        const f32 age = static_cast<f32>(es.clock - p.birth);
        const auto now = particle_at(p, age);
        ParticleInstance inst{};
        inst.pos_x = now.x;
        inst.pos_y = now.y;
        inst.pos_z = now.z;
        if (!place_seen) {
            const f32 dx = now.x - es.origin_x, dy = now.y - es.origin_y, dz = now.z - es.origin_z;
            farthest_sq = std::max(farthest_sq, dx * dx + dy * dy + dz * dz);
            largest = std::max({largest, p.size_start, p.size_end});
        }

        // The size at this age.
        f32 life_frac = (p.lifetime > 0) ? (age / p.lifetime) : 0.0f;
        life_frac = std::clamp(life_frac, 0.0f, 1.0f);

        // One without a size has none.
        inst.size = p.size_start + (p.size_end - p.size_start) * life_frac;

        inst.rotation = p.rotation + p.rotation_rate * age;
        inst.life_fraction = life_frac;
        inst.ramp_selection = p.ramp_selection;
        inst.facing = static_cast<f32>(facing);
        if (facing == ParticleFacing_Aligned) {
            const auto axis = [&](f32 vel, f32 accel) {
                return velocity_at(vel, accel, p.resistance, age, now.kept);
            };
            inst.axis_x = axis(p.vel_x, p.accel_x);
            inst.axis_y = axis(p.vel_y, p.accel_y);
            inst.axis_z = axis(p.vel_z, p.accel_z);
        }

        // The picture of an animation.
        u32 frame = 0;
        if (p.frame_rate > 0 && frame_count > 1) {
            frame = static_cast<u32>(age * p.frame_rate) % frame_count;
        }
        const u32 strip = std::min(
            p.texture_strip, std::max(strip_count, 1u) - 1u);
        inst.uv_x = static_cast<f32>(frame) * frame_w;
        inst.uv_y = static_cast<f32>(strip) * frame_h;
        inst.uv_w = frame_w;
        inst.uv_h = frame_h;

        instances_[instance_count_++] = inst;
    }
    // The quad's corner is sqrt(2) half-extents from its centre.
    if (!place_seen && !frustum->is_sphere_visible(es.origin_x, es.origin_y, es.origin_z,
                                                std::sqrt(farthest_sq) + largest * 1.41421356f))
        instance_count_ = first;
}

// A trail is one band and not many particles: two corners at each point of its way. Its width
// is turned to the camera by the shader, as in TrailVS.
void ParticleSystem::add_ribbon(const EmitterState& es, u32 batch_offset) {
    const auto& points = es.trail_points;
    const auto& bp = *es.blueprint;
    const f32 lifetime = std::max(bp.trail_length, 1.0e-6f);
    // The strips of a batch are one strip: the last corner of the one before and the first of
    // this one, twice each, make triangles without area, and those have no pixels.
    const size_t before = trail_vertices_.size();
    const bool joined = before > batch_offset;
    if (joined) {
        trail_vertices_.push_back(trail_vertices_.back());
        trail_vertices_.emplace_back();
    }
    for (size_t i = 0; i < points.size(); ++i) {
        const auto& point = points[i];
        const auto& previous = points[i == 0 ? i : i - 1];
        const auto& next = points[i + 1 < points.size() ? i + 1 : i];
        f32 dx = next.x - previous.x;
        f32 dy = next.y - previous.y;
        f32 dz = next.z - previous.z;
        const f32 direction_length = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (direction_length > 1.0e-6f) {
            dx /= direction_length;
            dy /= direction_length;
            dz /= direction_length;
        }
        const f32 age = std::clamp((presentation_tick_ - point.presentation_tick) / lifetime,
                                   0.0f, 1.0f);
        for (u32 side = 0; side < 2; ++side)
            trail_vertices_.push_back({point.x, point.y, point.z, dx, dy, dz, age,
                                       point.repeat_v, bp.trail_size, static_cast<f32>(side)});
    }
    if (joined) trail_vertices_[before + 1] = trail_vertices_[before + 2];
}

std::span<const ParticleInstance>
ParticleSystem::build_instances(f32 /*cam_x*/, f32 /*cam_y*/, f32 /*cam_z*/,
                               const Frustum* frustum, std::span<ParticleInstance> room) {
    if (const size_t most = particle_count(); room.size() >= most) {
        instances_ = room;
    } else {
        if (own_room_.size() < most) own_room_.resize(most);
        instances_ = own_room_;
    }
    instance_count_ = 0;
    instance_groups_.clear();
    trail_vertices_.clear();
    trail_groups_.clear();

    // The batches go in the order of their keys, SortOrder first (exe 0x0049bcc2), lowest
    // first, so a later one lies on top. A fight has thousands of emitters and some dozens of
    // keys.
    for (auto* batches : {&batches_, &ribbon_batches_})
        for (auto& [key, batch] : *batches) {
            batch.emitters.clear();
            batch.lights.clear();
        }
    for (auto& es : emitters_) {
        if (!es.visible || !es.blueprint) continue;
        if (es.blueprint->bp_class == EmitterClass::Trail ? es.trail_points.size() < 2
                                                          : es.particles.empty())
            continue;
        if (!es.batch) es.batch = batch_of(es);
        es.batch->emitters.push_back(&es);
    }
    // A light is a particle among the others (exe 0x00672030, 0x0049b4b6): without an order or
    // drag, and added. What has either, or a later blend mode, lies on top of it.
    constexpr const char* kLight = "TLight";
    for (auto& light : light_particles_) {
        if (!light.visible) continue;
        if (!light.batch)
            light.batch = &batches_[{0.0f, false, ParticleBlend_Add, light.texture_path,
                                     light.ramp_texture_path, kLight}];
        light.batch->lights.push_back(&light);
    }
    const auto below_water = [](f32 sort_order) { return sort_order < kParticleWaterSurface; };

    for (const auto& [key, batch] : batches_) {
        const u32 group_offset = instance_count_;
        for (const EmitterState* emitter : batch.emitters) add_instances(*emitter, frustum);
        for (const LightParticleState* light : batch.lights) add_light(*light);
        const u32 count = instance_count_ - group_offset;
        if (count == 0) continue; // all of it out of view
        InstanceGroup group;
        group.texture_path = key.texture_path;
        group.ramp_texture_path = key.ramp_texture_path;
        group.blendmode = key.blendmode;
        group.instance_offset = group_offset;
        group.instance_count = count;
        group.below_water = below_water(key.sort_order);
        group.depth_test = key.technique != kLight;
        instance_groups_.push_back(std::move(group));
    }

    for (const auto& [key, batch] : ribbon_batches_) {
        const u32 group_offset = static_cast<u32>(trail_vertices_.size());
        for (const EmitterState* emitter : batch.emitters) add_ribbon(*emitter, group_offset);
        const u32 count = static_cast<u32>(trail_vertices_.size()) - group_offset;
        if (count == 0) continue;
        trail_groups_.push_back({key.texture_path, key.ramp_texture_path, key.blendmode,
                                 group_offset, count, below_water(key.sort_order)});
    }

    return instances_.first(instance_count_);
}

// A light is one quad flat on the ground, added, without a depth test (particle.fx, TLight),
// with the script's own textures and time.
void ParticleSystem::add_light(const LightParticleState& light) {
    ParticleInstance inst{};
    inst.pos_x = light.origin_x;
    inst.pos_y = light.origin_y;
    inst.pos_z = light.origin_z;
    inst.size = light.size;
    inst.life_fraction = std::clamp(light.age / std::max(light.lifetime, 1.0e-6f), 0.0f, 1.0f);
    inst.ramp_selection = 0.0f;
    inst.facing = static_cast<f32>(ParticleFacing_Flat);
    inst.uv_w = 1.0f;
    inst.uv_h = 1.0f;
    instances_[instance_count_++] = inst;
}

// -- How many there are --

u32 ParticleSystem::particle_count() const {
    u32 total = 0;
    for (const auto& es : emitters_) {
        total += static_cast<u32>(es.particles.size());
    }
    total += static_cast<u32>(light_particles_.size());
    return total;
}

u32 ParticleSystem::active_emitter_count() const {
    return static_cast<u32>(std::count_if(
        emitters_.begin(), emitters_.end(),
        [](const EmitterState& emitter) { return emitter.active; }));
}

u32 ParticleSystem::visible_emitter_count() const {
    return static_cast<u32>(std::count_if(
        emitters_.begin(), emitters_.end(),
        [](const EmitterState& emitter) { return emitter.visible; }));
}

u32 ParticleSystem::visible_trail_count() const {
    return static_cast<u32>(std::count_if(
        emitters_.begin(), emitters_.end(), [](const EmitterState& emitter) {
            return emitter.visible && emitter.blueprint &&
                   emitter.blueprint->bp_class == EmitterClass::Trail;
        }));
}

u32 ParticleSystem::visible_light_particle_count() const {
    return static_cast<u32>(std::count_if(
        light_particles_.begin(), light_particles_.end(),
        [](const LightParticleState& light) { return light.visible; }));
}

// -- For the tests --

void ParticleSystem::seed_emitter_for_test(const EmitterBlueprintData* bp,
                                           f32 x, f32 y, f32 z,
                                           u32 effect_id) {
    EmitterState es;
    es.blueprint = bp;
    if (bp) es.params = bp->params();
    es.effect_id = effect_id;
    es.origin_x = x;
    es.origin_y = y;
    es.origin_z = z;
    if (bp && bp->bp_class == EmitterClass::Trail) {
        sample_trail(es, x, y, z, presentation_tick_);
    } else {
        // With one particle, so that there is something to draw.
        Particle p;
        p.pos_x = x;
        p.pos_y = y;
        p.pos_z = z;
        p.lifetime = 2.0f * kTicksPerSecond;
        add_particle(es, p);
    }
    emitters_.push_back(std::move(es));
}

void ParticleSystem::seed_light_for_test(f32 x, f32 y, f32 z, f32 size,
                                         f32 duration_ticks,
                                         const std::string& glow_texture,
                                         const std::string& ramp_texture) {
    LightParticleState light;
    light.origin_x = x;
    light.origin_y = y;
    light.origin_z = z;
    light.size = size;
    light.lifetime = duration_ticks * 0.1f;
    light.texture_path = particle_texture_path(glow_texture);
    light.ramp_texture_path = particle_texture_path(ramp_texture);
    light_particles_.push_back(std::move(light));
}

void ParticleSystem::sample_trail_for_test(u32 effect_id, f32 x, f32 y, f32 z,
                                           f32 presentation_tick) {
    presentation_tick_ = presentation_tick;
    for (auto& es : emitters_) {
        if (es.effect_id != effect_id) continue;
        sample_trail(es, x, y, z, presentation_tick);
        prune_trail(es, presentation_tick);
        return;
    }
}

} // namespace osc::renderer
