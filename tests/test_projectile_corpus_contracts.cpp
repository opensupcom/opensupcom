// What the engine has to give a projectile beyond what its blueprint says.
// FAF's scripts reckon with MaxSpeedRange and the other ...Range fields, which no blueprint
// states. They are 0 then (Moho 0x10109450).
// SetNewTargetGroundXYZ is a function of FAF's program only.

#include <catch2/catch_test_macros.hpp>

#include "blueprints/blueprint_store.hpp"
#include "lua/blueprint_bindings.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/entity_registry.hpp"
#include "sim/manipulator.hpp"
#include "sim/projectile.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "vfs/zip_mount.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <cmath>
#include <cstdlib>
#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace {

using osc::sim::Projectile;
using osc::sim::SimState;
using osc::sim::Unit;

double num_of(osc::lua::LuaState& lua, const std::string& expr) {
    auto r = lua.do_string("__v = " + expr);
    REQUIRE(r.ok());
    lua_State* L = lua.raw();
    lua_pushstring(L, "__v");
    lua_rawget(L, LUA_GLOBALSINDEX);
    const bool isnum = lua_isnumber(L, -1) != 0;
    const double v = isnum ? lua_tonumber(L, -1) : -12345.0;
    lua_pop(L, 1);
    return isnum ? v : -12345.0;
}

} // namespace

// -- From the game's own files --
// What is expected is read from the blueprints when the test runs.

namespace {

/// FAF's archive, else vanilla's; empty without either.
std::filesystem::path corpus_projectiles_archive() {
    namespace fs = std::filesystem;
    for (const char* var : {"OSC_FAF_PATH", "OSC_FA_PATH", "FA_PATH"}) {
        const char* root = std::getenv(var);
        if (!root || !*root) continue;
        std::error_code ec;
        const fs::path nx2 = fs::path(root) / "gamedata" / "projectiles.nx2";
        if (fs::exists(nx2, ec)) return nx2;
        const fs::path scd = fs::path(root) / "gamedata" / "projectiles.scd";
        if (fs::exists(scd, ec)) return scd;
    }
    return {};
}

/// Runs a .bp of the game and puts its table into __blueprints[key], where the engine reads it.
bool load_corpus_bp(osc::lua::LuaState& state,
                    const osc::vfs::ZipMount& zm, const char* archive_path,
                    const char* key) {
    lua_State* L = state.raw();
    auto data = zm.read_file(archive_path);
    if (!data && archive_path[0] == '/')
        data = zm.read_file(archive_path + 1);  // nx2 entries have no slash
    if (!data) return false;

    auto setup = state.do_string(
        "for _, n in {'MeshBlueprint','UnitBlueprint','ProjectileBlueprint'} do\n"
        "  rawset(_G, n, function(t) rawset(_G, '__captured_bp', t) return t end)\n"
        "end\n"
        "rawset(_G, 'Sound', function(t) return t end)\n"
        "if rawget(_G, '__blueprints') == nil then rawset(_G, '__blueprints', {}) end");
    if (!setup.ok()) return false;

    std::string chunk(data->begin(), data->end());
    if (luaL_loadbuffer(L, chunk.data(), chunk.size(), archive_path) != 0) {
        lua_pop(L, 1);
        return false;
    }
    if (lua_pcall(L, 0, 0, 0) != 0) {
        lua_pop(L, 1);
        return false;
    }

    lua_getglobal(L, "__captured_bp");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return false; }
    lua_getglobal(L, "__blueprints");
    lua_pushstring(L, key);
    lua_pushvalue(L, -3);
    lua_rawset(L, -3);
    lua_pop(L, 2);
    lua_pushnil(L);
    lua_setglobal(L, "__captured_bp");
    return true;
}

/// num_of cannot tell `false` from a field that is not there.
bool bool_of(osc::lua::LuaState& lua, const std::string& expr) {
    auto r = lua.do_string("__v = (" + expr + ") == true and 1 or 0");
    REQUIRE(r.ok());
    return num_of(lua, "__v") == 1.0;
}

osc::sim::Quaternion quat_conj(const osc::sim::Quaternion& q) {
    return {-q.x, -q.y, -q.z, q.w};
}

} // namespace

