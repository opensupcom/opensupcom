#include "renderer/emitter_blueprint.hpp"

#include <algorithm>
#include <random>
#include <cmath>
#include <cstdlib>
#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

namespace osc::renderer {

EmitterBlueprintCache& match_emitter_blueprints() {
    static EmitterBlueprintCache of_match;
    return of_match;
}

// -- Curves --

f32 EmitterCurve::sample(f32 t) const {
    if (keys.empty()) return 0.0f;
    if (keys.size() == 1) return keys[0].y;

    t = std::clamp(t, 0.0f, x_range);

    // The two points around t.
    for (size_t i = 0; i + 1 < keys.size(); ++i) {
        if (t <= keys[i + 1].x) {
            f32 span = keys[i + 1].x - keys[i].x;
            if (span <= 0.0f) return keys[i].y;
            f32 frac = (t - keys[i].x) / span;
            return keys[i].y + frac * (keys[i + 1].y - keys[i].y);
        }
    }
    return keys.back().y;
}

f32 random_fraction() {
    static std::mt19937 stream;
    return static_cast<f32>(stream()) / static_cast<f32>(std::mt19937::max());
}

f32 EmitterCurve::sample_random(f32 t) const {
    if (keys.empty()) return 0.0f;
    if (keys.size() == 1) {
        f32 variance = keys[0].z;
        f32 r = random_fraction();
        // y + z * (random - 0.5): z is the whole width, not half of it (Moho 0x101031d0).
        return keys[0].y + variance * (r - 0.5f);
    }

    t = std::clamp(t, 0.0f, x_range);

    for (size_t i = 0; i + 1 < keys.size(); ++i) {
        if (t <= keys[i + 1].x) {
            f32 span = keys[i + 1].x - keys[i].x;
            f32 frac = (span > 0.0f) ? (t - keys[i].x) / span : 0.0f;
            f32 y = keys[i].y + frac * (keys[i + 1].y - keys[i].y);
            f32 z = keys[i].z + frac * (keys[i + 1].z - keys[i].z);
            f32 r = random_fraction();
            return y + z * (r - 0.5f);
        }
    }

    f32 variance = keys.back().z;
    f32 r = random_fraction();
    return keys.back().y + variance * (r - 0.5f);
}

EmitterCurve EmitterCurve::lasting(f32 ticks) const {
    if (x_range <= 0.0f) return *this;
    EmitterCurve stretched = *this;
    for (auto& key : stretched.keys) key.x *= ticks / x_range;
    stretched.x_range = ticks;
    return stretched;
}

// -- For a running emitter --

const EmitterCurve& EmitterBlueprintData::curve(sim::EmitterCurveId id) const {
    using Id = sim::EmitterCurveId;
    switch (id) {
    case Id::DirectionX: return x_direction;
    case Id::DirectionY: return y_direction;
    case Id::DirectionZ: return z_direction;
    case Id::EmitRate: return emit_rate;
    case Id::Lifetime: return lifetime_curve;
    case Id::Velocity: return velocity;
    case Id::AccelX: return x_accel;
    case Id::AccelY: return y_accel;
    case Id::AccelZ: return z_accel;
    case Id::Resistance: return resistance;
    case Id::Size: return size_curve;
    case Id::PositionX: return x_pos;
    case Id::PositionY: return y_pos;
    case Id::PositionZ: return z_pos;
    case Id::BeginSize: return start_size;
    case Id::EndSize: return end_size;
    case Id::Rotation: return initial_rotation;
    case Id::RotationRate: return rotation_rate;
    case Id::FrameRate: return frame_rate;
    case Id::TextureSelection: return texture_selection;
    case Id::RampSelection: return ramp_selection;
    case Id::Count: break;
    }
    static const EmitterCurve empty;
    return empty;
}

sim::EmitterParams EmitterBlueprintData::params() const {
    using P = sim::EmitterParam;
    sim::EmitterParams out{};
    const auto set = [&out](P param, f32 value) {
        out[static_cast<size_t>(param)] = value;
    };
    const auto flag = [&set](P param, bool on) { set(param, on ? 1.0f : 0.0f); };
    set(P::Lifetime, lifetime);
    set(P::RepeatTime, repeattime);
    set(P::TickIncrement, 1.0f);
    set(P::BlendMode, static_cast<f32>(blendmode));
    set(P::FrameCount, static_cast<f32>(texture_frame_count));
    flag(P::UseLocalVelocity, local_velocity);
    flag(P::UseLocalAcceleration, local_acceleration);
    flag(P::UseGravity, gravity);
    flag(P::AlignRotation, align_rotation);
    flag(P::InterpolateEmission, interpolate_emission);
    set(P::TextureStripCount, static_cast<f32>(texture_strip_count));
    flag(P::AlignToBone, align_to_bone);
    set(P::SortOrder, sort_order);
    flag(P::Flat, flat);
    set(P::Scale, 1.0f);
    set(P::LodCutoff, lod_cutoff);
    flag(P::EmitIfVisible, emit_if_visible);
    flag(P::CatchupEmit, catchup_emit);
    flag(P::CreateIfVisible, create_if_visible);
    flag(P::SnapToWaterline, snap_to_waterline);
    flag(P::OnlyEmitOnWater, only_emit_on_water);
    flag(P::ParticleResistance, particle_resistance);
    return out;
}

// -- Reading fields --

static f32 lua_field_f32(lua_State* L, int table_idx, const char* name,
                         f32 fallback = 0.0f) {
    lua_pushstring(L, name);
    lua_rawget(L, table_idx);
    f32 val = lua_isnumber(L, -1) ? static_cast<f32>(lua_tonumber(L, -1))
                                  : fallback;
    lua_pop(L, 1);
    return val;
}

static bool lua_field_bool(lua_State* L, int table_idx, const char* name,
                           bool fallback = false) {
    lua_pushstring(L, name);
    lua_rawget(L, table_idx);
    bool val = lua_isboolean(L, -1) ? (lua_toboolean(L, -1) != 0) : fallback;
    lua_pop(L, 1);
    return val;
}

static std::string lua_field_string(lua_State* L, int table_idx,
                                    const char* name,
                                    const char* fallback = "") {
    lua_pushstring(L, name);
    lua_rawget(L, table_idx);
    std::string val;
    if (lua_type(L, -1) == LUA_TSTRING) {
        val = lua_tostring(L, -1);
    } else {
        val = fallback;
    }
    lua_pop(L, 1);
    return val;
}

static u32 lua_field_u32(lua_State* L, int table_idx, const char* name,
                         u32 fallback = 0) {
    lua_pushstring(L, name);
    lua_rawget(L, table_idx);
    u32 val = lua_isnumber(L, -1) ? static_cast<u32>(lua_tonumber(L, -1))
                                  : fallback;
    lua_pop(L, 1);
    return val;
}

// -- Reading a curve --

EmitterCurve EmitterBlueprintCache::parse_curve(lua_State* L, int table_idx,
                                                const char* field_name) {
    EmitterCurve curve;

    lua_pushstring(L, field_name);
    lua_rawget(L, table_idx);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return curve;
    }
    int curve_idx = lua_gettop(L);

