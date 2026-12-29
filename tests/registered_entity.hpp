#pragma once
// Bindings resolve a Lua handle through the entity registry (lua_handles.hpp),
// so an entity on a test's stack is not one a script could hold. These make the
// ones the sim owns.
#include <memory>
#include <utility>

#include "sim/entity_registry.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"

namespace osc::test {

template <typename T>
T& registered(sim::SimState& sim) {
    auto owned = std::make_unique<T>();
    T& entity = *owned;
    sim.entity_registry().register_entity(std::move(owned));
    return entity;
}

inline sim::Weapon& armed(sim::Unit& unit) {
    auto owned = std::make_unique<sim::Weapon>();
    sim::Weapon& weapon = *owned;
    weapon.owner_entity_id = unit.entity_id(); // as sim_bindings does
    unit.add_weapon(std::move(owned));
    return weapon;
}

} // namespace osc::test
