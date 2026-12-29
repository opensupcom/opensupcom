#pragma once

#include "sim/entity.hpp"

#include <array>

namespace osc::sim {

class Unit;

/// A false blip of a unit whose Jammer is on: retail's ReconBlip that is a fake
/// (exe +0x294). It keeps the distance from its unit that it was given at first
/// (0x005c54b8) and has no body: shots pass through it. All armies share it; each
/// has its own flags for it, as for a unit.
class Decoy final : public Entity {
public:
    Decoy(const Unit& unit, const Vector3& offset);
    bool is_decoy() const override { return true; }

    /// The unit it is taken for, or null when that is dead or gone.
    const Unit* unit() const;
    u32 unit_id() const { return unit_id_; }
    const Vector3& offset() const { return offset_; }
    /// Goes where its unit has gone.
    void follow();

    /// ReconFlag bits; 0 while the army has not been given it.
    u8 recon(u32 army) const { return army < recon_.size() ? recon_[army] : 0; }
    void set_recon(u32 army, u8 flags) {
        if (army < recon_.size()) recon_[army] = flags;
    }
    bool used() const;

private:
    u32 unit_id_;
    Vector3 offset_;
    std::array<u8, 32> recon_{};
};

/// The unit that something is taken for: itself, or the one a decoy stands for.
const Unit* taken_for(const Entity& entity);

} // namespace osc::sim
