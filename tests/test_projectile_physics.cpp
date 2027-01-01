// How projectiles fly, what they hit, and what their script hears of it. By Projectile::update
// itself, without weapons and blueprints, so that nothing of theirs comes in between.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "drawn_match.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "map/heightmap.hpp"
#include "map/terrain.hpp"
#include "renderer/render_transform.hpp"
#include "sim/manipulator.hpp"
#include "sim/projectile.hpp"
#include "sim/prop.hpp"
#include "sim/shield.hpp"
#include "core/game_profile.hpp"
#include "diagnostics/tmd_observation.hpp"
#include "sim/bone_data.hpp"
#include "sim/weapon.hpp"
#include "lua/category_utils.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "any_target.hpp"
#include "real_window.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

TEST_CASE("TMD verdict requires a causal terminal event, not an X coordinate",
          "[projectile][tmd]") {
    using namespace osc::diagnostics;
    TmdObservation o;
    CHECK_FALSE(o.neutralized());
    o.destroyed = true;
    CHECK_FALSE(o.neutralized());
    o.terminal = TmdTerminal::Expiry;
    CHECK_FALSE(o.neutralized());
    o.redirected_by_defender = true;
    CHECK_FALSE(o.neutralized());
    o.lifetime_shortened_after_redirect = true;
    CHECK(o.neutralized());
    o.terminal = TmdTerminal::DefenderImpact;
    CHECK_FALSE(o.neutralized());
    o.terminal = TmdTerminal::Terrain;
    CHECK_FALSE(o.neutralized());
    o.terminal = TmdTerminal::Interception;
    CHECK(o.neutralized());
    o.defender_damage = 1;
    CHECK_FALSE(o.neutralized());
    o.defender_damage = 0;
    o.destroyed = false;
    CHECK_FALSE(o.neutralized());
}

namespace {

using osc::sim::Projectile;
using osc::sim::SimState;
using osc::sim::Unit;

/// At 0, without water.
void flat_terrain(SimState& sim) {
    osc::map::Heightmap hm(128, 128, 0.1f,
                           std::vector<osc::u16>(129 * 129, 0));
    sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false));
}

/// The ground at 0 and the water where one wants it. A tenth of an ogrid a step.
void water_terrain(SimState& sim, float water_level) {
    osc::map::Heightmap hm(128, 128, 0.1f,
                           std::vector<osc::u16>(129 * 129, 0));
    sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), water_level, true));
}

/// High from there on.
void ridge_terrain(SimState& sim, int ridge_at, osc::u16 raw_height) {
    std::vector<osc::u16> h(129 * 129, 0);
    for (int z = 0; z < 129; z++)
        for (int x = 0; x < 129; x++)
            if (x >= ridge_at) h[static_cast<size_t>(z) * 129 + x] = raw_height;
    osc::map::Heightmap hm(128, 128, 0.1f, std::move(h));
    sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false));
}

/// High between `lo` and `hi`, and low on both sides.
void ridge_with_basin(SimState& sim, int lo, int hi, osc::u16 raw_height) {
    std::vector<osc::u16> h(129 * 129, 0);
    for (int z = 0; z < 129; z++)
        for (int x = 0; x < 129; x++)
            if (x >= lo && x < hi)
                h[static_cast<size_t>(z) * 129 + x] = raw_height;
    osc::map::Heightmap hm(128, 128, 0.1f, std::move(h));
    sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false));
}

/// From x = slope_start on it rises by raw_per_x tenths for each ogrid, up to plateau_raw.
void gentle_slope_to_plateau(SimState& sim, int slope_start,
                             osc::u16 raw_per_x, osc::u16 plateau_raw) {
    std::vector<osc::u16> h(129 * 129, 0);
    for (int z = 0; z < 129; z++)
        for (int x = slope_start; x < 129; x++) {
            const int rise = (x - slope_start) * raw_per_x;
            h[static_cast<size_t>(z) * 129 + x] =
                static_cast<osc::u16>(std::min(rise, static_cast<int>(plateau_raw)));
        }
    osc::map::Heightmap hm(128, 128, 0.1f, std::move(h));
    sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false));
}

/// One whose script writes down what it is told.
Projectile* make_probe(SimState& sim, osc::lua::LuaState& lua,
                       const char* global) {
    auto p = std::make_unique<Projectile>();
    p->set_army(0);
    p->set_lifetime(30.0f, 0);
    auto id = sim.entity_registry().register_entity(std::move(p));
    auto* raw = static_cast<Projectile*>(sim.entity_registry().find(id));

    lua_State* L = lua.raw();
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, raw);
    lua_rawset(L, -3);
    lua_pushvalue(L, -1);
    raw->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    lua_setglobal(L, global);

    auto r = lua.do_string(
        std::string("setmetatable(") + global +
        ", {__index = moho.projectile_methods})\n"
        "__osc_impact_type = nil\n"
        "__osc_impact_tick = -1\n"
        "__osc_impacts = 0\n"
        "__osc_lost_target = 0\n"
        "__osc_enter_water = 0\n"
        "__osc_exit_water = 0\n"
        "__osc_tick = 0\n" +
        global + ".OnImpact = function(self, t, target)\n"
        "  __osc_impacts = __osc_impacts + 1\n"
        "  __osc_impact_type = t\n"
        "  __osc_impact_tick = __osc_tick\n"
        "  moho.entity_methods.Destroy(self)\n" // as nearly every script does
        "end\n" +
        global + ".OnLostTarget = function(self)\n"
        "  __osc_lost_target = __osc_lost_target + 1\n"
        "end\n" +
        global + ".OnEnterWater = function(self)\n"
        "  __osc_enter_water = __osc_enter_water + 1\n"
        "end\n" +
        global + ".OnExitWater = function(self)\n"
        "  __osc_exit_water = __osc_exit_water + 1\n"
        "end\n"
        "return true");
    REQUIRE(r.ok());
    return raw;
}

/// A plain unit target with a Lua table.
Unit* make_unit(SimState& sim, osc::lua::LuaState& lua, const char* global,
                osc::sim::Vector3 at, int army) {
    auto u = std::make_unique<Unit>();
    u->set_army(army);
    u->set_position(at);
    // With a body, because it has no blueprint.
    u->set_collision_shape({osc::sim::CollisionShapeType::BOX, 0,.5f,0,.5f,.5f,.5f});
    u->set_max_health(10000.0f);
    u->set_health(10000.0f);
    auto id = sim.entity_registry().register_entity(std::move(u));
    auto* raw = static_cast<Unit*>(sim.entity_registry().find(id));

    lua_State* L = lua.raw();
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, raw);
    lua_rawset(L, -3);
    lua_pushvalue(L, -1);
    raw->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    lua_setglobal(L, global);
    auto r = lua.do_string(std::string("setmetatable(") + global +
                           ", {__index = moho.unit_methods})\n" + global +
                           ".OnCollisionCheck = function() return true end\nreturn true");
    REQUIRE(r.ok());
    return raw;
}

std::string lua_str(osc::lua::LuaState& lua, const char* expr) {
    auto r = lua.do_string(std::string("return tostring(") + expr + ")");
    REQUIRE(r.ok());
    lua_State* L = lua.raw();
    std::string v = lua_tostring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    return v;
}

int lua_int(osc::lua::LuaState& lua, const char* expr) {
    auto r = lua.do_string(std::string("return ") + expr);
    REQUIRE(r.ok());
    lua_State* L = lua.raw();
    int v = static_cast<int>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    return v;
}

/// The script can read the tick.
void tick_n(SimState& sim, osc::lua::LuaState& lua, int n) {
    for (int i = 0; i < n; i++) {
        lua.do_string("__osc_tick = __osc_tick + 1 return true");
        sim.tick();
    }
}

/// Until it has hit something. One tick later the script is told, and the projectile is gone.
bool tick_to_recorded_impact(SimState& sim, osc::lua::LuaState& lua,
                             Projectile* p, int max_ticks) {
    for (int i = 0; i < max_ticks; i++) {
        tick_n(sim, lua, 1);
        if (p->impact_pending) return true;
        if (p->destroyed()) return false;
    }
    return false;
}

struct Fixture {
    osc::lua::LuaState lua;
    SimState sim{lua.raw(), nullptr};
    Fixture() {
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
    }
};

} // namespace

TEST_CASE("simulation motion publication is staged and immediate setters snap",
          "[projectile][collision][publication]") {
    Fixture f;
    auto created = std::make_unique<Projectile>();
    created->set_position({12, 20, 30});
    const auto id = f.sim.entity_registry().register_entity(std::move(created));
    auto* born = f.sim.entity_registry().find(id);
    REQUIRE(born);
    CHECK(born->published_position().x == 12);
    CHECK(born->published_movement().x == 0);
    born->set_position({16, 20, 30});
    born->set_staged_motion_scale(2);
    CHECK(born->published_position().x == 12);
    CHECK(born->published_movement().x == 0);
    born->publish_sim_position();
    CHECK(born->published_position().x == 16);
    CHECK(born->published_movement().x == 8);
    born->publish_sim_position(); // no stage: no stale movement on idle beats
    CHECK(born->published_movement().x == 0);

    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10, 20, 30});
    p->snap_sim_position();
    REQUIRE(f.lua.do_string("moho.entity_methods.SetPosition(proj, {14,20,30}, false)").ok());
    CHECK(p->published_position().x == 10);
    p->publish_sim_position();
    CHECK(p->published_movement().x == 4);
    REQUIRE(f.lua.do_string("moho.entity_methods.SetPosition(proj, {100,20,30}, true)").ok());
    CHECK(p->published_position().x == 100);
    CHECK(p->published_movement().x == 0);
    p->set_position({105,20,30});
    p->publish_sim_position();
    CHECK(p->published_movement().x == 5);
    REQUIRE(f.lua.do_string("moho.entity_methods.SetOrientation(proj, {0,0,0,1}, true)").ok());
    CHECK(p->published_movement().x == 0);
    REQUIRE(f.lua.do_string("Warp(proj, {200,30,40})").ok());
    CHECK(p->published_position().x == 200);
    CHECK(p->published_movement().x == 0);
}

TEST_CASE("partial impacts publish position and bounded reciprocal motion scale",
          "[projectile][collision][publication]") {
    for (float fraction : {0.f, .0005f, .001f, .002f, .1f, .5f, 1.f}) {
        Fixture f;
        auto* p = make_probe(f.sim, f.lua, "proj");
        p->set_position({10,20,30});
        p->snap_sim_position();
        p->record_impact(osc::sim::ImpactType::Terrain, 0, {12,20,30}, fraction);
        CHECK(p->position().x == 12);
        CHECK(p->published_position().x == 10);
        const auto staged_digest = f.sim.compute_sync_digest().entities;
        const auto scale = fraction > .001f ? 1/fraction : 1000;
        CHECK(p->staged_motion_scale() == scale);
        p->publish_sim_position();
        CHECK(p->published_position().x == 12);
        CHECK(p->published_movement().x == 2*scale);
        CHECK(f.sim.compute_sync_digest().entities != staged_digest);
        const auto published_digest = f.sim.compute_sync_digest().entities;
        p->publish_sim_position();
        CHECK(p->published_movement().x == 0);
        CHECK(f.sim.compute_sync_digest().entities != published_digest);
    }
}

TEST_CASE("unshaped assigned projectile uses published displacement not physics velocity",
          "[projectile][collision][publication]") {
    Fixture f;
    auto* p = make_probe(f.sim, f.lua, "proj");
    auto* target = make_probe(f.sim, f.lua, "target");
    p->set_position({0,20,0});
    p->snap_sim_position();
    p->velocity = {20,0,0};
    p->collide_surface = false;
    p->target_entity_id = target->entity_id();
    target->set_position({1,20,.5f});
    target->snap_sim_position();
    target->collide_entity = target->collide_surface = false;
    REQUIRE(f.lua.do_string("calls=0; target.OnCollisionCheck=function() calls=calls+1; return true end").ok());
    bool hit = true;
    int calls = 1;
    float fraction = .5f;
    float endpoint = 2;
    SECTION("stationary target inside native half squared radius") {}
    SECTION("inclusive boundary is displacement squared plus one half") {
        target->set_position({1,20.5f,.5f});
        target->snap_sim_position();
        // gap squared = .5 exactly, published movement = zero.
    }
    SECTION("large terminal velocity cannot manufacture published movement") {
        target->velocity = {10000,0,0};
        target->set_position({1,20,2});
        target->snap_sim_position();
        hit = false; calls = 0;
    }
    SECTION("published movement accepts beyond the stationary radius") {
        target->set_position({1,20,2});
        target->publish_sim_position(); // 1.5 beat displacement, not velocity
        target->set_staged_motion_scale(9); // unpublished scale must not leak
        // gap^2=4 exceeds 1.5^2+.5, so publish a partial-motion scale of two.
        target->set_position({1,20,.5f});
        target->publish_sim_position();
        target->set_position({1,20,2});
        target->set_staged_motion_scale(2);
        target->publish_sim_position();
        target->set_position({100,20,100}); // next stage also must not leak
    }
    SECTION("callback refusal is not acceptance") {
        REQUIRE(f.lua.do_string("target.OnCollisionCheck=function() calls=calls+1; return false end").ok());
        hit = false;
    }
    SECTION("segment endpoints clamp the fraction") {
        target->set_position({2.5f,20,0});
        target->snap_sim_position();
        fraction = 1;
    }
    SECTION("zero-length accepted step uses native fraction one") {
        p->velocity = {};
        target->set_position({0,20,.5f});
        target->snap_sim_position();
        endpoint = 0;
        fraction = 1;
    }
    SECTION("a shaped projectile uses its authored body instead") {
        target->set_collision_shape({osc::sim::CollisionShapeType::SPHERE,0,0,0,.1f,0,0});
        hit = false; calls = 0;
    }
    p->update(.1, f.sim.entity_registry(), f.lua.raw());
    CHECK(p->impact_pending == hit);
    CHECK(lua_int(f.lua, "calls") == calls);
    if (hit) {
        CHECK(p->pending_type == osc::sim::ImpactType::Projectile);
        CHECK(p->pending_target_id == target->entity_id());
        CHECK(p->pending_position.x == endpoint); // endpoint, not nearest point
        CHECK(p->position().x == endpoint);
        CHECK(p->staged_motion_scale() == 1/fraction);
        CHECK(p->published_position().x == 0); // deferred publication
        p->publish_sim_position();
        CHECK(p->published_movement().x == endpoint/fraction);
    }
}

TEST_CASE("unshaped assigned projectile rejection bypasses other bodies and height burst",
          "[projectile][collision][publication]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* p = make_probe(f.sim, f.lua, "proj");
    auto* target = make_probe(f.sim, f.lua, "target");
    p->set_position({0,20,0});
    p->snap_sim_position();
    p->velocity = {20,10,0};
    p->target_entity_id = target->entity_id();
    target->set_position({1,20,100});
    target->snap_sim_position();
    p->bp_detonate_above_height = 10;
    auto* other = make_unit(f.sim, f.lua, "other", {1,20,0}, 1);
    REQUIRE(other);
    SECTION("geometric rejection bypasses both branches") {
        p->update(.1, f.sim.entity_registry(), f.lua.raw(), f.sim.terrain());
        CHECK_FALSE(p->impact_pending);
    }
    SECTION("policy rejection bypasses both branches") {
        target->set_position({1,20.5f,0});
        target->snap_sim_position();
        REQUIRE(f.lua.do_string("target.OnCollisionCheck=function() return false end").ok());
        p->update(.1, f.sim.entity_registry(), f.lua.raw(), f.sim.terrain());
        CHECK_FALSE(p->impact_pending);
    }
    SECTION("preceding terrain collision is retained") {
        p->set_position({0,1,0});
        p->snap_sim_position();
        p->velocity = {20,-20,0};
        p->bp_detonate_below_height = 3;
        p->update(.1, f.sim.entity_registry(), f.lua.raw(), f.sim.terrain());
        REQUIRE(p->impact_pending);
        CHECK(p->pending_type == osc::sim::ImpactType::Terrain);
        CHECK(std::abs(p->position().y) < .001f);
        CHECK(std::abs(p->staged_motion_scale()-2) < .001f);
    }
}

TEST_CASE("both projectile job orders read the same previous publication",
          "[projectile][collision][publication]") {
    for (bool target_first : {false, true}) {
        Fixture f;
        auto* first = make_probe(f.sim, f.lua, "first");
        auto* second = make_probe(f.sim, f.lua, "second");
        auto* target = target_first ? first : second;
        auto* p = target_first ? second : first;
        REQUIRE(f.lua.do_string("first.OnCollisionCheck=function() return true end; second.OnCollisionCheck=first.OnCollisionCheck").ok());
        p->set_position({0,20,0});
        p->snap_sim_position();
        p->velocity = {20,0,0};
        p->collide_surface = false;
        p->target_entity_id = target->entity_id();
        target->set_position({1,20,.5f});
        target->snap_sim_position();
        target->velocity = {0,0,100};
        target->collide_entity = target->collide_surface = false;
        f.sim.tick();
        REQUIRE(p->impact_pending);
        CHECK(p->pending_target_id == target->entity_id());
        CHECK(target->published_position().z == 10.5f);
        CHECK(target->published_movement().z == 10);
        CHECK(p->published_position().x == 2);
        CHECK(p->published_movement().x == 4); // fraction=.5 -> scale=2
    }
}

TEST_CASE("projectile collision needs an explicit Lua acceptance",
          "[projectile][collision][callback]") {
    Fixture f;
    auto* p = make_probe(f.sim, f.lua, "probe");
    auto* target = make_unit(f.sim, f.lua, "target", {10,10,10}, 1);
    auto* L = f.lua.raw();
    const int top = lua_gettop(L);
    CHECK(osc::sim::lua_collision_allowed(L, *target, p->lua_table_ref()));
    for (const char* callback : {"nil", "false", "42", "function() return false end",
                                 "function() return nil end", "function() error('refuse') end"}) {
        INFO(callback);
        REQUIRE(f.lua.do_string(std::string("target.OnCollisionCheck = ")+callback).ok());
        CHECK_FALSE(osc::sim::lua_collision_allowed(L, *target, p->lua_table_ref()));
        CHECK(lua_gettop(L) == top);
    }
    osc::sim::Entity scriptless;
    CHECK_FALSE(osc::sim::lua_collision_allowed(L, scriptless, p->lua_table_ref()));
    CHECK_FALSE(osc::sim::lua_collision_allowed(nullptr, *target, p->lua_table_ref()));
    CHECK_FALSE(osc::sim::lua_collision_allowed(L, *target, LUA_NOREF));
    // It gets the projectile itself.
    REQUIRE(f.lua.do_string("target.OnCollisionCheck = function(self, other) "
                            "return other == probe end").ok());
    CHECK(osc::sim::lua_collision_allowed(L, *target, p->lua_table_ref()));
    CHECK(lua_gettop(L) == top);
    REQUIRE(f.lua.do_string("target.OnCollisionCheck = setmetatable({}, "
        "{__call = function(_, self, other) return self == target and other == nil end})").ok());
    CHECK(osc::sim::lua_collision_allowed(L, *target, LUA_NOREF));
    CHECK_FALSE(osc::sim::lua_collision_allowed(L, *target, p->lua_table_ref()));
    CHECK(lua_gettop(L) == top);
}

