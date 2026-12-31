#pragma once

#include "core/types.hpp"
#include "picture/picture.hpp"
#include "renderer/emitter_blueprint.hpp"
#include "renderer/emitter_view.hpp"
#include "renderer/frustum.hpp"

#include <array>
#include <compare>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace osc::map {
class Terrain;
} // namespace osc::map

namespace osc::renderer {

class RenderTransformInterpolator;

struct EffectSubmissionCount {
    u32 matched = 0;
    u32 submitted = 0;
    u32 hidden = 0;
};

struct EffectSubmissionCensus {
    EffectSubmissionCount billboard;
    EffectSubmissionCount trail;
    EffectSubmissionCount light;
};

/// A particle, as it was born. Where it is by now follows from its age and is worked out when
/// it is drawn (particle_at). All speeds and times are in ticks, as in the blueprints and in
/// particle.fx.
struct Particle {
    f64 birth = 0;                             // on the emitter's clock, ticks
    f32 pos_x = 0, pos_y = 0, pos_z = 0;       // ogrids
    f32 vel_x = 0, vel_y = 0, vel_z = 0;       // ogrids/tick
    f32 accel_x = 0, accel_y = 0, accel_z = 0; // ogrids/tick^2
    f32 resistance = 0;     // drag per tick; 0 = none
    f32 size_start = 1.0f;
    f32 size_end = 1.0f;
    f32 rotation = 0;       // radians
    f32 rotation_rate = 0;  // radians/tick
    f32 lifetime = 1.0f;    // ticks
    f32 frame_rate = 0;     // texture animation frames/tick
    u32 texture_strip = 0;  // selected row in the particle texture
    f32 ramp_selection = 0; // normalized row in the lifetime ramp texture
    bool still = false;     // AlignToBone: vel_* only says which way it points
};

/// A point of a trail. Its time is that of the match, tick and part of a tick, and only for
/// drawing.
struct TrailPoint {
    f32 x = 0, y = 0, z = 0;
    f32 presentation_tick = 0;
    f32 repeat_v = 0; // cumulative strip distance * TextureRepeatRate
};

struct ParticleBatch;

/// A running emitter.
struct EmitterState {
    const EmitterBlueprintData* blueprint = nullptr;
    // The blueprint's parameter block with whatever ScaleEmitter, SetEmitterParam and
    // SetEmitterCurveParam replaced in it.
    sim::EmitterParams params{};
    std::vector<std::pair<sim::EmitterCurveId, EmitterCurve>> replaced_curves;
    u32 param_revision = 0; // Effect::revision already copied

    f32 param(sim::EmitterParam p) const {
        return params[static_cast<size_t>(p)];
    }
    bool flag(sim::EmitterParam p) const { return param(p) > 0.0f; }
    const EmitterCurve& curve(sim::EmitterCurveId id) const {
        for (const auto& [replaced, value] : replaced_curves)
            if (replaced == id) return value;
        return blueprint->curve(id);
    }
    u32 effect_id = 0;
    std::shared_ptr<const picture::Effect> effect; ///< as it is now; null when it is over
    u32 entity_id = 0;
    u32 target_entity_id = 0;
    i32 army = -1;

    // The emitter runs once per tick, as the engine's OnTick does: it decides how many
    // particles that tick throws, and InterpolateEmission says whether they are born together
    // or spread over it. `clock` is presentation time in ticks since creation; `next_tick` is
    // the first tick not run yet.
    f64 clock = 0;
    f64 next_tick = 0;
    f32 emit_remainder = 0; // particles owed, below one
    struct Births {
        f64 tick = 0;       // when the tick began, on `clock`
        f32 time = 0;       // the emitter's own TICKCOUNT then
        u32 count = 0;
        u32 born = 0;
        bool spread = false;
    } births;
    // Where the emitter was at each tick it skipped for being out of view, oldest first; the
    // catch-up throws particles from there.
    std::vector<std::array<f32, 3>> skipped;
    u32 skipped_ticks = 0;
    // The previous frame, for what was born between it and this one.
    std::array<f32, 3> last_origin{};
    std::array<f32, 9> last_basis{};
    f64 last_clock = -1;

    f32 origin_x = 0, origin_y = 0, origin_z = 0; // world position
    // Only the turn, column by column. The place goes by it also without LocalVelocity,
    // LocalAcceleration and AlignToBone.
    std::array<f32, 9> position_basis{1, 0, 0, 0, 1, 0, 0, 0, 1};
    bool active = true;
    bool visible = true;
    ParticleBatch* batch = nullptr; // null until it is drawn, and after its parameters changed

