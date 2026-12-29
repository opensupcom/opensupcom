// A unit that stands still does not walk on the spot. The game's script (WalkingLandUnit)
// starts the walk when the last state was 'Stopped' and ends it with the next 'Stopped', so
// that has to come. Checked by the animation itself, over 200 ticks without an order and
// without a movement.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "map/heightmap.hpp"
#include "map/pathfinder.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/terrain.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"

#include <vector>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

using Catch::Approx;
using osc::sim::MotionHorzState;
using osc::sim::SimState;
using osc::sim::Unit;

namespace {

/// A flat map with paths, and whole ticks of the simulation.
struct WalkFixture {
    lua_State* L = lua_open();
    SimState sim{L, nullptr};

    WalkFixture() {
        osc::map::Heightmap hm(256, 256, 0.1f,
                               std::vector<osc::u16>(257 * 257, 0));
        sim.set_terrain(std::make_unique<osc::map::Terrain>(std::move(hm),
                                                            0.0f, false));
        sim.build_pathfinding_grid();
    }
    ~WalkFixture() { lua_close(L); }

    Unit* spawn(float x, float z, int army) {
        auto u = std::make_unique<Unit>();
        u->set_position({x, 0.0f, z});
        u->set_army(army);
        u->set_max_speed(10.0f);
        // One that cannot turn would never arrive.
        u->set_turn_rate_rad(3.0f);
        const auto id = sim.entity_registry().register_entity(std::move(u));
        auto* p = static_cast<Unit*>(sim.entity_registry().find(id));
        // As CreateUnit does it.
        p->navigator().set_sim_state(&sim);
        return p;
    }

    /// As the game's script does it. `__walk_anim` means that the legs move.
    void install_walking_land_unit(Unit* u) {
        REQUIRE(lua_dostring(L, R"(
            __walk_anim = false
            __walk_created = 0
            __walk_destroyed = 0
            __walk_unit = {
                OnMotionHorzEventChange = function(self, new, old)
                    if old == 'Stopped' then
                        if not __walk_anim then
                            __walk_anim = true
                            __walk_created = __walk_created + 1
                        end
                    elseif new == 'Stopped' then
                        if __walk_anim then
                            __walk_anim = false
                            __walk_destroyed = __walk_destroyed + 1
                        end
                    end
                end,
            }
        )") == 0);
        lua_getglobal(L, "__walk_unit");
        u->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    }

    bool walk_anim_live() {
        lua_getglobal(L, "__walk_anim");
        const bool b = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        return b;
    }
    int walk_count(const char* g) {
        lua_getglobal(L, g);
        const int n = static_cast<int>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        return n;
    }

    void issue_move(Unit* u, float x, float z, bool clear = true) {
        osc::sim::UnitCommand move;
        move.type = osc::sim::CommandType::Move;
        move.target_pos = {x, 0.0f, z};
        move.command_id = 7031;
        u->push_command(move, clear);
    }
};

} // namespace

TEST_CASE("traffic yielding stops walking again after orders complete",
          "[motion]") {
    // Two that cross each other's way: one gives way, and when both orders are done both stand
    // still.
    WalkFixture f;
    Unit* mover = f.spawn(20,20,1);
    Unit* other = f.spawn(10,32,1);
    f.install_walking_land_unit(mover);
    for (auto* u : {mover, other}) {
        u->set_motion_type("RULEUMT_Land");
        u->set_max_speed(4);
        u->set_max_acceleration(2);
        u->set_max_brake(3);
        u->set_surface_turn_rate_degrees(90);
        u->set_footprint_size(2,2);
        u->set_blueprint_size(2,1,2);
        u->set_collision_shape({osc::sim::CollisionShapeType::BOX,
                                0,.5f,0,.1f,.5f,.1f});
    }
    other->set_orientation(osc::sim::euler_to_quat(1.57079632679f,0,0));
    f.issue_move(mover,20,60);
    f.issue_move(other,50,32);
    int yield_ticks = 0;
    for (int t = 0; t < 1000; ++t) {
        f.sim.tick();
        if (mover->navigator().is_yielding() || other->navigator().is_yielding())
            ++yield_ticks;
    }
    REQUIRE(yield_ticks > 0);
    REQUIRE(mover->command_queue().empty());
    REQUIRE(other->command_queue().empty());
    REQUIRE(f.walk_count("__walk_created") > 0);
    const auto stopped = mover->position();
    for (int t = 0; t < 300; ++t) {
        f.sim.tick();
        CHECK(mover->position().x == stopped.x);
        CHECK(mover->position().z == stopped.z);
        CHECK_FALSE(f.walk_anim_live());
        CHECK(mover->motion_state() == MotionHorzState::Stopped);
        CHECK_FALSE(mover->navigator().is_moving());
    }
}
TEST_CASE("a goal handed to an orderless unit is consumed, not leaked",
          "[motion]") {
    // One without an order that is sent somewhere by the engine: it goes there or drops it, and
    // then stands still.
    WalkFixture f;
    Unit* parked = f.spawn(30.0f, 30.0f, 1);
    f.install_walking_land_unit(parked);
    // So slow that it can turn in time.
    parked->set_max_speed(2.0f);

    REQUIRE(f.sim.pathfinder() != nullptr);
    const auto start = parked->position();
    parked->navigator().set_goal({34.0f, 0.0f, 30.0f});
    // It has begun.
    REQUIRE(parked->navigator().is_moving());
    REQUIRE(parked->command_queue().empty());

    int walking_ticks_after_settle = 0;
    int settled_ticks = 0;
    osc::Vector3 prev = parked->position();
    for (int t = 0; t < 400; ++t) {
        f.sim.tick();
        const auto& p = parked->position();
        const bool still = p.x == Approx(prev.x) && p.z == Approx(prev.z);
        settled_ticks = still ? settled_ticks + 1 : 0;
        prev = p;
        if (settled_ticks >= 100 && f.walk_anim_live())
            ++walking_ticks_after_settle;
    }

    INFO("created=" << f.walk_count("__walk_created")
                    << " destroyed=" << f.walk_count("__walk_destroyed")
                    << " settled_ticks=" << settled_ticks
                    << " moved_x=" << (parked->position().x - start.x)
                    << " state=" << osc::sim::motion_state_name(
                                        parked->motion_state()));
    // And has come to rest.
    REQUIRE(settled_ticks >= 200);
    // And its legs have stopped.
    CHECK(parked->navigator().is_moving() == false);
    CHECK(parked->motion_state() == MotionHorzState::Stopped);
    CHECK(f.walk_anim_live() == false);
    CHECK(walking_ticks_after_settle == 0);
}