TEST_CASE("projectile displacement averages old and new velocity",
          "[projectile][physics][contract]") {
    Fixture f;
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({0, 100, 0});
    p->velocity = {20, 10, 0};
    p->collide_entity = false;
    p->collide_surface = false;
    p->ballistic_accel = -4.9f;
    SECTION("ballistic trajectory follows the continuous firing solution") {
        // It moves by the mean of the old and the new speed, as in retail, and so as the aiming
        // expects it.
        for (int n = 1; n <= 40; ++n) {
            tick_n(f.sim, f.lua, 1);
            const float t = n * .1f;
            CHECK(std::abs(p->position().y - (100+10*t-2.45f*t*t)) < .001f);
            CHECK(std::abs(p->position().x - 20*t) < .001f);
        }
    }
    SECTION("forward acceleration and speed clamp use the same averaging") {
        p->ballistic_accel = 0;
        p->acceleration = 30;
        p->max_speed = 23;
        for (int n = 0; n < 10; ++n) {
            const auto before = p->position();
            const auto old_v = p->velocity;
            tick_n(f.sim, f.lua, 1);
            const auto after = p->position();
            CHECK(std::abs(after.x-before.x-(old_v.x+p->velocity.x)*.05f) < .00001f);
            CHECK(std::abs(after.y-before.y-(old_v.y+p->velocity.y)*.05f) < .00001f);
            CHECK(std::abs(after.z-before.z-(old_v.z+p->velocity.z)*.05f) < .00001f);
        }
    }
}

TEST_CASE("a projectile is ballistic only while it does not track",
          "[projectile][physics][contract]") {
    Fixture f;
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({0, 100, 0});
    p->velocity = {20, 0, 0};
    p->collide_entity = false;
    p->collide_surface = false;
    p->ballistic_accel = 10;
    p->target_position = {1000, 100, 0};
    p->has_target_position = true;
    p->turn_rate = 0; // as the Inaino missile holds it on the way
    p->set_orientation(osc::sim::orientation_facing(p->velocity));
    p->tracking = true;
    tick_n(f.sim, f.lua, 20);
    CHECK(p->velocity.y == 0);
    CHECK(p->position().y == 100);
    CHECK(p->position().x > 39);

    p->tracking = false;
    tick_n(f.sim, f.lua, 10);
    CHECK(std::abs(p->velocity.y - 10) < .001f);
}

// How a homing shot leads (exe 0x006a3436): the time to the target is worked out at MaxSpeed,
// from where the target is and once more from where that puts it. Without a MaxSpeed there is
// no lead.
TEST_CASE("a homing round leads in two steps, at its top speed",
          "[projectile][physics][contract][lead]") {
    Fixture f;
    auto* target = make_unit(f.sim, f.lua, "runner", {100, 0, 0}, 1);
    // What it moved last tick is what it is led by.
    const osc::f32 speed = 1.5f;
    const auto fly = [&](osc::f32 max_speed) {
        auto* p = make_probe(f.sim, f.lua, "seeker");
        p->set_position({0, 0, 0});
        p->velocity = {4, 0, 0};
        p->collide_entity = false;
        p->collide_surface = false;
        p->ballistic_accel = 0;
        p->max_speed = max_speed;
        p->turn_rate = 100000; // straight at it, whatever the angle
        p->lead_target = true;
        p->tracking = true;
        p->target_entity_id = target->entity_id();
        target->set_position({100, 0, 0});
        target->sample_tick_velocity();
        target->set_position({100, 0, speed});
        target->sample_tick_velocity();
        p->update(0.1, f.sim.entity_registry(), f.lua.raw());
        const auto v = p->velocity;
        p->mark_destroyed();
        return std::atan2(v.z, v.x);
    };
    const osc::f32 slow = fly(0), fast = fly(10);
    // By hand; the aim point is above the target, so its height counts too.
    const osc::f32 z = speed, per_tick = 10.0f * 0.1f;
    const osc::f32 height =
        osc::sim::vanilla_bone_aim_point(*target, -1).y - target->position().y;
    const osc::f32 once = std::sqrt(100.0f * 100.0f + height * height + z * z) / per_tick;
    const osc::f32 there = z + speed * once;
    const osc::f32 twice = std::sqrt(100.0f * 100.0f + height * height + there * there) / per_tick;
    REQUIRE(twice > once * 1.2f); // or one step would do as well
    CHECK(std::abs(fast - std::atan2(z + speed * twice, 100.0f)) < 1e-3f);
    CHECK(std::abs(slow - std::atan2(z, 100.0f)) < 1e-3f);
}

// SetBallisticAcceleration() without an argument is full gravity. Retail takes 0, 1 or 4
// arguments (Moho 0x102824d0).
TEST_CASE("SetBallisticAcceleration() defaults to -4.9",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* p = make_probe(f.sim, f.lua, "proj");

    REQUIRE(f.lua.do_string("proj:SetBallisticAcceleration() return true").ok());
    CHECK(p->ballistic_accel == -4.9f);

    REQUIRE(f.lua.do_string("proj:SetBallisticAcceleration(-2.5) return true").ok());
    CHECK(p->ballistic_accel == -2.5f);
}

// With three numbers it is a direction, and Y counts. In the games' scripts X is always 0.
TEST_CASE("SetBallisticAcceleration(x,y,z) takes Y, not X",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* p = make_probe(f.sim, f.lua, "proj");

    // The Seraphim's shot against nukes.
    REQUIRE(f.lua.do_string(
                "proj:SetBallisticAcceleration(0, -89.92, 0) return true").ok());
    CHECK(p->ballistic_accel == -89.92f);

    // The Aeon's against torpedoes.
    REQUIRE(f.lua.do_string(
                "proj:SetBallisticAcceleration(0, -9.5, 0) return true").ok());
    CHECK(p->ballistic_accel == -9.5f);

    // One number still works.
    REQUIRE(f.lua.do_string("proj:SetBallisticAcceleration(-3.25) return true").ok());
    CHECK(p->ballistic_accel == -3.25f);
}

// SetScaleVelocity takes one number or three. It lets the thing grow and leaves its flight alone.
TEST_CASE("SetScaleVelocity lets a projectile grow, and does not change how it flies",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 20.0f, 10.0f});
    p->velocity = {1.0f, 0.0f, 0.0f};
    p->collide_entity = false;
    p->set_scale(1.0f, 1.0f, 1.0f);

    REQUIRE(f.lua.do_string("proj:SetScaleVelocity(2, 3, 4) return true").ok());
    tick_n(f.sim, f.lua, 10);
    CHECK(p->velocity.x == 1.0f);
    CHECK(std::abs(p->scale_x() - 3.0f) < 0.001f);
    CHECK(std::abs(p->scale_y() - 4.0f) < 0.001f);
    CHECK(std::abs(p->scale_z() - 5.0f) < 0.001f);

    REQUIRE(f.lua.do_string("proj:SetScaleVelocity(-1) return true").ok());
    tick_n(f.sim, f.lua, 10);
    CHECK(std::abs(p->scale_x() - 2.0f) < 0.001f);
    CHECK(std::abs(p->scale_z() - 4.0f) < 0.001f);
}

// The fire of the UEF's nuclear explosion: ten of these in a ring, which the script turns along it after a second. They
// roll on about their own noses then, and throw the fire inwards, and outwards, and inwards.
TEST_CASE("a projectile rolls on about its nose when VelocityAlign is taken away", "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 20.0f, 10.0f});
    p->velocity = {1.0f, 0.0f, 0.0f};
    p->collide_entity = false;
    p->velocity_align = true;
    p->angular_velocity = {0.6f, 0.8f, 0.0f}; // as it was drawn, 1 radian a second
    tick_n(f.sim, f.lua, 5);

    REQUIRE(f.lua.do_string("proj:SetVelocityAlign(false) return true").ok());
    p->set_orientation(osc::sim::orientation_facing({0, 0, 1}));
    tick_n(f.sim, f.lua, 10);
    const auto nose = osc::sim::quat_rotate(p->orientation(), osc::Vector3{0, 0, 1});
    CHECK(std::abs(nose.z - 1.0f) < 0.001f);
    const auto side = osc::sim::quat_rotate(p->orientation(), osc::Vector3{1, 0, 0});
    CHECK(std::abs(side.x - std::cos(1.0f)) < 0.001f);
    CHECK(std::abs(side.y - std::sin(1.0f)) < 0.001f);
}

// There is no drag: nothing but MaxSpeed ever takes speed away.
TEST_CASE("no drag, velocity is unchanged over 100 ticks",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 20.0f, 10.0f});
    p->velocity = {7.0f, 0.0f, 3.0f};
    p->collide_entity = false;

    tick_n(f.sim, f.lua, 100);

    REQUIRE_FALSE(p->destroyed());
    CHECK(p->velocity.x == 7.0f);
    CHECK(p->velocity.z == 3.0f);
    // 100 ticks at dt=0.1 and 7 ogrids/s is 70 ogrids of travel.
    CHECK(std::abs(p->position().x - 80.0f) < 0.01f);
}

TEST_CASE("a pending projectile is drawn at contact, not past its hit",
          "[projectile][renderer]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* victim = make_unit(f.sim, f.lua, "victim",
                             {5.0f, 0.0f, 10.0f}, 1);
    victim->set_footprint_size(2.0f, 2.0f);

    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({0.0f, 0.5f, 10.0f});
    p->velocity = {100.0f, 0.0f, 0.0f}; // endpoint is x=10 this tick
    p->collide_surface = false;
    const float uncollided_x = p->position().x + p->velocity.x * .1f;

    tick_n(f.sim, f.lua, 1);
    REQUIRE(p->impact_pending);
    REQUIRE(p->pending_target_id == victim->entity_id());
    // It is really where it has hit.
    REQUIRE(p->position().x == p->pending_position.x);
    REQUIRE(p->pending_position.x < victim->position().x);

    osc::test::DrawnMatch transforms;
    transforms.capture_sim_tick(f.sim);
    transforms.begin_frame(f.sim, 1.0f);
    const auto drawn = transforms.position(*p);
    CHECK(drawn.x == p->pending_position.x);
    CHECK(drawn.y == p->pending_position.y);
    CHECK(drawn.z == p->pending_position.z);
    CHECK(drawn.x != uncollided_x);
}

TEST_CASE("A projectile without a mesh and without an effect is not seen",
          "[projectile][renderer][gpu]") {
    if (!osc::test::GpuProbe::instance()) SKIP(osc::test::GpuProbe::reason());
    osc::test::RealWindow window(400, 300);
    auto& renderer = window.renderer();
    Fixture f;
    flat_terrain(f.sim);
    renderer.set_player_army(0);
    renderer.build_scene(std::make_unique<osc::picture::PictureSource>(f.sim), nullptr, f.lua.raw(), nullptr);
    auto& camera = renderer.camera();
    camera.init(128, 128);
    camera.set_terrain(f.sim.terrain());
    camera.set_target(64, 64);
    camera.set_distance(20);
    const auto shot = [&] {
        renderer.look_again();
        for (int frame = 0; frame < 20; ++frame) renderer.render(f.lua.raw());
        return window.picture();
    };
    const auto without = shot();
    /// How many pixels are not as they were.
    const auto changed = [&] {
        const auto now = shot();
        REQUIRE(now.rgba.size() == without.rgba.size());
        int count = 0;
        for (osc::u32 y = 0; y < now.height; ++y)
            for (osc::u32 x = 0; x < now.width; ++x) count += now.at(x, y) != without.at(x, y);
        return count;
    };
    CHECK(changed() == 0); // nothing else moves

    // As the one a UEF engineer's beams end on, which FAF leaves drifting when what it built is
    // done: a little over the ground, in the middle of the picture.
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({64, 1, 64});
    p->velocity = {0.25f, 0.1f, -0.9f};
    CHECK(changed() == 0);
    REQUIRE_FALSE(p->destroyed());
    renderer.clear_scene();
}

// MaxSpeed counts also without an Acceleration.
TEST_CASE("MaxSpeed clamps without Acceleration",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 50.0f, 10.0f});
    p->velocity = {30.0f, 0.0f, 0.0f};
    p->max_speed = 10.0f;
    p->acceleration = 0.0f;
    p->collide_entity = false;

    tick_n(f.sim, f.lua, 2);

    REQUIRE_FALSE(p->destroyed());
    CHECK(std::abs(p->velocity.x - 10.0f) < 0.001f);
}

// SetLifetime(1.0) ends it after 10 ticks, and the script hears 'Air'.
TEST_CASE("SetLifetime(1.0) impacts 'Air' exactly 10 ticks later",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 50.0f, 10.0f});
    p->velocity = {5.0f, 0.0f, 0.0f};
    p->collide_entity = false;

    REQUIRE(f.lua.do_string("proj:SetLifetime(1.0) return true").ok());
    CHECK(p->last_tick == 10);

    // It ends with tick 10, and the script hears it with tick 11, like every hit.
    tick_n(f.sim, f.lua, 10);
    CHECK(p->impact_pending);
    CHECK(lua_int(f.lua, "__osc_impacts") == 0);

    tick_n(f.sim, f.lua, 1);
    CHECK(lua_int(f.lua, "__osc_impacts") == 1);
    CHECK(lua_int(f.lua, "__osc_impact_tick") == 11);
    CHECK(lua_str(f.lua, "__osc_impact_type") == "Air");
}

// Below the water it is 'Underwater' (Moho 0x1027d74e).
TEST_CASE("lifetime expiry under water impacts 'Underwater'",
          "[projectile][physics][contract]") {
    Fixture f;
    water_terrain(f.sim, 20.0f);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 10.0f, 10.0f}); // below the plane at 20
    p->velocity = {5.0f, 0.0f, 0.0f};
    p->collide_entity = false;
    p->collide_surface = false; // seabed is at 0; don't let it hit that
    p->in_water = true;
    p->set_lifetime(0.5f, 0);

    tick_n(f.sim, f.lua, 7); // 5 to expire, one more to dispatch

    CHECK(lua_int(f.lua, "__osc_impacts") == 1);
    CHECK(lua_str(f.lua, "__osc_impact_type") == "Underwater");
}

// The original moves a shot, looks for what it meets, and only then asks whether its time is up
// (exe 0x006a2f93 to 0x006a2fb6).
TEST_CASE("a shot makes its last move and hits what stands at the end of it",
          "[projectile][physics]") {
    for (const bool target : {false, true}) {
        Fixture f;
        flat_terrain(f.sim);
        auto* p = make_probe(f.sim, f.lua, "proj");
        p->set_position({10.0f, 0.5f, 10.0f});
        p->velocity = {80.0f, 0.0f, 0.0f};
        p->set_lifetime(0.3f, f.sim.tick_count());
        // Two moves end at 26, three at 34.
        if (target) make_unit(f.sim, f.lua, "victim", {32.0f, 0.0f, 10.0f}, 1);

        tick_n(f.sim, f.lua, 2);
        REQUIRE_FALSE(p->impact_pending);
        tick_n(f.sim, f.lua, 1);
        REQUIRE(p->impact_pending);
        CHECK(p->pending_type == (target ? osc::sim::ImpactType::Unit : osc::sim::ImpactType::Air));
        CHECK(std::abs(p->position().x - (target ? 31.5f : 34.0f)) < 0.001f);
    }
}

// Whatever makes a shot, it is in the list of what moves before the list is worked through to
// its end (exe 0x00409ac0), so it moves in the tick it is made in and in as many more as its
// lifetime has.
TEST_CASE("a shot moves in the tick it is made in, whoever makes it",
          "[projectile][physics]") {
    for (const bool by_thread : {true, false}) {
        Fixture f;
        flat_terrain(f.sim);
        make_unit(f.sim, f.lua, "owner", {10.0f, 40.0f, 10.0f}, 0);
        auto* p = make_probe(f.sim, f.lua, "proj");
        p->set_position({10.0f, 50.0f, 60.0f});
        p->collide_entity = false;
        p->set_lifetime(0.2f, f.sim.tick_count()); // its script hears of it in tick 3
        REQUIRE(f.lua.do_string(
            "setmetatable(moho.unit_methods, {__index = moho.entity_methods})\n"
            "__blueprints = __blueprints or {}\n"
            "__blueprints['/projectiles/launch/launch_proj.bp'] = { Physics = {\n"
            "  InitialSpeed = 80, InitialSpeedRange = 0, CollideEntity = false,\n"
            "  CollideSurface = false, UseGravity = false } }\n"
            "function fire()\n"
            "  shot = owner:CreateProjectile('/projectiles/launch/launch_proj.bp',\n"
            "    0, 0, 0, 1, 0, 0)\n"
            "  shot:SetLifetime(0.3)\n"
            "end\n"
            "by_thread = " + std::string(by_thread ? "true" : "false") + "\n"
            "if by_thread then ForkThread(function() coroutine.yield(3) fire() end) end\n"
            "proj.OnImpact = function(self)\n"
            "  if not by_thread then fire() end\n"
            "  self:Destroy()\n"
            "end\n"
            "return true").ok());
        while (lua_str(f.lua, "shot") == "nil" && f.sim.tick_count() < 10)
            tick_n(f.sim, f.lua, 1);
        const auto made = f.sim.tick_count();
        REQUIRE(made < 10);
        const auto* shot = static_cast<Projectile*>(f.sim.entity_registry().find(
            static_cast<osc::u32>(lua_int(f.lua, "shot._entity_id"))));
        REQUIRE(shot != nullptr);
        CHECK(shot->position().x == 18.0f);
        CHECK(shot->last_tick == made + 3);
        tick_n(f.sim, f.lua, 2);
        CHECK_FALSE(shot->impact_pending);
        tick_n(f.sim, f.lua, 1);
        CHECK(shot->impact_pending);
        CHECK(shot->position().x == 42.0f);
    }
}

// The original writes a lifetime down with `fistp`: to the nearest tick. The Seraphim bomb's
// sparks ask for 0.25 to 0.35 s.
TEST_CASE("SetLifetime goes to the nearest tick",
          "[projectile][binding]") {
    Fixture f;
    auto* p = make_probe(f.sim, f.lua, "proj");
    const auto told = [&](const char* seconds) {
        REQUIRE(f.lua.do_string(std::string("proj:SetLifetime(") + seconds +
                                ") return true").ok());
        return p->last_tick - f.sim.tick_count();
    };
    CHECK(told("0.27") == 3);
    CHECK(told("0.34") == 3);
    CHECK(told("1.65") == 16); // 16.5 as a float lies on the half, which goes to the even one
    CHECK(told("0") == 0);
    CHECK(told("100000") == 1000000);
}