    std::vector<Particle> particles;
    f64 next_end = std::numeric_limits<f64>::infinity(); // when the first of them is over
    std::vector<TrailPoint> trail_points;
};

/// A light from CreateLightParticle: one quad flat on the ground, with its texture and its
/// ramp, for so many ticks.
struct LightParticleState {
    u32 effect_id = 0;
    u32 entity_id = 0;
    u32 target_entity_id = 0;
    i32 army = -1;
    f32 origin_x = 0, origin_y = 0, origin_z = 0;
    f32 size = 1.0f;
    f32 age = 0.0f;
    f32 lifetime = 0.1f;
    bool visible = true;
    std::string texture_path;
    std::string ramp_texture_path;
    ParticleBatch* batch = nullptr; // null until it is drawn
};

/// What the card gets for a particle, in the order of the shader's inputs.
struct ParticleInstance {
    f32 pos_x, pos_y, pos_z;   // world position
    f32 size;                   // current billboard half-extent
    f32 rotation;               // billboard rotation (radians)
    f32 life_fraction;          // age / lifetime, ramp texture U coordinate
    f32 ramp_selection;         // authored ramp texture V coordinate
    f32 facing;                 // ParticleFacing
    f32 uv_x, uv_y;            // texture frame offset
    f32 uv_w, uv_h;            // texture frame size
    f32 axis_x, axis_y, axis_z; // what an Aligned quad points along
};

/// Which way a quad faces: particle.fx WorldVS(inFlat false/true) and WorldVSAlign.
enum ParticleFacing : u32 {
    ParticleFacing_Camera = 0,  // TRamp
    ParticleFacing_Flat = 1,    // TRampFlat, TLight
    ParticleFacing_Aligned = 2, // TRampAlign, TRampAlignToBone
};

/// A draw call: particles that follow each other in the list of build_instances() and look
/// alike.
struct InstanceGroup {
    std::string texture_path;   // VFS path of the main texture
    std::string ramp_texture_path; // lifetime colour/opacity ramp
    u32 blendmode = 0;          // ParticleBlendMode (from the emitter blueprint)
    u32 instance_offset = 0;    // first instance index
    u32 instance_count = 0;     // number of instances in this run
    bool depth_test = true;      // TLight disables depth; TRamp enables it
    bool below_water = false;    // drawn before the water surface
};

/// What the engine draws in one go, whichever emitters threw it: the key of its map of batches,
/// in the order of its comparison (exe 0x00498db0). There one more number, not identified,
/// follows the blend mode, and the addresses of the textures decide where their names do here.
/// The ribbons have a map of their own with the same key but for the drag (0x00499040).
struct ParticleBatchKey {
    f32 sort_order = 0;
    bool drag = false;
    u32 blendmode = 0;
    std::string texture_path;
    std::string ramp_texture_path;
    std::string technique;
    auto operator<=>(const ParticleBatchKey&) const = default;
};
struct ParticleBatch { // in this frame, each in creation order
    std::vector<const EmitterState*> emitters;
    std::vector<const LightParticleState*> lights;
};

/// A corner of a trail, two (side 0 and 1) for each point. The shader does as TrailVS: the
/// width is turned to the camera, RepeatTexture goes by (side, repeat_v) and RampTexture by
/// (age_fraction, side).
struct TrailVertex {
    f32 pos_x, pos_y, pos_z;
    f32 dir_x, dir_y, dir_z;
    f32 age_fraction;
    f32 repeat_v;
    f32 half_width;
    f32 side;
};

struct TrailGroup {
    std::string repeat_texture_path;
    std::string ramp_texture_path;
    u32 blendmode = 0;
    u32 vertex_offset = 0;
    u32 vertex_count = 0;
    bool below_water = false;
};

/// All effects of the scene. Each frame: sync_effects(), update(), build_instances(). Nothing
/// here changes the match.
class ParticleSystem {
public:
    /// What the scripts have made, ended and moved.
    /// `sight` is null where no fog hides anything.
    void sync_effects(const picture::Picture& picture, EmitterBlueprintCache& bp_cache, struct lua_State* L,
                      const RenderTransformInterpolator& transforms, f32 presentation_tick = 0.0f,
                      const picture::Sight* sight = nullptr);

    /// For particles that go by the water or the ground. Null without a map.
    void set_ground(const map::Terrain* ground) { terrain_ = ground; }

    /// The camera this frame, before sync_effects(). Without one every emitter counts as seen.
    void set_view(const std::optional<EmitterView>& view) { view_ = view; }

    /// Throws new particles and takes away old ones. An emitter ends here for the picture alone.
    /// Its effect stays until the simulation ends it: the scripts hold it in their tables, and
    /// what is in those must not go by where the camera looks.
    void update(f32 dt);

    /// After update(). What an emitter has thrown is drawn wherever the emitter is by now, also
    /// beyond the edge of the map. They go into `room` when they fit, the buffer the GPU reads
    /// for one: a large fight has five megabytes of them in every frame. Nothing is read back
    /// from there.
    std::span<const ParticleInstance> build_instances(
        f32 cam_x, f32 cam_y, f32 cam_z,
        const Frustum* frustum = nullptr, std::span<ParticleInstance> room = {});

    /// The draw calls of the last build_instances(), in their order: one for each
    /// ParticleBatchKey that has something to show.
    const std::vector<InstanceGroup>& instance_groups() const {
        return instance_groups_;
    }