TEST_CASE("a projectile blueprint's *Range family defaults to 0",
          "[blueprint][projectile]") {
    osc::lua::LuaState lua;
    osc::blueprints::BlueprintStore store(lua.raw());
    lua.set_blueprint_store(&store);
    osc::lua::register_blueprint_store_bindings(lua);

    // As in the games: a MaxSpeed and an Acceleration, and none of the ranges.
    REQUIRE(lua.do_string(
                // The scripts read the same table as self.Blueprint.
                "__bp = {\n"
                "  BlueprintId = '/projectiles/T/T_proj.bp',\n"
                "  Physics = { MaxSpeed = 12, Acceleration = 3, TurnRate = 0 },\n"
                "}\n"
                "RegisterProjectileBlueprint(__bp)\n"
                "return true").ok());

    // First: it is there.
    REQUIRE(num_of(lua, "__bp and __bp.Physics.MaxSpeed or -1") == 12.0);

    // As the scripts write it. Nearly equal, because the number has been a float.
    CHECK(std::abs(num_of(lua, "0.11 * (__bp.Physics.MaxSpeed + "
                               "__bp.Physics.MaxSpeedRange)") - 1.32) < 1e-4);

    // All the fields that retail sets to 0.
    CHECK(num_of(lua, "__bp.Physics.MaxSpeedRange") == 0.0);
    CHECK(num_of(lua, "__bp.Physics.TurnRateRange") == 0.0);
    CHECK(num_of(lua, "__bp.Physics.LifetimeRange") == 0.0);
    CHECK(num_of(lua, "__bp.Physics.InitialSpeedRange") == 0.0);
    CHECK(num_of(lua, "__bp.Physics.AccelerationRange") == 0.0);

    // Lifetime and InitialSpeed are not 0 in retail; ours leaves them out here.
    CHECK(num_of(lua, "__bp.Physics.Lifetime") == -12345.0);
    CHECK(num_of(lua, "__bp.Physics.InitialSpeed") == -12345.0);
}

TEST_CASE("a declared *Range value is never overwritten",
          "[blueprint][projectile]") {
    osc::lua::LuaState lua;
    osc::blueprints::BlueprintStore store(lua.raw());
    lua.set_blueprint_store(&store);
    osc::lua::register_blueprint_store_bindings(lua);

    // What a blueprint does state stays.
    REQUIRE(lua.do_string(
                "__bp = {\n"
                "  BlueprintId = '/projectiles/M/M_proj.bp',\n"
                "  Physics = { MaxSpeed = 20, MaxSpeedRange = 4,\n"
                "              TurnRateRange = 7 },\n"
                "}\n"
                "RegisterProjectileBlueprint(__bp)\n"
                "return true").ok());
    REQUIRE(num_of(lua, "__bp and __bp.Physics.MaxSpeed or -1") == 20.0);
    CHECK(num_of(lua, "__bp.Physics.MaxSpeedRange") == 4.0);
    CHECK(num_of(lua, "__bp.Physics.TurnRateRange") == 7.0);
    // And the others are filled in.
    CHECK(num_of(lua, "__bp.Physics.AccelerationRange") == 0.0);
}

TEST_CASE("SetNewTargetGroundXYZ retargets exactly like its table form",
          "[projectile][lua]") {
    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    auto make = [&](const char* global) {
        auto p = std::make_unique<Projectile>();
        p->set_army(0);
        const auto id = sim.entity_registry().register_entity(std::move(p));
        auto* raw = static_cast<Projectile*>(sim.entity_registry().find(id));
        raw->target_entity_id = 4242; // something to be cleared
        lua_State* L = lua.raw();
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, raw);
        lua_rawset(L, -3);
        lua_pushvalue(L, -1);
        raw->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        lua_setglobal(L, global);
        REQUIRE(lua.do_string(std::string("setmetatable(") + global +
                              ", {__index = moho.projectile_methods}) "
                              "return true").ok());
        return raw;
    };

    auto* by_xyz = make("pxyz");
    auto* by_table = make("ptab");

    // It is there, or FAF's scripts would fail.
    REQUIRE(lua.do_string("__v = type(pxyz.SetNewTargetGroundXYZ) == 'function' "
                          "and 1 or 0").ok());
    CHECK(num_of(lua, "type(pxyz.SetNewTargetGroundXYZ) == 'function' and 1 or 0")
          == 1.0);

    REQUIRE(lua.do_string("pxyz:SetNewTargetGroundXYZ(11, 22, 33) "
                          "return true").ok());
    REQUIRE(lua.do_string("ptab:SetNewTargetGround({11, 22, 33}) "
                          "return true").ok());

    // Both ways of giving a place do the same, and let go of the target.
    CHECK(by_xyz->target_position.x == by_table->target_position.x);
    CHECK(by_xyz->target_position.y == by_table->target_position.y);
    CHECK(by_xyz->target_position.z == by_table->target_position.z);
    CHECK(by_xyz->target_position.x == 11.0f);
    CHECK(by_xyz->target_position.y == 22.0f);
    CHECK(by_xyz->target_position.z == 33.0f);
    CHECK(by_xyz->target_entity_id == 0u);
    CHECK(by_table->target_entity_id == 0u);
}

