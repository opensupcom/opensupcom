#pragma once

#include "sim/entity.hpp"

extern "C" {
#include <lua.h>
}

#include <string_view>

namespace osc::sim {

/// The body an entity is made with (exe 0x00681900).
/// Box: centre (CollisionOffsetX, CollisionOffsetY + SizeY/2, CollisionOffsetZ), so it stands
/// on the origin.
/// Sphere: radius SizeX/2, centre.y = CollisionOffsetY + SizeX/2, with SizeX there too.
/// `unless_stated` is a box for units and props and nothing for projectiles, whatever their
/// size (exe 0x005187b0, 0x005222e5). A size starts at 1 (0x005187ba).
inline CollisionShape blueprint_shape(lua_State* L, int bp, CollisionShapeType unless_stated) {
    const auto number = [&](const char* key, f32 unless) {
        lua_pushstring(L, key);
        lua_gettable(L, bp);
        const f32 v = lua_isnumber(L, -1) ? static_cast<f32>(lua_tonumber(L, -1)) : unless;
        lua_pop(L, 1);
        return v;
    };
    CollisionShape s;
    s.type = unless_stated;
    lua_pushstring(L, "CollisionShape");
    lua_gettable(L, bp);
    if (lua_type(L, -1) == LUA_TSTRING) {
        const std::string_view name = lua_tostring(L, -1);
        if (name == "None") s.type = CollisionShapeType::NONE;
        else if (name == "Box") s.type = CollisionShapeType::BOX;
        else if (name == "Sphere") s.type = CollisionShapeType::SPHERE;
    }
    lua_pop(L, 1);
    const f32 x = number("SizeX", 1), y = number("SizeY", 1), z = number("SizeZ", 1);
    // Ours: what is written as nothing in every direction has no body, instead of
    // one that is a point.
    if (s.type == CollisionShapeType::SPHERE ? x <= 0 : x <= 0 && y <= 0 && z <= 0)
        s.type = CollisionShapeType::NONE;
    if (s.type == CollisionShapeType::NONE) return {};
    const bool round = s.type == CollisionShapeType::SPHERE;
    s.sx = x * 0.5f;
    s.sy = (round ? x : y) * 0.5f;
    s.sz = (round ? x : z) * 0.5f;
    s.cx = number("CollisionOffsetX", 0);
    s.cy = number("CollisionOffsetY", 0) + s.sy;
    s.cz = number("CollisionOffsetZ", 0);
    return s;
}

} // namespace osc::sim
