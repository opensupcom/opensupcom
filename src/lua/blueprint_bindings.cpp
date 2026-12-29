#include "lua/blueprint_bindings.hpp"
#include "map/footprint.hpp"
#include "lua/lua_state.hpp"
#include "blueprints/blueprint_store.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <vector>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::lua {

static int register_blueprint(lua_State* L, blueprints::BlueprintType type) {
    luaL_checktype(L, 1, LUA_TTABLE);
    auto* store = LuaState::get_blueprint_store(L);
    if (!store) {
        return luaL_error(L, "BlueprintStore not initialized");
    }
    store->register_blueprint(L, type, 1);
    return 0;
}

// What the engine adds to a unit's blueprint after it has been read. Retail reads a blueprint
// into a structure of its own whose constructor gives every field a value, and the scripts rely
// on that: they read fields the file leaves out. The table is changed in place, so everybody
// sees the additions. Fields that are missing get retail's value; only the skirt is rewritten
// even if it is there, as in retail.

// Makes parent[key] a table if it is none, leaves it on the stack and returns its index.
static int ensure_table_field(lua_State* L, int parent, const char* key) {
    lua_pushstring(L, key);
    lua_rawget(L, parent);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushstring(L, key);
        lua_pushvalue(L, -2);   // the new table
        lua_rawset(L, parent);  // parent[key] = new table
    }
    return lua_gettop(L);
}

static bool read_number_field(lua_State* L, int tbl, const char* key,
                              double* out) {
    lua_pushstring(L, key);
    lua_rawget(L, tbl);
    bool ok = lua_isnumber(L, -1) != 0;
    if (ok) *out = lua_tonumber(L, -1);
    lua_pop(L, 1);
    return ok;
}

static void default_number_field(lua_State* L, int tbl, const char* key,
                                 double value) {
    lua_pushstring(L, key);
    lua_rawget(L, tbl);
    bool present = lua_isnumber(L, -1) != 0;
    lua_pop(L, 1);
    if (!present) {
        lua_pushstring(L, key);
        lua_pushnumber(L, value);
        lua_rawset(L, tbl);
    }
}

// Even if there is a value already.
static void set_number_field(lua_State* L, int tbl, const char* key,
                             double value) {
    lua_pushstring(L, key);
    lua_pushnumber(L, value);
    lua_rawset(L, tbl);
}

static void default_string_field(lua_State* L, int tbl, const char* key,
                                 const char* value) {
    lua_pushstring(L, key);
    lua_rawget(L, tbl);
    bool present = lua_isstring(L, -1) != 0;
    lua_pop(L, 1);
    if (!present) {
        lua_pushstring(L, key);
        lua_pushstring(L, value);
        lua_rawset(L, tbl);
    }
}

// Only if there is nothing: false is a value, and so is a number.
static void default_bool_field(lua_State* L, int tbl, const char* key,
                               bool value) {
    lua_pushstring(L, key);
    lua_rawget(L, tbl);
    bool absent = lua_isnil(L, -1);
    lua_pop(L, 1);
    if (absent) {
        lua_pushstring(L, key);
        lua_pushboolean(L, value ? 1 : 0);
        lua_rawset(L, tbl);
    }
}

static const char* read_string_field(lua_State* L, int tbl, const char* key) {
    lua_pushstring(L, key);
    lua_rawget(L, tbl);
    const char* s = lua_isstring(L, -1) ? lua_tostring(L, -1) : nullptr;
    lua_pop(L, 1);
    return s;  // points into the blueprint's own interned string, not the stack
}

static void default_table_field(lua_State* L, int tbl, const char* key) {
    lua_pushstring(L, key);
    lua_rawget(L, tbl);
    bool present = lua_istable(L, -1);
    lua_pop(L, 1);
    if (!present) {
        lua_pushstring(L, key);
        lua_newtable(L);
        lua_rawset(L, tbl);
    }
}

// The footprints of footprints.lua: a unit that moves on the ground or the water gets the one
// nearest in size, by the larger of the two differences, among those with exactly its layers;
// the first of equals (Moho 0x10117ea0). Which layers a motion type has: map::walked_layers.
struct FootprintSpec {
    int x;
    int z;
    int layer;
    int flags;
    // What the ground must be like. Left out they stay 0 (Moho 0x10115c91).
    double max_slope;
    double min_water_depth;
    double max_water_depth;
};

