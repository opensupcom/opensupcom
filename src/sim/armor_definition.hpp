#pragma once

#include "core/types.hpp"

#include <string>
#include <unordered_map>

struct lua_State;

namespace osc::sim {

class ArmorDefinition {
public:
    /// From the Lua global `armordefinition`.
    void load_from_lua(lua_State* L);

    /// 1.0 where the table says nothing.
    f32 get_multiplier(const std::string& armor_type,
                       const std::string& damage_type) const;

    size_t size() const { return table_.size(); }

private:
    // armor_type -> (damage_type -> multiplier)
    std::unordered_map<std::string,
        std::unordered_map<std::string, f32>> table_;
};

} // namespace osc::sim
