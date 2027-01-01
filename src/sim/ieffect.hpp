#pragma once

#include "core/types.hpp"
#include "sim/emitter_params.hpp"

#include <array>
#include <memory>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace osc::sim {

enum class EffectType : u8 {
    EMITTER_AT_ENTITY,   // CreateEmitterAtEntity (stays at the place, on no entity)
    EMITTER_AT_BONE,     // CreateEmitterAtBone (the same, turned as the bone was)
    ATTACHED_EMITTER,    // CreateAttachedEmitter / CreateEmitterOnEntity (follows it)
    BEAM_EMITTER,        // CreateBeamEmitter (unattached beam visual)
    ATTACHED_BEAM,       // CreateAttachedBeam (fixed-length beam on entity)
    BEAM_ENTITY_TO_ENTITY, // AttachBeamEntityToEntity / CreateBeamEntityToEntity
    LIGHT_PARTICLE,      // CreateLightParticle / CreateLightParticleIntel
    DECAL,               // CreateDecal
    SPLAT,               // CreateSplat
    TRAIL_EMITTER,       // CreateTrail (bone-attached trail, TrailEmitter bp)
};

/// What Create*Emitter, beams, decals and lights return to a script. Lua holds its address.
class IEffect {
public:
    /// `changes` goes up whenever something is set here that is seen: IEffectRegistry::changes().
    explicit IEffect(u64& changes) : changes_(&changes) {}

    u32 id() const { return id_; }
    void set_id(u32 i) { id_ = i; }

    EffectType type() const { return type_; }
    void set_type(EffectType t) { type_ = t; }

    const std::string& blueprint_path() const { return blueprint_path_; }
    void set_blueprint_path(const std::string& p) { blueprint_path_ = p; }

    u32 entity_id() const { return entity_id_; }
    void set_entity_id(u32 id) { entity_id_ = id; ++*changes_; }

    u32 target_entity_id() const { return target_entity_id_; }
    void set_target_entity_id(u32 id) { target_entity_id_ = id; ++*changes_; }

    i32 bone_index() const { return bone_index_; }
    void set_bone_index(i32 b) { bone_index_ = b; }

    i32 target_bone_index() const { return target_bone_index_; }
    void set_target_bone_index(i32 b) { target_bone_index_ = b; }

    i32 army() const { return army_; }
    void set_army(i32 a) { army_ = a; ++*changes_; }

    /// ScaleEmitter is SetEmitterParam('SCALE', s) in the engine.
    f32 scale() const { return emitter_param(EmitterParam::Scale).value_or(1.0f); }
    void set_scale(f32 s) { set_emitter_param(EmitterParam::Scale, s); }

    f32 offset_x() const { return offset_x_; }
    f32 offset_y() const { return offset_y_; }
    f32 offset_z() const { return offset_z_; }
    void set_offset(f32 x, f32 y, f32 z) { offset_x_ = x; offset_y_ = y; offset_z_ = z; ++*changes_; }

    /// The place of an emitter on no entity: its offset is counted from here and along
    /// these axes, three numbers each.
    struct Frame {
        std::array<f32, 3> position{};
        std::array<f32, 9> axes{1, 0, 0, 0, 1, 0, 0, 0, 1};
    };
    const Frame& frame() const { return frame_; }
    void set_frame(const Frame& f) { frame_ = f; ++*changes_; }

    bool destroyed() const { return destroyed_; }
    void mark_destroyed() { destroyed_ = true; ++*changes_; }

    int lua_table_ref() const { return lua_table_ref_; }
    void set_lua_table_ref(int r) { lua_table_ref_ = r; }

    /// What a script has changed in this emitter's parameters; the rest is the blueprint's. The
    /// renderer copies it when the revision moves.
    struct EmitterCurveOverride {
        EmitterCurveId curve;
        f32 height; // the value
        f32 size;   // full random range around it
    };
    void set_emitter_param(EmitterParam param, f32 value) {
        ++emitter_revision_;
        ++*changes_;
        for (auto& [known, current] : emitter_params_)
            if (known == param) { current = value; return; }
        emitter_params_.emplace_back(param, value);
    }
    std::optional<f32> emitter_param(EmitterParam param) const {
        for (const auto& [known, value] : emitter_params_)
            if (known == param) return value;
        return std::nullopt;
    }
    const std::vector<std::pair<EmitterParam, f32>>& emitter_params() const {
        return emitter_params_;
    }
    void set_emitter_curve(EmitterCurveId curve, f32 height, f32 size) {
        ++emitter_revision_;
        ++*changes_;
        for (auto& known : emitter_curves_)
            if (known.curve == curve) {
                known = {curve, height, size};
                return;
            }
        emitter_curves_.push_back({curve, height, size});
    }
    const std::vector<EmitterCurveOverride>& emitter_curves() const {
        return emitter_curves_;
    }
    u32 emitter_revision() const { return emitter_revision_; }

    /// Trails and beams have other parameters in the same slots, and nothing reads back what
    /// scripts write there.
    bool is_particle_emitter() const {
        return type_ == EffectType::EMITTER_AT_ENTITY ||
               type_ == EffectType::EMITTER_AT_BONE ||
               type_ == EffectType::ATTACHED_EMITTER;
    }