// A missile zigzags by steering for a place beside its way, one second ahead (exe 0x006a36e6 to
// 0x006a39f5). One that cannot turn does not zigzag.
TEST_CASE("a missile that cannot turn flies straight, whatever its zigzag",
          "[projectile][physics]") {
    Fixture f;
    flat_terrain(f.sim);
    make_unit(f.sim, f.lua, "victim", {90.0f, 0.0f, 10.0f}, 1);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 0.5f, 10.0f});
    p->velocity = {35.0f, 0.0f, 0.0f};
    p->set_orientation(osc::sim::orientation_facing(p->velocity));
    p->tracking = true;
    p->velocity_align = true;
    p->target_position = {90.0f, 0.5f, 10.0f};
    p->has_target_position = true;
    p->max_speed = 45.0f;
    p->max_zig_zag = 5.0f;
    p->zig_zag_freq = 1.0f;
    REQUIRE(tick_to_recorded_impact(f.sim, f.lua, p, 40));
    CHECK(p->pending_type == osc::sim::ImpactType::Unit);
    CHECK(p->position().z == 10.0f);
    CHECK(p->position().y == 0.5f);
}

TEST_CASE("one that can turn points beside its target, no further than its zigzag, and arrives",
          "[projectile][physics]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({5.0f, 50.0f, 64.0f});
    p->velocity = {20.0f, 0.0f, 0.0f};
    p->set_orientation(osc::sim::orientation_facing(p->velocity));
    p->tracking = true;
    p->velocity_align = true;
    p->turn_rate = 360.0f;
    p->target_position = {125.0f, 50.0f, 64.0f};
    p->has_target_position = true;
    p->max_speed = 20.0f;
    p->acceleration = 40.0f; // a turn costs speed
    p->max_zig_zag = 4.0f;
    p->zig_zag_freq = 0.3f;
    // The draw is a box: its corner lies farthest beside the way.
    const float most = std::asin(std::sqrt(3.0f) * p->max_zig_zag / p->max_speed);
    float widest = 0.0f, nearest = 1000.0f;
    int draws = 0;
    osc::sim::Vector3 offset = p->zig_zag_offset;
    osc::u32 drawn = 0;
    for (int i = 0; i < 80 && nearest > 1.0f; ++i) {
        const auto at = p->position();
        tick_n(f.sim, f.lua, 1);
        const osc::sim::Vector3 to{125.0f - at.x, 50.0f - at.y, 64.0f - at.z};
        const auto nose = osc::sim::quat_rotate(p->orientation(), osc::sim::Vector3{0, 0, 1});
        const float far = std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
        const float off = std::acos(std::min(
            1.0f, (nose.x * to.x + nose.y * to.y + nose.z * to.z) / far));
        if (far > 2.0f) widest = std::max(widest, off);
        nearest = std::min(nearest, far);
        if (offset.x != p->zig_zag_offset.x) {
            offset = p->zig_zag_offset;
            if (draws++ > 0) CHECK(f.sim.tick_count() - drawn == 3);
            drawn = f.sim.tick_count();
        }
    }
    CHECK(draws > 10);
    CHECK(widest <= most + 0.001f);
    CHECK(widest > most * 0.3f);
    CHECK(nearest < 2.0f);
}

TEST_CASE("a missile that does not track does not zigzag",
          "[projectile][physics]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 50.0f, 10.0f});
    p->velocity = {20.0f, 0.0f, 0.0f};
    p->turn_rate = 360.0f;
    p->max_speed = 20.0f;
    p->max_zig_zag = 5.0f;
    p->zig_zag_freq = 0.2f;
    const auto draws = f.sim.entity_registry().sim_random().draws();
    tick_n(f.sim, f.lua, 20);
    CHECK(p->position().z == 10.0f);
    CHECK(p->position().y == 50.0f);
    CHECK(f.sim.entity_registry().sim_random().draws() == draws);
}

// When its target is gone the script hears OnLostTarget once, and it goes straight on.
TEST_CASE("target destroyed mid-flight fires OnLostTarget once",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* victim = make_unit(f.sim, f.lua, "victim", {60.0f, 0.0f, 10.0f}, 1);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 5.0f, 10.0f});
    p->velocity = {5.0f, 0.0f, 0.0f};
    p->tracking = true;
    p->turn_rate = 90.0f;
    p->target_entity_id = victim->entity_id();
    p->collide_entity = false;

    tick_n(f.sim, f.lua, 2);
    CHECK(lua_int(f.lua, "__osc_lost_target") == 0);

    f.sim.queue_destroy(*victim);
    tick_n(f.sim, f.lua, 5);

    CHECK(lua_int(f.lua, "__osc_lost_target") == 1);
    CHECK_FALSE(p->tracking);
}

// The motion of a shot asks what a weapon asks of its target (exe 0x006a3391, 0x005e94e0),
// and nothing more.
TEST_CASE("a killed unit is no target, though it still falls",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* victim = make_unit(f.sim, f.lua, "victim", {60.0f, 30.0f, 10.0f}, 1);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 5.0f, 10.0f});
    p->velocity = {5.0f, 0.0f, 0.0f};
    p->tracking = true;
    p->target_entity_id = victim->entity_id();
    p->collide_entity = false;
    const auto& registry = f.sim.entity_registry();
    // What the script itself says of TrackTarget while it hears of it does not count.
    REQUIRE(f.lua.do_string("local told = proj.OnLostTarget\n"
                            "proj.OnLostTarget = function(self) told(self) self:TrackTarget(true) end\n"
                            "return true").ok());
    tick_n(f.sim, f.lua, 2);
    CHECK(p->has_target(registry));
    CHECK(lua_int(f.lua, "__osc_lost_target") == 0);
    CHECK(lua_int(f.lua, "proj:GetTrackingTarget() == victim and 1 or 0") == 1);

    SECTION("at the unit") {
        victim->mark_killed();
        CHECK_FALSE(p->has_target(registry));
        CHECK(lua_int(f.lua, "proj:GetTrackingTarget() == nil and 1 or 0") == 1);
        tick_n(f.sim, f.lua, 3);
        CHECK(registry.find(victim->entity_id()) != nullptr);
        CHECK(lua_int(f.lua, "__osc_lost_target") == 1);
        CHECK_FALSE(p->tracking);
        // One that would begin now does not, unless it does not home.
        CHECK(p->may_begin(registry));
        p->tracking = true;
        CHECK_FALSE(p->may_begin(registry));
    }
    SECTION("at its blip, on a player's order: that is there until the unit is gone") {
        p->at_blip = true;
        victim->mark_killed();
        tick_n(f.sim, f.lua, 3);
        CHECK(lua_int(f.lua, "__osc_lost_target") == 0);
        f.sim.queue_destroy(*victim);
        tick_n(f.sim, f.lua, 3);
        CHECK(lua_int(f.lua, "__osc_lost_target") == 1);
    }
    SECTION("a missile it has destroyed in this very tick is one: FAF's Loyalist sends it back") {
        auto* other = make_probe(f.sim, f.lua, "other");
        p->target_entity_id = other->entity_id();
        f.sim.queue_destroy(*other);
        CHECK(p->may_begin(registry));
        tick_n(f.sim, f.lua, 2);
        CHECK_FALSE(p->has_target(registry));
    }
    SECTION("it does not say what it flies at while it does not home") {
        REQUIRE(f.lua.do_string("proj:TrackTarget(false) return true").ok());
        CHECK(lua_int(f.lua, "proj:GetTrackingTarget() == nil and 1 or 0") == 1);
    }
}

// SetTurnRate is in degrees a second.
TEST_CASE("SetTurnRate(45) turns at most 0.0785 rad per tick",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    // Beside and behind it, so that it turns as much as it can.
    auto* victim = make_unit(f.sim, f.lua, "victim", {10.0f, 5.0f, 90.0f}, 1);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 5.0f, 10.0f});
    p->velocity = {20.0f, 0.0f, 0.0f};
    p->set_orientation(osc::sim::orientation_facing(p->velocity));
    p->tracking = true;
    p->target_entity_id = victim->entity_id();
    p->collide_entity = false;
    p->collide_surface = false;

    REQUIRE(f.lua.do_string("proj:SetTurnRate(45) return true").ok());
    CHECK(p->turn_rate == 45.0f);

    const float before = std::atan2(p->velocity.x, p->velocity.z);
    tick_n(f.sim, f.lua, 1);
    const float after = std::atan2(p->velocity.x, p->velocity.z);
    float d = std::abs(after - before);
    if (d > 3.14159265f) d = 2 * 3.14159265f - d;

    // 4.5 degrees in a tick.
    CHECK(d <= 0.0786f);
    CHECK(d > 0.07f); // it really did turn; a no-op would also pass the bound
}

// It is the facing that is steered (exe 0x006a3a12). Under VelocityAlign the velocity
// keeps its part along the new facing (0x006a3c34) and the acceleration is added along it
// afterwards (0x006a2a12); without the flag it keeps its way.
TEST_CASE("a homing turn costs speed, and the acceleration gives it back",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    const auto fly = [&](bool aligned, float acceleration) {
        auto* p = make_probe(f.sim, f.lua, "proj");
        p->set_position({100.0f, 50.0f, 100.0f});
        p->velocity = {0.0f, 0.0f, 20.0f};
        p->set_orientation(osc::sim::orientation_facing(p->velocity));
        p->ballistic_accel = 0;
        p->acceleration = acceleration;
        p->turn_rate = 300;
        p->velocity_align = aligned;
        p->tracking = true;
        p->has_target_position = true;
        p->target_position = {200.0f, 50.0f, 100.0f}; // square to its way
        p->collide_entity = p->collide_surface = false;
        tick_n(f.sim, f.lua, 1);
        const auto nose = osc::sim::quat_rotate(p->orientation(), {0, 0, 1});
        CHECK(std::abs(std::atan2(nose.x, nose.z) - 30 * 3.14159265f / 180) < 1e-4f);
        return p->velocity;
    };
    const auto speed = [](const osc::Vector3& v) { return std::hypot(v.x, v.y, v.z); };
    const float kept = std::cos(30 * 3.14159265f / 180);
    CHECK(std::abs(speed(fly(true, 0)) - 20 * kept) < 1e-3f);
    CHECK(std::abs(speed(fly(true, 30)) - (20 * kept + 3)) < 1e-3f);
    CHECK(std::abs(speed(fly(false, 0)) - 20) < 1e-3f);
    CHECK(std::abs(fly(false, 0).x) < 1e-3f);
}

// The same cap holds for one that only follows its velocity (exe 0x006a2bcb).
TEST_CASE("a shell comes round to its velocity by its turn rate and no faster",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    const auto dips = [&](float turn_rate) {
        auto* p = make_probe(f.sim, f.lua, "proj");
        p->set_position({100.0f, 50.0f, 100.0f});
        p->set_orientation(osc::sim::orientation_facing({0, 0, 1}));
        p->velocity = {0.0f, -20.0f, 0.0f};
        p->ballistic_accel = 0;
        p->turn_rate = turn_rate;
        p->collide_entity = p->collide_surface = false;
        tick_n(f.sim, f.lua, 1);
        return std::asin(-osc::sim::quat_rotate(p->orientation(), {0, 0, 1}).y);
    };
    CHECK(std::abs(dips(0)) < 1e-4f);
    CHECK(std::abs(dips(300) - 30 * 3.14159265f / 180) < 1e-4f);
}

// With DestroyOnWater there is one 'Water', at the surface.
TEST_CASE("DestroyOnWater impacts 'Water' at the plane",
          "[projectile][physics][contract]") {
    Fixture f;
    water_terrain(f.sim, 20.0f);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 25.0f, 10.0f});
    p->velocity = {0.0f, -50.0f, 0.0f}; // 5 ogrids per tick, straight down
    p->destroy_on_water = true;
    p->collide_entity = false;

    REQUIRE(tick_to_recorded_impact(f.sim, f.lua, p, 4));

    CHECK(p->pending_type == osc::sim::ImpactType::Water);
    // Exactly there, and not where the step would have ended.
    CHECK(std::abs(p->pending_position.y - 20.0f) < 0.01f);

    tick_n(f.sim, f.lua, 1);
    CHECK(lua_int(f.lua, "__osc_impacts") == 1);
    CHECK(lua_str(f.lua, "__osc_impact_type") == "Water");
}

// Without it the script hears OnEnterWater and OnExitWater.
TEST_CASE("water plane crossings fire OnEnterWater / OnExitWater",
          "[projectile][physics][contract]") {
    Fixture f;
    water_terrain(f.sim, 20.0f);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 25.0f, 10.0f});
    p->velocity = {0.0f, -50.0f, 0.0f};
    p->collide_entity = false; // the seabed at 0 is out of reach

    // After the first tick it is just at the surface, which is not under it.
    tick_n(f.sim, f.lua, 2);
    CHECK(lua_int(f.lua, "__osc_enter_water") == 1);
    CHECK(lua_int(f.lua, "__osc_exit_water") == 0);

    p->velocity = {0.0f, 50.0f, 0.0f}; // back up through the plane
    tick_n(f.sim, f.lua, 3);
    CHECK(lua_int(f.lua, "__osc_exit_water") == 1);
    CHECK(lua_int(f.lua, "__osc_enter_water") == 1);
}

// The plane is asked about only with CollideSurface (exe 0x006a3d21).
TEST_CASE("without CollideSurface the water plane is nothing",
          "[projectile][physics][contract]") {
    Fixture f;
    water_terrain(f.sim, 20.0f);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 25.0f, 10.0f});
    p->velocity = {0.0f, -50.0f, 0.0f};
    p->collide_entity = false;
    p->collide_surface = false;
    p->destroy_on_water = true;
    tick_n(f.sim, f.lua, 3);
    REQUIRE(p->position().y < 20.0f);
    CHECK(lua_int(f.lua, "__osc_enter_water") == 0);
    CHECK(lua_int(f.lua, "__osc_impacts") == 0);
}

// Ground at 25 over water at 20, and one step that goes through both. The original tells the
// script about the water before it looks at the ground (exe 0x006a3d21, then 0x006a403f); FAF
// looks at the ground first.
TEST_CASE("a shell buried in a bank enters the water in vanilla only",
          "[projectile][physics][contract]") {
    const auto saved = osc::game_profile();
    for (auto profile : {osc::GameProfile::VanillaExe, osc::GameProfile::FafExe}) {
        osc::set_game_profile(profile);
        Fixture f;
        osc::map::Heightmap hm(128, 128, 0.1f, std::vector<osc::u16>(129 * 129, 250));
        f.sim.set_terrain(std::make_unique<osc::map::Terrain>(std::move(hm), 20.0f, true));
        auto* p = make_probe(f.sim, f.lua, "proj");
        p->set_position({10.0f, 26.0f, 10.0f});
        p->velocity = {0.0f, -100.0f, 0.0f};
        p->collide_entity = false;
        tick_n(f.sim, f.lua, 2);
        CHECK(lua_int(f.lua, "__osc_enter_water") ==
              (profile == osc::GameProfile::VanillaExe ? 1 : 0));
        CHECK(lua_int(f.lua, "__osc_impacts") == 1);
        CHECK(lua_str(f.lua, "__osc_impact_type") == "Terrain");
    }
    osc::set_game_profile(saved);
}

// Acceleration counts whatever its sign (Moho 0x1027d1ca).
TEST_CASE("a negative acceleration brakes", "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 50.0f, 10.0f});
    p->velocity = {0.0f, 0.0f, 20.0f};
    p->set_orientation(osc::sim::orientation_facing(p->velocity));
    p->ballistic_accel = 0;
    p->acceleration = -10.0f;
    tick_n(f.sim, f.lua, 5);
    CHECK(std::fabs(p->velocity.z - 15.0f) < 1e-3f);
}

// Going up past DetonateAboveHeight it ends as 'Air'.
TEST_CASE("ascending past DetonateAboveHeight impacts 'Air'",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 5.0f, 10.0f});
    p->velocity = {0.0f, 50.0f, 0.0f}; // climbing
    p->bp_detonate_above_height = 30.0f;
    p->collide_entity = false;

    REQUIRE(tick_to_recorded_impact(f.sim, f.lua, p, 10));
    CHECK(p->pending_type == osc::sim::ImpactType::Air);
    CHECK(p->pending_position.y >= 30.0f);
    tick_n(f.sim, f.lua, 1);
    CHECK(lua_str(f.lua, "__osc_impact_type") == "Air");
}

// And going down past DetonateBelowHeight as well.
TEST_CASE("descending past DetonateBelowHeight impacts 'Air'",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 60.0f, 10.0f});
    p->velocity = {0.0f, -50.0f, 0.0f};
    p->bp_detonate_below_height = 20.0f;
    p->collide_entity = false;

    REQUIRE(tick_to_recorded_impact(f.sim, f.lua, p, 12));
    CHECK(p->pending_type == osc::sim::ImpactType::Air);
    // Not on the ground.
    CHECK(p->pending_position.y > 1.0f);
    tick_n(f.sim, f.lua, 1);
    CHECK(lua_str(f.lua, "__osc_impact_type") == "Air");
}

// ChangeDetonateAboveHeight(-1) means that the blueprint's counts again.
TEST_CASE("ChangeDetonateAboveHeight(-1) reverts to the blueprint",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->bp_detonate_above_height = 30.0f;

    REQUIRE(f.lua.do_string("proj:ChangeDetonateAboveHeight(12) return true").ok());
    CHECK(p->effective_detonate_above() == 12.0f);

    REQUIRE(f.lua.do_string("proj:ChangeDetonateAboveHeight(-1) return true").ok());
    CHECK(p->effective_detonate_above() == 30.0f);
}

// The ground stops it.
// The ridge is at the edge, so what flies out below its top has to know how high the ground is there.
TEST_CASE("a shell that leaves the map meets the ground out there in FAF only",
          "[projectile][physics][contract]") {
    const auto saved = osc::game_profile();
    const auto profile = GENERATE(osc::GameProfile::VanillaExe, osc::GameProfile::FafExe);
    osc::set_game_profile(profile);
    Fixture f;
    ridge_terrain(f.sim, 0, 300); // 30 ogrids high all over
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({126.0f, 34.0f, 10.0f});
    p->velocity = {40.0f, -20.0f, 0.0f}; // over the edge in the first tick, down to 30 in the second
    p->collide_entity = false;
    p->set_lifetime(1.0f, f.sim.tick_count());
    tick_n(f.sim, f.lua, 12);
    CHECK(lua_int(f.lua, "__osc_impacts") == 1);
    const bool faf = profile == osc::GameProfile::FafExe;
    CHECK(lua_str(f.lua, "__osc_impact_type") == (faf ? "Terrain" : "Air"));
    // Told in the tick after the one that takes it to the ground, or when its second is over.
    CHECK((lua_int(f.lua, "__osc_impact_tick") < 5) == faf);
    osc::set_game_profile(saved);
}