    curve.x_range = lua_field_f32(L, curve_idx, "XRange", 1.0f);

    // Its points.
    lua_pushstring(L, "Keys");
    lua_rawget(L, curve_idx);
    if (lua_istable(L, -1)) {
        int keys_idx = lua_gettop(L);
        int n = luaL_getn(L, keys_idx);
        curve.keys.reserve(static_cast<size_t>(n));
        for (int i = 1; i <= n; ++i) {
            lua_rawgeti(L, keys_idx, i);
            if (lua_istable(L, -1)) {
                int key_idx = lua_gettop(L);
                CurveKey k;
                k.x = lua_field_f32(L, key_idx, "x");
                k.y = lua_field_f32(L, key_idx, "y");
                k.z = lua_field_f32(L, key_idx, "z");
                curve.keys.push_back(k);
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1); // Keys

    lua_pop(L, 1); // curve table
    return curve;
}

// -- Reading a blueprint --

EmitterBlueprintData EmitterBlueprintCache::parse_from_lua(lua_State* L,
                                                           int table_idx) {
    EmitterBlueprintData bp;

    bp.lifetime = lua_field_f32(L, table_idx, "Lifetime", 1.0f);
    // "Repeattime" with a small t, as the files have it. It is how long a curve goes until it
    // begins again, and does not switch anything on.
    bp.repeattime = lua_field_f32(L, table_idx, "Repeattime", 1.0f);
    bp.texture_frame_count =
        lua_field_u32(L, table_idx, "TextureFramecount", 1);
    bp.texture_strip_count =
        lua_field_u32(L, table_idx, "TextureStripcount", 1);
    bp.blendmode = lua_field_u32(L, table_idx, "Blendmode", 0);
    bp.blendmode = lua_field_u32(L, table_idx, "BlendMode", bp.blendmode);
    bp.lod_cutoff = lua_field_f32(L, table_idx, "LODCutoff", 100.0f);
    bp.sort_order = lua_field_f32(L, table_idx, "SortOrder", 0.0f);

    // A beam is 10 long and 1 thick by itself (exe 0x005159f0).
    bp.beam_thickness = lua_field_f32(L, table_idx, "Thickness", 1.0f);
    bp.beam_length = lua_field_f32(L, table_idx, "Length", 10.0f);
    bp.beam_repeat_rate = lua_field_f32(L, table_idx, "RepeatRate", 0.0f);
    bp.beam_u_shift = lua_field_f32(L, table_idx, "UShift", 0.0f);
    bp.beam_v_shift = lua_field_f32(L, table_idx, "VShift", 0.0f);
    bp.beam_blend = lua_field_u32(L, table_idx, "Blendmode", 3);
    auto beam_color = [&](const char* field, std::array<f32, 4>& color) {
        lua_pushstring(L, field);
        lua_rawget(L, table_idx);
        if (lua_istable(L, -1)) {
            const int index = lua_gettop(L);
            const char* components[] = {"x", "y", "z", "w"};
            for (int i = 0; i < 4; ++i)
                color[i] = lua_field_f32(L, index, components[i], color[i]);
        }
        lua_pop(L, 1);
    };
    beam_color("StartColor", bp.beam_start_color);
    beam_color("EndColor", bp.beam_end_color);

    // A TrailEmitterBlueprint has fields of its own and hardly any curves.
    bp.trail_length = lua_field_f32(L, table_idx, "TrailLength", 0.0f);
    bp.trail_size = lua_field_f32(L, table_idx, "Size", 0.0f);
    bp.texture_repeat_rate =
        lua_field_f32(L, table_idx, "TextureRepeatRate", 1.0f);

    // Switches, with the engine's own defaults (Moho 0x100fc339, 0x100fcde3).
    bp.at_fidelity = {lua_field_bool(L, table_idx, "LowFidelity", true),
                      lua_field_bool(L, table_idx, "MedFidelity", true),
                      lua_field_bool(L, table_idx, "HighFidelity", true)};
    bp.local_velocity =
        lua_field_bool(L, table_idx, "LocalVelocity", true);
    bp.local_acceleration =
        lua_field_bool(L, table_idx, "LocalAcceleration", false);
    bp.gravity = lua_field_bool(L, table_idx, "Gravity", false);
    bp.particle_resistance =
        lua_field_bool(L, table_idx, "ParticleResistance", false);
    bp.align_rotation =
        lua_field_bool(L, table_idx, "AlignRotation", false);
    bp.align_to_bone = lua_field_bool(L, table_idx, "AlignToBone", false);
    bp.flat = lua_field_bool(L, table_idx, "Flat", false);
    bp.emit_if_visible =
        lua_field_bool(L, table_idx, "EmitIfVisible", true);
    bp.catchup_emit = lua_field_bool(L, table_idx, "CatchupEmit", true);
    bp.snap_to_waterline =
        lua_field_bool(L, table_idx, "SnapToWaterline", true);
    bp.create_if_visible =
        lua_field_bool(L, table_idx, "CreateIfVisible", false);
    bp.only_emit_on_water =
        lua_field_bool(L, table_idx, "OnlyEmitOnWater", false);
    bp.interpolate_emission =
        lua_field_bool(L, table_idx, "InterpolateEmission", true);

    // "Texture" for an emitter, "TextureName" for a beam.
    bp.texture_path =
        lua_field_string(L, table_idx, "Texture", "");
    if (bp.texture_path.empty()) {
        bp.texture_path =
            lua_field_string(L, table_idx, "TextureName", "");
    }
    bp.ramp_texture_path =
        lua_field_string(L, table_idx, "RampTexture", "");
    bp.repeat_texture_path =
        lua_field_string(L, table_idx, "RepeatTexture", "");

    // Emitters write `Blendmode` and trails `BlendMode`. Both are read above.

    bp.emit_rate = parse_curve(L, table_idx, "EmitRateCurve");
    bp.x_direction = parse_curve(L, table_idx, "XDirectionCurve");
    bp.y_direction = parse_curve(L, table_idx, "YDirectionCurve");
    bp.z_direction = parse_curve(L, table_idx, "ZDirectionCurve");
    bp.velocity = parse_curve(L, table_idx, "VelocityCurve");
    bp.x_accel = parse_curve(L, table_idx, "XAccelCurve");
    bp.y_accel = parse_curve(L, table_idx, "YAccelCurve");
    bp.z_accel = parse_curve(L, table_idx, "ZAccelCurve");
    bp.resistance = parse_curve(L, table_idx, "ResistanceCurve");
    bp.x_pos = parse_curve(L, table_idx, "XPosCurve");
    bp.y_pos = parse_curve(L, table_idx, "YPosCurve");
    bp.z_pos = parse_curve(L, table_idx, "ZPosCurve");

    bp.lifetime_curve = parse_curve(L, table_idx, "LifetimeCurve");
    bp.start_size = parse_curve(L, table_idx, "StartSizeCurve");
    bp.end_size = parse_curve(L, table_idx, "EndSizeCurve");
    bp.size_curve = parse_curve(L, table_idx, "SizeCurve");
    bp.initial_rotation =
        parse_curve(L, table_idx, "InitialRotationCurve");
    bp.rotation_rate = parse_curve(L, table_idx, "RotationRateCurve");
    bp.frame_rate = parse_curve(L, table_idx, "FrameRateCurve");
    bp.texture_selection =
        parse_curve(L, table_idx, "TextureSelectionCurve");
    bp.ramp_selection = parse_curve(L, table_idx, "RampSelectionCurve");

    return bp;
}

// -- Loading --

const EmitterBlueprintData*
EmitterBlueprintCache::get(const std::string& bp_path, lua_State* L) {
    auto it = cache_.find(bp_path);
    if (it != cache_.end()) {
        return &it->second;
    }
    if (invalid_.contains(bp_path)) return nullptr;

    // The file is only a call, EmitterBlueprint { ... } or one of the two others, and returns
    // nothing. So these three globals are replaced for the time of the dofile by functions that
    // keep the table and say which of them it was, and are put back afterwards.

    static constexpr const char* CAPTURE_KEY = "osc_emitter_bp_capture";
    static constexpr const char* CAPTURE_CLASS_KEY = "osc_emitter_bp_class";

    // In the order of EmitterClass.
    struct ClassEntry { const char* global; int tag; };
    static constexpr ClassEntry CLASS_ENTRIES[3] = {
        {"EmitterBlueprint",        0}, // Billboard
        {"TrailEmitterBlueprint",   1}, // Trail
        {"BeamBlueprint",           2}, // Beam
    };

    int top = lua_gettop(L);

    // What the names had before, or that they had nothing.
    auto save_global = [&](const char* name) -> int {
        lua_pushstring(L, name);
        lua_rawget(L, LUA_GLOBALSINDEX);
        return luaL_ref(L, LUA_REGISTRYINDEX); // LUA_NOREF if it was nil
    };
    int saved_refs[3] = {
        save_global(CLASS_ENTRIES[0].global),
        save_global(CLASS_ENTRIES[1].global),
        save_global(CLASS_ENTRIES[2].global),
    };

    lua_pushstring(L, CAPTURE_KEY);
    lua_pushnil(L);
    lua_rawset(L, LUA_GLOBALSINDEX);
    lua_pushstring(L, CAPTURE_CLASS_KEY);
    lua_pushnil(L);
    lua_rawset(L, LUA_GLOBALSINDEX);

    // Each has its class as upvalue 1.
    for (const auto& ce : CLASS_ENTRIES) {
        lua_pushstring(L, ce.global);     // globals key
        lua_pushnumber(L, static_cast<lua_Number>(ce.tag)); // upvalue 1
        lua_pushcclosure(L, [](lua_State* Ls) -> int {
            const int cls = static_cast<int>(lua_tonumber(Ls, lua_upvalueindex(1)));
            if (lua_istable(Ls, 1)) {
                lua_pushstring(Ls, CAPTURE_KEY);
                lua_pushvalue(Ls, 1);     // copy table arg
                lua_rawset(Ls, LUA_GLOBALSINDEX);
                lua_pushstring(Ls, CAPTURE_CLASS_KEY);
                lua_pushnumber(Ls, static_cast<lua_Number>(cls));
                lua_rawset(Ls, LUA_GLOBALSINDEX);
            }
            return 1; // pass table through (dofile's return is unused)
        }, 1);
        lua_rawset(L, LUA_GLOBALSINDEX);
    }

    // Puts the three back.
    auto restore_globals = [&]() {
        for (int i = 0; i < 3; ++i) {
            if (saved_refs[i] != LUA_NOREF) {
                lua_rawgeti(L, LUA_REGISTRYINDEX, saved_refs[i]);
            } else {
                lua_pushnil(L);
            }
            lua_pushstring(L, CLASS_ENTRIES[i].global);
            lua_insert(L, -2);
            lua_rawset(L, LUA_GLOBALSINDEX);
            if (saved_refs[i] != LUA_NOREF) {
                luaL_unref(L, LUA_REGISTRYINDEX, saved_refs[i]);
            }
        }
    };

    // The path as an argument and not as part of a text.
    bool dofile_ok = false;
    {
        lua_pushstring(L, "dofile");
        lua_rawget(L, LUA_GLOBALSINDEX);
        lua_pushstring(L, bp_path.c_str());
        if (lua_pcall(L, 1, 0, 0) == 0) {
            dofile_ok = true;
        } else {
            spdlog::warn("EmitterBlueprint: failed to load {}: {}",
                         bp_path, lua_tostring(L, -1));
        }
    }

    // The table and the class.
    lua_pushstring(L, CAPTURE_KEY);
    lua_rawget(L, LUA_GLOBALSINDEX);

    bool have_table = dofile_ok && lua_istable(L, -1);
    if (!have_table) {
        if (dofile_ok) {
            spdlog::warn("EmitterBlueprint: {} did not define an "
                         "EmitterBlueprint/TrailEmitterBlueprint/BeamBlueprint "
                         "table", bp_path);
        }
        // Everything as before.
        lua_pushstring(L, CAPTURE_KEY);
        lua_pushnil(L);
        lua_rawset(L, LUA_GLOBALSINDEX);
        lua_pushstring(L, CAPTURE_CLASS_KEY);
        lua_pushnil(L);
        lua_rawset(L, LUA_GLOBALSINDEX);
        restore_globals();
        lua_settop(L, top);
        invalid_.insert(bp_path);
        return nullptr;
    }

    EmitterBlueprintData data = parse_from_lua(L, lua_gettop(L));
    data.blueprint_id = bp_path;

    // Without a class it is a billboard.
    {
        lua_pushstring(L, CAPTURE_CLASS_KEY);
        lua_rawget(L, LUA_GLOBALSINDEX);
        int tag = lua_isnumber(L, -1) ? static_cast<int>(lua_tonumber(L, -1)) : 0;
        lua_pop(L, 1);
        if (tag >= 0 && tag <= 2) {
            data.bp_class = static_cast<EmitterClass>(tag);
        }
    }

    // Everything as before.
    if (data.bp_class == EmitterClass::Beam)
        data.lod_cutoff = lua_field_f32(L, lua_gettop(L), "LODCutoff", 200.0f);
    lua_pushstring(L, CAPTURE_KEY);
    lua_pushnil(L);
    lua_rawset(L, LUA_GLOBALSINDEX);
    lua_pushstring(L, CAPTURE_CLASS_KEY);
    lua_pushnil(L);
    lua_rawset(L, LUA_GLOBALSINDEX);
    restore_globals();
    lua_settop(L, top);

    auto [ins, _] = cache_.emplace(bp_path, std::move(data));
    return &ins->second;
}

} // namespace osc::renderer
