#pragma once
/// What the scripts have put into the world only to be seen.

#include "core/math_types.hpp"
#include "core/types.hpp"
#include "picture/name.hpp"
#include "sim/effect_changes.hpp"
#include "sim/emitter_params.hpp"

#include <array>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace osc::picture {

/// One of them (sim::IEffect). A new object when a script has changed something in it.
struct Effect {
    enum class What : u8 {
        Emitter,     ///< of particles or of a trail: its blueprint says which
        Light,
        Beam,        ///< from a bone, as long as its blueprint says
        BeamBetween, ///< from one thing to another
        LooseBeam,   ///< on nothing until AttachBeamToEntity
        Decal,
        Splat,
    };
    u32 id = 0; ///< in the order they were made
    What what = What::Emitter;
    i32 army = -1; ///< from 0; -1 is nobody's
    Name blueprint; ///< of a decal or a splat its texture
    u32 on = 0, to = 0; ///< the things it hangs on and leads to, or 0
    i32 bone = -1, to_bone = -1;
    Vector3 offset{};
    /// On nothing: from here and along these axes, three numbers each.
    std::array<f32, 3> position{};
    std::array<f32, 9> axes{1, 0, 0, 0, 1, 0, 0, 0, 1};

    /// What a script has set in place of the blueprint's.
    struct Curve {
        sim::EmitterCurveId curve;
        f32 height, size;
    };
    std::vector<std::pair<sim::EmitterParam, f32>> params;
    std::vector<Curve> curves;
    u32 revision = 0; ///< goes up with these two
    std::optional<f32> length, thickness; ///< of a beam

    f32 light_size = 0, light_ticks = 0;
    Name texture, ramp; ///< of a light; of a decal the second one, and the name of its kind

    // Of what lies on the ground.
    f32 turn = 0, width = 0, depth = 0, lod_cutoff = 0;
    std::optional<u32> made; ///< in which tick; nothing for what is there for ever
};

/// All of them, by ascending id. The pieces and what is in them are shared with the picture before
/// where nothing has changed.
struct Effects {
    static constexpr u32 PIECE = sim::EffectChanges::PIECE;
    using List = std::vector<std::shared_ptr<const Effect>>;
    struct Piece {
        u32 number = 0; ///< its ids begin at number * PIECE
        List emitters, beams, marks; ///< lights are with the emitters; marks lie on the ground
        std::vector<u32> props;      ///< on which one of them hangs, or to which it leads
    };
    std::vector<std::shared_ptr<const Piece>> pieces;

    /// For one who asks for ever higher ids, as whoever has a list in the same order does.
    class Walk {
    public:
        Walk(const Effects& all, List Piece::*list) : all_(all), list_(list) {}
        const std::shared_ptr<const Effect>* find(u32 id) {
            const u32 number = id / PIECE;
            if (at_ > 0 && at_ <= all_.pieces.size() && all_.pieces[at_ - 1]->number >= number) at_ = 0;
            while (at_ < all_.pieces.size() && all_.pieces[at_]->number < number) ++at_;
            if (at_ == all_.pieces.size() || all_.pieces[at_]->number != number) return nullptr;
            for (const auto& effect : (*all_.pieces[at_]).*list_)
                if (effect->id == id) return &effect;
            return nullptr;
        }

    private:
        const Effects& all_;
        List Piece::*list_;
        size_t at_ = 0;
    };
};

} // namespace osc::picture