// -- AccelerationRange --
// Retail draws Acceleration + Range * (2u - 1) once, when the projectile is made (exe
// 0x006a1ca0 to 0x006a1cfb), and TurnRate and MaxSpeed in the same way (0x006a1be2,
// 0x006a1c41). Only torpedoes of the games state one.
TEST_CASE("AccelerationRange randomises the instance acceleration once",
          "[projectile][blueprint]") {
    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);

    // A torpedo's: 5 and 2.
    REQUIRE(lua.do_string(
                "__blueprints = __blueprints or {}\n"
                "__blueprints['/projectiles/torp/torp_proj.bp'] = { Physics = {\n"
                "  Acceleration = 5, AccelerationRange = 2,\n"
                "  InitialSpeed = 0, UseGravity = false } }\n"
                "__blueprints['/projectiles/flat/flat_proj.bp'] = { Physics = {\n"
                "  Acceleration = 5, AccelerationRange = 0,\n"
                "  InitialSpeed = 0, UseGravity = false } }\n"
                "return true").ok());

    auto spawn = [&](const char* bp) {
        auto p = std::make_unique<Projectile>();
        p->set_army(0);
        const auto id = sim.entity_registry().register_entity(std::move(p));
        auto* raw = static_cast<Projectile*>(sim.entity_registry().find(id));
        osc::sim::apply_projectile_blueprint_physics(
            lua.raw(), *raw, bp, sim.entity_registry());
        return raw->acceleration;
    };

    constexpr int kN = 200;
    std::vector<float> accel;
    accel.reserve(kN);
    for (int i = 0; i < kN; i++)
        accel.push_back(spawn("/projectiles/torp/torp_proj.bp"));

    // 200 of them, not all alike.
    REQUIRE(accel.size() == static_cast<size_t>(kN));
    int distinct_from_base = 0, in_bounds = 0, below = 0, above = 0;
    double sum = 0.0;
    for (float a : accel) {
        if (a != 5.0f) distinct_from_base++;
        if (a >= 3.0f && a < 7.0f) in_bounds++;
        if (a < 5.0f) below++;
        if (a > 5.0f) above++;
        sum += a;
    }
    // 1. It varies.
    CHECK(distinct_from_base == kN);
    // 2. Between Acceleration - Range and Acceleration + Range.
    CHECK(in_bounds == kN);
    // 3. To both sides.
    CHECK(below > kN / 4);
    CHECK(above > kN / 4);
    // 4. With Acceleration in the middle. 0.4 is five times what chance would do.
    CHECK(std::abs(sum / kN - 5.0) < 0.4);

    // With a range of 0, or none, it is always the same.
    for (int i = 0; i < 20; i++)
        CHECK(spawn("/projectiles/flat/flat_proj.bp") == 5.0f);

    // Once: it does not change while it flies.
    auto p = std::make_unique<Projectile>();
    p->set_army(0);
    const auto id = sim.entity_registry().register_entity(std::move(p));
    auto* raw = static_cast<Projectile*>(sim.entity_registry().find(id));
    osc::sim::apply_projectile_blueprint_physics(
        lua.raw(), *raw, "/projectiles/torp/torp_proj.bp",
        sim.entity_registry());
    const float at_birth = raw->acceleration;
    for (int t = 0; t < 5; t++)
        raw->update(0.1, sim.entity_registry(), lua.raw(), nullptr);
    CHECK(raw->acceleration == at_birth);
}