// From the last call of SpecFootprints, which replaces the list.
static std::vector<FootprintSpec> g_footprint_specs;

// One warning for each time that blueprints are loaded.
static bool g_warned_no_footprint_specs = false;

static void apply_unit_blueprint_defaults(lua_State* L, int bp) {
    // -- Footprint and skirt --
    // Worked out in retail's order (Moho 0x1010d4e0, 0x10100a70, 0x1010dcc0): a footprint of 0
    // becomes the size rounded up, the skirt's offset is never above 0, and the skirt is at
    // least as large as the footprint.
    {
        // A 0 in the file counts as missing. SizeX and SizeZ are 1 if not stated.
        double top_sx = 1.0, top_sz = 1.0;
        read_number_field(L, bp, "SizeX", &top_sx);
        read_number_field(L, bp, "SizeZ", &top_sz);

        double fp_x = 0, fp_z = 0;
        {
            int fp = ensure_table_field(L, bp, "Footprint");
            read_number_field(L, fp, "SizeX", &fp_x);
            read_number_field(L, fp, "SizeZ", &fp_z);
            if (fp_x == 0) {
                fp_x = std::ceil(top_sx);
                set_number_field(L, fp, "SizeX", fp_x);
            }
            if (fp_z == 0) {
                fp_z = std::ceil(top_sz);
                set_number_field(L, fp, "SizeZ", fp_z);
            }
            lua_pop(L, 1); // Footprint
        }

        // Before the skirt, which reads the result. Only for what can move.
        {
            double maxspeed = 0;
            const char* mt = nullptr;
            lua_pushstring(L, "Physics");
            lua_rawget(L, bp);
            if (lua_istable(L, -1)) {
                int phys_ro = lua_gettop(L);
                read_number_field(L, phys_ro, "MaxSpeed", &maxspeed);
                mt = read_string_field(L, phys_ro, "MotionType");
                // The string belongs to the blueprint, so it stays valid.
            }
            const int caps = mt ? map::walked_layers(mt) : 0;
            lua_pop(L, 1); // Physics

            if (maxspeed != 0.0 && (caps & 0xf) != 0 &&
                g_footprint_specs.empty()) {
                // Said, because without the list every unit would keep a wrong footprint.
                if (!g_warned_no_footprint_specs) {
                    g_warned_no_footprint_specs = true;
                    const char* id = read_string_field(L, bp, "BlueprintId");
                    spdlog::warn(
                        "Mobile unit blueprint '{}' registered with no "
                        "footprint specs loaded: /lua/footprints.lua has not "
                        "run, so mobile units keep their unsnapped footprints "
                        "(reported once per blueprint load)",
                        id ? id : "?");
                }
            } else if (maxspeed != 0.0 && (caps & 0xf) != 0) {
                const FootprintSpec* best = nullptr;
                int best_score = 0x7fff; // retail's initial best (0x10117eaf)
                for (const auto& s : g_footprint_specs) {
                    if (s.layer != caps) continue; // EXACT byte equality
                    const int score = std::max(
                        std::abs(s.x - static_cast<int>(fp_x)),
                        std::abs(s.z - static_cast<int>(fp_z)));
                    if (score < best_score) { // strict: first in list wins ties
                        best_score = score;
                        best = &s;
                    }
                }
                if (best) {
                    fp_x = best->x;
                    fp_z = best->z;
                    int fp = ensure_table_field(L, bp, "Footprint");
                    set_number_field(L, fp, "SizeX", fp_x);
                    set_number_field(L, fp, "SizeZ", fp_z);
                    set_number_field(L, fp, "Flags", best->flags);
                    // The whole record is copied (exe 0x1010dd5a). Scripts see all of it but
                    // MaxWaterDepth; ours is in the table because that is how it gets to the
                    // unit.
                    set_number_field(L, fp, "OccupancyCaps", best->layer);
                    set_number_field(L, fp, "MaxSlope", best->max_slope);
                    set_number_field(L, fp, "MinWaterDepth", best->min_water_depth);
                    set_number_field(L, fp, "MaxWaterDepth", best->max_water_depth);
                    lua_pop(L, 1); // Footprint
                } else {
                    // As retail warns.
                    spdlog::warn("no footprint in the list fits {}", mt);
                }
            }
        }

        // The scripts of the AI reckon with the skirt of every unit, so it has to be there.
        int phys = ensure_table_field(L, bp, "Physics");
        double skirt_x = 0, skirt_z = 0, off_x = 0, off_z = 0;
        read_number_field(L, phys, "SkirtSizeX", &skirt_x);
        read_number_field(L, phys, "SkirtSizeZ", &skirt_z);
        read_number_field(L, phys, "SkirtOffsetX", &off_x);
        read_number_field(L, phys, "SkirtOffsetZ", &off_z);
        set_number_field(L, phys, "SkirtSizeX", std::max(skirt_x, fp_x));
        set_number_field(L, phys, "SkirtSizeZ", std::max(skirt_z, fp_z));
        set_number_field(L, phys, "SkirtOffsetX", std::min(off_x, 0.0));
        set_number_field(L, phys, "SkirtOffsetZ", std::min(off_z, 0.0));
        lua_pop(L, 1); // Physics
    }

    // -- General.UpgradesFrom, UpgradesTo, UpgradesFromBase --
    // UpgradesFrom and UpgradesFromBase are 'none' and UpgradesTo is '' if not stated (Moho
    // 0x1010d830). The build panel compares them: without that every building would count as an
    // upgrade of the selected unit.
    {
        int general = ensure_table_field(L, bp, "General");
        default_string_field(L, general, "UpgradesFrom", "none");
        // Empty and not 'none': the scripts compare it with ''.
        default_string_field(L, general, "UpgradesTo", "");
        default_string_field(L, general, "UpgradesFromBase", "none");
        lua_pop(L, 1); // General
    }

    // -- Intel --
    // The scripts read all of these without asking whether they are there. The radii are 0 but
    // for the two below (Moho 0x1010e350).
    {
        int intel = ensure_table_field(L, bp, "Intel");
        default_number_field(L, intel, "RadarRadius", 0);
        default_number_field(L, intel, "SonarRadius", 0);
        default_number_field(L, intel, "OmniRadius", 0);
        default_number_field(L, intel, "RadarStealthFieldRadius", 0);
        default_number_field(L, intel, "SonarStealthFieldRadius", 0);
        default_number_field(L, intel, "CloakFieldRadius", 0);
        default_table_field(L, intel, "JamRadius");
        default_table_field(L, intel, "SpoofRadius");
        // 10 and not 0 (Moho 0x1010e350), so a mass extractor sees the ground around it.
        default_number_field(L, intel, "VisionRadius", 10);
        default_number_field(L, intel, "WaterVisionRadius", 10);
        lua_pop(L, 1); // Intel
    }

    // -- Numbers for the panel of a unit --
    // The panel prints them without asking, also for buildings. An error there would keep the
    // build button from working.
    {
        int physics = ensure_table_field(L, bp, "Physics");
        default_number_field(L, physics, "MaxSpeed", 0);
        default_number_field(L, physics, "MaxAcceleration", 0);
        default_number_field(L, physics, "TurnRate", 0);

        // A negative number stands for "as fast as forward" (Moho 0x1010db00, 0x1010dcc0). A
        // unit without a speed keeps the -1.
        {
            double max_speed = 0;
            read_number_field(L, physics, "MaxSpeed", &max_speed);
            double rev = -1.0;
            read_number_field(L, physics, "MaxSpeedReverse", &rev);
            if (rev < 0.0) {
                lua_pushstring(L, "MaxSpeedReverse");
                lua_pushnumber(L, max_speed != 0.0 ? max_speed : -1.0);
                lua_rawset(L, physics);
            }
        }

        // What it steers by: the constructor's values (exe 0x00525c3b to 0x00525c6e).
        default_number_field(L, physics, "TurnRadius", 5.0);
        default_number_field(L, physics, "RotateOnSpotThreshold", 0.5);
        default_number_field(L, physics, "LayerChangeOffsetHeight", -0.1);
        default_number_field(L, physics, "Elevation", 0);
        // BackUpDistance is -1 there (0x00525c61), and what is below 0 becomes
        // three times the unit's length (0x00525f9b, FAF 0x0051f49b): to a place
        // nearer than that behind it, it drives backwards.
        {
            double length = 1.0, back = -1.0;
            read_number_field(L, bp, "SizeZ", &length);
            read_number_field(L, physics, "BackUpDistance", &back);
            if (back < 0.0) set_number_field(L, physics, "BackUpDistance", length * 3.0);
        }
        lua_pop(L, 1); // Physics
    }

    // -- AI --
    // The constructor's values (exe 0x005262f4 to 0x00526394). GuardFormationName and
    // TargetBones are asked for where they are used.
    {
        int ai = ensure_table_field(L, bp, "AI");
        default_number_field(L, ai, "GuardScanRadius", 25.0);
        default_number_field(L, ai, "GuardReturnRadius", 50.0);
        default_number_field(L, ai, "StagingPlatformScanRadius", 300.0);
        default_number_field(L, ai, "RefuelingMultiplier", 1.0);
        default_number_field(L, ai, "RefuelingRepairAmount", 20.0);
        default_number_field(L, ai, "RepairConsumeEnergy", 2.0);
        default_number_field(L, ai, "RepairConsumeMass", 0.5);
        lua_pop(L, 1); // AI
    }

    // -- Air --
    // The constructor's values (Moho 0x1010d960, exe 0x00527a40), for every unit and not only
    // for aircraft: the panel asks them of all.
    {
        // For the numbers worked out below.
        double phys_max_speed = 0;
        bool motion_is_air = false;
        {
            int physics = ensure_table_field(L, bp, "Physics");
            read_number_field(L, physics, "MaxSpeed", &phys_max_speed);
            const char* mt = read_string_field(L, physics, "MotionType");
            motion_is_air = mt && std::strcmp(mt, "RULEUMT_Air") == 0;
            lua_pop(L, 1); // Physics
        }
        double size_z = 1.0;
        read_number_field(L, bp, "SizeZ", &size_z);

        int air = ensure_table_field(L, bp, "Air");

        default_bool_field(L, air, "CanFly", false);
        default_bool_field(L, air, "Winged", false);
        default_bool_field(L, air, "FlyInWater", false);
        default_number_field(L, air, "AutoLandTime", 0);
        default_number_field(L, air, "MaxAirspeed", 0);
        default_number_field(L, air, "MinAirspeed", 0);
        default_number_field(L, air, "TurnSpeed", 1.0);
        default_number_field(L, air, "CombatTurnSpeed", 1.0);
        default_number_field(L, air, "StartTurnDistance", 0);
        default_number_field(L, air, "TightTurnMultiplier", 1.0);
        default_number_field(L, air, "SustainedTurnThreshold", 10.0);
        default_number_field(L, air, "LiftFactor", 5.0);
        default_number_field(L, air, "BankFactor", 0.5);
        default_bool_field(L, air, "BankForward", false);
        default_number_field(L, air, "EngageDistance", 0);
        default_number_field(L, air, "BreakOffTrigger", 0);
        default_number_field(L, air, "BreakOffDistance", 0);
        default_bool_field(L, air, "BreakOffIfNearNewTarget", false);
        default_number_field(L, air, "KMove", 1.0);
        default_number_field(L, air, "KMoveDamping", 1.0);
        default_number_field(L, air, "KLift", 1.0);
        default_number_field(L, air, "KLiftDamping", 1.0);
        default_number_field(L, air, "KTurn", 3.0);
        default_number_field(L, air, "KTurnDamping", 3.0);
        default_number_field(L, air, "KRoll", 3.0);
        default_number_field(L, air, "KRollDamping", 3.0);
        default_number_field(L, air, "CirclingTurnMult", 3.0);
        default_number_field(L, air, "CirclingRadiusChangeMinRatio", 0.6);
        default_number_field(L, air, "CirclingRadiusChangeMaxRatio", 0.9);
        default_number_field(L, air, "CirclingRadiusVsAirMult", 1.0);
        default_number_field(L, air, "CirclingElevationChangeRatio", 0.25);
        default_number_field(L, air, "CirclingFlightChangeFrequency", 2.0);
        default_bool_field(L, air, "CirclingDirChange", true);
        default_bool_field(L, air, "HoverOverAttack", false);
        default_number_field(L, air, "RandomBreakOffDistanceMult", 1.5);
        default_number_field(L, air, "RandomMinChangeCombatStateTime", 3.0);
        default_number_field(L, air, "RandomMaxChangeCombatStateTime", 6.0);
        default_number_field(L, air, "TransportHoverHeight", 0);
        default_number_field(L, air, "PredictAheadForBombDrop", 0);

        // Worked out from the others, after they have their values (Moho 0x1010da90).
        {
            // 1. CanFly, if not stated, comes from the motion type.
            lua_pushstring(L, "CanFly");
            lua_rawget(L, air);
            const bool can_fly_authored = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            bool can_fly = can_fly_authored;
            if (!can_fly && motion_is_air) {
                can_fly = true;
                lua_pushstring(L, "CanFly");
                lua_pushboolean(L, 1);
                lua_rawset(L, air);
            }

            // 2. MaxAirspeed is MaxSpeed for what flies and states none.
            double max_air = 0;
            read_number_field(L, air, "MaxAirspeed", &max_air);
            if (max_air == 0.0 && can_fly && phys_max_speed != 0.0) {
                max_air = phys_max_speed;
                lua_pushstring(L, "MaxAirspeed");
                lua_pushnumber(L, max_air);
                lua_rawset(L, air);
            }

            // 3. MinAirspeed is MaxAirspeed, not 0.
            double min_air = 0;
            read_number_field(L, air, "MinAirspeed", &min_air);
            if (min_air == 0.0 && max_air != 0.0) {
                lua_pushstring(L, "MinAirspeed");
                lua_pushnumber(L, max_air);
                lua_rawset(L, air);
            }

            // 4. StartTurnDistance is three times SizeZ.
            double start_turn = 0;
            read_number_field(L, air, "StartTurnDistance", &start_turn);
            if (start_turn == 0.0) {
                lua_pushstring(L, "StartTurnDistance");
                lua_pushnumber(L, size_z * 3.0);
                lua_rawset(L, air);
            }
        }
        lua_pop(L, 1); // Air
    }

    // -- Defense --
    // Retail's constructor (Moho 0x1010e300) gives MaxHealth and Health 1 and RegenRate 0. FAF
    // makes blueprints without any Defense, and the panel prints MaxHealth. ThreatLevel is left
    // out on purpose: no script reads it.
    {
        int defense = ensure_table_field(L, bp, "Defense");
        default_number_field(L, defense, "MaxHealth", 1.0);
        default_number_field(L, defense, "Health", 1.0);
        default_number_field(L, defense, "RegenRate", 0);
        lua_pop(L, 1); // Defense
    }

    // -- Weapons --
    // Damage, DamageRadius, MinRadius and MaxRadius are 0 and RateOfFire is 1 in retail (Moho
    // 0x1010df30). BeamLifetime, MuzzleSalvoDelay and MuzzleSalvoSize are ours: the engine has
    // no such fields, but the panel reads them without asking.
    {
        lua_pushstring(L, "Weapon");
        lua_rawget(L, bp);
        if (lua_istable(L, -1)) {
            const int weapons = lua_gettop(L);
            const int n = luaL_getn(L, weapons);
            for (int i = 1; i <= n; i++) {
                lua_rawgeti(L, weapons, i);
                if (lua_istable(L, -1)) {
                    const int w = lua_gettop(L);
                    default_number_field(L, w, "Damage", 0);
                    default_number_field(L, w, "DamageRadius", 0);
                    default_number_field(L, w, "MinRadius", 0);
                    default_number_field(L, w, "MaxRadius", 0);
                    default_number_field(L, w, "RateOfFire", 1);
                    default_number_field(L, w, "BeamLifetime", 0);
                    default_number_field(L, w, "MuzzleSalvoDelay", 0);
                    default_number_field(L, w, "MuzzleSalvoSize", 1);

                    // An empty name, as in retail: the panel uses it as a key, and nil cannot
                    // be one.
                    default_string_field(L, w, "DisplayName", "");
                    // Likewise a key: FAF files every weapon under its Label (exe 0x00525fec).
                    default_string_field(L, w, "Label", "");
                }
                lua_pop(L, 1); // weapon entry
            }
        }
        lua_pop(L, 1); // Weapon (or nil)
    }
    {
        int general = ensure_table_field(L, bp, "General");
        // 1 and not 0 (Moho 0x1010d830). Most files leave it out, and 0 would mean that the
        // unit does not count.
        default_number_field(L, general, "CapCost", 1.0);
        lua_pop(L, 1); // General
    }

    // -- Defense.Shield --
    // There for every unit, since the scripts read ShieldSize without asking: 0, and
    // RegenAssistMult 1 (Moho 0x1010e2e0).
    {
        int defense = ensure_table_field(L, bp, "Defense");
        lua_pushstring(L, "Shield");
        lua_rawget(L, defense);
        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            lua_newtable(L);
            int shield = lua_gettop(L);
            lua_pushstring(L, "ShieldSize");
            lua_pushnumber(L, 0);
            lua_rawset(L, shield);
            lua_pushstring(L, "RegenAssistMult");
            lua_pushnumber(L, 1);
            lua_rawset(L, shield);
            lua_pushstring(L, "Shield");
            lua_pushvalue(L, shield);
            lua_rawset(L, defense);
            lua_pop(L, 1); // shield
        } else {
            lua_pop(L, 1); // existing Shield
        }
        lua_pop(L, 1); // Defense
    }

    // -- Transport --
    // There for every unit, with the constructor's values (Moho 0x1010e1d0). TransportClass is
    // 1.
    {
        int transport = ensure_table_field(L, bp, "Transport");
        default_number_field(L, transport, "TransportClass", 1);
        default_number_field(L, transport, "ClassGenericUpTo", 0);
        default_number_field(L, transport, "Class2AttachSize", 2);
        default_number_field(L, transport, "Class3AttachSize", 6);
        default_number_field(L, transport, "Class4AttachSize", 1);
        default_number_field(L, transport, "ClassSAttachSize", 0);
        default_bool_field(L, transport, "AirClass", false);
        default_number_field(L, transport, "StorageSlots", 0);
        default_number_field(L, transport, "DockingSlots", 0);
        default_number_field(L, transport, "RepairRate", 0);
        lua_pop(L, 1); // Transport
    }

    // -- Economy --
    // The constructor's values (Moho 0x1010e390). BuildableCategory stays away where it is
    // missing, because an empty one means something else to the build panel.
    {
        int economy = ensure_table_field(L, bp, "Economy");
        default_number_field(L, economy, "BuildCostEnergy", 0);
        default_number_field(L, economy, "BuildCostMass", 0);
        default_number_field(L, economy, "BuildRate", 1.0);
        default_number_field(L, economy, "BuildTime", 0);
        default_number_field(L, economy, "StorageEnergy", 0);
        default_number_field(L, economy, "StorageMass", 0);
        default_bool_field(L, economy, "NaturalProducer", false);
        default_number_field(L, economy, "InitialRallyX", 0);
        default_number_field(L, economy, "InitialRallyZ", 5.0);
        default_bool_field(L, economy, "NeedToFaceTargetToBuild", false);
        default_number_field(L, economy, "SacrificeMassMult", 0);
        default_number_field(L, economy, "SacrificeEnergyMult", 0);
        default_number_field(L, economy, "MaxBuildDistance", 5.0);
        // MaintenanceConsumptionPerSecondEnergy, InitialRemoteViewingEnergyDrain and
        // Intel.RemoteViewingRadius are not the engine's, so they stay nil. The scripts ask
        // whether the first is there, and a 0 would count as yes.
        lua_pop(L, 1); // Economy
    }

    // -- CollisionOffsetX, Y and Z --
    // 0 if not stated (Moho 0x10100840). The scripts add to them when they make a wreck.
    {
        for (const char* key : {"CollisionOffsetX", "CollisionOffsetY",
                                "CollisionOffsetZ"}) {
            lua_pushstring(L, key);
            lua_rawget(L, bp);
            bool missing = !lua_isnumber(L, -1);
            lua_pop(L, 1);
            if (missing) {
                lua_pushstring(L, key);
                lua_pushnumber(L, 0.0);
                lua_rawset(L, bp);
            }
        }
    }

    // -- Display.MovementEffects --
    // The scripts index it without asking.
    {
        int display = ensure_table_field(L, bp, "Display");
        default_table_field(L, display, "MovementEffects");

        // The scripts index these three without asking as well. An empty table means no
        // effects.
        default_table_field(L, display, "IdleEffects");
        default_table_field(L, display, "LayerChangeEffects");
        default_table_field(L, display, "MotionChangeEffects");

        // The panel appends it to a text, and an error there would keep the build button from
        // working.
        lua_pushstring(L, "Description");
        lua_rawget(L, bp);
        const bool has_desc = lua_isstring(L, -1);
        lua_pop(L, 1);
        if (!has_desc) {
            lua_pushstring(L, "BlueprintId");
            lua_rawget(L, bp);
            const char* bid = lua_isstring(L, -1) ? lua_tostring(L, -1) : nullptr;
            if (bid) {
                spdlog::debug("blueprint '{}' has no Description; defaulting to "
                              "its id so the unguarded rollover read cannot "
                              "raise (unitviewDetail.lua:224)", bid);
                lua_pushstring(L, "Description");
                lua_pushvalue(L, -2); // the id string
                lua_rawset(L, bp);
            }
            lua_pop(L, 1); // BlueprintId (or nil)
        }

        // The blueprint's id if not stated (Moho 0x1010d640 fills it from an argument; that
        // this is the id is assumed).
        lua_pushstring(L, "IconName");
        lua_rawget(L, display);
        bool has_icon = lua_isstring(L, -1);
        lua_pop(L, 1);
        if (!has_icon) {
            lua_pushstring(L, "BlueprintId");
            lua_rawget(L, bp);
            if (lua_isstring(L, -1)) {
                lua_pushstring(L, "IconName");
                lua_pushvalue(L, -2);   // the id string
                lua_rawset(L, display); // Display.IconName = BlueprintId
            }
            lua_pop(L, 1); // BlueprintId (or nil)
        }

        // The game's own icon for units without one, by whether the unit moves.
        lua_pushstring(L, "StrategicIconName");
        lua_rawget(L, display);
        const bool has_strat = lua_isstring(L, -1);
        lua_pop(L, 1);
        if (!has_strat) {
            bool is_structure = true;
            lua_pushstring(L, "Physics");
            lua_rawget(L, bp);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "MotionType");
                lua_rawget(L, -2);
                if (lua_type(L, -1) == LUA_TSTRING) {
                    const std::string mt = lua_tostring(L, -1);
                    is_structure = mt.empty() || mt == "RULEUMT_None";
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 1); // Physics
            lua_pushstring(L, "StrategicIconName");
            lua_pushstring(L, is_structure ? "icon_structure_generic"
                                           : "icon_land_generic");
            lua_rawset(L, display);
        }
        lua_pop(L, 1); // Display
    }
}

