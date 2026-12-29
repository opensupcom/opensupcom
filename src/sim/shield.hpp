#pragma once

#include "sim/entity.hpp"

#include <string>

namespace osc::sim {

class Shield : public Entity {
public:
    bool is_shield() const override { return true; }

    u32 owner_id = 0;           // entity ID of owning unit
    bool is_on = false;          // read by MetaImpact; the scripts do not tell whether it is on

    /// A diameter, as in the script. For geometry use radius().
    f32 size = 10.0f;
    f32 radius() const { return size * 0.5f; }

    std::string shield_type;     // "Bubble", "Personal", etc.
};

} // namespace osc::sim
