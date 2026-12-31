#pragma once

#include "core/types.hpp"
#include "sim/effect_changes.hpp"
#include "sim/emitter_params.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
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

/// What the effects of a match tell their registry, so that it need not ask each of them on every
/// tick: there can be tens of thousands.
struct EffectNews {
    EffectChanges changes;    ///< whatever is set that is seen
    std::vector<u32> altered; ///< those that may have to end at another time, or with another entity
    std::vector<u32> ended;
};

/// What Create*Emitter, beams, decals and lights return to a script. Lua holds its address.
class IEffect {
public:
    /// `news` hears of everything that is set here: IEffectRegistry::changes().
    explicit IEffect(EffectNews& news) : news_(&news) {}

    u32 id() const { return id_; }
    void set_id(u32 i) { id_ = i; changed(); }
    /// The clock of EffectChanges when something was set here the last time.
    u64 changed_at() const { return changed_at_; }

    EffectType type() const { return type_; }
    void set_type(EffectType t) { type_ = t; changed(); }

    const std::string& blueprint_path() const { return blueprint_path_; }
    void set_blueprint_path(const std::string& p) { blueprint_path_ = p; changed(); }

    u32 entity_id() const { return entity_id_; }
    void set_entity_id(u32 id) { entity_id_ = id; changed(); altered(); }

    u32 target_entity_id() const { return target_entity_id_; }
    void set_target_entity_id(u32 id) { target_entity_id_ = id; changed(); }

    i32 bone_index() const { return bone_index_; }
    void set_bone_index(i32 b) { bone_index_ = b; changed(); }

    i32 target_bone_index() const { return target_bone_index_; }
    void set_target_bone_index(i32 b) { target_bone_index_ = b; changed(); }

    i32 army() const { return army_; }
    void set_army(i32 a) { army_ = a; changed(); }

    /// ScaleEmitter is SetEmitterParam('SCALE', s) in the engine.
    f32 scale() const { return emitter_param(EmitterParam::Scale).value_or(1.0f); }
    void set_scale(f32 s) { set_emitter_param(EmitterParam::Scale, s); }

    f32 offset_x() const { return offset_x_; }
    f32 offset_y() const { return offset_y_; }
    f32 offset_z() const { return offset_z_; }
    void set_offset(f32 x, f32 y, f32 z) { offset_x_ = x; offset_y_ = y; offset_z_ = z; changed(); }

    /// The place of an emitter on no entity: its offset is counted from here and along
    /// these axes, three numbers each.
    struct Frame {
        std::array<f32, 3> position{};
        std::array<f32, 9> axes{1, 0, 0, 0, 1, 0, 0, 0, 1};
    };
    const Frame& frame() const { return frame_; }
    void set_frame(const Frame& f) { frame_ = f; changed(); }

    bool destroyed() const { return destroyed_; }
    void mark_destroyed() {
        if (!destroyed_) news_->ended.push_back(id_);
        destroyed_ = true;
        changed();
    }

    int lua_table_ref() const { return lua_table_ref_; }
    void set_lua_table_ref(int r) { lua_table_ref_ = r; }

    /// What a script has changed in this emitter's parameters; the rest is the blueprint's. The
    /// renderer copies it when the revision moves.
    void set_emitter_param(EmitterParam param, f32 value) {
        ++emitter_revision_;
        changed();
        if (param == EmitterParam::Lifetime) altered();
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
        change_curve({curve, height, size});
    }
    /// A curve of one value is the same however long it is.
    void resize_emitter_curve(EmitterCurveId curve, f32 ticks) {
        for (const auto& known : emitter_curves_)
            if (known.curve == curve && !known.ticks) return;
        change_curve({curve, 0, 0, ticks});
    }
    const std::vector<EmitterCurveChange>& emitter_curves() const {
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
        changed();
        if (name != "LIFETIME") return;
        lifetime_ = value;
        altered();
    }
    /// LIFETIME among them, 0 without: asked of every effect on every tick.
    f64 lifetime() const { return lifetime_; }
    f64 get_param(const std::string& name) const {
        auto it = params_.find(name);
        return it != params_.end() ? it->second : 0.0;
    }
    bool has_param(const std::string& name) const { return params_.contains(name); }