// The same for props.

// -- Economy --
// Always there, with ReclaimMassMax and ReclaimEnergyMax 0: Prop.lua multiplies them. Retail's
// structure has these two fields and no others.
static void apply_prop_blueprint_defaults(lua_State* L, int bp) {
    int economy = ensure_table_field(L, bp, "Economy");
    default_number_field(L, economy, "ReclaimMassMax", 0);
    default_number_field(L, economy, "ReclaimEnergyMax", 0);
    lua_pop(L, 1); // Economy
}

/// The original writes the names of resources in lower case (exe 0x004afdd0), and FAF looks up
/// __blueprints[weapon.ProjectileId]. Done here for this field only.
static void lower_projectile_names(lua_State* L, int bp) {
    lua_pushstring(L, "Weapon");
    lua_rawget(L, bp);
    const int weapons = lua_gettop(L);
    for (int i = 1, n = lua_istable(L, weapons) ? luaL_getn(L, weapons) : 0; i <= n; ++i) {
        lua_rawgeti(L, weapons, i);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "ProjectileId");
            lua_pushvalue(L, -1);
            lua_rawget(L, -3);
            if (lua_type(L, -1) == LUA_TSTRING) {
                std::string name = lua_tostring(L, -1);
                std::transform(name.begin(), name.end(), name.begin(),
                               [](unsigned char c) { return std::tolower(c); });
                lua_pop(L, 1);
                lua_pushstring(L, name.c_str());
                lua_rawset(L, -3);
            } else {
                lua_pop(L, 2);
            }
        }
        lua_pop(L, 1);
    }
    lua_settop(L, weapons - 1);
}