TEST_CASE("a projectile fired into a ridge impacts 'Terrain'",
          "[projectile][physics][contract]") {
    Fixture f;
    // 30 ogrids high from x = 60 on.
    ridge_terrain(f.sim, 60, 300);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 5.0f, 10.0f});
    p->velocity = {50.0f, 0.0f, 0.0f}; // flat, into the cliff face
    p->collide_entity = false;

    REQUIRE(tick_to_recorded_impact(f.sim, f.lua, p, 40));

    CHECK(p->pending_type == osc::sim::ImpactType::Terrain);
    // At the slope.
    CHECK(p->pending_position.x >= 58.0f);
    CHECK(p->pending_position.x <= 66.0f);

    tick_n(f.sim, f.lua, 1);
    CHECK(lua_int(f.lua, "__osc_impacts") == 1);
    CHECK(lua_str(f.lua, "__osc_impact_type") == "Terrain");
}

// One that flies just at the height of the ground does not hit it; it has to go through.
TEST_CASE("travelling at exactly ground level is not a terrain impact",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 0.0f, 10.0f}); // terrain is 0 here
    p->velocity = {10.0f, 0.0f, 0.0f};
    p->collide_entity = false;

    tick_n(f.sim, f.lua, 20);

    CHECK(lua_int(f.lua, "__osc_impacts") == 0);
    REQUIRE_FALSE(p->destroyed());
}

// A shot that begins below the ground and stays there ends there, and does not come out on the
// other side of the hill.
TEST_CASE("a shell launched into a ridge impacts Terrain, not the unit beyond",
          "[projectile][physics][contract]") {
    Fixture f;
    // 20 ogrids high from 60 to 80.
    ridge_with_basin(f.sim, 60, 80, 200);
    // The target behind it is tall, so that a low shot would hit it.
    auto* beyond = make_unit(f.sim, f.lua, "beyond", {96.0f, 0.0f, 10.0f}, 1);
    beyond->set_footprint_size(6.0f, 6.0f);
    beyond->set_mesh_extents(6.0f, 8.0f, 6.0f);
    beyond->set_collision_shape({osc::sim::CollisionShapeType::BOX, 0,4,0,3,4,3});

    auto* p = make_probe(f.sim, f.lua, "proj");
    // It begins 18 below the ground, going up.
    p->set_position({70.0f, 2.0f, 10.0f});
    p->velocity = {22.0f, 3.0f, 0.0f};
    p->target_entity_id = beyond->entity_id();
    p->target_position = beyond->position();

    REQUIRE(tick_to_recorded_impact(f.sim, f.lua, p, 20));

    // It ended in the hill.
    CHECK(p->pending_type == osc::sim::ImpactType::Terrain);
    CHECK(p->pending_target_id == 0);
    CHECK(p->pending_position.x < 81.0f);     // not yet through the ridge body

    tick_n(f.sim, f.lua, 1);
    CHECK(lua_str(f.lua, "__osc_impact_type") == "Terrain");
}

// With nothing in the way it hits.
TEST_CASE("a shell on a clear line still reaches its unit",
          "[projectile][physics][contract]") {
    Fixture f;
    ridge_with_basin(f.sim, 60, 80, 200);   // the ridge is off to the right
    auto* victim = make_unit(f.sim, f.lua, "victim", {40.0f, 0.0f, 10.0f}, 1);
    victim->set_footprint_size(4.0f, 4.0f);
    victim->set_mesh_extents(4.0f, 6.0f, 4.0f);
    victim->set_collision_shape({osc::sim::CollisionShapeType::BOX, 0,3,0,2,3,2});

    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 3.0f, 10.0f});  // above the low ground the whole way
    p->velocity = {25.0f, 0.0f, 0.0f};
    p->target_entity_id = victim->entity_id();
    p->target_position = victim->position();

    REQUIRE(tick_to_recorded_impact(f.sim, f.lua, p, 20));
    CHECK(p->pending_type == osc::sim::ImpactType::Unit);
    CHECK(p->pending_target_id == victim->entity_id());

    tick_n(f.sim, f.lua, 1);
    CHECK(lua_str(f.lua, "__osc_impact_type") == "Unit");
}

// One that begins a little below the ground and comes out of it in the same step goes on: a
// muzzle can be in the slope in front of it. Only going down through the ground is a hit, or
// staying below.
TEST_CASE("a shell that starts slightly underground and emerges reaches its target",
          "[projectile][physics][contract]") {
    Fixture f;
    // From x = 60 on it rises by a tenth, up to 4.0. The shot rises faster.
    gentle_slope_to_plateau(f.sim, 60, 1, 40);
    // A box of 4 by 6 by 4 on top, from 4 to 10 high.
    auto* victim = make_unit(f.sim, f.lua, "victim", {104.0f, 4.0f, 10.0f}, 1);
    victim->set_footprint_size(4.0f, 4.0f);
    victim->set_mesh_extents(4.0f, 6.0f, 4.0f);
    victim->set_collision_shape({osc::sim::CollisionShapeType::BOX, 0,3,0,2,3,2});

    auto* p = make_probe(f.sim, f.lua, "proj");
    // 0.2 below the ground at x = 62, going up. It hits the box after about 17 ticks. Its
    // gravity is set here, because no weapon does it.
    p->set_position({62.0f, 0.0f, 10.0f});
    p->velocity = {25.0f, 8.0f, 0.0f};
    p->ballistic_accel = -4.9f;
    p->target_entity_id = victim->entity_id();
    p->target_position = victim->position();

    REQUIRE(tick_to_recorded_impact(f.sim, f.lua, p, 40));

    // It got there.
    CHECK(p->pending_type == osc::sim::ImpactType::Unit);
    CHECK(p->pending_target_id == victim->entity_id());

    tick_n(f.sim, f.lua, 1);
    CHECK(lua_str(f.lua, "__osc_impact_type") == "Unit");
}

// One that begins below and stays below ends at once.
TEST_CASE("a shell that starts underground and stays underground is still caught",
          "[projectile][physics][contract]") {
    Fixture f;
    ridge_with_basin(f.sim, 60, 80, 200);
    auto* beyond = make_unit(f.sim, f.lua, "beyond", {96.0f, 0.0f, 10.0f}, 1);
    beyond->set_footprint_size(6.0f, 6.0f);
    beyond->set_mesh_extents(6.0f, 8.0f, 6.0f);
    beyond->set_collision_shape({osc::sim::CollisionShapeType::BOX, 0,4,0,3,4,3});

    auto* p = make_probe(f.sim, f.lua, "proj");
    // 18 below, as above.
    p->set_position({70.0f, 2.0f, 10.0f});
    p->velocity = {22.0f, 3.0f, 0.0f};
    p->target_entity_id = beyond->entity_id();
    p->target_position = beyond->position();

    REQUIRE(tick_to_recorded_impact(f.sim, f.lua, p, 20));

    // It ended in the hill.
    CHECK(p->pending_type == osc::sim::ImpactType::Terrain);
    CHECK(p->pending_target_id == 0);
    CHECK(p->pending_position.x < 81.0f);

    tick_n(f.sim, f.lua, 1);
    CHECK(lua_str(f.lua, "__osc_impact_type") == "Terrain");
}

// It hits whatever is in its way and not only its target.
TEST_CASE("a projectile hits a unit that is not its assigned target",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    // It has no target, and somebody stands there.
    auto* blocker = make_unit(f.sim, f.lua, "blocker", {40.0f, 5.0f, 10.0f}, 1);
    blocker->set_footprint_size(4.0f, 4.0f);

    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 5.0f, 10.0f});
    p->velocity = {50.0f, 0.0f, 0.0f};
    p->target_entity_id = 0;

    tick_n(f.sim, f.lua, 10);

    CHECK(lua_int(f.lua, "__osc_impacts") == 1);
    CHECK(lua_str(f.lua, "__osc_impact_type") == "Unit");
}

TEST_CASE("What stands just behind the spot where a shot comes down",
          "[projectile][physics][contract]") {
    // How far a body is counts from the start of a way that is lengthened by a tenth of the
    // step, in FAF by a hundredth (exe 0x00505e9a, 0x006a46f3); how far the ground is does not.
    // The shot meets the ground after 95 hundredths of its step and the face of the unit after
    // 92.
    const auto saved = osc::game_profile();
    for (auto profile : {osc::GameProfile::VanillaExe, osc::GameProfile::FafExe}) {
        osc::set_game_profile(profile);
        Fixture f;
        flat_terrain(f.sim);
        make_unit(f.sim, f.lua, "tank", {20.0f, 0.0f, 10.0f}, 1);
        auto* p = make_probe(f.sim, f.lua, "proj");
        p->set_position({10.3f, 0.95f, 10.0f});
        p->velocity = {100.0f, -10.0f, 0.0f};
        const bool impact = tick_to_recorded_impact(f.sim, f.lua, p, 3);
        const auto type = p->pending_type;
        osc::set_game_profile(saved);
        REQUIRE(impact);
        CHECK(type == (profile == osc::GameProfile::VanillaExe
                           ? osc::sim::ImpactType::Terrain
                           : osc::sim::ImpactType::Unit));
    }
}

TEST_CASE("Vanilla's shot hits the first in the grid, FAF's the nearest",
          "[projectile][physics][contract]") {
    const auto saved = osc::game_profile();
    for (auto profile : {osc::GameProfile::VanillaExe, osc::GameProfile::FafExe}) {
        const bool vanilla = profile == osc::GameProfile::VanillaExe;
        CAPTURE(vanilla);
        osc::set_game_profile(profile);
        Fixture f;
        // Two in one cell of the grid, which is 4 wide: of those the one that came last is the
        // first (exe 0x00503a20 puts it before the others).
        const auto* nearer = make_unit(f.sim, f.lua, "nearer", {17.0f, 5.0f, 10.0f}, 1);
        const auto* behind = make_unit(f.sim, f.lua, "behind", {18.6f, 5.0f, 10.0f}, 1);
        const auto shoot = [&](const char* name, float z) {
            auto* p = make_probe(f.sim, f.lua, name);
            p->set_position({10.0f, 5.5f, z});
            p->velocity = {100.0f, 0.0f, 0.0f};
            const bool impact = tick_to_recorded_impact(f.sim, f.lua, p, 3);
            return impact ? p->pending_target_id : 0u;
        };
        const auto first = shoot("one", 10);

        // After a unit only its own shield can still come before it. The unit is in
        // the cells of its skirt, so the shot comes to it first. A dome stands where
        // its unit does: the other one's is of a neighbour, beside the way.
        std::array<osc::u32, 2> taken{}, tank{}, dome{};
        for (int own = 0; own < 2; ++own) {
            const float z = 30.0f + 20.0f * static_cast<float>(own);
            auto* wide = make_unit(f.sim, f.lua, "wide", {18.5f, 5.0f, z}, 1);
            wide->set_blueprint_size(12, 1, 1);
            const auto* under = own ? wide : make_unit(f.sim, f.lua, "beside", {18.3f, 5.0f, z + 1.6f}, 1);
            auto shield = std::make_unique<osc::sim::Shield>();
            shield->owner_id = under->entity_id();
            shield->set_position(under->position());
            shield->set_collision_shape({osc::sim::CollisionShapeType::SPHERE, 0, 0, 0, 2.2f});
            const auto id = f.sim.entity_registry().register_entity(std::move(shield));
            lua_State* L = f.lua.raw();
            lua_newtable(L);
            lua_pushvalue(L, -1);
            f.sim.entity_registry().find(id)->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
            lua_setglobal(L, "dome");
            REQUIRE(f.lua.do_string("dome.OnCollisionCheck = function() return true end").ok());
            wide->publish_sim_position(); // with its size it is in more cells
            tank[static_cast<size_t>(own)] = wide->entity_id();
            dome[static_cast<size_t>(own)] = id;
            taken[static_cast<size_t>(own)] = shoot("another", z);
        }
        osc::set_game_profile(saved);
        CHECK(first == (vanilla ? behind : nearer)->entity_id());
        CHECK(taken[0] == (vanilla ? tank[0] : dome[0])); // somebody else's
        CHECK(taken[1] == dome[1]);
    }
}

TEST_CASE("A shot flies through a prop, and an area of damage finds it",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    // A tree and, behind it, a tank. Both agree to be hit.
    auto prop = std::make_unique<osc::sim::Prop>();
    prop->set_position({30.0f, 5.0f, 10.0f});
    prop->set_collision_shape({osc::sim::CollisionShapeType::BOX, 0, 0, 0, 2, 2, 2});
    const auto tree = f.sim.entity_registry().register_entity(std::move(prop));
    lua_State* L = f.lua.raw();
    lua_newtable(L);
    lua_pushvalue(L, -1);
    f.sim.entity_registry().find(tree)->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    lua_setglobal(L, "tree");
    REQUIRE(f.lua.do_string("tree.OnCollisionCheck = function() return true end").ok());
    auto* tank = make_unit(f.sim, f.lua, "tank", {40.0f, 5.0f, 10.0f}, 1);
    tank->set_footprint_size(4.0f, 4.0f);

    auto* shot = make_probe(f.sim, f.lua, "proj");
    shot->set_position({10.0f, 5.0f, 10.0f});
    shot->velocity = {50.0f, 0.0f, 0.0f};
    tick_n(f.sim, f.lua, 10);
    CHECK(lua_str(f.lua, "__osc_impact_type") == "Unit");

    const auto& all = f.sim.entity_registry();
    const auto holds = [](const std::vector<osc::u32>& ids, osc::u32 id) {
        return std::find(ids.begin(), ids.end(), id) != ids.end();
    };
    const auto hit = all.collect_collision_in_rect(25, 5, 45, 15);
    const auto met = all.collect_shot_obstacles_in_rect(25, 5, 45, 15);
    CHECK(holds(hit, tree));
    CHECK(holds(hit, tank->entity_id()));
    CHECK_FALSE(holds(met, tree));
    CHECK(holds(met, tank->entity_id()));
}

// It hits in one tick and its script hears of it in the next. FAF's scripts count on that.
TEST_CASE("a collision is dispatched on the tick AFTER it is recorded",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* blocker = make_unit(f.sim, f.lua, "blocker", {15.0f, 5.0f, 10.0f}, 1);
    blocker->set_footprint_size(2.0f, 2.0f);

    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 5.0f, 10.0f});
    p->velocity = {50.0f, 0.0f, 0.0f}; // 5 ogrids per tick: reaches it in one

    tick_n(f.sim, f.lua, 1);
    CHECK(p->impact_pending);                       // recorded
    CHECK(lua_int(f.lua, "__osc_impacts") == 0);    // but not yet delivered

    tick_n(f.sim, f.lua, 1);
    CHECK(lua_int(f.lua, "__osc_impacts") == 1);    // delivered on the next
}

// If the script says no to one, what is behind it still counts, as when a nuke goes through a
// shield.
TEST_CASE("a script-rejected body does not shadow the one behind it",
          "[projectile][physics][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* pass_through = make_unit(f.sim, f.lua, "ghost", {20.0f, 5.0f, 10.0f}, 1);
    pass_through->set_footprint_size(4.0f, 4.0f);
    auto* solid = make_unit(f.sim, f.lua, "solid", {40.0f, 5.0f, 10.0f}, 1);
    solid->set_footprint_size(4.0f, 4.0f);

    REQUIRE(f.lua.do_string(
        "ghost.OnCollisionCheck = function(self, other) return false end\n"
        "solid.OnCollisionCheck = function(self, other) return true end\n"
        "return true").ok());

    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 5.0f, 10.0f});
    p->velocity = {50.0f, 0.0f, 0.0f};

    REQUIRE(tick_to_recorded_impact(f.sim, f.lua, p, 12));

    // The second one.
    CHECK(p->pending_target_id == solid->entity_id());
    CHECK(p->pending_position.x > 30.0f);
}

// -- Shields --
// What a shield does is up to its script. The engine finds out what hits it, asks it before an
// area of damage, and keeps it where its unit is.

namespace {

/// With the two functions that the engine calls: OnGetDamageAbsorption, and OnDamage.
osc::sim::Shield* make_shield(SimState& sim, osc::lua::LuaState& lua,
                              const char* global, osc::sim::Vector3 at,
                              float diameter, float hp, int army) {
    auto s = std::make_unique<osc::sim::Shield>();
    s->set_army(army);
    s->set_position(at);
    s->size = diameter;
    s->set_collision_shape({osc::sim::CollisionShapeType::SPHERE, 0,0,0,diameter*.5f,0,0});
    s->is_on = true;
    s->set_max_health(hp);
    s->set_health(hp);
    auto id = sim.entity_registry().register_entity(std::move(s));
    auto* raw = static_cast<osc::sim::Shield*>(sim.entity_registry().find(id));

    lua_State* L = lua.raw();
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, raw);
    lua_rawset(L, -3);
    lua_pushvalue(L, -1);
    raw->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    lua_setglobal(L, global);

    // With the functions of an Entity as well, which the game's classes would join.
    REQUIRE(lua.do_string(
        "__osc_flatten = function(t)\n"
        "  local out = {}\n"
        "  local chain = {}\n"
        "  local c = t\n"
        "  while c do table.insert(chain, 1, c) c = c[1] end\n"
        "  for _, tbl in chain do\n"
        "    for k, v in tbl do if type(k) == 'string' then out[k] = v end end\n"
        "  end\n"
        "  return out\n"
        "end\n"
        "return true").ok());

    auto r = lua.do_string(
        std::string("setmetatable(") + global +
        ", {__index = __osc_flatten(moho.shield_methods)})\n"
        "__osc_absorbed = 0\n"
        "__osc_shield_hits = 0\n" +
        global + ".OnGetDamageAbsorption = function(self, inst, amount, t)\n"
        "  local h = self:GetHealth()\n"
        "  if h < amount then return h else return amount end\n"
        "end\n" +
        global + ".OnDamage = function(self, inst, amount, vec, t)\n"
        "  __osc_shield_hits = __osc_shield_hits + 1\n"
        "  local a = self:OnGetDamageAbsorption(inst, amount, t)\n"
        "  __osc_absorbed = __osc_absorbed + a\n"
        "  self:SetHealth(inst, self:GetHealth() - a)\n"
        "end\n"
        "return true");
    REQUIRE(r.ok());
    return raw;
}

/// Writes down its damage.
Unit* make_recording_unit(SimState& sim, osc::lua::LuaState& lua,
                          const char* global, osc::sim::Vector3 at, int army) {
    auto* u = make_unit(sim, lua, global, at, army);
    auto r = lua.do_string(
        std::string("__osc_dmg_") + global + " = 0\n" + global +
        ".OnDamage = function(self, inst, amount, vec, t)\n"
        "  __osc_dmg_" + global + " = __osc_dmg_" + global + " + amount\n"
        "end\nreturn true");
    REQUIRE(r.ok());
    return u;
}

} // namespace

