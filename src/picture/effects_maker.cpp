#include "picture/effects_maker.hpp"

#include "picture/names.hpp"
#include "sim/ieffect.hpp"
#include "sim/sim_state.hpp"

#include <algorithm>
#include <cmath>

namespace osc::picture {
namespace {

Effect::What what_is(sim::EffectType type) {
    using enum sim::EffectType;
    switch (type) {
        case LIGHT_PARTICLE: return Effect::What::Light;
        case ATTACHED_BEAM: return Effect::What::Beam;
        case BEAM_ENTITY_TO_ENTITY: return Effect::What::BeamBetween;
        case BEAM_EMITTER: return Effect::What::LooseBeam;
        case DECAL: return Effect::What::Decal;
        case SPLAT: return Effect::What::Splat;
        case EMITTER_AT_ENTITY:
        case EMITTER_AT_BONE:
        case ATTACHED_EMITTER:
        case TRAIL_EMITTER: break;
    }
    return Effect::What::Emitter;
}

std::shared_ptr<const Effect> read(const sim::IEffect& fx, Names& names) {
    auto made = std::make_shared<Effect>();
    Effect& e = *made;
    const auto number = [&](const char* name) { return static_cast<f32>(fx.get_param(name)); };
    const auto if_set = [&](const char* name) {
        return fx.has_param(name) ? std::optional{number(name)} : std::nullopt;
    };
    e.id = fx.id();
    e.what = what_is(fx.type());
    e.army = fx.army() > 0 ? fx.army() - 1 : -1; // scripts count from one
    e.blueprint = names.keep(fx.blueprint_path());
    e.on = fx.entity_id();
    e.to = fx.target_entity_id();
    e.bone = fx.bone_index();
    e.to_bone = fx.target_bone_index();
    e.offset = {fx.offset_x(), fx.offset_y(), fx.offset_z()};
    e.position = fx.frame().position;
    e.axes = fx.frame().axes;
    e.params = fx.emitter_params();
    for (const auto& c : fx.emitter_curves()) e.curves.push_back({c.curve, c.height, c.size});
    e.revision = fx.emitter_revision();
    e.texture = names.keep(fx.glow_texture());
    e.ramp = names.keep(fx.ramp_texture());
    switch (e.what) {
        case Effect::What::Light:
            e.light_size = fx.light_size();
            e.light_ticks = fx.light_duration();
            break;
        case Effect::What::Decal:
        case Effect::What::Splat:
            e.turn = number("ROTATION");
            e.width = number("WIDTH");
            e.depth = number("HEIGHT");
            e.lod_cutoff = number("LOD_CUTOFF");
            if (fx.birth_time() >= 0) e.made = static_cast<u32>(std::lround(fx.birth_time() * 10));
            break;
        case Effect::What::Beam:
        case Effect::What::BeamBetween:
        case Effect::What::LooseBeam:
            e.length = if_set("LENGTH");
            e.thickness = if_set("THICKNESS");
            break;
        case Effect::What::Emitter: break;
    }
    return made;
}

Effects::List& list_of(Effects::Piece& piece, Effect::What what) {
    switch (what) {
        case Effect::What::Beam:
        case Effect::What::BeamBetween:
        case Effect::What::LooseBeam: return piece.beams;
        case Effect::What::Decal:
        case Effect::What::Splat: return piece.marks;
        case Effect::What::Emitter:
        case Effect::What::Light: break;
    }
    return piece.emitters;
}

} // namespace

const std::shared_ptr<const Effects>& EffectsMaker::make(const sim::SimState& sim, Names& names) {
    const auto& registry = sim.effect_registry();
    const auto& changes = registry.changes();
    if (last_ && changes.clock() == seen_) return last_;

    auto next = std::make_shared<Effects>();
    const auto look = [&](u32 number, const Effects::Piece* before) {
        auto piece = std::make_shared<Effects::Piece>();
        piece->number = number;
        registry.for_each_of(number, [&](const sim::IEffect& fx) {
            if (fx.destroyed()) return;
            auto& list = list_of(*piece, what_is(fx.type()));
            const std::shared_ptr<const Effect>* known = nullptr;
            if (before && fx.changed_at() <= seen_)
                for (const auto& effect : list_of(const_cast<Effects::Piece&>(*before), what_is(fx.type())))
                    if (effect->id == fx.id()) known = &effect;
            list.push_back(known ? *known : read(fx, names));
            for (const u32 id : {fx.entity_id(), fx.target_entity_id()})
                if (const auto* e = id ? sim.entity_registry().find(id) : nullptr; e && e->is_prop())
                    piece->props.push_back(id);
        });
        if (!piece->emitters.empty() || !piece->beams.empty() || !piece->marks.empty())
            next->pieces.push_back(std::move(piece));
    };
    const u32 newest = registry.newest();
    // Those that there were: a piece without anything in it never gets something again, but for the
    // last one.
    u32 following = 0;
    if (last_) {
        next->pieces.reserve(last_->pieces.size() + 16);
        for (const auto& piece : last_->pieces) {
            if (changes.last(piece->number) > seen_) look(piece->number, piece.get());
            else next->pieces.push_back(piece);
        }
        following = newest_ / Effects::PIECE;
        if (!last_->pieces.empty()) following = std::max(following, last_->pieces.back()->number + 1);
    }
    for (u32 number = following; number <= newest / Effects::PIECE; ++number)
        if (changes.last(number) > seen_ || !last_) look(number, nullptr);

    props_.clear();
    for (const auto& piece : next->pieces) props_.insert(props_.end(), piece->props.begin(), piece->props.end());
    std::sort(props_.begin(), props_.end());
    props_.erase(std::unique(props_.begin(), props_.end()), props_.end());

    seen_ = changes.clock();
    newest_ = newest;
    last_ = std::move(next);
    return last_;
}

} // namespace osc::picture