static int l_RegisterUnitBlueprint(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    lower_projectile_names(L, 1);
    register_blueprint(L, blueprints::BlueprintType::Unit);

    // After it has been registered: the store points to this same table.
    apply_unit_blueprint_defaults(L, 1);
    return 0;
}

// The ranges on a projectile's Physics, how far a value may vary, are 0 if not stated (Moho
// 0x10109450). FAF's scripts add them up without asking.
static void apply_projectile_blueprint_defaults(lua_State* L, int bp) {
    int physics = ensure_table_field(L, bp, "Physics");
    default_number_field(L, physics, "TurnRateRange", 0);
    default_number_field(L, physics, "LifetimeRange", 0);
    default_number_field(L, physics, "InitialSpeedRange", 0);
    default_number_field(L, physics, "MaxSpeedRange", 0);
    default_number_field(L, physics, "AccelerationRange", 0);
    lua_pop(L, 1); // Physics
}

static int l_RegisterProjectileBlueprint(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    register_blueprint(L, blueprints::BlueprintType::Projectile);
    apply_projectile_blueprint_defaults(L, 1);
    return 0;
}

static int l_RegisterMeshBlueprint(lua_State* L) {
    return register_blueprint(L, blueprints::BlueprintType::Mesh);
}

static int l_RegisterPropBlueprint(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    register_blueprint(L, blueprints::BlueprintType::Prop);

    // After it has been registered: the store points to this same table.
    apply_prop_blueprint_defaults(L, 1);
    return 0;
}