// What the shield does not take goes through to the unit.
TEST_CASE("a dome absorbs area damage and the excess bleeds through",
          "[shield][damage][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    make_shield(f.sim, f.lua, "dome", {50.0f, 0.0f, 50.0f}, 40.0f, 300.0f, 1);
    make_recording_unit(f.sim, f.lua, "inside", {52.0f, 0.0f, 50.0f}, 1);

    // 300 of 1000 are taken, 700 go through. From outside, because from within the shield is
    // not asked (FAF 0x00736f9b).
    REQUIRE(f.lua.do_string(
        "DamageArea(nil, {80, 0, 50}, 40, 1000, 'Normal', true) return true").ok());

    CHECK(lua_int(f.lua, "__osc_absorbed") == 300);
    CHECK(lua_int(f.lua, "__osc_dmg_inside") == 700);
}

// If it can take all of it the unit gets nothing.
TEST_CASE("a dome fully absorbs a blast it can pay for",
          "[shield][damage][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    make_shield(f.sim, f.lua, "dome", {50.0f, 0.0f, 50.0f}, 40.0f, 5000.0f, 1);
    make_recording_unit(f.sim, f.lua, "inside", {52.0f, 0.0f, 50.0f}, 1);

    REQUIRE(f.lua.do_string(
        "DamageArea(nil, {80, 0, 50}, 40, 400, 'Normal', true) return true").ok());

    CHECK(lua_int(f.lua, "__osc_absorbed") == 400);
    CHECK(lua_int(f.lua, "__osc_dmg_inside") == 0);
}

// Two shields over one unit both take their part.
TEST_CASE("overlapping domes each absorb, and their absorption sums",
          "[shield][damage][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    make_shield(f.sim, f.lua, "domeA", {50.0f, 0.0f, 50.0f}, 40.0f, 300.0f, 1);
    make_shield(f.sim, f.lua, "domeB", {54.0f, 0.0f, 50.0f}, 40.0f, 200.0f, 1);
    make_recording_unit(f.sim, f.lua, "inside", {52.0f, 0.0f, 50.0f}, 1);

    REQUIRE(f.lua.do_string(
        "DamageArea(nil, {80, 0, 50}, 40, 1000, 'Normal', true) return true").ok());

    // 300 and 200.
    CHECK(lua_int(f.lua, "__osc_absorbed") == 500);
    CHECK(lua_int(f.lua, "__osc_dmg_inside") == 500);
}

// Who stands outside gets all of it.
TEST_CASE("a unit outside the dome is not protected by it",
          "[shield][damage][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    // It reaches 5, and the unit is 20 away.
    make_shield(f.sim, f.lua, "dome", {50.0f, 0.0f, 50.0f}, 10.0f, 5000.0f, 1);
    make_recording_unit(f.sim, f.lua, "outside", {68.0f, 0.0f, 50.0f}, 1);

    REQUIRE(f.lua.do_string(
        "DamageArea(nil, {80, 0, 50}, 40, 400, 'Normal', true) return true").ok());

    CHECK(lua_int(f.lua, "__osc_dmg_outside") == 400);
}

// DamageRing asks a shield but does not damage it. DamageArea does both.
TEST_CASE("DamageRing absorbs but does not damage the dome",
          "[shield][damage][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    make_shield(f.sim, f.lua, "dome", {50.0f, 0.0f, 50.0f}, 40.0f, 5000.0f, 1);
    make_recording_unit(f.sim, f.lua, "inside", {52.0f, 0.0f, 50.0f}, 1);

    REQUIRE(f.lua.do_string(
        "DamageRing(nil, {80, 0, 50}, 1, 40, 400, 'Normal', true) return true").ok());

    // The unit got nothing,
    CHECK(lua_int(f.lua, "__osc_dmg_inside") == 0);
    // and the shield nothing either.
    CHECK(lua_int(f.lua, "__osc_shield_hits") == 0);
}

TEST_CASE("absorption belongs only to domes containing each victim",
          "[shield][damage][filter]") {
    Fixture f;
    make_shield(f.sim, f.lua, "domeA", {46,0,50}, 10, 30, 1);
    make_shield(f.sim, f.lua, "domeB", {54,0,50}, 10, 50, 1);
    make_recording_unit(f.sim, f.lua, "onlyA", {46,0,50}, 1);
    make_recording_unit(f.sim, f.lua, "onlyB", {54,0,50}, 1);
    make_recording_unit(f.sim, f.lua, "both", {50,0,50}, 1);
    make_recording_unit(f.sim, f.lua, "neither", {62,0,50}, 1);
    SECTION("area") {
        REQUIRE(f.lua.do_string("DamageArea(nil,{50,10,50},20,100,'Normal',true)").ok());
        CHECK(lua_int(f.lua, "__osc_shield_hits") == 2);
        CHECK(lua_int(f.lua, "__osc_absorbed") == 80);
    }
    SECTION("ring") {
        REQUIRE(f.lua.do_string("DamageRing(nil,{50,10,50},1,20,100,'Normal',true)").ok());
        CHECK(lua_int(f.lua, "__osc_shield_hits") == 0);
    }
    CHECK(lua_int(f.lua, "__osc_dmg_onlyA") == 70);
    CHECK(lua_int(f.lua, "__osc_dmg_onlyB") == 50);
    CHECK(lua_int(f.lua, "__osc_dmg_both") == 20);
    CHECK(lua_int(f.lua, "__osc_dmg_neither") == 100);
}

TEST_CASE("shield interior explosion bypass and thin surface margin",
          "[shield][damage][filter]") {
    Fixture f;
    make_shield(f.sim, f.lua, "dome", {50,0,50}, 10, 5000, 1);
    make_recording_unit(f.sim, f.lua, "inside", {50,0,50}, 1);
    SECTION("interior") {
        REQUIRE(f.lua.do_string("DamageArea(nil,{54.8,0,50},10,100,'Normal',true)").ok());
        CHECK(lua_int(f.lua, "__osc_dmg_inside") == 100);
        CHECK(lua_int(f.lua, "__osc_shield_hits") == 0);
    }
    SECTION("within the native 0.1 margin") {
        REQUIRE(f.lua.do_string("DamageArea(nil,{54.95,0,50},10,100,'Normal',true)").ok());
        CHECK(lua_int(f.lua, "__osc_dmg_inside") == 0);
        CHECK(lua_int(f.lua, "__osc_shield_hits") == 1);
    }
}

TEST_CASE("shield query uses offset primitive and Lua absorption policy",
          "[shield][damage][filter]") {
    Fixture f;
    auto* shield = make_shield(f.sim, f.lua, "dome", {200,0,50}, 2, 300, 1);
    shield->set_collision_shape({osc::sim::CollisionShapeType::SPHERE,-150,0,0,5,0,0});
    shield->is_on = false; // native does not second-guess Lua's answer
    shield->set_health(0);
    REQUIRE(f.lua.do_string("dome.OnGetDamageAbsorption=function() return 40 end").ok());
    make_recording_unit(f.sim, f.lua, "inside", {50,0,50}, 1);
    REQUIRE(f.lua.do_string("DamageArea(nil,{50,10,50},20,100,'Normal',true)").ok());
    CHECK(lua_int(f.lua, "__osc_dmg_inside") == 60);
    CHECK(lua_int(f.lua, "__osc_shield_hits") == 1);
}

TEST_CASE("area damages shields after victims with recorded absorption",
          "[shield][damage][filter]") {
    Fixture f;
    make_shield(f.sim, f.lua, "dome", {50,0,50}, 10, 30, 1);
    make_recording_unit(f.sim, f.lua, "inside", {50,0,50}, 1);
    REQUIRE(f.lua.do_string(
        "__order=''\n"
        "inside.OnDamage=function(self,inst,amount)\n"
        "  __order=__order..'V'; __victim=amount; __shield_hp=dome:GetHealth()\n"
        "end\n"
        "dome.OnDamage=function(self,inst,amount,vec)\n"
        "  __order=__order..'S'; __shield_amount=amount; __impact_y=vec[2]\n"
        "end\n"
        "DamageArea(nil,{50,10,50},20,100,'Normal',true)").ok());
    CHECK(lua_str(f.lua, "__order") == "VS");
    CHECK(lua_int(f.lua, "__victim") == 70);
    CHECK(lua_int(f.lua, "__shield_hp") == 30);
    CHECK(lua_int(f.lua, "__shield_amount") == 30);
    CHECK(lua_int(f.lua, "__impact_y") == -10);
}

TEST_CASE("damage alliance filters have native directed ownership",
          "[shield][damage][filter]") {
    Fixture f;
    f.sim.add_army("ARMY_1", "one");
    f.sim.add_army("ARMY_2", "two");
    make_recording_unit(f.sim, f.lua, "inst", {90,0,50}, 0);
    make_shield(f.sim, f.lua, "dome", {50,0,50}, 10, 30, 1);
    make_recording_unit(f.sim, f.lua, "inside", {50,0,50}, 1);
    SECTION("victim filter reads instigator row") {
        f.sim.set_alliance_one_way(0, 1, osc::sim::Alliance::Ally);
        REQUIRE(f.lua.do_string("DamageArea(inst,{50,10,50},20,100,'Normal',false)").ok());
        CHECK(lua_int(f.lua, "__osc_dmg_inside") == 0);
        CHECK(lua_int(f.lua, "__osc_shield_hits") == 1);
    }
    SECTION("shield filter reads shield row") {
        f.sim.set_alliance_one_way(1, 0, osc::sim::Alliance::Ally);
        REQUIRE(f.lua.do_string("DamageArea(inst,{50,10,50},20,100,'Normal',false)").ok());
        CHECK(lua_int(f.lua, "__osc_dmg_inside") == 100);
        CHECK(lua_int(f.lua, "__osc_shield_hits") == 0);
    }
    SECTION("ring victim filter also reads instigator row") {
        f.sim.set_alliance_one_way(0, 1, osc::sim::Alliance::Ally);
        REQUIRE(f.lua.do_string("DamageRing(inst,{50,10,50},1,20,100,'Normal',false)").ok());
        CHECK(lua_int(f.lua, "__osc_dmg_inside") == 0);
    }
}

TEST_CASE("shield callback teardown invalidates coverage without dangling pointers",
          "[shield][damage][filter]") {
    Fixture f;
    auto* shield = make_shield(f.sim, f.lua, "dome", {50,0,50}, 10, 30, 1);
    const auto shield_id = shield->entity_id();
    make_recording_unit(f.sim, f.lua, "first", {50,0,50}, 1);
    make_recording_unit(f.sim, f.lua, "second", {51,0,50}, 1);
    REQUIRE(f.sim.entity_registry().ordered_shield_ids() == std::vector<osc::u32>{shield_id});
    SECTION("victim destroys dome before later victim") {
        REQUIRE(f.lua.do_string(
            "first.OnDamage=function(self,inst,amount) __first=amount; dome:Destroy() end\n"
            "DamageArea(nil,{50,10,50},20,100,'Normal',true)").ok());
        CHECK(lua_int(f.lua, "__first") == 70);
    }
    // A dome that is destroyed meanwhile is there until the tick is over: it still covers
    // whoever comes later, and takes what it absorbed. The original asks it nothing in between
    // (FAF 0x00737140).
    SECTION("absorption callback destroys its own dome") {
        REQUIRE(f.lua.do_string(
            "dome.OnGetDamageAbsorption=function(self) self:Destroy(); return 30 end\n"
            "DamageArea(nil,{50,10,50},20,100,'Normal',true)").ok());
        CHECK(lua_int(f.lua, "__osc_dmg_first") == 70);
    }
    CHECK(lua_int(f.lua, "__osc_dmg_second") == 70);
    CHECK(lua_int(f.lua, "__osc_shield_hits") == 1);
    f.sim.tick();
    CHECK(f.sim.entity_registry().find(shield_id) == nullptr);
    CHECK(f.sim.entity_registry().ordered_shield_ids().empty());
}

TEST_CASE("shield coverage follows box primitive and explicit None",
          "[shield][damage][filter]") {
    Fixture f;
    auto* shield = make_shield(f.sim, f.lua, "dome", {50,0,50}, 100, 30, 1);
    shield->set_collision_shape({osc::sim::CollisionShapeType::BOX,0,0,0,2,3,4});
    make_recording_unit(f.sim, f.lua, "edge", {52,3,54}, 1);
    make_recording_unit(f.sim, f.lua, "outside", {52.01f,0,50}, 1);
    SECTION("box boundary includes point") {
        REQUIRE(f.lua.do_string("DamageArea(nil,{50,10,50},20,100,'Normal',true)").ok());
        CHECK(lua_int(f.lua, "__osc_dmg_edge") == 70);
        CHECK(lua_int(f.lua, "__osc_shield_hits") == 1);
    }
    SECTION("None never reconstructed from graphical dome size") {
        shield->set_collision_shape({osc::sim::CollisionShapeType::NONE,0,0,0,2,3,4});
        REQUIRE(f.lua.do_string("DamageArea(nil,{50,10,50},20,100,'Normal',true)").ok());
        CHECK(lua_int(f.lua, "__osc_dmg_edge") == 100);
        CHECK(lua_int(f.lua, "__osc_shield_hits") == 0);
    }
    CHECK(lua_int(f.lua, "__osc_dmg_outside") == 100);
}

TEST_CASE("native point containment is strict for spheres and inclusive for boxes",
          "[shield][damage][filter]") {
    osc::sim::Entity body;
    using osc::sim::CollisionShapeType;
    using osc::sim::point_inside_entity;
    body.set_collision_shape({CollisionShapeType::SPHERE,0,0,0,2,0,0});
    CHECK(point_inside_entity({1,0,0}, body));
    CHECK_FALSE(point_inside_entity({2,0,0}, body));
    body.set_collision_shape({CollisionShapeType::BOX,0,0,0,2,3,4});
    CHECK(point_inside_entity({2,3,4}, body));
    CHECK_FALSE(point_inside_entity({2.001f,0,0}, body));
    body.set_collision_shape({CollisionShapeType::NONE,0,0,0,4,6,8});
    CHECK_FALSE(point_inside_entity({0,0,0}, body));
}

// A shot ends at the shield as 'Shield', by which the scripts go.
TEST_CASE("a projectile impacts a dome as type 'Shield'",
          "[shield][projectile][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* dome = make_shield(f.sim, f.lua, "dome", {40.0f, 5.0f, 10.0f},
                             10.0f, 5000.0f, 1);
    REQUIRE(f.lua.do_string("dome.OnCollisionCheck = function() return true end").ok());

    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({10.0f, 5.0f, 10.0f});
    p->velocity = {50.0f, 0.0f, 0.0f};

    REQUIRE(tick_to_recorded_impact(f.sim, f.lua, p, 12));
    CHECK(p->pending_type == osc::sim::ImpactType::Shield);
    CHECK(p->pending_target_id == dome->entity_id());

    tick_n(f.sim, f.lua, 1);
    CHECK(lua_str(f.lua, "__osc_impact_type") == "Shield");
}

// It goes with its unit, hung on its middle with its offset, as shield.lua says.
TEST_CASE("a dome follows the unit that owns it",
          "[shield][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* owner = make_unit(f.sim, f.lua, "owner", {50.0f, 0.0f, 50.0f}, 1);
    auto* dome = make_shield(f.sim, f.lua, "dome", {50.0f, 0.0f, 50.0f},
                             40.0f, 5000.0f, 1);
    dome->owner_id = owner->entity_id();
    owner->set_blueprint_size(1.0f, 4.0f, 1.0f);
    dome->set_parent(owner->entity_id(), -1, -1);
    dome->set_parent_offset({0.0f, -3.0f, 0.0f});

    owner->set_position({80.0f, 0.0f, 50.0f});
    tick_n(f.sim, f.lua, 1);

    CHECK(std::abs(dome->position().x - 80.0f) < 0.01f);
    CHECK(std::abs(dome->position().y - (owner->position().y + 2.0f - 3.0f)) < 0.01f);
}

// -- How often a weapon fires --
// 10 / RateOfFire, in whole ticks.

TEST_CASE("the reload period is 10/RoF ticks, rounded to the nearest",
          "[weapon][pacing][contract]") {
    osc::sim::Weapon w;

    // Without a remainder,
    w.rate_of_fire = 1.0f;  CHECK(w.reload_ticks() == 10);
    w.rate_of_fire = 2.0f;  CHECK(w.reload_ticks() == 5);
    w.rate_of_fire = 2.5f;  CHECK(w.reload_ticks() == 4);
    w.rate_of_fire = 5.0f;  CHECK(w.reload_ticks() == 2);
    w.rate_of_fire = 10.0f; CHECK(w.reload_ticks() == 1);

    // and with one: to the nearest tick, a half to the even one (`fistp`, exe 0x006da940).
    w.rate_of_fire = 1.5f;  CHECK(w.reload_ticks() == 7);   // 6.67
    w.rate_of_fire = 3.0f;  CHECK(w.reload_ticks() == 3);   // 3.33
    w.rate_of_fire = 4.0f;  CHECK(w.reload_ticks() == 2);   // 2.5
    w.rate_of_fire = 0.8f;  CHECK(w.reload_ticks() == 12);  // 12.5
    w.rate_of_fire = 0.3f;  CHECK(w.reload_ticks() == 33);  // 33.3
    w.rate_of_fire = 0.6f;  CHECK(w.reload_ticks() == 17);  // 16.7

    // Rate 0 fires once: ten over nothing, cast, is 2^31 ticks (exe 0x006da932).
    w.rate_of_fire = 0.0f;  CHECK(w.reload_ticks() == std::numeric_limits<osc::i32>::max());
}

// -- Damage by area --

// It reaches what is under water, too (exe 0x0073e100, FAF 0x00737680).
TEST_CASE("executable DamageArea reaches submerged primitives from above water",
          "[damage][contract][filter]") {
    Fixture f;
    water_terrain(f.sim, 20.0f);
    auto* sub = make_recording_unit(f.sim, f.lua, "sub", {50.0f, 5.0f, 50.0f}, 1);
    sub->set_layer("Sub");

    // From above the water,
    REQUIRE(f.lua.do_string(
        "DamageArea(nil, {50, 25, 50}, 20, 500, 'Normal', true) return true").ok());
    CHECK(lua_int(f.lua, "__osc_dmg_sub") == 500);

    // and from below.
    REQUIRE(f.lua.do_string(
        "DamageArea(nil, {50, 10, 50}, 20, 500, 'Normal', true) return true").ok());
    CHECK(lua_int(f.lua, "__osc_dmg_sub") == 1000);
}

// DamageRing does not ask for the water either.
TEST_CASE("DamageRing has no water check, it reaches a submerged unit",
          "[damage][contract]") {
    Fixture f;
    water_terrain(f.sim, 20.0f);
    auto* sub = make_recording_unit(f.sim, f.lua, "sub", {60.0f, 5.0f, 50.0f}, 1);
    sub->set_layer("Sub");

    // The submarine is between the two circles.
    REQUIRE(f.lua.do_string(
        "DamageRing(nil, {50, 25, 50}, 2, 30, 500, 'Normal', true) return true").ok());
    CHECK(lua_int(f.lua, "__osc_dmg_sub") == 500);
}

