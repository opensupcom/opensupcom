// SetArmyStart(army, x, z) has no height, so the engine takes that of the surface there.

#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "map/heightmap.hpp"
#include "map/terrain.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <memory>
#include <vector>

namespace {

/// 256 by 256, all at 25.0 (3200/128), so that 0 would be seen.
struct MapFixture {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};

    explicit MapFixture(osc::u16 raw_height = 3200, osc::f32 water = 0.0f,
                        bool has_water = false) {
        osc::map::Heightmap hm(256, 256, 0.0078125f,
                               std::vector<osc::u16>(257 * 257, raw_height));
        sim.set_terrain(std::make_unique<osc::map::Terrain>(
            std::move(hm), water, has_water));
        sim.add_army("ARMY_1", "ARMY_1");
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
    }
};

} // namespace

TEST_CASE("SetArmyStart takes its height from the map", "[army][start]") {
    MapFixture f;
    // As the game's script calls it.
    auto r = f.lua.do_string("SetArmyStart('ARMY_1', 100, 200) return true");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());

    const auto& pos = f.sim.get_army(0)->start_position();
    CHECK(pos.x == 100.0f);
    CHECK(pos.z == 200.0f);
    // 3200/128.
    CHECK(pos.y == 25.0f);
}

TEST_CASE("an army start on water stands on the water", "[army][start]") {
    // The surface and not the ground, because a start may be on water.
    MapFixture f(/*raw_height=*/1280, /*water=*/17.5f, /*has_water=*/true);
    REQUIRE(f.lua.do_string("SetArmyStart('ARMY_1', 64, 64) return true").ok());

    const auto& pos = f.sim.get_army(0)->start_position();
    CHECK(pos.y == 17.5f); // water beats the 10.0 of terrain under it
}

TEST_CASE("SetArmyStart without a map does not invent a height",
          "[army][start]") {
    // Without a map there is no height, and it is 0.
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    sim.add_army("ARMY_1", "ARMY_1");
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    REQUIRE(lua.do_string("SetArmyStart('ARMY_1', 10, 20) return true").ok());
    const auto& pos = sim.get_army(0)->start_position();
    CHECK(pos.x == 10.0f);
    CHECK(pos.z == 20.0f);
    CHECK(pos.y == 0.0f);
}