static int l_RegisterBeamBlueprint(lua_State* L) {
    return register_blueprint(L, blueprints::BlueprintType::Beam);
}

static int l_RegisterEmitterBlueprint(lua_State* L) {
    return register_blueprint(L, blueprints::BlueprintType::Emitter);
}

static int l_RegisterTrailEmitterBlueprint(lua_State* L) {
    return register_blueprint(L, blueprints::BlueprintType::TrailEmitter);
}

static int l_SpecFootprints(lua_State* L) {
    // SpecFootprints {{Name, SizeX, SizeZ, Caps, ...}, ...}. Caps is a number here. Replaces
    // the list.
    luaL_checktype(L, 1, LUA_TTABLE);
    g_footprint_specs.clear();
    const int n = luaL_getn(L, 1);
    for (int i = 1; i <= n; ++i) {
        lua_rawgeti(L, 1, i);
        if (lua_istable(L, -1)) {
            const int spec = lua_gettop(L);
            double x = 0, z = 0, caps = 0, flags = 0;
            double max_slope = 0, min_depth = 0, max_depth = 0;
            read_number_field(L, spec, "MaxSlope", &max_slope);
            read_number_field(L, spec, "MinWaterDepth", &min_depth);
            read_number_field(L, spec, "MaxWaterDepth", &max_depth);
            read_number_field(L, spec, "SizeX", &x);
            read_number_field(L, spec, "SizeZ", &z);
            read_number_field(L, spec, "Caps", &caps);
            read_number_field(L, spec, "Flags", &flags);
            g_footprint_specs.push_back({static_cast<int>(x),
                                         static_cast<int>(z),
                                         static_cast<int>(caps) & 0xff,
                                         static_cast<int>(flags) & 0xff, max_slope,
                                         min_depth, max_depth});
        }
        lua_pop(L, 1);
    }
    spdlog::debug("SpecFootprints: {} specs", g_footprint_specs.size());
    return 0;
}

void register_blueprint_store_bindings(LuaState& state) {
    g_warned_no_footprint_specs = false;
    state.register_function("RegisterUnitBlueprint", l_RegisterUnitBlueprint);
    state.register_function("RegisterProjectileBlueprint",
                            l_RegisterProjectileBlueprint);
    state.register_function("RegisterMeshBlueprint", l_RegisterMeshBlueprint);
    state.register_function("RegisterPropBlueprint", l_RegisterPropBlueprint);
    state.register_function("RegisterBeamBlueprint", l_RegisterBeamBlueprint);
    state.register_function("RegisterEmitterBlueprint",
                            l_RegisterEmitterBlueprint);
    state.register_function("RegisterTrailEmitterBlueprint",
                            l_RegisterTrailEmitterBlueprint);
    state.register_function("SpecFootprints", l_SpecFootprints);
}

} // namespace osc::lua