// A unit with NOSPLASHDAMAGE gets none.
TEST_CASE("NOSPLASHDAMAGE is not splashed", "[damage][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* immune = make_recording_unit(f.sim, f.lua, "immune", {52.0f, 0.0f, 50.0f}, 1);
    immune->add_category("NOSPLASHDAMAGE");
    make_recording_unit(f.sim, f.lua, "normal", {53.0f, 0.0f, 50.0f}, 1);

    REQUIRE(f.lua.do_string(
        "DamageArea(nil, {50, 0, 50}, 20, 400, 'Normal', true) return true").ok());

    CHECK(lua_int(f.lua, "__osc_dmg_immune") == 0);
    CHECK(lua_int(f.lua, "__osc_dmg_normal") == 400);
}

TEST_CASE("DamageRing also excludes NOSPLASHDAMAGE",
          "[damage][filter]") {
    Fixture f;
    auto* immune = make_recording_unit(f.sim, f.lua, "immune", {55,0,50}, 1);
    immune->add_category("NOSPLASHDAMAGE");
    make_recording_unit(f.sim, f.lua, "normal", {56,0,50}, 1);
    REQUIRE(f.lua.do_string("DamageRing(nil,{50,0,50},1,20,400,'Normal',true)").ok());
    CHECK(lua_int(f.lua, "__osc_dmg_immune") == 0);
    CHECK(lua_int(f.lua, "__osc_dmg_normal") == 400);
}

// DamageRing needs an inner radius above 0 and below the outer one.
TEST_CASE("DamageRing rejects minRadius 0 and min >= max",
          "[damage][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    make_recording_unit(f.sim, f.lua, "victim", {55.0f, 0.0f, 50.0f}, 1);

    REQUIRE(f.lua.do_string(
        "DamageRing(nil, {50, 0, 50}, 0, 30, 400, 'Normal', true) return true").ok());
    CHECK(lua_int(f.lua, "__osc_dmg_victim") == 0);

    REQUIRE(f.lua.do_string(
        "DamageRing(nil, {50, 0, 50}, 30, 30, 400, 'Normal', true) return true").ok());
    CHECK(lua_int(f.lua, "__osc_dmg_victim") == 0);

    // A sound one works.
    REQUIRE(f.lua.do_string(
        "DamageRing(nil, {50, 0, 50}, 1, 30, 400, 'Normal', true) return true").ok());
    CHECK(lua_int(f.lua, "__osc_dmg_victim") == 400);
}

// The same at the edge as in the middle.
TEST_CASE("area damage is flat, no falloff with distance",
          "[damage][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    make_recording_unit(f.sim, f.lua, "near", {51.0f, 0.0f, 50.0f}, 1);
    make_recording_unit(f.sim, f.lua, "far", {69.0f, 0.0f, 50.0f}, 1);

    REQUIRE(f.lua.do_string(
        "DamageArea(nil, {50, 0, 50}, 20, 400, 'Normal', true) return true").ok());

    CHECK(lua_int(f.lua, "__osc_dmg_near") == 400);
    CHECK(lua_int(f.lua, "__osc_dmg_far") == 400);
}

// Damage() may hit an ally, but not whoever does it.
TEST_CASE("Damage() hits an ally but not the instigator itself",
          "[damage][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    make_recording_unit(f.sim, f.lua, "ally", {50.0f, 0.0f, 50.0f}, 1);
    make_recording_unit(f.sim, f.lua, "shooter", {60.0f, 0.0f, 50.0f}, 1);

    // One of the same army, and it counts.
    REQUIRE(f.lua.do_string(
        "Damage(shooter, {50, 0, 50}, ally, 250, 'Normal') return true").ok());
    CHECK(lua_int(f.lua, "__osc_dmg_ally") == 250);

    // Itself, and it does not.
    REQUIRE(f.lua.do_string(
        "Damage(shooter, {60, 0, 50}, shooter, 250, 'Normal') return true").ok());
    CHECK(lua_int(f.lua, "__osc_dmg_shooter") == 0);
}

// -- When a weapon may fire --
// Retail asks for seven things, among them MaxHeightDiff and the arc.

namespace {

/// A unit with a single weapon, wired to fire.
Unit* make_shooter(SimState& sim, osc::lua::LuaState& lua, const char* global,
                   osc::sim::Vector3 at, int army,
                   osc::sim::Weapon** out_weapon) {
    auto* u = make_unit(sim, lua, global, at, army);
    auto w = std::make_unique<osc::sim::Weapon>();
    w->max_range = 60.0f;
    w->damage = 10.0f;
    w->rate_of_fire = 1.0f;
    auto* raw = w.get();
    u->add_weapon(std::move(w));
    *out_weapon = raw;
    return u;
}

} // namespace

TEST_CASE("MaxHeightDiff refuses a target too far above the firer",
          "[weapon][firecheck][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    osc::sim::Weapon* w = nullptr;
    auto* pd = make_shooter(f.sim, f.lua, "pd", {50.0f, 0.0f, 50.0f}, 0, &w);
    auto* high = make_unit(f.sim, f.lua, "high", {60.0f, 40.0f, 50.0f}, 1);

    using Status = osc::sim::Weapon::RangeStatus;
    // No limit unless the blueprint states one: the gunship is fair game.
    CHECK(w->range_status(*pd, high->position()) == Status::InRange);

    // With a limit in the blueprint.
    w->max_height_diff = 10.0f;
    CHECK(w->range_status(*pd, high->position()) == Status::TooFar);
}

TEST_CASE("the heading arc is applied, and 180+ means no test",
          "[weapon][firecheck][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    osc::sim::Weapon* w = nullptr;
    auto* turret = make_shooter(f.sim, f.lua, "turret", {50.0f, 0.0f, 50.0f}, 0, &w);
    // Straight ahead in +Z, and straight behind in -Z.
    auto* front = make_unit(f.sim, f.lua, "front", {50.0f, 0.0f, 70.0f}, 1);
    auto* behind = make_unit(f.sim, f.lua, "behind", {50.0f, 0.0f, 30.0f}, 1);

    using Status = osc::sim::Weapon::RangeStatus;
    // A full circle is not asked about.
    w->heading_arc_range = 360.0f;
    CHECK(w->range_status(*turret, front->position()) == Status::InRange);
    CHECK(w->range_status(*turret, behind->position()) == Status::InRange);

    // 60 degrees to the front.
    w->heading_arc_center = 0.0f;
    w->heading_arc_range = 60.0f;
    CHECK(w->range_status(*turret, front->position()) == Status::InRange);
    CHECK(w->range_status(*turret, behind->position()) == Status::OutOfArc);
}

TEST_CASE("weapon range is a ring in the plane, whatever the height",
          "[weapon][firecheck]") {
    Fixture f;
    flat_terrain(f.sim);
    osc::sim::Weapon* w = nullptr;
    auto* gun = make_shooter(f.sim, f.lua, "gun", {50.0f, 0.0f, 50.0f}, 0, &w);
    using Status = osc::sim::Weapon::RangeStatus;
    w->min_range = 5.0f;
    for (float height : {0.0f, 25.0f, -25.0f}) {
        CHECK(w->range_status(*gun, {50.0f + w->max_range, height, 50.0f}) == Status::InRange);
        CHECK(w->range_status(*gun, {50.0f, height, 50.5f + w->max_range}) == Status::TooFar);
        CHECK(w->range_status(*gun, {50.0f + w->min_range, height, 50.0f}) == Status::TooClose);
        CHECK(w->range_status(*gun, {50.5f + w->min_range, height, 50.0f}) == Status::InRange);
    }
}

TEST_CASE("no-bone target point distinguishes Unit override from FAF base call",
          "[weapon][aim][profile][aa-parity]") {
    const auto saved = osc::game_profile();
    Unit target;
    target.set_position({10, 20, 30});
    target.set_blueprint_size(2, 4, 6);
    target.set_blueprint_collision_offset({3, -1, 5});
    // 90-degree roll moves local +Y onto world -X.
    const float s = std::sqrt(0.5f);
    target.set_orientation({0, 0, s, s});
    // The shape of the body can be changed, and is not the blueprint's.
    osc::sim::CollisionShape cs;
    cs.type = osc::sim::CollisionShapeType::SPHERE;
    cs.cx = 100; cs.cy = 100; cs.cz = 100; cs.sx = 20;
    target.set_collision_shape(cs);
    osc::set_game_profile(osc::GameProfile::VanillaExe);
    const auto vanilla = osc::sim::vanilla_bone_aim_point(target, -1);
    CHECK(std::abs(vanilla.x - 8) < .0001f);
    CHECK(std::abs(vanilla.y - 20) < .0001f);
    CHECK(std::abs(vanilla.z - 30) < .0001f);
    osc::set_game_profile(osc::GameProfile::FafExe);
    const auto faf = osc::sim::vanilla_bone_aim_point(target, -1);
    CHECK(std::abs(faf.x - 9) < .0001f);
    CHECK(std::abs(faf.y - 23) < .0001f);
    CHECK(std::abs(faf.z - 35) < .0001f);
    osc::set_game_profile(saved);
}

TEST_CASE("projectile and splash narrow phases preserve oriented primitives",
          "[projectile][collision][aa-parity]") {
    using namespace osc::sim;
    Unit target;
    CollisionShape cs;
    cs.type = CollisionShapeType::BOX;
    cs.sx = 1; cs.sy = 1; cs.sz = 4;
    target.set_collision_shape(cs);
    const float s = std::sqrt(.5f);
    target.set_orientation({0,s,0,s}); // long local Z now along world X
    float t = -1;
    REQUIRE(segment_enters_entity({3,0,-5},{0,0,10},target,t));
    CHECK(std::abs(t-.4f) < .0001f);
    CHECK_FALSE(segment_enters_entity({0,0,3},{0,0,1},target,t));
    CHECK(sphere_hits_entity({3,0,0},.1f,target));
    CHECK_FALSE(sphere_hits_entity({0,0,3},.1f,target));

    // Retail's own answers, the same in Moho and FAF.
    target.set_orientation({}); cs.sz=1; target.set_collision_shape(cs);
    REQUIRE(segment_enters_entity({-3,0,0},{6,0,0},target,t));
    CHECK(std::abs(t-1.f/3) < .0001f);
    CHECK_FALSE(segment_enters_entity({0,0,0},{.5f,0,0},target,t));
    CHECK_FALSE(segment_enters_entity({-1,0,0},{2,0,0},target,t));
    REQUIRE(segment_enters_entity({0,0,0},{3,0,0},target,t));
    CHECK(t == 0);
    CHECK_FALSE(sphere_hits_entity({2,0,0},1,target)); // strict tangency

    cs.type=CollisionShapeType::SPHERE; target.set_collision_shape(cs);
    CHECK_FALSE(segment_enters_entity({.9f,.9f,-3},{0,0,6},target,t));
    REQUIRE(segment_enters_entity({0,0,0},{3,0,0},target,t));
    CHECK(std::abs(t-1.f/3) < .0001f);
    CHECK_FALSE(segment_enters_entity({0,0,0},{.5f,0,0},target,t));
    CHECK_FALSE(sphere_hits_entity({.9f,.9f,0},.1f,target));
    REQUIRE(segment_enters_entity({-1,0,0},{1,0,0},target,t));
    CHECK(t == 2); // native boundary-inward arm returns far intersection
    CHECK(sphere_hits_entity({1.05f,0,0},.1f,target));
    CHECK_FALSE(sphere_hits_entity({2,0,0},1,target));
}

TEST_CASE("explicit None removes collision even from a sized unit",
          "[projectile][damage][contract]") {
    using namespace osc::sim;
    Fixture f;
    auto* u = make_recording_unit(f.sim, f.lua, "absent", {50,20,50}, 1);
    REQUIRE(entity_has_collision_volume(*u));
    REQUIRE(f.lua.do_string("absent:SetCollisionShape('None') return true").ok());
    CHECK_FALSE(entity_has_collision_volume(*u));
    float t = -1;
    CHECK_FALSE(segment_enters_entity({40,20,50}, {20,0,0}, *u, t));
    CHECK_FALSE(sphere_hits_entity({50,20,50}, 1, *u));
    CHECK_FALSE(area_query_hits_entity({50,20,50}, 100, *u));
    REQUIRE(f.lua.do_string("DamageArea(nil,{50,20,50},100,100,'Normal',true) return true").ok());
    CHECK(lua_int(f.lua, "__osc_dmg_absent") == 0);
    REQUIRE(f.lua.do_string("absent:SetCollisionShape('Sphere',0,0,0,1) return true").ok());
    REQUIRE(f.lua.do_string("DamageArea(nil,{50,20,50},100,100,'Normal',true) return true").ok());
    CHECK(lua_int(f.lua, "__osc_dmg_absent") == 100);
}

TEST_CASE("collision candidates follow primitive bounds beyond fixed padding",
          "[projectile][damage][contract]") {
    using namespace osc::sim;
    Fixture f;
    f.sim.entity_registry().init_spatial_grid(512,512);
    auto* u = make_recording_unit(f.sim, f.lua, "distant", {200,20,100}, 1);
    u->set_collision_shape({CollisionShapeType::SPHERE, -100,0,0, 5,0,0});
    REQUIRE(f.lua.do_string("DamageArea(nil,{100,20,100},1,100,'Normal',true) return true").ok());
    CHECK(lua_int(f.lua, "__osc_dmg_distant") == 100);
    // What is no unit counts as well, also when it grows later.
    auto flare = std::make_unique<Entity>();
    flare->set_position({100,20,200});
    const auto id = f.sim.entity_registry().register_entity(std::move(flare));
    auto* e = f.sim.entity_registry().find(id);
    e->set_collision_shape({CollisionShapeType::SPHERE, 0,0,0, 101,0,0});
    auto candidates = f.sim.entity_registry().collect_collision_in_rect(99,99,101,101);
    CHECK(std::find(candidates.begin(),candidates.end(),id) != candidates.end());
    e->set_collision_shape({});
    candidates = f.sim.entity_registry().collect_collision_in_rect(99,99,101,101);
    CHECK(std::find(candidates.begin(),candidates.end(),id) == candidates.end());
    // Rotation brings an offset primitive into range without changing shape.
    u->set_orientation({0,1,0,0});
    CHECK(f.sim.entity_registry().collect_collision_in_rect(99,99,101,101).empty());
    CHECK_FALSE(f.sim.entity_registry().collect_collision_in_rect(299,99,301,101).empty());
}

TEST_CASE("area query preserves retail large-radius early acceptance",
          "[projectile][damage][contract]") {
    using namespace osc::sim;
    Entity e;
    e.set_collision_shape({CollisionShapeType::SPHERE, 0,0,0, .01f,0,0});
    // Inside all three faces of the native inner cube, outside the sphere.
    e.set_position({2.8f,2.8f,2.8f});
    CHECK_FALSE(sphere_hits_entity({}, 4, e));
    CHECK(area_query_hits_entity({}, 4, e));
    // With a radius of 3 it is measured exactly, and above that roughly.
    e.set_position({2.12f,2.12f,2.12f});
    CHECK_FALSE(area_query_hits_entity({}, 3, e));
    CHECK(area_query_hits_entity({}, 3.001f, e));
    e.set_position({2.8282f,2.8f,2.8f});
    e.set_collision_shape({CollisionShapeType::SPHERE, 0,0,0, .0001f,0,0});
    CHECK_FALSE(area_query_hits_entity({}, 4, e));
    e.set_position({0,10,0});
    CHECK_FALSE(area_query_hits_entity({}, 4, e));

    // By the function that scripts call. A ring is always exact.
    Fixture f;
    auto* u = make_recording_unit(f.sim, f.lua, "corner", {52.8f,22.8f,52.8f}, 1);
    u->set_collision_shape({CollisionShapeType::SPHERE, 0,0,0,.01f,0,0});
    REQUIRE(f.lua.do_string("DamageArea(nil,{50,20,50},4,100,'Normal',true) return true").ok());
    CHECK(lua_int(f.lua, "__osc_dmg_corner") == 100);
    REQUIRE(f.lua.do_string("DamageRing(nil,{50,20,50},.1,4,100,'Normal',true) return true").ok());
    CHECK(lua_int(f.lua, "__osc_dmg_corner") == 100);
}

TEST_CASE("sub-centimetre projectile travel uses the native radius-one overlap",
          "[projectile][collision][aa-parity]") {
    using namespace osc::sim;
    for (float travel : {0.0f, .009f, .01f, .011f}) {
        CAPTURE(travel);
        Fixture f;
        auto* target = make_unit(f.sim, f.lua, "target", {0,20,.5f}, 1);
        target->set_collision_shape({CollisionShapeType::SPHERE,0,0,0,.01f,0,0});
        auto* p = make_probe(f.sim, f.lua, "proj");
        p->set_position({0,20,0});
        p->velocity = {travel,0,0};
        p->update(1.0, f.sim.entity_registry(), f.lua.raw());
        CHECK(p->impact_pending == (travel < .01f));
        if (p->impact_pending) {
            CHECK(p->pending_target_id == target->entity_id());
            CHECK(p->pending_position.x == 0);
            CHECK(p->pending_position.y == 20);
            CHECK(p->pending_position.z == 0);
        }
    }
    SECTION("a previously found terrain contact takes precedence") {
        Fixture f;
        flat_terrain(f.sim);
        make_unit(f.sim, f.lua, "target", {50,0,50}, 1);
        auto* p = make_probe(f.sim, f.lua, "proj");
        p->set_position({50,.004f,50});
        p->velocity = {0,-.09f,0};
        REQUIRE(tick_to_recorded_impact(f.sim,f.lua,p,1));
        CHECK(p->pending_type == ImpactType::Terrain);
        CHECK(p->pending_target_id == 0);
    }
    SECTION("successful overlap returns before detonate-height") {
        Fixture f;
        flat_terrain(f.sim);
        auto* target = make_unit(f.sim, f.lua, "target", {50,20,50.5f}, 1);
        auto* p = make_probe(f.sim, f.lua, "proj");
        p->set_position({50,20,50});
        p->velocity = {0,.05f,0};
        p->bp_detonate_above_height = 20.001f;
        REQUIRE(tick_to_recorded_impact(f.sim,f.lua,p,1));
        CHECK(p->pending_type == ImpactType::Unit);
        CHECK(p->pending_target_id == target->entity_id());
        CHECK(p->pending_position.y == 20);
    }
}

TEST_CASE("fast flak bursts at interpolated target height not step endpoint",
          "[projectile][physics][aa-parity]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* p = make_probe(f.sim, f.lua, "proj");
    p->set_position({50,2,50});
    p->velocity={100,100,0};
    p->bp_detonate_above_height=5;
    p->collide_entity=false;
    REQUIRE(tick_to_recorded_impact(f.sim,f.lua,p,1));
    CHECK(p->pending_type == osc::sim::ImpactType::Air);
    CHECK(std::abs(p->pending_position.x-53) < .0001f);
    CHECK(std::abs(p->pending_position.y-5) < .0001f);
    CHECK(p->pending_position.z == 50);
    CHECK(lua_str(f.lua,"__osc_impact_type") == "nil"); // still deferred
    tick_n(f.sim,f.lua,1);
    CHECK(lua_str(f.lua,"__osc_impact_type") == "Air");
}

