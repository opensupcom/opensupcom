/// Effects and the decals of the interface.
#include "lua/bindings/moho_internal.hpp"

#include "sim/ieffect.hpp"
#include "sim/unit.hpp"
#include "sim/sim_state.hpp"
#include "sim/entity_registry.hpp"

namespace osc::lua {

// These return self, so that calls can be chained.

static sim::IEffect* check_ieffect(lua_State* L, int idx = 1) {
    if (!lua_istable(L, idx)) return nullptr;
    // By its id: a script may keep the table longer than the effect lives.
    lua_pushstring(L, "_c_id");
    lua_rawget(L, idx);
    bool has_id = lua_isnumber(L, -1) != 0;
    u32 id = has_id ? static_cast<u32>(lua_tonumber(L, -1)) : 0;
    lua_pop(L, 1);
    if (has_id && id != 0) {
        auto* sim = get_sim(L);
        return sim ? sim->effect_registry().find(id) : nullptr;
    }
    // Without an id: the pointer.
    lua_pushstring(L, "_c_object");
    lua_rawget(L, idx);
    auto* fx = lua_isuserdata(L, -1)
                   ? static_cast<sim::IEffect*>(lua_touserdata(L, -1))
                   : nullptr;
    lua_pop(L, 1);
    return fx;
}

// The five below write one block of parameters in the engine's order (sim/emitter_params.hpp).
// Trails and beams have other things there, so they only keep their offset.

// ScaleEmitter(scale) → self. SetEmitterParam('SCALE', scale).
static int ieffect_ScaleEmitter(lua_State* L) {
    auto* fx = check_ieffect(L);
    if (fx && fx->is_particle_emitter())
        fx->set_scale(static_cast<f32>(luaL_optnumber(L, 2, 1.0)));
    lua_pushvalue(L, 1);
    return 1;
}

// OffsetEmitter(x, y, z) → self. ADDS to the offset the emitter already has
// (SupremeCommander.exe 0x00674c60, MohoEngine.dll 0x102540fb..0x1025413b).
static int ieffect_OffsetEmitter(lua_State* L) {
    auto* fx = check_ieffect(L);
    if (fx) fx->set_offset(
        fx->offset_x() + static_cast<f32>(luaL_optnumber(L, 2, 0)),
        fx->offset_y() + static_cast<f32>(luaL_optnumber(L, 3, 0)),
        fx->offset_z() + static_cast<f32>(luaL_optnumber(L, 4, 0)));
    lua_pushvalue(L, 1);
    return 1;
}

// SetEmitterParam(name, value) → self
static int ieffect_SetEmitterParam(lua_State* L) {
    auto* fx = check_ieffect(L);
    if (fx) {
        const char* name = luaL_optstring(L, 2, "");
        const f32 value = static_cast<f32>(luaL_optnumber(L, 3, 0));
        const auto param = sim::emitter_param_by_name(name);
        if (!param) return luaL_error(L, "an effect has no parameter '%s'", name);
        // The first three elements ARE the offset OffsetEmitter writes.
        switch (*param) {
        case sim::EmitterParam::PositionX:
            fx->set_offset(value, fx->offset_y(), fx->offset_z());
            break;
        case sim::EmitterParam::PositionY:
            fx->set_offset(fx->offset_x(), value, fx->offset_z());
            break;
        case sim::EmitterParam::PositionZ:
            fx->set_offset(fx->offset_x(), fx->offset_y(), value);
            break;
        default:
            if (fx->is_particle_emitter()) fx->set_emitter_param(*param, value);
            break;
        }
    }
    lua_pushvalue(L, 1);
    return 1;
}

// SetEmitterCurveParam(curve, height, size) → self. The curve becomes one key:
// `height`, with `size` as the full random range around it
// (SupremeCommander.exe 0x00674a98..0x00674b0f).
static int ieffect_SetEmitterCurveParam(lua_State* L) {
    auto* fx = check_ieffect(L);
    if (fx) {
        const char* name = luaL_optstring(L, 2, "");
        const auto curve = sim::emitter_curve_by_name(name);
        if (!curve)
            return luaL_error(L, "an emitter has no curve '%s'", name);
        if (fx->is_particle_emitter())
            fx->set_emitter_curve(*curve,
                                  static_cast<f32>(luaL_optnumber(L, 3, 0)),
                                  static_cast<f32>(luaL_optnumber(L, 4, 0)));
    }
    lua_pushvalue(L, 1);
    return 1;
}

// ResizeEmitterCurve(curve, ticks) → self (exe 0x006746b0).
static int ieffect_ResizeEmitterCurve(lua_State* L) {
    if (auto* fx = check_ieffect(L)) {
        const char* name = luaL_checkstring(L, 2);
        const f32 ticks = static_cast<f32>(luaL_checknumber(L, 3));
        const auto curve = sim::emitter_curve_by_name(name);
        if (!curve) return luaL_error(L, "an emitter has no curve '%s'", name);
        if (fx->is_particle_emitter()) fx->resize_emitter_curve(*curve, ticks);
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int ieffect_Destroy(lua_State* L) {
    auto* fx = check_ieffect(L);
    if (fx) {
        if (auto* state = get_sim(L))
            state->beam_trace().destroyed(*fx, state->tick_count(), L);
    }
    if (fx) fx->mark_destroyed();
    return 0;
}

// The mark on the ground under the cursor while an attack is aimed (UserDecal.lua), by its id,
// since a script may keep one that is gone. Nothing draws it yet, but the scripts need it to be
// there, or the cursor does not change.
struct UserDecalState {
    u32         id = 0;
    std::string texture;
    f32         scale_x = 0.0f, scale_y = 0.0f, scale_z = 0.0f;
    f32         pos_x = 0.0f, pos_y = 0.0f, pos_z = 0.0f;
};

static std::unordered_map<u32, UserDecalState>& user_decals() {
    static std::unordered_map<u32, UserDecalState> d;
    return d;
}

static UserDecalState* check_user_decal(lua_State* L) {
    if (!lua_istable(L, 1)) return nullptr;
    lua_pushstring(L, "_c_id");
    lua_rawget(L, 1);
    if (!lua_isnumber(L, -1)) { lua_pop(L, 1); return nullptr; }
    const u32 id = static_cast<u32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    auto it = user_decals().find(id);
    return it == user_decals().end() ? nullptr : &it->second;
}

static int userdecal_SetTexture(lua_State* L) {
    auto* d = check_user_decal(L);
    if (d && lua_type(L, 2) == LUA_TSTRING) d->texture = lua_tostring(L, 2);
    return 0;
}

static int userdecal_SetScale(lua_State* L) {
    auto* d = check_user_decal(L);
    if (!d) return 0;
    // Retail passes a Vector(x, y, z).
    if (lua_istable(L, 2)) {
        auto field = [&](const char* k) -> f32 {
            lua_pushstring(L, k);
            lua_rawget(L, 2);
            f32 v = lua_isnumber(L, -1) ? static_cast<f32>(lua_tonumber(L, -1))
                                        : 0.0f;
            lua_pop(L, 1);
            return v;
        };
        d->scale_x = field("x");
        d->scale_y = field("y");
        d->scale_z = field("z");
    } else if (lua_isnumber(L, 2)) {
        d->scale_x = d->scale_y = d->scale_z =
            static_cast<f32>(lua_tonumber(L, 2));
    }
    return 0;
}

static int userdecal_SetPosition(lua_State* L) {
    auto* d = check_user_decal(L);
    if (!d || !lua_istable(L, 2)) return 0;
    auto field = [&](const char* k) -> f32 {
        lua_pushstring(L, k);
        lua_rawget(L, 2);
        f32 v = lua_isnumber(L, -1) ? static_cast<f32>(lua_tonumber(L, -1))
                                    : 0.0f;
        lua_pop(L, 1);
        return v;
    };
    d->pos_x = field("x");
    d->pos_y = field("y");
    d->pos_z = field("z");
    return 0;
}

static int userdecal_SetPositionByScreen(lua_State* L) {
    return userdecal_SetPosition(L);
}

static int userdecal_Destroy(lua_State* L) {
    if (const auto* d = check_user_decal(L)) user_decals().erase(d->id);
    return 0;
}

const MethodEntry user_decal_methods[] = {
    {"SetTexture",          userdecal_SetTexture},
    {"SetScale",            userdecal_SetScale},
    {"SetPosition",         userdecal_SetPosition},
    {"SetPositionByScreen", userdecal_SetPositionByScreen},
    {"Destroy",             userdecal_Destroy},
    {nullptr, nullptr},
};

/// _c_CreateDecal(self) — a decal that only the user layer has.
int l_c_CreateDecal(lua_State* L) {
    if (!lua_istable(L, 1))
        return luaL_error(L, "_c_CreateDecal: arg 1 must be self table");
    static u32 next_id = 1;
    const u32 id = next_id++;
    user_decals()[id] = UserDecalState{id};
    lua_pushstring(L, "_c_id");
    lua_pushnumber(L, id);
    lua_rawset(L, 1);
    return 0;
}

const MethodEntry ieffect_methods[] = {
    {"ScaleEmitter",            ieffect_ScaleEmitter},
    {"OffsetEmitter",           ieffect_OffsetEmitter},
    {"SetEmitterParam",         ieffect_SetEmitterParam},
    {"SetEmitterCurveParam",    ieffect_SetEmitterCurveParam},
    {"ResizeEmitterCurve",      ieffect_ResizeEmitterCurve},
    {"Destroy",                 ieffect_Destroy},
    {nullptr, nullptr},
};

// What CreateDecal answers is an effect here.
const MethodEntry decal_handle_methods[] = {
    {"Destroy",                 ieffect_Destroy},
    {nullptr, nullptr},
};

} // namespace osc::lua
