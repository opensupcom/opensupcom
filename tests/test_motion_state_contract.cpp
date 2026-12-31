// What a script hears of the speed of a unit (OnMotionHorzEventChange), as in retail (Moho
// 0x102a10a0, 0x102a0360): Cruise up to 8 % of MaxSpeed, TopSpeed above that, Stopping at the
// end, and Stopped only when there is nothing left to do. One that waits for its path or is
// pushed is not Stopped, or its legs would stand still. Each test first makes sure that what it
// is about has happened.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "one_tick.hpp"

#include "lua/bindings/moho_internal.hpp"
#include "map/heightmap.hpp"
#include "map/pathfinder.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/terrain.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"

#include <algorithm>
#include <vector>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

using Catch::Approx;
using osc::sim::SimContext;
using osc::sim::SimState;
using osc::sim::Unit;

namespace {

struct MotionFixture {
    lua_State* L = lua_open();
    SimState sim{L, nullptr};
    Unit* unit = nullptr;

    MotionFixture() {
        auto created = std::make_unique<Unit>();
        created->set_position({10.0f, 0.0f, 10.0f});
        const auto id = sim.entity_registry().register_entity(std::move(created));
        unit = static_cast<Unit*>(sim.entity_registry().find(id));
    }
    ~MotionFixture() { lua_close(L); }

    // Counts the events, and keeps their order. Without the library for tables, which is not
    // open here.
    void install_counter() {
        REQUIRE(lua_dostring(L, R"(
            __mc_events = { Moving = 0, Stopped = 0, Cruise = 0,
                            TopSpeed = 0, Stopping = 0 }
            __mc_seqstr = ""
            __mc_unit = {
                OnMotionHorzEventChange = function(self, new, old)
                    __mc_events[new] = __mc_events[new] + 1
                    if __mc_seqstr ~= "" then
                        __mc_seqstr = __mc_seqstr .. ","
                    end
                    __mc_seqstr = __mc_seqstr .. new
                end,
            }
        )") == 0);
        lua_getglobal(L, "__mc_unit");
        unit->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    }

    int event_count(const char* name) {
        lua_getglobal(L, "__mc_events");
        lua_pushstring(L, name);
        lua_gettable(L, -2);
        const int n = static_cast<int>(lua_tonumber(L, -1));
        lua_pop(L, 2);
        return n;
    }

    std::string event_sequence() {
        lua_getglobal(L, "__mc_seqstr");
        const char* s = lua_tostring(L, -1);
        std::string out = s ? s : "";
        lua_pop(L, 1);
        return out;
    }

    void issue_move(float x, float z) {
        osc::sim::UnitCommand move;
        move.type = osc::sim::CommandType::Move;
        move.target_pos = {x, 0.0f, z};
        move.command_id = 4242;
        unit->push_command(move, true);
    }
};

} // namespace

TEST_CASE("path-pending publishes no Stopped and holds the order",
          "[motion]") {
    MotionFixture f;
    f.install_counter();
    f.unit->set_max_speed(10.0f);

    // The path is only missing because its army has not had its turn.
    osc::map::Heightmap hm(256, 256, 0.1f, std::vector<osc::u16>(257 * 257, 0));
    auto terrain = std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false);
    const osc::map::Terrain* terrain_p = terrain.get();
    f.sim.set_terrain(std::move(terrain));
    f.sim.build_pathfinding_grid();
    auto* grid = f.sim.pathfinding_grid();
    REQUIRE(grid != nullptr);
    osc::map::Pathfinder& pathfinder = *f.sim.pathfinder();
    f.unit->navigator().set_sim_state(&f.sim);

    SimContext ctx{f.sim.entity_registry(), f.L, terrain_p,
                   &pathfinder, grid, nullptr, &f.sim};

    f.issue_move(200.0f, 200.0f);

    int pending_ticks = 0;
    for (int i = 0; i < 10; ++i) {
        one_tick(*f.unit, 0.1, ctx);
        if (f.unit->navigator().is_moving() &&
            f.unit->position().x == Approx(10.0f) &&
            f.unit->position().z == Approx(10.0f)) {
            ++pending_ticks;
        }
    }
    // It really waits for its path.
    REQUIRE(pending_ticks == 10);
    // It has begun, at nearly no speed: Cruise, once.
    CHECK(f.event_count("Cruise") == 1); // can-fire proof: the counter saw the order start
    CHECK(f.event_count("Stopped") == 0);
    CHECK(f.event_count("Moving") == 0); // not a retail state: zero refs in both binaries
    // The order is still there.
    CHECK(f.unit->navigator().is_moving());
    CHECK(f.unit->command_queue().empty() == false);