// -- RotationalVelocity, its range, and RealisticOrdinance --
// As in retail:
//   when it is made (exe 0x005233c0): an axis in any direction, times RotationalVelocity +/- Range, in degrees a second, once
//   each tick (0x006a2d94): round its own +Z with VelocityAlign or TrackTarget, round its own +Y with StayUpright, else round that axis
//   RealisticOrdinance (0x006a200a): it begins with ten times what its launcher moves in a tick, and InitialSpeed is not read. RotationalVelocityRange is then also a spread of its speed along X and Z (0x006a2260 to 0x006a22ea)

TEST_CASE("RealisticOrdinance inherits the launcher velocity and "
          "RotationalVelocityRange scatters X and Z, never Y",
          "[projectile][blueprint]") {
    const auto archive = corpus_projectiles_archive();
    if (archive.empty()) {
        WARN("no mounted corpus (OSC_FAF_PATH/OSC_FA_PATH); skipping");
        return;
    }
    osc::vfs::ZipMount zm(archive);
    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);

    const char* k01 = "/projectiles/TIFNapalmCarpetBomb01/"
                      "TIFNapalmCarpetBomb01_proj.bp";
    const char* k02 = "/projectiles/TIFNapalmCarpetBomb02/"
                      "TIFNapalmCarpetBomb02_proj.bp";
    REQUIRE(load_corpus_bp(lua, zm, k01, k01));
    REQUIRE(load_corpus_bp(lua, zm, k02, k02));

    const std::string p01 = std::string("__blueprints['") + k01 + "'].Physics";
    const std::string p02 = std::string("__blueprints['") + k02 + "'].Physics";

    // 01 has a range, and 02 is the same without one.
    const float rvr = static_cast<float>(
        num_of(lua, p01 + ".RotationalVelocityRange"));
    REQUIRE(rvr > 0.0f);
    REQUIRE(bool_of(lua, p01 + ".RealisticOrdinance"));
    REQUIRE(bool_of(lua, p02 + ".RealisticOrdinance"));
    REQUIRE(num_of(lua, p02 + ".RotationalVelocityRange") == -12345.0);

    // A number that would be seen if it were read.
    REQUIRE(lua.do_string(p01 + ".InitialSpeed = 9973 return true").ok());

    // A launcher that moves; sample_tick_velocity says how much.
    auto launcher = std::make_unique<Unit>();
    launcher->set_army(0);
    const auto launcher_id =
        sim.entity_registry().register_entity(std::move(launcher));
    auto* unit = static_cast<Unit*>(sim.entity_registry().find(launcher_id));
    unit->set_position({100.0f, 50.0f, 100.0f});
    unit->sample_tick_velocity();  // first sample establishes the epoch
    unit->set_position({101.3f, 49.8f, 100.8f});
    unit->sample_tick_velocity();  // now tick_velocity = (1.3, -0.2, 0.8)
    const osc::Vector3 tv = unit->tick_velocity();
    const osc::Vector3 base{tv.x * 10.0f, tv.y * 10.0f, tv.z * 10.0f};

    auto spawn = [&](const char* bp, unsigned int launcher_arg,
                     std::optional<osc::Vector3> dir = std::nullopt) {
        auto p = std::make_unique<Projectile>();
        p->set_army(0);
        p->launcher_id = launcher_arg;
        const auto id = sim.entity_registry().register_entity(std::move(p));
        auto* raw = static_cast<Projectile*>(sim.entity_registry().find(id));
        osc::sim::apply_projectile_blueprint_physics(
            lua.raw(), *raw, bp, sim.entity_registry(), dir);
        return raw;
    };

    constexpr int kN = 200;
    int in_bounds = 0, distinct = 0, below = 0, above = 0, y_exact = 0;
    double sum_x = 0.0;
    osc::Vector3 first{};
    for (int i = 0; i < kN; i++) {
        const auto* raw = spawn(k01, launcher_id);
        const osc::Vector3 v = raw->velocity;
        if (i == 0) first = v;
        if (v.x != first.x || v.z != first.z) distinct++;
        if (v.x >= base.x - rvr && v.x <= base.x + rvr &&
            v.z >= base.z - rvr && v.z <= base.z + rvr)
            in_bounds++;
        if (v.y == base.y) y_exact++;  // Y is never spread — horizontal only
        if (v.x < base.x) below++;
        if (v.x > base.x) above++;
        sum_x += v.x;
    }
    // 1. It varies.
    CHECK(distinct == kN - 1);
    // 2. By no more than the range, in X and Z.
    CHECK(in_bounds == kN);
    // 3. To both sides.
    CHECK(below > kN / 4);
    CHECK(above > kN / 4);
    // 4. With the launcher's own speed in the middle.
    CHECK(std::abs(sum_x / kN - base.x) < 0.4 * rvr);
    // 5. And Y is exactly the launcher's.
    CHECK(y_exact == kN);

    // 02 has no range, so all are alike.
    for (int i = 0; i < 20; i++) {
        const auto* raw = spawn(k02, launcher_id);
        CHECK(raw->velocity.x == base.x);
        CHECK(raw->velocity.y == base.y);
        CHECK(raw->velocity.z == base.z);
    }

    // Without a launcher, or without the flag; by blueprints made here.
    REQUIRE(lua.do_string(
                "__blueprints['/projectiles/dead/dead_proj.bp'] = { Physics = {\n"
                "  RealisticOrdinance = true, InitialSpeed = 9,\n"
                "  UseGravity = false } }\n"
                "__blueprints['/projectiles/off/off_proj.bp'] = { Physics = {\n"
                "  RealisticOrdinance = false, InitialSpeed = 9,\n"
                "  UseGravity = false } }\n"
                "return true").ok());
    // A dead launcher: the blueprint's speed.
    {
        const auto* raw = spawn("/projectiles/dead/dead_proj.bp", 0,
                                osc::Vector3{0, 0, 1});
        CHECK(raw->velocity.x == 0.0f);
        CHECK(raw->velocity.y == 0.0f);
        CHECK(raw->velocity.z == 9.0f);
    }
    // Without the flag the launcher does not count.
    {
        const auto* raw = spawn("/projectiles/off/off_proj.bp", launcher_id,
                                osc::Vector3{0, 0, 1});
        CHECK(raw->velocity.x == 0.0f);
        CHECK(raw->velocity.y == 0.0f);
        CHECK(raw->velocity.z == 9.0f);
    }
}

