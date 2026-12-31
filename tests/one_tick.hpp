#pragma once

#include "sim/unit.hpp"

/// A tick of a single unit without the rest of a match: its weapons, its orders, then its body.
inline void one_tick(osc::sim::Unit& unit, osc::f64 dt, osc::sim::SimContext& ctx) {
    unit.sample_tick_velocity();
    unit.use_weapons(dt, ctx);
    unit.take_orders(dt, ctx);
    unit.move(dt, ctx);
}