TEST_CASE("height burst overwrites position but retains a prior entity contact",
          "[projectile][physics][aa-parity]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* target=make_unit(f.sim,f.lua,"target",{51,3,50},1);
    osc::sim::CollisionShape cs;
    cs.type=osc::sim::CollisionShapeType::BOX;
    cs.sx=cs.sy=cs.sz=.1f;
    target->set_collision_shape(cs);
    auto* p=make_probe(f.sim,f.lua,"proj");
    p->set_position({50,2,50}); p->velocity={100,100,0};
    p->bp_detonate_above_height=5;
    REQUIRE(tick_to_recorded_impact(f.sim,f.lua,p,1));
    CHECK(p->pending_type == osc::sim::ImpactType::Air);
    CHECK(p->pending_target_id == target->entity_id());
    CHECK(std::abs(p->pending_position.y-5) < .0001f);
}

TEST_CASE("sweep extension is ten percent vanilla and one percent FAF",
          "[projectile][collision][profile][aa-parity]") {
    const auto saved=osc::game_profile();
    for (auto profile : {osc::GameProfile::VanillaExe,osc::GameProfile::FafExe}) {
        osc::set_game_profile(profile);
        Fixture f;
        flat_terrain(f.sim);
        auto* target=make_unit(f.sim,f.lua,"target",{51.08f,20,50},1);
        osc::sim::CollisionShape cs;
        cs.type=osc::sim::CollisionShapeType::BOX;
        cs.sx=cs.sy=cs.sz=.01f;
        target->set_collision_shape(cs);
        auto* p=make_probe(f.sim,f.lua,"proj");
        p->set_position({50,20,50}); p->velocity={10,0,0};
        const bool hit=tick_to_recorded_impact(f.sim,f.lua,p,1);
        CHECK(hit == (profile == osc::GameProfile::VanillaExe));
    }
    osc::set_game_profile(saved);
}

TEST_CASE("DamageArea reaches an Air collision volume in three dimensions",
          "[projectile][damage][aa-parity]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* target=make_recording_unit(f.sim,f.lua,"target",{50,20,50},1);
    target->set_layer("Air");
    osc::sim::CollisionShape cs;
    cs.type=osc::sim::CollisionShapeType::BOX;
    cs.sx=cs.sy=1; cs.sz=4;
    target->set_collision_shape(cs);
    const float s=std::sqrt(.5f);
    target->set_orientation({0,s,0,s});
    // Origin is three units away, but the rotated long hull contains the burst.
    REQUIRE(f.lua.do_string("DamageArea(nil,{53,20,50},.1,100,'Normal',true) return true").ok());
    CHECK(lua_int(f.lua,"__osc_dmg_target") == 100);
    // Same XZ but ten units higher: AIR inclusion is not a flat distance test.
    REQUIRE(f.lua.do_string("DamageArea(nil,{53,30,50},.1,100,'Normal',true) return true").ok());
    CHECK(lua_int(f.lua,"__osc_dmg_target") == 100);
}

TEST_CASE("vanilla aims at a TargetBone, FAF at the collision-box centre",
          "[weapon][aim][contract][profile]") {
    // What a weapon aims at. The two games differ.
    Fixture f;
    flat_terrain(f.sim);
    osc::sim::Weapon* w = nullptr;
    auto* shooter = make_shooter(f.sim, f.lua, "aimsh", {50.0f, 0.0f, 50.0f}, 0, &w);
    auto* target = make_unit(f.sim, f.lua, "aimtg", {50.0f, 0.0f, 70.0f}, 1);
    shooter->set_fraction_complete(1.0f);
    target->set_fraction_complete(1.0f);

    // One bone high up, which the blueprint names as a target.
    static osc::sim::BoneData bd;   // BoneData is shared per blueprint and
    bd.bones.clear();               // borrowed by raw pointer, not owned.
    bd.name_to_index.clear();
    osc::sim::BoneInfo b;
    b.name = "Turret";
    b.world_position = {0.0f, 9.0f, 0.0f};
    bd.bones.push_back(b);
    bd.name_to_index["turret"] = 0;
    bd.model_scale = 1.0f;
    target->set_bone_data(&bd);
    target->set_target_bones({"Turret"});

    const auto box_centre = osc::sim::entity_collide_box(*target).centre;

    const auto vanilla = osc::sim::vanilla_bone_aim_point(*target, 0);
    CHECK(std::abs(vanilla.y - (target->position().y + 9.0f)) < 0.001f);
    // The bone and not the middle of the box, in both games.
    CHECK(std::abs(vanilla.y - box_centre.y) > 1.0f);

    osc::set_game_profile(osc::GameProfile::FafExe); // leave the default set
    CHECK(shooter != nullptr);
}

// At the bone, plus what the target moves in a tick. Vanilla always adds that (exe 0x00638280),
// and FAF only if the target has not moved yet in this tick (FA-Binary-Patches, Aim.hook).
TEST_CASE("unled aim = bone + one-tick lead, FAF-conditional",
          "[weapon][aim][contract][profile]") {
    const osc::GameProfile saved = osc::game_profile();
    Fixture f;
    flat_terrain(f.sim);
    osc::sim::Weapon* w = nullptr;
    make_shooter(f.sim, f.lua, "aimsh", {50.0f, 0.0f, 50.0f}, 0, &w);
    auto* target = make_unit(f.sim, f.lua, "aimtg", {50.0f, 0.0f, 70.0f}, 1);

    // The same skeleton as above.
    static osc::sim::BoneData bd;   // shared per blueprint, borrowed not owned
    bd.bones.clear();
    bd.name_to_index.clear();
    osc::sim::BoneInfo b;
    b.name = "Turret";
    b.world_position = {0.0f, 9.0f, 0.0f};
    bd.bones.push_back(b);
    bd.name_to_index["turret"] = 0;
    bd.model_scale = 1.0f;
    target->set_bone_data(&bd);
    target->set_target_bones({"Turret"});
    w->aim_bone_index = 0;

    // It moves by 2 along x, less than what would count as a jump.
    target->sample_tick_velocity();
    target->set_position({52.0f, 0.0f, 70.0f});
    target->sample_tick_velocity();

    // Vanilla: 9 up, and 2 ahead.
    osc::set_game_profile(osc::GameProfile::VanillaExe);
    const auto vanilla =
        w->compute_aim_point_unled(*target, f.sim.entity_registry());
    CHECK(std::abs(vanilla.y - (target->position().y + 9.0f)) < 0.001f);
    CHECK(std::abs(vanilla.x - 54.0f) < 0.001f);

    // FAF, when it has moved already: not ahead.
    osc::set_game_profile(osc::GameProfile::FafExe);
    f.sim.entity_registry().set_current_tick(7);
    target->set_last_update_tick(7);
    const auto faf_fresh =
        w->compute_aim_point_unled(*target, f.sim.entity_registry());
    CHECK(std::abs(faf_fresh.y - vanilla.y) < 0.001f);
    CHECK(std::abs(faf_fresh.x - 52.0f) < 0.001f);  // the bone, UN-led
    CHECK(std::abs(faf_fresh.z - vanilla.z) < 0.001f);

    // When it has not: as in vanilla.
    target->set_last_update_tick(6);
    const auto faf_stale =
        w->compute_aim_point_unled(*target, f.sim.entity_registry());
    CHECK(std::abs(faf_stale.x - vanilla.x) < 0.001f);
    CHECK(std::abs(faf_stale.y - vanilla.y) < 0.001f);
    CHECK(std::abs(faf_stale.z - vanilla.z) < 0.001f);

    osc::set_game_profile(saved);
}

TEST_CASE("A barrel stands too high for a target below the middle of its arc, as in the original",
          "[weapon][aim]") {
    Fixture f;
    auto* unit = make_unit(f.sim, f.lua, "barrel", {50.0f, 0.0f, 50.0f}, 0);
    // How far above the direction to the target the barrel comes to stand.
    const auto too_high = [&](float lowest, float highest, float target) {
        osc::sim::AimManipulator aim;
        aim.set_firing_arc(-180.0f, 180.0f, 9999.0f, lowest, highest, 9999.0f);
        aim.set_owner(unit);
        aim.set_pitch_bone(0);
        const float up = target * 3.14159265f / 180.0f;
        aim.aim_along({0.0f, std::sin(up), std::cos(up)});
        aim.tick(0.1f);
        CHECK(aim.on_target()); // it asks the same sum, so it does not mind
        return aim.pitch() - target;
    };
    for (const float target : {0.0f, 20.0f, 45.0f, 80.0f}) {
        CAPTURE(target);
        CHECK(std::abs(too_high(-90, 90, target)) < 0.01f);
    }
    CHECK(std::abs(too_high(-90, 90, -20) - 0.30f) < 0.01f);
    CHECK(std::abs(too_high(-90, 90, -45) - 2.91f) < 0.01f);
    CHECK(std::abs(too_high(-90, 90, -60) - 7.37f) < 0.01f);
    // It counts from the middle of the arc: a gun against aircraft that reaches from level to
    // straight up is right above 45 degrees and too high for what flies low.
    CHECK(std::abs(too_high(0, 90, 60)) < 0.01f);
    CHECK(std::abs(too_high(0, 90, 0) - 2.91f) < 0.01f);
}

TEST_CASE("a weapon holds fire until the turret has traversed",
          "[weapon][firecheck][contract]") {
    // A turret that does not point at its target yet holds its fire, and last_refusal says so.
    Fixture f;
    flat_terrain(f.sim);
    osc::sim::Weapon* w = nullptr;
    auto* turret = make_shooter(f.sim, f.lua, "aimtest", {50.0f, 0.0f, 50.0f},
                                0, &w);
    auto* target = make_unit(f.sim, f.lua, "aimtgt", {50.0f, 0.0f, 70.0f}, 1);
    turret->set_fraction_complete(1.0f);
    target->set_fraction_complete(1.0f);
    takes_any_unit(*w, f.lua.raw());

    // As the scripts make it, so that Weapon::aim says where it points.
    osc::sim::AimManipulator aim;
    // Slow: 10 degrees a second, so it is not there after a few ticks.
    aim.set_firing_arc(-180.0f, 180.0f, 10.0f, -90.0f, 90.0f, 10.0f);
    w->firing_tolerance = 1.0f;
    aim.set_owner(turret);
    aim.set_yaw_bone(0);
    w->add_aim_controller("Default", &aim);
    REQUIRE(w->aim_manip == &aim);   // the default fire control, per retail
    // It looks the other way.
    turret->set_orientation(osc::sim::euler_to_quat(3.14159265f, 0, 0));

    // In the order of a real tick.
    auto step = [&]() {
        w->update(0.1, *turret, f.sim.entity_registry(), f.lua.raw(), nullptr);
        w->aim(*turret, f.sim.entity_registry(), f.lua.raw());
        aim.tick(0.1f);
    };

    // While it turns it does not fire, and for that reason.
    for (int t = 0; t < 3; ++t) step();
    REQUIRE_FALSE(aim.on_target());        // the premise, not an assumption
    CHECK(w->last_refusal ==
          osc::sim::Weapon::FireRefusal::AimNotOnTarget);

    // After 18 seconds it is there, and fires.
    for (int t = 0; t < 250; ++t) step();
    REQUIRE(aim.on_target());
    CHECK(w->last_refusal !=
          osc::sim::Weapon::FireRefusal::AimNotOnTarget);
    CHECK(target != nullptr);
}

// In the first mission the outpost's gun turrets stand beside the trucks of an army that nobody
// has called their enemy, nor their friend.
TEST_CASE("a weapon leaves alone whom nobody has called an enemy", "[weapon][targeting][alliance]") {
    Fixture f;
    flat_terrain(f.sim);
    f.sim.add_army("ARMY_1", "one");
    f.sim.add_army("ARMY_2", "two");
    osc::sim::Weapon* w = nullptr;
    auto* turret = make_shooter(f.sim, f.lua, "turret", {50.0f, 0.0f, 50.0f}, 0, &w);
    auto* truck = make_unit(f.sim, f.lua, "truck", {50.0f, 0.0f, 70.0f}, 1);
    turret->set_fraction_complete(1.0f);
    truck->set_fraction_complete(1.0f);
    truck->add_category("VISIBLETORECON");
    takes_any_unit(*w, f.lua.raw());
    const auto looks_around = [&] {
        for (int t = 0; t < 30; ++t)
            w->update(0.1, *turret, f.sim.entity_registry(), f.lua.raw(), nullptr, &f.sim);
        return w->target_entity_id;
    };
    CHECK(looks_around() == 0);
    f.sim.set_alliance_one_way(1, 0, osc::sim::Alliance::Enemy); // the truck's side, not the turret's
    CHECK(looks_around() == 0);
    f.sim.set_alliance_one_way(0, 1, osc::sim::Alliance::Enemy);
    CHECK(looks_around() == truck->entity_id());
}

// The two flags are asked of a unit on the seabed and of nothing else (exe 0x006dc048).
TEST_CASE("Above/BelowWaterTargetsOnly ask which side of the water a wader shows",
          "[weapon][firecheck][contract]") {
    Fixture f;
    water_terrain(f.sim, 20.0f);
    osc::sim::Weapon* w = nullptr;
    auto* ship = make_shooter(f.sim, f.lua, "ship", {50.0f, 20.0f, 50.0f}, 0, &w);
    w->water_level = 20.0f;
    auto* wader = make_unit(f.sim, f.lua, "wader", {60.0f, 0.0f, 50.0f}, 1);
    wader->set_layer("Seabed");
    auto* sub = make_unit(f.sim, f.lua, "sub", {61.0f, 18.0f, 50.0f}, 1);
    sub->set_layer("Sub");
    const auto ok = [&](osc::sim::Unit* u) {
        return w->can_target(*ship, *u, f.lua.raw(), nullptr);
    };

    w->above_water_targets_only = true;
    CHECK_FALSE(ok(wader));                      // over its head
    wader->set_position({60.0f, 20.5f, 50.0f});
    CHECK(ok(wader));                            // it shows above the plane
    CHECK(ok(sub));                              // not this rule's business ...
    w->fire_target_layer_caps = osc::sim::parse_layer_caps("Land|Water|Seabed");
    CHECK_FALSE(ok(sub));                        // ... but the caps'

    w->above_water_targets_only = false;
    w->below_water_targets_only = true;
    CHECK_FALSE(ok(wader));
    wader->set_position({60.0f, 0.0f, 50.0f});
    CHECK(ok(wader));
}

// A torpedo defence is one whose caps say Water (exe 0x005decc2).
TEST_CASE("a projectile is in the water or in the air by its height",
          "[weapon][firecheck][contract]") {
    Fixture f;
    water_terrain(f.sim, 20.0f);
    osc::sim::Weapon* w = nullptr;
    auto* ship = make_shooter(f.sim, f.lua, "ship", {50.0f, 20.0f, 50.0f}, 0, &w);
    w->water_level = 20.0f;
    w->target_kind = osc::sim::Weapon::TargetKind::Projectile;
    auto* shot = make_probe(f.sim, f.lua, "shot");
    shot->set_army(1);
    const auto picks = [&](const char* caps, float y) {
        w->fire_target_layer_caps = osc::sim::parse_layer_caps(caps);
        shot->set_position({58.0f, y, 50.0f});
        return w->can_target(*ship, *shot, f.lua.raw(), nullptr);
    };
    CHECK(picks("Water", 18.0f));
    CHECK_FALSE(picks("Water", 25.0f));
    CHECK(picks("Air", 25.0f));
    CHECK_FALSE(picks("Air", 18.0f));
}

TEST_CASE("a CountedProjectile weapon will not fire an empty silo",
          "[weapon][firecheck][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    osc::sim::Weapon* w = nullptr;
    auto* silo = make_shooter(f.sim, f.lua, "silo", {50.0f, 0.0f, 50.0f}, 0, &w);

    // An ordinary weapon always has a shot.
    CHECK(w->has_ammo(*silo));

    // One that counts its missiles needs one. The scripts only take them away.
    w->counted_projectile = true;
    w->nuke_weapon = true;
    CHECK_FALSE(w->has_ammo(*silo));
    silo->give_nuke_silo_ammo(1);
    CHECK(w->has_ammo(*silo));

    // The two silos are separate: tactical ammo does not load a nuke.
    w->nuke_weapon = false;
    CHECK_FALSE(w->has_ammo(*silo));
    silo->give_tactical_silo_ammo(2);
    CHECK(w->has_ammo(*silo));
}

// A weapon against missiles takes missiles for its target.
TEST_CASE("a RULEWTT_Projectile weapon targets a missile, not a unit",
          "[weapon][firecheck][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    osc::sim::Weapon* w = nullptr;
    auto* tmd = make_shooter(f.sim, f.lua, "tmd", {50.0f, 0.0f, 50.0f}, 0, &w);
    auto* tank = make_unit(f.sim, f.lua, "tank", {60.0f, 0.0f, 50.0f}, 1);

    auto* missile = make_probe(f.sim, f.lua, "missile");
    missile->set_army(1);
    missile->set_position({58.0f, 5.0f, 50.0f});

    CHECK(w->can_target(*tmd, *tank, f.lua.raw(), nullptr));
    CHECK_FALSE(w->can_target(*tmd, *missile, f.lua.raw(), nullptr));

    // And no unit.
    w->target_kind = osc::sim::Weapon::TargetKind::Projectile;
    CHECK_FALSE(w->can_target(*tmd, *tank, f.lua.raw(), nullptr));
    CHECK(w->can_target(*tmd, *missile, f.lua.raw(), nullptr));
}

// 'TACTICAL MISSILE' is two categories, and both have to fit.
TEST_CASE("TargetRestrictOnlyAllow is a category AND expression",
          "[weapon][firecheck][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    osc::sim::Weapon* w = nullptr;
    auto* tmd = make_shooter(f.sim, f.lua, "tmd", {50.0f, 0.0f, 50.0f}, 0, &w);

    auto* tactical = make_unit(f.sim, f.lua, "tactical", {60.0f, 0.0f, 50.0f}, 1);
    tactical->add_category("TACTICAL");
    tactical->add_category("MISSILE");
    auto* strategic = make_unit(f.sim, f.lua, "strategic", {61.0f, 0.0f, 50.0f}, 1);
    strategic->add_category("STRATEGIC");
    strategic->add_category("MISSILE");

    lua_State* L = f.lua.raw();
    osc::lua::push_parsed_category(L, "TACTICAL MISSILE");
    w->target_restrict_allow_ref = luaL_ref(L, LUA_REGISTRYINDEX);

    CHECK(w->can_target(*tmd, *tactical, L, nullptr));
    // Only one of them does.
    CHECK_FALSE(w->can_target(*tmd, *strategic, L, nullptr));
}

