#pragma once

#include "core/types.hpp"
#include "sim/emitter_params.hpp"

#include <string>
#include <array>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct lua_State;

namespace osc::renderer {

/// `Blendmode` and `BlendMode`: which technique of particle.fx is used (exe 0x0049a734). What
/// each does to the picture is in particle_fx_pipeline().
enum ParticleBlendMode : u32 {
    ParticleBlend_AlphaBlend      = 0, // _ALPHABLEND         640 + 17
    ParticleBlend_ModulateInverse = 1, // _MODULATEINVERSE    162 + 13, darkens
    ParticleBlend_Modulate2xInv   = 2, // _MODULATE2XINVERSE  14
    ParticleBlend_Add             = 3, // _ADD                1579 + 151
    ParticleBlend_PremodAlpha     = 4, // _PREMODALPHA        21 + 3
    ParticleBlend_Refract         = 5, // _REFRACT            21 + 0, bends what is behind it
};

/// A point of a curve: time (x), value (y), and how far it may vary (z), as y + z * (random -
/// 0.5).
struct CurveKey {
    f32 x = 0; // time along curve
    f32 y = 0; // value at this point
    f32 z = 0; // full random range centered on y
};

/// 0 to 1, of the effects' own stream: the C library's is anybody's.
f32 random_fraction();

/// A curve of a blueprint.
struct EmitterCurve {
    f32 x_range = 0;              // total time range
    std::vector<CurveKey> keys;

    /// The value at t, between two points on a line, without chance.
    f32 sample(f32 t) const;

    /// With chance: y + z * random(-0.5, +0.5).
    f32 sample_random(f32 t) const;

    /// The same course from 0 to this end (exe 0x0051bb90).
    EmitterCurve lasting(f32 ticks) const;
};

/// Which of the three functions the file calls. Each kind is drawn by a shader of its own:
/// billboards (TRamp), trails (TPolyTrail) and beams (TBeam).
enum class EmitterClass : u8 {
    Billboard = 0, // `EmitterBlueprint { ... }`        — TRamp family
    Trail     = 1, // `TrailEmitterBlueprint { ... }`   — TPolyTrail family
    Beam      = 2, // `BeamBlueprint { ... }`           — TBeam family
};

/// A blueprint of an effect.
struct EmitterBlueprintData {
    std::string blueprint_id;
    EmitterClass bp_class = EmitterClass::Billboard; // which Lua class produced this
    f32 lifetime = 1.0f;
    f32 repeattime = 1.0f;
    u32 texture_frame_count = 1;
    u32 texture_strip_count = 1;
    u32 blendmode = 0;           // ParticleBlendMode (0=AlphaBlend, 3=Add; see enum)
    f32 lod_cutoff = 100.0f;     // view width in ogrids; <= 0 = none
    f32 sort_order = 0;

    // For trails.
    f32 trail_length = 0.0f;       // presentation ticks retained by the strip
    f32 trail_size = 0.0f;         // ribbon half-width
    f32 texture_repeat_rate = 1.0f;
    std::string repeat_texture_path;

    // For beams, with the original's defaults (Moho 0x100fd0a0).
    f32 beam_thickness = 1.0f; // WORLD half-width
    f32 beam_length = 10.0f;
    f32 beam_repeat_rate = 0.0f;
    f32 beam_u_shift = 0.0f, beam_v_shift = 0.0f;
    std::array<f32, 4> beam_start_color{1, 1, 1, 0};
    std::array<f32, 4> beam_end_color{1, 1, 1, 0};
    u32 beam_blend = 3;

    bool local_velocity = false;
    bool local_acceleration = false;
    bool gravity = false;
    bool particle_resistance = false; // drag on; its strength is `resistance`
    bool align_rotation = false;
    bool align_to_bone = false;
    bool flat = false;
    bool emit_if_visible = true;
    bool catchup_emit = true;    // no reader in the engine either
    bool create_if_visible = false;
    bool snap_to_waterline = false;
    bool only_emit_on_water = false;
    bool interpolate_emission = true;
    /// LowFidelity, MedFidelity, HighFidelity: whether there is such an effect at graphics_Fidelity
    /// 0, 1 and 2.
    std::array<bool, 3> at_fidelity{true, true, true};

    std::string texture_path;
    std::string ramp_texture_path;

    // Curves over the life of the emitter
    EmitterCurve emit_rate;
    EmitterCurve x_direction, y_direction, z_direction;
    EmitterCurve velocity;
    EmitterCurve x_accel, y_accel, z_accel;
    EmitterCurve resistance; // drag per tick, used when particle_resistance
    EmitterCurve x_pos, y_pos, z_pos;

    // Curves over the life of a particle
    EmitterCurve lifetime_curve; // particle lifetime
    EmitterCurve start_size, end_size, size_curve;
    EmitterCurve initial_rotation, rotation_rate;
    EmitterCurve frame_rate;
    EmitterCurve texture_selection, ramp_selection;

    /// The curve a script names in SetEmitterCurveParam.
    const EmitterCurve& curve(sim::EmitterCurveId id) const;
    /// The parameters of a new emitter, before a script changes any (Moho 0x10241700).
    sim::EmitterParams params() const;
};

/// Blueprints of effects, by their path.
class EmitterBlueprintCache {
public:
    /// Loads it if it is not there yet. Null for a file that is not there or makes no emitter;
    /// that is remembered too, so a script that names one costs one warning and not a file read
    /// every frame.
    const EmitterBlueprintData* get(const std::string& bp_path, lua_State* L);

    void clear() {
        cache_.clear();
        invalid_.clear();
    }

private:
    static EmitterBlueprintData parse_from_lua(lua_State* L, int table_idx);
    static EmitterCurve parse_curve(lua_State* L, int table_idx, const char* field_name);

    std::unordered_map<std::string, EmitterBlueprintData> cache_;
    std::unordered_set<std::string> invalid_;
};

/// The match's own, which it asks when an emitter ends (emitter_lifetime_seconds) and whether there is
/// such a blueprint. The renderer has another, for it draws while the match is calculated. Until
/// release_match().
EmitterBlueprintCache& match_emitter_blueprints();

/// After how many seconds an emitter ends by itself; below 0 means never. The blueprint's
/// Lifetime is in ticks (Moho 0x10241700, 0x10241fd0). Both sides have to use this one.
inline f32 emitter_lifetime_seconds(const EmitterBlueprintData& bp) {
    return bp.lifetime < 0.0f ? -1.0f : bp.lifetime * 0.1f;
}

} // namespace osc::renderer