TEST_CASE("RotationalVelocity draws one body-frame angular velocity, "
          "in degrees per second, at construction",
          "[projectile][blueprint]") {
    const auto archive = corpus_projectiles_archive();
    if (archive.empty()) {
        WARN("no mounted corpus (OSC_FAF_PATH/OSC_FA_PATH); skipping");
        return;
    }
    osc::vfs::ZipMount zm(archive);
    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);

    // One with a rate alone, and one with a range as well.
    const char* kM = "/projectiles/CDFRocketMeson01/CDFRocketMeson01_proj.bp";
    const char* kC = "/projectiles/CIFNeutronClusterBomb02/"
                     "CIFNeutronClusterBomb02_proj.bp";
    REQUIRE(load_corpus_bp(lua, zm, kM, kM));
    REQUIRE(load_corpus_bp(lua, zm, kC, kC));
    const std::string pM = std::string("__blueprints['") + kM + "'].Physics";
    const std::string pC = std::string("__blueprints['") + kC + "'].Physics";
    const float rv_m = static_cast<float>(
        num_of(lua, pM + ".RotationalVelocity"));
    REQUIRE(rv_m > 0.0f);
    // 0 or not there, both are none.
    const float rvr_m_read = static_cast<float>(
        num_of(lua, pM + ".RotationalVelocityRange"));
    const float rvr_m = rvr_m_read == -12345.0f ? 0.0f : rvr_m_read;
    REQUIRE(rvr_m == 0.0f);
    const float rv_c = static_cast<float>(
        num_of(lua, pC + ".RotationalVelocity"));
    const float rvr_c = static_cast<float>(
        num_of(lua, pC + ".RotationalVelocityRange"));
    REQUIRE(rv_c > 0.0f);
    REQUIRE(rvr_c > 0.0f);

    auto spawn = [&](const char* bp) {
        auto p = std::make_unique<Projectile>();
        p->set_army(0);
        const auto id = sim.entity_registry().register_entity(std::move(p));
        auto* raw = static_cast<Projectile*>(sim.entity_registry().find(id));
        osc::sim::apply_projectile_blueprint_physics(
            lua.raw(), *raw, bp, sim.entity_registry());
        return raw;
    };

    constexpr float kDegToRad = 3.14159265f / 180.0f;
    constexpr int kN = 100;

    // Without a range it is the rate exactly, in radians.
    int exact_rate = 0, distinct_axes = 0;
    int pos[3] = {0, 0, 0};
    osc::Vector3 first_av{};
    for (int i = 0; i < kN; i++) {
        const auto* raw = spawn(kM);
        const osc::Vector3 av = raw->angular_velocity;
        if (i == 0) first_av = av;
        const float mag = std::sqrt(av.x * av.x + av.y * av.y + av.z * av.z);
        if (std::abs(mag - rv_m * kDegToRad) < 1e-4f * rv_m * kDegToRad)
            exact_rate++;
        if (av.x != first_av.x || av.y != first_av.y || av.z != first_av.z)
            distinct_axes++;
        if (av.x > 0) pos[0]++;
        if (av.y > 0) pos[1]++;
        if (av.z > 0) pos[2]++;
    }
    CHECK(exact_rate == kN);
    CHECK(distinct_axes == kN - 1);  // the axis really is drawn per projectile
    // In every direction: each part is positive about half of the time.
    for (int c = 0; c < 3; c++)
        CHECK((pos[c] > kN / 4 && pos[c] < 3 * kN / 4));

    // With one it is within it, on both sides, and varies.
    int in_bounds = 0, below = 0, above = 0, distinct_mag = 0;
    float first_mag = 0.0f;
    for (int i = 0; i < kN; i++) {
        const auto* raw = spawn(kC);
        const osc::Vector3 av = raw->angular_velocity;
        const float mag =
            std::sqrt(av.x * av.x + av.y * av.y + av.z * av.z) / kDegToRad;
        if (i == 0) first_mag = mag;
        if (mag != first_mag) distinct_mag++;
        if (mag >= rv_c - rvr_c && mag <= rv_c + rvr_c) in_bounds++;
        if (mag < rv_c) below++;
        if (mag > rv_c) above++;
    }
    CHECK(in_bounds == kN);
    CHECK(distinct_mag == kN - 1);
    CHECK(below > kN / 4);
    CHECK(above > kN / 4);

    // Once, when it is made.
    auto* raw = spawn(kC);
    const osc::Vector3 at_birth = raw->angular_velocity;
    for (int t = 0; t < 5; t++)
        raw->update(0.1, sim.entity_registry(), lua.raw(), nullptr);
    CHECK(raw->angular_velocity.x == at_birth.x);
    CHECK(raw->angular_velocity.y == at_birth.y);
    CHECK(raw->angular_velocity.z == at_birth.z);
}

