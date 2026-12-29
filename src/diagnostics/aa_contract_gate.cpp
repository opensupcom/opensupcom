#include "diagnostics/aa_contract_gate.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "map/heightmap.hpp"
#include "map/terrain.hpp"
#include "sim/manipulator.hpp"
#include "sim/projectile.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"
#include <algorithm>
#include <cmath>
#include <spdlog/spdlog.h>
extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace osc::diagnostics {
namespace {
using namespace osc::sim;
struct Control {
    lua::LuaState lua;
    SimState sim{lua.raw(), nullptr};
    Control() {
        lua::register_moho_bindings(lua, sim);
        lua::register_sim_bindings(lua, sim);
        map::Heightmap hm(128, 128, .1f, std::vector<u16>(129 * 129, 0));
        sim.set_terrain(std::make_unique<map::Terrain>(std::move(hm), 0, false));
    }
    bool script(const std::string& text) {
        const auto result = lua.do_string(text);
        if (!result)
            spdlog::error("[FAIL] aa/control: Lua {}", result.error().message);
        lua_settop(lua.raw(), 0);
        return result.ok();
    }
    void expose(Entity& e, const char* name) {
        auto* L = lua.raw();
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, &e);
        lua_rawset(L, -3);
        lua_pushvalue(L, -1);
        e.set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        lua_setglobal(L, name);
    }
    Unit* target(Vector3 position) {
        auto unit = std::make_unique<Unit>();
        unit->set_army(1);
        unit->set_layer("Air");
        unit->set_position(position);
        unit->set_collision_shape({CollisionShapeType::SPHERE, 0, 0, 0, 1, 0, 0});
        auto id = sim.entity_registry().register_entity(std::move(unit));
        auto* u = static_cast<Unit*>(sim.entity_registry().find(id));
        expose(*u, "target");
        return u;
    }
};
float distance(Vector3 a, Vector3 b) {
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) +
                     (a.z - b.z) * (a.z - b.z));
}
} // namespace

int run_aa_contract_controls() {
    int failures = 0, contacts = 0, bursts = 0;
    // A round target that stands still, with no spread, ground or homing in the way. The shot
    // is made and flown for real, not compared with the aim that the engine worked out itself.
    for (float height : {12.f, 24.f})
        for (int heading = 0; heading < 4; ++heading) {
            Control c;
            const float angle = heading * 1.57079632679f;
            const Vector3 destination{64 + 20 * std::cos(angle), height, 64 + 20 * std::sin(angle)};
            auto* target = c.target(destination);
            if (!c.script("setmetatable(target,{__index=moho.unit_methods}); "
                          "target.OnCollisionCheck=function() return true end; "
                          "__blueprints={aa_control={Physics={UseGravity=false,"
                          "TrackTarget=false}}}")) {
                ++failures;
                continue;
            }
            Unit owner;
            owner.set_army(0);
            owner.set_position({64, 8, 64});
            Weapon weapon;
            weapon.projectile_bp_id = "aa_control";
            weapon.muzzle_velocity = 40;
            weapon.target_entity_id = target->entity_id();
            auto* p = weapon.spawn_projectile(owner, c.sim.entity_registry(), c.lua.raw());
            if (!p) {
                ++failures;
                continue;
            }
            for (int tick = 0; tick < 30 && !p->impact_pending && !p->destroyed(); ++tick)
                p->update(.1, c.sim.entity_registry(), c.lua.raw(), c.sim.terrain());
            // A shot that is going to hit within the next tick counts as well.
            const bool contact = p->impact_pending && p->pending_target_id == target->entity_id() &&
                                 std::abs(distance(p->pending_position, destination) - 1.f) < .002f;
            if (contact)
                ++contacts;
            else {
                ++failures;
                spdlog::error("[FAIL] aa/control: stationary aircraft height={} heading={} "
                              "contact={} target={} expected={} surface_error={}",
                              height, heading, p->impact_pending, p->pending_target_id,
                              target->entity_id(), distance(p->pending_position, destination) - 1);
            }
        }
    // The height comes from a script. A shot may begin a tick exactly at that height, and then
    // it goes off a little later; that case is in here. The blueprint's own height is always 5,
    // so a function that does nothing would be found out.
    for (float height : {12.f, 20.f, 23.25f})
        for (float speed : {10.f, 37.f}) {
            Control c;
            c.target({64, height, 64});
            auto created = std::make_unique<Projectile>();
            created->set_position({50, 2, 50});
            created->velocity = {10, speed, 0};
            created->bp_detonate_above_height = 5;
            created->collide_entity = false;
            auto id = c.sim.entity_registry().register_entity(std::move(created));
            auto* p = static_cast<Projectile*>(c.sim.entity_registry().find(id));
            c.expose(*p, "proj");
            if (!c.script("setmetatable(target,{__index=moho.unit_methods}); "
                          "setmetatable(proj,{__index=moho.projectile_methods}); "
                          "proj:ChangeDetonateAboveHeight(moho.entity_methods."
                          "GetPosition(target)[2])")) {
                ++failures;
                continue;
            }
            bool good = p->effective_detonate_above() == height;
            Vector3 expected{};
            bool predicted = false;
            for (int tick = 0; tick < 40 && !p->impact_pending && !p->destroyed(); ++tick) {
                const auto before = p->position();
                const float dy = speed * .1f;
                predicted = before.y + dy > height;
                const float t = std::clamp((height - before.y) / dy, .1f, 1.f);
                expected = {before.x + 1.f * t, before.y + dy * t, before.z};
                p->update(.1, c.sim.entity_registry(), c.lua.raw(), c.sim.terrain());
                good = good && p->impact_pending == predicted;
            }
            good = good && predicted && p->impact_pending && p->pending_type == ImpactType::Air &&
                   distance(expected, p->pending_position) < .0001f;
            if (good)
                ++bursts;
            else {
                ++failures;
                spdlog::error("[FAIL] aa/control: height burst requested={} applied={} "
                              "speed={} observed_y={} expected_y={} predicted={}",
                              height, p->effective_detonate_above(), speed, p->pending_position.y,
                              expected.y, predicted);
            }
        }
    spdlog::info("[aa] CONTROL-RELATIONS: stationary aircraft contacts {}/8; "
                 "target-height bursts {}/6; failures={}",
                 contacts, bursts, failures);
    return failures;
}
} // namespace osc::diagnostics