    const std::vector<TrailVertex>& trail_vertices() const {
        return trail_vertices_;
    }
    const std::vector<TrailGroup>& trail_groups() const {
        return trail_groups_;
    }

    u32 emitter_count() const { return static_cast<u32>(emitters_.size()); }
    u32 active_emitter_count() const;
    u32 visible_emitter_count() const;
    u32 visible_trail_count() const;
    u32 visible_light_particle_count() const;
    u32 light_particle_count() const {
        return static_cast<u32>(light_particles_.size());
    }
    u32 particle_count() const;
    /// Particles never thrown because MAX_PARTICLES were alive already.
    u64 dropped_particles() const { return dropped_particles_; }
    const EffectSubmissionCensus& effect_submission_census() const {
        return effect_submission_census_;
    }

    /// When the scene ends.
    void clear() {
        emitters_.clear();
        seen_.reset();
        newest_effect_ = 0;
        batches_.clear();
        ribbon_batches_.clear();
        light_particles_.clear();
        instances_ = {};
        instance_count_ = 0;
        instance_groups_.clear();
        trail_vertices_.clear();
        trail_groups_.clear();
        view_.reset();
        terrain_ = nullptr;
    }

    /// For tests: an emitter without a match. `effect_id` is its effect, 0 for none.
    void seed_emitter_for_test(const EmitterBlueprintData* bp,
                               f32 x, f32 y, f32 z, u32 effect_id = 0);

    /// For tests: a light.
    void seed_light_for_test(f32 x, f32 y, f32 z, f32 size,
                             f32 duration_ticks,
                             const std::string& glow_texture,
                             const std::string& ramp_texture);

    /// For tests: a point of a trail, which otherwise comes from sync_effects().
    void sample_trail_for_test(u32 effect_id, f32 x, f32 y, f32 z,
                               f32 presentation_tick);

    /// The engine's 400 buffers (exe 0x0049940d) of 200 particles (0x00499455). Beyond them
    /// what is thrown last is lost. It gives each batch of one picture its own buffers and so
    /// runs out a little sooner than we do.
    static constexpr u32 MAX_PARTICLES = 400 * 200;

private:
    void run_emitter(EmitterState& es, f32 ticks, u32& running_total);
    void begin_births(EmitterState& es, f64 tick, f32 time);
    void bear_particles(EmitterState& es, u32& running_total,
                        const std::array<f32, 3>* older = nullptr,
                        const std::array<f32, 3>* newer = nullptr);
    void spawn_particle(EmitterState& es, f64 birth, f32 time,
                        const std::array<f32, 3>& origin,
                        const std::array<f32, 9>& basis, u32& running_total);
    static void add_particle(EmitterState& es, const Particle& p);
    static void drop_ended(EmitterState& es, f64 now);
    ParticleBatch* batch_of(const EmitterState& es);
    /// `each_in_sight`: without those of its particles that are not in the picture. For what
    /// bends the scene, because one of them is enough to have the scene copied.
    void add_instances(const EmitterState& es, const Frustum* frustum, bool each_in_sight);
    void add_ribbon(const EmitterState& es, u32 batch_offset);
    void add_light(const LightParticleState& light);
    bool within_lod(const EmitterState& es) const;
    bool in_view(const EmitterState& es) const;
    static void sample_trail(EmitterState& es, f32 x, f32 y, f32 z,
                             f32 presentation_tick);
    void prune_trail(EmitterState& es, f32 presentation_tick);

    /// What sync_effects() looked at last: while it is the same, an emitter on no entity, and
    /// one that is over, is as it was.
    struct Seen {
        picture::Picture::Match match;
        u32 tick = 0;
        i32 viewer = -1;
        bool fog = false;
        std::shared_ptr<const picture::Effects> effects;
        bool operator==(const Seen&) const = default;
    };
    std::optional<Seen> seen_;
    u32 newest_effect_ = 0; // up to this id every effect has had its emitter or light
    std::vector<EmitterState> emitters_;
    std::vector<LightParticleState> light_particles_;
    std::map<ParticleBatchKey, ParticleBatch> batches_;
    std::map<ParticleBatchKey, ParticleBatch> ribbon_batches_;
    std::vector<ParticleInstance> own_room_; // for a caller who brought none
    std::span<ParticleInstance> instances_;  // where those of the last build are
    u32 instance_count_ = 0;                 // how many of it are written
    std::vector<InstanceGroup> instance_groups_;
    std::vector<TrailVertex> trail_vertices_;
    std::vector<TrailGroup> trail_groups_;
    EffectSubmissionCensus effect_submission_census_{};
    f32 presentation_tick_ = 0.0f;
    std::optional<EmitterView> view_;
    const map::Terrain* terrain_ = nullptr; // for the water line
    u64 dropped_particles_ = 0;
    bool said_cap_ = false; // the log has it once
};

} // namespace osc::renderer