TEST_CASE("the tumble is a body-frame roll about the nose under "
          "VelocityAlign, a yaw under StayUpright, free otherwise",
          "[projectile][blueprint]") {
    const auto archive = corpus_projectiles_archive();
    if (archive.empty()) {
        WARN("no mounted corpus (OSC_FAF_PATH/OSC_FA_PATH); skipping");
        return;
    }
    osc::vfs::ZipMount zm(archive);
    osc::lua::LuaState lua;
    SimState sim(lua.raw(), nullptr);

    const char* kM = "/projectiles/CDFRocketMeson01/CDFRocketMeson01_proj.bp";
    const char* kC = "/projectiles/CIFNeutronClusterBomb02/"
                     "CIFNeutronClusterBomb02_proj.bp";
    REQUIRE(load_corpus_bp(lua, zm, kM, kM));
    REQUIRE(load_corpus_bp(lua, zm, kC, kC));
    const std::string pM = std::string("__blueprints['") + kM + "'].Physics";
    const std::string pC = std::string("__blueprints['") + kC + "'].Physics";
    // These flags decide what comes below.
    REQUIRE(bool_of(lua, pM + ".VelocityAlign"));
    REQUIRE(!bool_of(lua, pC + ".VelocityAlign"));
    REQUIRE(!bool_of(lua, pC + ".TrackTarget"));
    REQUIRE(!bool_of(lua, pC + ".StayUpright"));
    // At a constant speed, so that nothing else turns it.
    REQUIRE(lua.do_string(pM + ".UseGravity = false return true").ok());
    REQUIRE(lua.do_string(pC + ".UseGravity = false return true").ok());

    auto spawn = [&](const char* bp) {
        auto p = std::make_unique<Projectile>();
        p->set_army(0);
        const auto id = sim.entity_registry().register_entity(std::move(p));
        auto* raw = static_cast<Projectile*>(sim.entity_registry().find(id));
        osc::sim::apply_projectile_blueprint_physics(
            lua.raw(), *raw, bp, sim.entity_registry());
        return raw;
    };
    auto close = [](float a, float b) { return std::abs(a - b) < 1e-3f; };

    // VelocityAlign: it rolls round its own +Z, by the rate times 0.1 s each tick.
    {
        auto* raw = spawn(kM);
        const osc::Vector3 av = raw->angular_velocity;
        const float rate =
            std::sqrt(av.x * av.x + av.y * av.y + av.z * av.z);
        REQUIRE(rate > 0.0f);
        const float half = rate * 0.1f * 0.5f;
        raw->velocity = {10.0f, 0.0f, 0.0f};
        raw->set_orientation(
            osc::sim::orientation_facing(osc::Vector3{1, 0, 0}));
        for (int t = 0; t < 10; t++) {
            const auto prev = raw->orientation();
            raw->update(0.1, sim.entity_registry(), lua.raw(), nullptr);
            const auto o = raw->orientation();
            // Its nose stays where it flies.
            const osc::Vector3 nose =
                osc::sim::quat_rotate(o, osc::Vector3{0, 0, 1});
            CHECK(close(nose.x, 1.0f));
            CHECK(close(nose.y, 0.0f));
            CHECK(close(nose.z, 0.0f));
            // The turn from one tick to the next.
            const auto d = osc::sim::quat_multiply(quat_conj(prev), o);
            CHECK(close(d.x, 0.0f));
            CHECK(close(d.y, 0.0f));
            CHECK(close(d.z, std::sin(half)));
            CHECK(close(d.w, std::cos(half)));
        }
    }

    // Free: round the axis that was drawn, in its own frame, the same in every tick.
    {
        auto* raw = spawn(kC);
        const osc::Vector3 av = raw->angular_velocity;
        const float rate =
            std::sqrt(av.x * av.x + av.y * av.y + av.z * av.z);
        REQUIRE(rate > 0.0f);
        const float half = rate * 0.1f * 0.5f;
        const float s = std::sin(half) / rate;
        const osc::sim::Quaternion expected{av.x * s, av.y * s, av.z * s,
                                            std::cos(half)};
        auto prev = raw->orientation();
        for (int t = 0; t < 5; t++) {
            raw->update(0.1, sim.entity_registry(), lua.raw(), nullptr);
            const auto o = raw->orientation();
            const auto d = osc::sim::quat_multiply(quat_conj(prev), o);
            CHECK(close(d.x, expected.x));
            CHECK(close(d.y, expected.y));
            CHECK(close(d.z, expected.z));
            CHECK(close(d.w, expected.w));
            prev = o;
        }
    }

    // StayUpright: round its own +Y. No blueprint of the games has both, so this one is made
    // here.
    {
        const float rv_m = static_cast<float>(
            num_of(lua, pM + ".RotationalVelocity"));
        REQUIRE(rv_m > 0.0f);
        REQUIRE(lua.do_string(
                    "__blueprints['/projectiles/su/su_proj.bp'] = { Physics = {\n"
                    "  StayUpright = true, VelocityAlign = false,\n"
                    "  UseGravity = false,\n"
                    "  RotationalVelocity = " +
                    std::to_string(rv_m) + " } }\nreturn true")
                    .ok());
        auto* raw = spawn("/projectiles/su/su_proj.bp");
        const osc::Vector3 av = raw->angular_velocity;
        const float rate =
            std::sqrt(av.x * av.x + av.y * av.y + av.z * av.z);
        const float half = rate * 0.1f * 0.5f;
        auto prev = raw->orientation();
        raw->update(0.1, sim.entity_registry(), lua.raw(), nullptr);
        const auto o = raw->orientation();
        const auto d = osc::sim::quat_multiply(quat_conj(prev), o);
        CHECK(close(d.x, 0.0f));
        CHECK(close(d.y, std::sin(half)));
        CHECK(close(d.z, 0.0f));
        CHECK(close(d.w, std::cos(half)));
    }
}
