#pragma once
/// For the makers of the picture alone: what of a unit is looked up in many places.

#include "picture/picture.hpp"

#include <memory>

namespace osc::sim {
class SimState;
class Unit;
} // namespace osc::sim

namespace osc::picture {

class Names;

/// Null if it has none. `before` itself if they are the same as then; `room` is for the work.
std::shared_ptr<const Orders> orders_of(const sim::SimState& sim, const sim::Unit& unit, i32 viewer,
                                        const std::shared_ptr<const Orders>& before, Names& names, Orders& room);

/// `before` itself if they are the same as then.
std::shared_ptr<const Ranges> ranges_of(const sim::Unit& unit, const std::shared_ptr<const Ranges>& before);

} // namespace osc::picture