    // Then the path comes, it goes, and at the end there is one Stopped.
    int arrived_tick = -1;
    for (int i = 0; i < 600 && arrived_tick < 0; ++i) {
        pathfinder.tick();
        one_tick(*f.unit, 0.1, ctx);
        if (!f.unit->navigator().is_moving() && f.unit->command_queue().empty())
            arrived_tick = i;
    }
    REQUIRE(arrived_tick >= 0);
    CHECK(f.event_count("Stopped") == 1);
    // Faster than 8 % once.
    CHECK(f.event_count("TopSpeed") == 1);
    CHECK(f.event_count("Cruise") == 1);
    CHECK(f.event_sequence() == "Cruise,TopSpeed,Stopped");
}

TEST_CASE("braking publishes no Stopped before arrival",
          "[motion]") {
    MotionFixture f;
    f.install_counter();
    f.unit->set_max_speed(50.0f);
    // It needs a turn rate, because without one it does not turn.
    f.unit->set_surface_turn_rate_degrees(90);
    // So fast that the end of the way is below 8 %.
    f.unit->set_max_acceleration(4.0f);
    f.unit->set_max_brake(4.0f);

    SimContext ctx{f.sim.entity_registry(), f.L, nullptr, nullptr,
                   nullptr, nullptr, &f.sim};

    f.issue_move(110.0f, 10.0f);

    float prev_speed = 0.0f;
    float peak_speed = 0.0f;
    float last_moving_speed = 0.0f;
    int braking_ticks = 0;
    int arrived_tick = -1;
    for (int i = 0; i < 600 && arrived_tick < 0; ++i) {
        one_tick(*f.unit, 0.1, ctx);
        const float v = f.unit->navigator().current_speed();
        if (f.unit->navigator().is_moving()) last_moving_speed = v;
        peak_speed = std::max(peak_speed, v);
        if (f.unit->navigator().is_moving() && v > 0.0f && v < prev_speed - 1e-4f)
            ++braking_ticks;
        prev_speed = v;
        if (!f.unit->navigator().is_moving() && f.unit->command_queue().empty())
            arrived_tick = i;
    }
    // It was fast, and it did brake.
    REQUIRE(peak_speed > 5.0f);
    REQUIRE(braking_ticks >= 3);
    REQUIRE(arrived_tick >= 0);
    // All four, once each and in this order.
    CHECK(f.event_count("Cruise") == 1);
    CHECK(f.event_count("TopSpeed") == 1);
    INFO("native braking ticks=" << braking_ticks << " peak=" << peak_speed
         << " arrival tick=" << arrived_tick << " last moving=" << last_moving_speed);
    CHECK(f.event_count("Stopping") == 1);
    CHECK(f.event_count("Stopped") == 1);
    CHECK(f.event_count("Moving") == 0);
    CHECK(f.event_sequence() == "Cruise,TopSpeed,Stopping,Stopped");
}

TEST_CASE("collision suspension publishes no Stopped while pushed",
          "[motion]") {
    MotionFixture f;
    f.install_counter();
    f.unit->set_max_speed(10.0f);
    f.unit->set_position({10.0f, 0.0f, 10.0f});
    f.unit->set_army(1);
    f.unit->navigator().set_sim_state(&f.sim);
    // It looks that way already, or it would go round the other one.
    f.unit->set_orientation(osc::sim::euler_to_quat(1.5708f, 0.0f, 0.0f));

    // The other stands in its way.
    auto blocker = std::make_unique<Unit>();
    blocker->set_position({13.0f, 0.0f, 10.0f});
    blocker->set_army(2);
    blocker->set_max_speed(10.0f); // what cannot move takes part in no push
    // Both have a body.
    for (Unit* u : {f.unit, blocker.get()}) {
        u->set_blueprint_size(1,1,1);
        u->set_collision_shape({osc::sim::CollisionShapeType::BOX,0,.5f,0,.5f,.5f,.5f});
    }
    const auto blocker_id =
        f.sim.entity_registry().register_entity(std::move(blocker));
    auto* blocker_p =
        static_cast<Unit*>(f.sim.entity_registry().find(blocker_id));
    blocker_p->navigator().set_sim_state(&f.sim);

    SimContext ctx{f.sim.entity_registry(), f.L, nullptr, nullptr,
                   nullptr, nullptr, &f.sim};

    f.issue_move(60.0f, 10.0f);

    int pushed_ticks = 0;
    int stopped_while_pushed = 0;
    for (int i = 0; i < 25; ++i) {
        one_tick(*f.unit, 0.1, ctx);
        one_tick(*blocker_p, 0.1, ctx);
        if (f.unit->pushed()) {
            ++pushed_ticks;
            // It must not be Stopped while it is pushed.
            if (f.event_count("Stopped") > 0) ++stopped_while_pushed;
        }
    }
    // It was pushed.
    REQUIRE(pushed_ticks >= 1);
    CHECK(stopped_while_pushed == 0);
    CHECK(f.event_count("Stopped") == 0);
    CHECK(f.event_count("Moving") == 0);
    CHECK(f.event_count("Stopping") == 0);
    // Which of the two it is depends on how hard it is pushed, but it has begun.
    INFO("motion events during suspension: " << f.event_sequence());
    CHECK(f.event_count("TopSpeed") >= 1);
}