// -- CreateProjectileAtBone --

// (blueprint, bone), in this order.
TEST_CASE("CreateProjectileAtBone takes (blueprint, bone), in that order",
          "[projectile][binding][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* owner = make_unit(f.sim, f.lua, "owner", {50.0f, 0.0f, 50.0f}, 0);
    REQUIRE(owner != nullptr);

    // A blueprint like that of the projectile on which a dead ship sinks, and the chain of
    // classes that the game's scripts would make.
    auto r = f.lua.do_string(
        "setmetatable(moho.unit_methods, {__index = moho.entity_methods})\n"
        "__blueprints = __blueprints or {}\n"
        "__blueprints['/projectiles/test/test_proj.bp'] = {\n"
        "  Physics = { CollideEntity = false, UseGravity = false,\n"
        "              Lifetime = 100 } }\n"
        "shot = owner:CreateProjectileAtBone(\n"
        "  '/projectiles/test/test_proj.bp', 0)\n"
        "return shot ~= nil");
    REQUIRE(r.ok());
    lua_State* L = f.lua.raw();
    REQUIRE(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);

    // In small letters, as in __blueprints.
    const int id = lua_int(f.lua, "shot._entity_id");
    auto* e = f.sim.entity_registry().find(static_cast<osc::u32>(id));
    REQUIRE(e != nullptr);
    REQUIRE(e->is_projectile());
    auto* p = static_cast<Projectile*>(e);
    CHECK(p->blueprint_id() == "/projectiles/test/test_proj.bp");

    // CollideEntity is no: it begins inside its unit.
    CHECK_FALSE(p->collide_entity);
    CHECK(p->ballistic_accel == 0.0f);        // UseGravity = false
    CHECK(p->last_tick == 1000);         // Lifetime 100 s, in TICKS
}

// From a unit that is gone it is an error, as in retail (exe 0x005aeaf0), and not nil. FAF's
// scripts do try that.
TEST_CASE("a destroyed firer raises retail's error, it does not answer nil",
          "[projectile][binding][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* owner = make_unit(f.sim, f.lua, "owner", {50.0f, 0.0f, 50.0f}, 0);
    REQUIRE(owner != nullptr);

    auto setup = f.lua.do_string(
        "setmetatable(moho.unit_methods, {__index = moho.entity_methods})\n"
        "__blueprints = __blueprints or {}\n"
        "__blueprints['/projectiles/sinker/sinker_proj.bp'] = {\n"
        "  Physics = { CollideEntity = false, UseGravity = false,\n"
        "              Lifetime = 100 } }\n"
        "return true");
    REQUIRE(setup.ok());

    // As the script does it, with the unit destroyed before.
    REQUIRE(f.lua.do_string("owner:Destroy()").ok());
    f.sim.tick();  // until then it could still fire
    auto r = f.lua.do_string(
        "local ok, err = pcall(function()\n"
        "  local proj = owner:CreateProjectileAtBone(\n"
        "    '/projectiles/sinker/sinker_proj.bp', 0)\n"
        "  proj:Start(4, owner, 0, nil)\n"
        "end)\n"
        "__ok = ok and 1 or 0\n"
        "__err = tostring(err)\n"
        "return true");
    REQUIRE(r.ok());

    // It fails, as in retail.
    CHECK(lua_int(f.lua, "__ok") == 0);

    // And says why.
    const std::string err = lua_str(f.lua, "__err");
    CHECK(err.find("this object no longer exists") != std::string::npos);
    CHECK(err.find("Start") == std::string::npos);
}

// Something that never was an object has another message.
TEST_CASE("a non-entity table is 'expected a game object', not 'destroyed'",
          "[projectile][binding][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    (void)make_unit(f.sim, f.lua, "owner", {50.0f, 0.0f, 50.0f}, 0);

    auto r = f.lua.do_string(
        "setmetatable(moho.unit_methods, {__index = moho.entity_methods})\n"
        "local fake = {}\n"
        "setmetatable(fake, {__index = moho.entity_methods})\n"
        "local ok, err = pcall(function()\n"
        "  fake:CreateProjectileAtBone('/projectiles/x/x_proj.bp', 0)\n"
        "end)\n"
        "__ok = ok and 1 or 0\n"
        "__err = tostring(err)\n"
        "return true");
    REQUIRE(r.ok());

    CHECK(lua_int(f.lua, "__ok") == 0);
    const std::string err = lua_str(f.lua, "__err");
    CHECK(err.find("no object of the game") != std::string::npos);
    CHECK(err.find("no longer exists") == std::string::npos);
}

// Without any fields the defaults are retail's: CollideEntity = 1, UseGravity = 1, Lifetime =
// 15.
TEST_CASE("an empty Physics block yields retail's defaults, not zeros",
          "[projectile][binding][contract]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* owner = make_unit(f.sim, f.lua, "owner", {50.0f, 0.0f, 50.0f}, 0);
    REQUIRE(owner != nullptr);

    auto r = f.lua.do_string(
        "setmetatable(moho.unit_methods, {__index = moho.entity_methods})\n"
        "__blueprints = __blueprints or {}\n"
        "__blueprints['/projectiles/bare/bare_proj.bp'] = { Physics = {} }\n"
        "shot = owner:CreateProjectileAtBone(\n"
        "  '/projectiles/bare/bare_proj.bp', 0)\n"
        "return shot ~= nil");
    REQUIRE(r.ok());
    lua_State* L = f.lua.raw();
    REQUIRE(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);

    const int id = lua_int(f.lua, "shot._entity_id");
    auto* p = static_cast<Projectile*>(
        f.sim.entity_registry().find(static_cast<osc::u32>(id)));
    REQUIRE(p != nullptr);
    CHECK(p->collide_entity);
    CHECK(p->collide_surface);
    CHECK(p->ballistic_accel == -4.9f);       // UseGravity defaults to 1
    CHECK(p->last_tick == 150);          // Lifetime defaults to 15.0 s
}

// -- What every way of making one gives it --

TEST_CASE("CreateProjectile treats dir args as direction and bp as speed",
          "[projectile][binding]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* owner = make_unit(f.sim, f.lua, "owner", {10.0f, 2.0f, 20.0f}, 0);
    REQUIRE(owner != nullptr);

    auto r = f.lua.do_string(
        "setmetatable(moho.unit_methods, {__index = moho.entity_methods})\n"
        "__blueprints = __blueprints or {}\n"
        "__blueprints['/projectiles/launch/launch_proj.bp'] = { Physics = {\n"
        "  InitialSpeed = 10, InitialSpeedRange = 0,\n"
        "  CollideEntity = false, CollideSurface = false,\n"
        "  UseGravity = false, StayUpright = true,\n"
        "  Acceleration = 3, MaxSpeed = 12, TurnRate = 45, Lifetime = 27 } }\n"
        "shot = owner:CreateProjectile(\n"
        "  '/projectiles/launch/launch_proj.bp', 1, 2, 3, 3, 0, 4)\n"
        "return shot ~= nil");
    REQUIRE(r.ok());
    lua_State* L = f.lua.raw();
    REQUIRE(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);

    auto* p = static_cast<Projectile*>(f.sim.entity_registry().find(
        static_cast<osc::u32>(lua_int(f.lua, "shot._entity_id"))));
    REQUIRE(p != nullptr);
    CHECK(std::abs(p->velocity.x - 6.0f) < 0.0001f);
    CHECK(std::abs(p->velocity.y) < 0.0001f);
    CHECK(std::abs(p->velocity.z - 8.0f) < 0.0001f);
    CHECK(p->position().x == 11.0f);
    CHECK(p->position().y == 4.0f);
    CHECK(p->position().z == 23.0f);
    CHECK_FALSE(p->collide_entity);
    CHECK_FALSE(p->collide_surface);
    CHECK(p->ballistic_accel == 0.0f);
    CHECK(p->stay_upright);
    CHECK(p->acceleration == 3.0f);
    CHECK(p->max_speed == 12.0f);
    CHECK(p->turn_rate == 45.0f);
    CHECK(p->last_tick == 270);
}

// Without a direction from the script the blueprint's is drawn, and the shot leaves along it
// at InitialSpeed (exe 0x00690e4a, 0x00691008, 0x006a22ef).
TEST_CASE("CreateProjectile without a direction leaves along the blueprint's",
          "[projectile][binding]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* owner = make_unit(f.sim, f.lua, "owner", {10.0f, 2.0f, 20.0f}, 0);
    REQUIRE(owner != nullptr);
    owner->set_orientation(osc::sim::euler_to_quat(1.57079632679f, 0, 0));
    constexpr osc::u64 seed = 0x131;
    f.sim.set_seed(seed);
    osc::sim::SimRandom expected_rng(seed);
    // It says nothing, and the defaults are (0, 1, 0) and (1.5, 0, 1.5).
    const float dx = expected_rng.range(-1.5f, 1.5f);
    const float dz = expected_rng.range(-1.5f, 1.5f);
    const float len = std::sqrt(dx * dx + 1.0f + dz * dz);

    REQUIRE(f.lua.do_string(
        "setmetatable(moho.unit_methods, {__index = moho.entity_methods})\n"
        "__blueprints = __blueprints or {}\n"
        "__blueprints['/projectiles/facing/facing_proj.bp'] = { Physics = {\n"
        "  InitialSpeed = 7, InitialSpeedRange = 0 } }\n"
        "__blueprints['/projectiles/still/still_proj.bp'] = { Physics = {\n"
        "  InitialSpeed = 7, InitialSpeedRange = 0,\n"
        "  DirectionX = 0, DirectionY = 0, DirectionZ = 0,\n"
        "  DirectionXRange = 0, DirectionYRange = 0, DirectionZRange = 0 } }\n"
        "shot = owner:CreateProjectile(\n"
        "  '/projectiles/facing/facing_proj.bp', 0, 0, 0, nil, nil, nil)\n"
        "still = owner:CreateProjectile(\n"
        "  '/projectiles/still/still_proj.bp', 0, 0, 0, nil, nil, nil)\n"
        "return shot ~= nil and still ~= nil").ok());
    lua_State* L = f.lua.raw();
    REQUIRE(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);

    const auto made = [&](const char* id) {
        return static_cast<Projectile*>(
            f.sim.entity_registry().find(static_cast<osc::u32>(lua_int(f.lua, id))));
    };
    const auto* p = made("shot._entity_id");
    REQUIRE(p != nullptr);
    CHECK(std::abs(p->velocity.x - 7.0f * dx / len) < 0.0001f);
    CHECK(std::abs(p->velocity.y - 7.0f / len) < 0.0001f);
    CHECK(std::abs(p->velocity.z - 7.0f * dz / len) < 0.0001f);
    const auto nose = osc::sim::quat_rotate(p->orientation(), {0, 0, 1});
    CHECK(std::abs(nose.y - 1.0f / len) < 0.0001f);

    // One that says (0, 0, 0), as build and teleport effects do, lies as its maker does. By our
    // reading the original turns it to +Z.
    const auto* still = made("still._entity_id");
    REQUIRE(still != nullptr);
    CHECK(std::abs(still->velocity.x - 7.0f) < 0.0001f);
}

// Without a place, the blueprint's is drawn as well, before the direction, and set beside
// the maker along the axes of the map (exe 0x00690d17, 0x00690fcd).
TEST_CASE("CreateProjectile without a place is made at the blueprint's",
          "[projectile][binding]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* owner = make_unit(f.sim, f.lua, "owner", {10.0f, 2.0f, 20.0f}, 0);
    REQUIRE(owner != nullptr);
    owner->set_orientation(osc::sim::euler_to_quat(1.57079632679f, 0, 0));
    constexpr osc::u64 seed = 0x132;
    f.sim.set_seed(seed);
    osc::sim::SimRandom expected_rng(seed);
    const float x = 1 + expected_rng.range(-0.5f, 0.5f);
    const float z = expected_rng.range(-2.0f, 2.0f);
    const float dx = expected_rng.range(-1.5f, 1.5f);
    const float dz = expected_rng.range(-1.5f, 1.5f);

    REQUIRE(f.lua.do_string(
        "setmetatable(moho.unit_methods, {__index = moho.entity_methods})\n"
        "__blueprints = __blueprints or {}\n"
        "__blueprints['/projectiles/placed/placed_proj.bp'] = { Physics = {\n"
        "  PositionX = 1, PositionXRange = 0.5, PositionY = 3, PositionZRange = 2 } }\n"
        "bare = owner:CreateProjectile('/projectiles/placed/placed_proj.bp')\n"
        "given = owner:CreateProjectile('/projectiles/placed/placed_proj.bp', 0, 1, 0, 0, 1, 0)\n"
        "nils = owner:CreateProjectile('/projectiles/placed/placed_proj.bp', nil, 0, 0, 0, 1, 0)\n"
        "return bare ~= nil and given ~= nil and nils ~= nil").ok());
    lua_State* L = f.lua.raw();
    REQUIRE(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);
    const auto made = [&](const char* id) {
        return f.sim.entity_registry().find(static_cast<osc::u32>(lua_int(f.lua, id)));
    };

    const auto* bare = static_cast<Projectile*>(made("bare._entity_id"));
    REQUIRE(bare != nullptr);
    CHECK(std::abs(bare->position().x - (10 + x)) < 0.0001f);
    CHECK(std::abs(bare->position().y - 5) < 0.0001f);
    CHECK(std::abs(bare->position().z - (20 + z)) < 0.0001f);
    CHECK(std::abs(bare->velocity.x - dx * bare->velocity.y) < 0.0001f);
    CHECK(std::abs(bare->velocity.z - dz * bare->velocity.y) < 0.0001f);
    CHECK(made("given._entity_id")->position().x == 10);
    CHECK(made("given._entity_id")->position().y == 3);
    CHECK(made("nils._entity_id")->position().y == 5);
}

TEST_CASE("at-bone launch uses deterministic Direction range",
          "[projectile][binding]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* owner = make_unit(f.sim, f.lua, "owner", {50.0f, 0.0f, 50.0f}, 0);
    REQUIRE(owner != nullptr);
    constexpr osc::u64 seed = 0x130;
    f.sim.set_seed(seed);
    osc::sim::SimRandom expected_rng(seed);
    const float dx = expected_rng.range(-1.5f, 1.5f);
    const float dz = expected_rng.range(-1.5f, 1.5f);

    REQUIRE(f.lua.do_string(
        "setmetatable(moho.unit_methods, {__index = moho.entity_methods})\n"
        "__blueprints = __blueprints or {}\n"
        "__blueprints['/projectiles/scatter/scatter_proj.bp'] = { Physics = {\n"
        "  InitialSpeed = 9, InitialSpeedRange = 0,\n"
        "  DirectionX = 0, DirectionY = 1, DirectionZ = 0,\n"
        "  DirectionXRange = 1.5, DirectionYRange = 0,\n"
        "  DirectionZRange = 1.5 } }\n"
        "shot = owner:CreateProjectileAtBone(\n"
        "  '/projectiles/scatter/scatter_proj.bp', 0)\n"
        "return shot ~= nil").ok());
    lua_State* L = f.lua.raw();
    REQUIRE(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);

    auto* p = static_cast<Projectile*>(f.sim.entity_registry().find(
        static_cast<osc::u32>(lua_int(f.lua, "shot._entity_id"))));
    REQUIRE(p != nullptr);
    // The direction as drawn times the speed (exe 0x00691509..0x0069154f).
    CHECK(std::abs(p->velocity.x - 9.0f * dx) < 0.0001f);
    CHECK(std::abs(p->velocity.y - 9.0f) < 0.0001f);
    CHECK(std::abs(p->velocity.z - 9.0f * dz) < 0.0001f);
}

TEST_CASE("child projectile leaves along its parent's nose, by its own Physics",
          "[projectile][binding]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* parent = make_probe(f.sim, f.lua, "proj");
    // Where the parent is carried does not matter (exe 0x006aa739, 0x006a22ef).
    parent->velocity = {5, 0, 0};
    parent->set_orientation(osc::sim::orientation_facing({0, 3, 4}));
    parent->publish_sim_position();

    REQUIRE(f.lua.do_string(
        "__blueprints = __blueprints or {}\n"
        "__blueprints['/projectiles/child/child_proj.bp'] = { Physics = {\n"
        "  InitialSpeed = 8, InitialSpeedRange = 0,\n"
        "  CollideEntity = false, UseGravity = false, Lifetime = 40 } }\n"
        "child = proj:CreateChildProjectile(\n"
        "  '/PROJECTILES/CHILD/CHILD_PROJ.BP')\n"
        "return child ~= nil").ok());
    lua_State* L = f.lua.raw();
    REQUIRE(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);

    auto* child = static_cast<Projectile*>(f.sim.entity_registry().find(
        static_cast<osc::u32>(lua_int(f.lua, "child._entity_id"))));
    REQUIRE(child != nullptr);
    CHECK(child->blueprint_id() == "/projectiles/child/child_proj.bp");
    CHECK(std::abs(child->velocity.x) < 0.0001f);
    CHECK(std::abs(child->velocity.y - 4.8f) < 0.0001f);
    CHECK(std::abs(child->velocity.z - 6.4f) < 0.0001f);
    CHECK_FALSE(child->collide_entity);
    CHECK(child->ballistic_accel == 0.0f);
    CHECK(child->last_tick == 400);
}

TEST_CASE("InitialSpeed range is deterministic and may reach zero",
          "[projectile][binding]") {
    Fixture f;
    flat_terrain(f.sim);
    auto* owner = make_unit(f.sim, f.lua, "owner", {0, 0, 0}, 0);
    REQUIRE(owner != nullptr);
    constexpr osc::u64 seed = 0x5150;
    f.sim.set_seed(seed);
    osc::sim::SimRandom expected_rng(seed);
    const float expected =
        std::max(0.0f, 6.5f + expected_rng.range(-6.5f, 6.5f));

    REQUIRE(f.lua.do_string(
        "setmetatable(moho.unit_methods, {__index = moho.entity_methods})\n"
        "__blueprints = __blueprints or {}\n"
        "__blueprints['/projectiles/debris/debris_proj.bp'] = { Physics = {\n"
        "  InitialSpeed = 6.5, InitialSpeedRange = 6.5 } }\n"
        "shot = owner:CreateProjectile(\n"
        "  '/projectiles/debris/debris_proj.bp', 0, 0, 0, 2, 0, 0)\n"
        "return shot ~= nil").ok());
    lua_State* L = f.lua.raw();
    REQUIRE(lua_toboolean(L, -1) != 0);
    lua_pop(L, 1);

    auto* p = static_cast<Projectile*>(f.sim.entity_registry().find(
        static_cast<osc::u32>(lua_int(f.lua, "shot._entity_id"))));
    REQUIRE(p != nullptr);
    CHECK(std::abs(p->velocity.x - expected) < 0.0001f);
    CHECK(std::abs(p->velocity.y) < 0.0001f);
    CHECK(std::abs(p->velocity.z) < 0.0001f);
}
