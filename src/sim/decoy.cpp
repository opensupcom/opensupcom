#include "sim/decoy.hpp"

#include "sim/entity_registry.hpp"
#include "sim/unit.hpp"

#include <algorithm>

namespace osc::sim {

Decoy::Decoy(const Unit& unit, const Vector3& offset)
    : unit_id_(unit.entity_id()), offset_(offset) {
    set_army(unit.army());
    const Vector3& at = unit.position();
    set_position({at.x + offset.x, at.y + offset.y, at.z + offset.z});
}

const Unit* Decoy::unit() const {
    const auto* e = registry() ? registry()->find(unit_id_) : nullptr;
    return e && !e->destroyed() && !e->is_killed() ? static_cast<const Unit*>(e) : nullptr;
}

void Decoy::follow() {
    const Unit* of = unit();
    if (!of) return;
    const Vector3& at = of->position();
    set_position({at.x + offset_.x, at.y + offset_.y, at.z + offset_.z});
    set_last_update_tick(of->last_update_tick());
}

bool Decoy::used() const {
    return std::any_of(recon_.begin(), recon_.end(), [](u8 flags) { return flags != 0; });
}

const Unit* taken_for(const Entity& entity) {
    if (entity.is_unit()) return static_cast<const Unit*>(&entity);
    return entity.is_decoy() ? static_cast<const Decoy&>(entity).unit() : nullptr;
}

} // namespace osc::sim