    f64 birth_time() const { return birth_time_; }
    void set_birth_time(f64 t) { birth_time_ = t; changed(); altered(); }

    /// Is its time over, when it is `game_time`?
    bool timed_out(f64 game_time) const {
        const f64 span = time_to_live();
        return span >= 0 && game_time - birth_time_ >= span;
    }
    /// A little before that is so, whatever the rounding does; infinity if it is never.
    f64 look_at() const {
        const f64 span = time_to_live();
        return span >= 0 ? birth_time_ + span - 0.001 : std::numeric_limits<f64>::infinity();
    }
    /// For its registry, which has taken note of what is altered.
    void noted() { altered_ = false; }

    f32 light_size() const { return light_size_; }
    void set_light_size(f32 s) { light_size_ = s; changed(); }
    f32 light_duration() const { return light_duration_; }
    void set_light_duration(f32 d) { light_duration_ = d; changed(); }
    const std::string& glow_texture() const { return glow_texture_; }
    void set_glow_texture(const std::string& t) { glow_texture_ = t; changed(); }
    const std::string& ramp_texture() const { return ramp_texture_; }
    void set_ramp_texture(const std::string& t) { ramp_texture_ = t; changed(); }

private:
    void change_curve(const EmitterCurveChange& change) {
        ++emitter_revision_;
        changed();
        for (auto& known : emitter_curves_)
            if (known.curve == change.curve) {
                known = change;
                return;
            }
        emitter_curves_.push_back(change);
    }
    /// In seconds, below 0 for ever.
    f64 time_to_live() const {
        if (birth_time_ < 0) return -1; // no auto-expiry
        // LIFETIME counts ticks from creation (exe 0x006631dd): below zero until it is
        // destroyed, zero ends it at once. The half tick keeps rounding out of it.
        if (const auto ticks = emitter_param(EmitterParam::Lifetime))
            return *ticks >= 0.0f ? std::max(0.0, (*ticks - 0.5) * 0.1) : -1;
        return lifetime_ > 0 ? lifetime_ : -1;
    }
    void changed() { changed_at_ = news_->changes.note(id_); }
    void altered() {
        if (!altered_) news_->altered.push_back(id_);
        altered_ = true;
    }