TEST_CASE("the four-state vocabulary over one full trip",
          "[motion]") {
    // All four, over a way of 100 ogrids.
    MotionFixture f;
    f.install_counter();
    // As above.
    f.unit->set_max_speed(50.0f);
    f.unit->set_max_acceleration(4.0f);
    f.unit->set_max_brake(4.0f);
    f.unit->set_surface_turn_rate_degrees(90);

    SimContext ctx{f.sim.entity_registry(), f.L, nullptr, nullptr,
                   nullptr, nullptr, &f.sim};

    f.issue_move(110.0f, 10.0f);

    // Ticks of each kind.
    int ticks_above_threshold = 0; // TopSpeed's phase: speed > 8% MaxSpeed
    int ticks_below_threshold_moving = 0; // Cruise/Stopping's phase
    int arrived_tick = -1;
    for (int i = 0; i < 600 && arrived_tick < 0; ++i) {
        one_tick(*f.unit, 0.1, ctx);
        if (f.unit->navigator().is_moving()) {
            const float v = f.unit->navigator().current_speed();
            if (v > 50.0f * 0.08f) ++ticks_above_threshold;
            else ++ticks_below_threshold_moving;
        }
        if (!f.unit->navigator().is_moving() && f.unit->command_queue().empty())
            arrived_tick = i;
    }
    REQUIRE(arrived_tick >= 0);
    REQUIRE(ticks_above_threshold >= 10);
    REQUIRE(ticks_below_threshold_moving >= 2);

    CHECK(f.event_count("Cruise") == 1);
    CHECK(f.event_count("TopSpeed") == 1);
    CHECK(f.event_count("Stopping") == 1);
    CHECK(f.event_count("Stopped") == 1);
    CHECK(f.event_count("Moving") == 0);
    CHECK(f.event_sequence() == "Cruise,TopSpeed,Stopping,Stopped");
}

TEST_CASE("a killed unit's reported velocity matches its position delta",
          "[motion]") {
    // A dead unit has no speed, though it was moving and was being pushed when it died.
    MotionFixture f;
    f.install_counter();
    f.unit->set_max_speed(10.0f);

    SimContext ctx{f.sim.entity_registry(), f.L, nullptr, nullptr,
                   nullptr, nullptr, &f.sim};

    f.issue_move(110.0f, 10.0f);
    for (int i = 0; i < 50 && f.unit->navigator().current_speed() <= 5.0f; ++i)
        one_tick(*f.unit, 0.1, ctx);
    // It was fast.
    REQUIRE(f.unit->navigator().current_speed() > 5.0f);

    // And pushed.
    f.unit->set_velocity({1.5f, 0.0f, -0.5f});
    REQUIRE(f.unit->speed() > 0.1f);

    f.unit->mark_killed();
    const auto death_pos = f.unit->position();
    for (int i = 0; i < 20; ++i) one_tick(*f.unit, 0.1, ctx);

    // It stands, and says so.
    const auto& v = f.unit->velocity();
    CHECK(v.x == 0.0f);
    CHECK(v.y == 0.0f);
    CHECK(v.z == 0.0f);
    CHECK(f.unit->position().x == Approx(death_pos.x));
    CHECK(f.unit->position().z == Approx(death_pos.z));
    const auto& tv = f.unit->tick_velocity();
    CHECK(tv.x * tv.x + tv.y * tv.y + tv.z * tv.z < 1e-8f);
}