    /// Named values of the other effect types (decals, beams, lights).
    void set_param(const std::string& name, f64 value) {
        params_[name] = value;
        if (name == "LIFETIME") lifetime_ = value;
    }
    /// LIFETIME among them, 0 without: asked of every effect on every tick.
    f64 lifetime() const { return lifetime_; }
    f64 get_param(const std::string& name) const {
        auto it = params_.find(name);
        return it != params_.end() ? it->second : 0.0;
    }
    bool has_param(const std::string& name) const { return params_.contains(name); }

    f64 birth_time() const { return birth_time_; }
    void set_birth_time(f64 t) { birth_time_ = t; }

    f32 light_size() const { return light_size_; }
    void set_light_size(f32 s) { light_size_ = s; }
    f32 light_duration() const { return light_duration_; }
    void set_light_duration(f32 d) { light_duration_ = d; }
    const std::string& glow_texture() const { return glow_texture_; }
    void set_glow_texture(const std::string& t) { glow_texture_ = t; }
    const std::string& ramp_texture() const { return ramp_texture_; }
    void set_ramp_texture(const std::string& t) { ramp_texture_ = t; }

private:
    u64* changes_;
    u32 id_ = 0;
    EffectType type_ = EffectType::EMITTER_AT_ENTITY;
    std::string blueprint_path_;
    u32 entity_id_ = 0;        // parent entity
    u32 target_entity_id_ = 0; // for beam entity-to-entity
    i32 bone_index_ = -1;
    i32 target_bone_index_ = -1;
    i32 army_ = 0;
    f32 offset_x_ = 0, offset_y_ = 0, offset_z_ = 0;
    Frame frame_;
    bool destroyed_ = false;
    int lua_table_ref_ = -2; // LUA_NOREF
    std::unordered_map<std::string, f64> params_;
    std::vector<std::pair<EmitterParam, f32>> emitter_params_;
    std::vector<EmitterCurveOverride> emitter_curves_;
    u32 emitter_revision_ = 0;

    f64 birth_time_ = -1.0; // -1 = no auto-expiry
    f64 lifetime_ = 0;

    f32 light_size_ = 0;
    f32 light_duration_ = 0;
    std::string glow_texture_;
    std::string ramp_texture_;
};

class IEffectRegistry {
public:
    // Called for every effect that goes, so that its Lua handle can be released.
    void set_on_remove(std::function<void(IEffect&)> callback) {
        on_remove_ = std::move(callback);
    }
    void clear() {
        for (auto& fx : effects_) if (fx && on_remove_) on_remove_(*fx);
        by_id_.clear();
        effects_.clear();
    }
    IEffect* create() {
        auto fx = std::make_unique<IEffect>(changes_);
        fx->set_id(next_id_++);
        auto* ptr = fx.get();
        by_id_[ptr->id()] = ptr;
        effects_.push_back(std::move(fx));
        return ptr;
    }

    /// By an index, not a search: there can be very many.
    IEffect* find(u32 id) const {
        auto it = by_id_.find(id);
        if (it == by_id_.end()) return nullptr;
        // One that is destroyed counts as gone at once.
        return it->second->destroyed() ? nullptr : it->second;
    }

    /// An emitter on an entity dies with it: the scripts do not keep the handle of a
    /// projectile's trail. One that is only at a place burns out there.
    template <typename IsEntityAlive>
    void expire_orphaned(IsEntityAlive&& alive) {
        for (auto& fx : effects_) {
            if (!fx || fx->destroyed()) continue;
            if (fx->entity_id() != 0 && !alive(fx->entity_id()))
                fx->mark_destroyed();
        }
    }

    void expire_timed(f64 game_time) {
        for (auto& fx : effects_) {
            if (!fx || fx->destroyed()) continue;
            if (fx->birth_time() < 0) continue; // no auto-expiry
            const f64 elapsed = game_time - fx->birth_time();
            // LIFETIME counts ticks from creation (exe 0x006631dd): below zero until it is
            // destroyed, zero ends it at once. The half tick keeps rounding out of it.
            if (const auto ticks = fx->emitter_param(EmitterParam::Lifetime)) {
                if (*ticks >= 0.0f && elapsed >= (*ticks - 0.5) * 0.1)
                    fx->mark_destroyed();
                continue;
            }
            const f64 lifetime = fx->lifetime();
            if (lifetime > 0 && elapsed >= lifetime) {
                fx->mark_destroyed();
            }
        }
    }

    void gc() {
        for (const auto& fx : effects_) {
            if (!fx || fx->destroyed()) {
                if (fx && on_remove_) on_remove_(*fx);
                by_id_.erase(fx ? fx->id() : 0);
            }
        }
        effects_.erase(
            std::remove_if(effects_.begin(), effects_.end(),
                           [](const std::unique_ptr<IEffect>& fx) {
                               return !fx || fx->destroyed();
                           }),
            effects_.end());
    }

    const std::vector<std::unique_ptr<IEffect>>& all() const { return effects_; }
    /// Goes up whenever something is set on one of them. While it stands still nobody needs to
    /// look at the effects again.
    u64 changes() const { return changes_; }
    size_t count() const { return effects_.size(); }

private:
    u64 changes_ = 0;
    std::function<void(IEffect&)> on_remove_;
    std::vector<std::unique_ptr<IEffect>> effects_;
    std::unordered_map<u32, IEffect*> by_id_;   // non-owning; see gc()
    u32 next_id_ = 1;
};

} // namespace osc::sim