    EffectNews* news_;
    u64 changed_at_ = 0;
    bool altered_ = false;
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
    std::vector<EmitterCurveChange> emitter_curves_;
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
        for (auto& fx : effects_) if (on_remove_) on_remove_(*fx);
        news_.altered.clear();
        news_.ended.clear();
        put_on_.clear();
        by_id_.clear();
        effects_.clear();
        watch_.clear();
    }
    IEffect* create() {
        auto fx = std::make_unique<IEffect>(news_);
        fx->set_id(next_id_++);
        auto* ptr = fx.get();
        by_id_[ptr->id()] = ptr;
        watch_.push_back({std::numeric_limits<f64>::infinity(), ptr->id(), 0});
        effects_.push_back(std::move(fx));
        return ptr;
    }

    /// By an index, not a search: there can be very many.
    IEffect* find(u32 id) const {
        const auto it = by_id_.find(id);
        // One that is destroyed counts as gone at once.
        return it == by_id_.end() || it->second->destroyed() ? nullptr : it->second;
    }

    /// An emitter on an entity dies with it: the scripts do not keep the handle of a
    /// projectile's trail. One that is only at a place burns out there. `gone`: the entities that
    /// went since the last call. Of the others only those are asked about that something was
    /// put on since.
    template <typename IsEntityAlive>
    void expire_orphaned(IsEntityAlive&& alive, const std::vector<u32>& gone = {}) {
        take_note();
        for (u32 id : put_on_) {
            auto* fx = find(id);
            if (fx && fx->entity_id() != 0 && !alive(fx->entity_id())) fx->mark_destroyed();
        }
        put_on_.clear();
        if (gone.empty()) return;
        const auto word = [](u32 entity) { return static_cast<size_t>(entity / 64); };
        const auto bit = [](u32 entity) { return u64{1} << (entity % 64); };
        for (u32 entity : gone) {
            if (alive(entity)) continue;
            if (gone_.size() <= word(entity)) gone_.resize(word(entity) + 1);
            gone_[word(entity)] |= bit(entity);
        }
        for (size_t i = 0; i < watch_.size(); ++i) {
            const u32 entity = watch_[i].entity;
            if (word(entity) < gone_.size() && (gone_[word(entity)] & bit(entity)) &&
                !effects_[i]->destroyed())
                effects_[i]->mark_destroyed();
        }
        for (u32 entity : gone)
            if (word(entity) < gone_.size()) gone_[word(entity)] = 0;
    }

    void expire_timed(f64 game_time) {
        take_note();
        for (size_t i = 0; i < watch_.size(); ++i)
            if (watch_[i].at <= game_time && !effects_[i]->destroyed() &&
                effects_[i]->timed_out(game_time))
                effects_[i]->mark_destroyed();
    }

    /// Those that have ended go, in the order in which they were made.
    void gc() {
        auto& ended = news_.ended;
        if (ended.empty()) return;
        std::sort(ended.begin(), ended.end());
        size_t to = index_of(ended.front()), next = 0;
        for (size_t from = to; from < effects_.size(); ++from) {
            if (next < ended.size() && watch_[from].id == ended[next]) {
                ++next;
                if (on_remove_) on_remove_(*effects_[from]);
                by_id_.erase(watch_[from].id);
                effects_[from].reset();
                continue;
            }
            effects_[to] = std::move(effects_[from]);
            watch_[to++] = watch_[from];
        }
        effects_.resize(to);
        watch_.resize(to);
        ended.clear();
    }

    const std::vector<std::unique_ptr<IEffect>>& all() const { return effects_; }
    /// While its clock stands still nobody needs to look at the effects again.
    const EffectChanges& changes() const { return news_.changes; }
    /// Those of one piece of EffectChanges, by ascending id.
    template <typename Fn>
    void for_each_of(size_t piece, Fn&& fn) const {
        const u64 first = u64{piece} * EffectChanges::PIECE, end = first + EffectChanges::PIECE;
        for (auto at = std::lower_bound(effects_.begin(), effects_.end(), first,
                                        [](const auto& fx, u64 id) { return fx->id() < id; });
             at != effects_.end() && (*at)->id() < end; ++at)
            fn(static_cast<const IEffect&>(**at));
    }
    /// Of the one that was made last, or 0. It may be gone.
    u32 newest() const { return next_id_ - 1; }
    size_t count() const { return effects_.size(); }

private:
    /// What every tick asks of every effect. It stands together here, because to look at tens of
    /// thousands of effects one by one takes longer than all the questions.
    struct Watch {
        f64 at; ///< look_at()
        u32 id;
        u32 entity;
    };
    /// Their number if there is none: by its id, for the ids ascend.
    size_t index_of(u32 id) const {
        const auto at = std::partition_point(watch_.begin(), watch_.end(),
                                             [id](const Watch& w) { return w.id < id; });
        return at == watch_.end() || at->id != id ? watch_.size()
                                                  : static_cast<size_t>(at - watch_.begin());
    }
    void take_note() {
        size_t at = 0;
        for (u32 id : news_.altered) {
            // Mostly the one that was made after the last one.
            if (++at >= watch_.size() || watch_[at].id != id) at = index_of(id);
            if (at == watch_.size()) continue;
            IEffect& fx = *effects_[at];
            fx.noted();
            watch_[at] = {fx.look_at(), id, fx.entity_id()};
            if (fx.entity_id() != 0) put_on_.push_back(id);
        }
        news_.altered.clear();
    }

    EffectNews news_;
    std::vector<u32> put_on_; // on an entity, and not asked about yet
    std::vector<u64> gone_;   // a bit for each entity; all are 0 between two calls
    std::function<void(IEffect&)> on_remove_;
    std::vector<std::unique_ptr<IEffect>> effects_;
    std::vector<Watch> watch_; // of effects_, one for one
    std::unordered_map<u32, IEffect*> by_id_;   // non-owning; see gc()
    u32 next_id_ = 1;
};

} // namespace osc::sim
