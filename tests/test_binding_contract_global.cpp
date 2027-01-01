// Global functions of the simulation that the games' scripts call, in small worlds made here.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "lua/engine_bindings.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "map/terrain.hpp"
#include "sim/bone_data.hpp"
#include "sim/manipulator.hpp"
#include "sim/prop.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <memory>
#include <string>
#include <vector>

namespace {

struct Fixture {
  osc::lua::LuaState lua;
  osc::sim::SimState sim{lua.raw(), nullptr};

  Fixture() {
    osc::lua::register_init_bindings(lua);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);
  }

  bool run(const char *source) {
    auto result = lua.do_string(source);
    if (!result)
      UNSCOPED_INFO(result.error().message);
    return result.ok();
  }
};

osc::u32 publish_unit(Fixture &fixture, const char *name, osc::i32 army,
                      osc::sim::Vector3 position = {}) {
  auto unit = std::make_unique<osc::sim::Unit>();
  unit->set_army(army);
  unit->set_position(position);
  const auto id =
      fixture.sim.entity_registry().register_entity(std::move(unit));
  auto *entity = fixture.sim.entity_registry().find(id);
  lua_State *L = fixture.lua.raw();
  lua_newtable(L);
  lua_pushstring(L, "_c_object");
  lua_pushlightuserdata(L, entity);
  lua_rawset(L, -3);
  lua_pushstring(L, "EntityId");
  lua_pushnumber(L, id);
  lua_rawset(L, -3);
  lua_pushstring(L, "_entity_id");
  lua_pushnumber(L, id);
  lua_rawset(L, -3);
  lua_pushstring(L, "_c_sim_gen");
  lua_pushnumber(L, osc::sim::SimState::sim_generation());
  lua_rawset(L, -3);
  lua_pushvalue(L, -1);
  entity->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
  lua_setglobal(L, name);
  return id;
}

} // namespace

TEST_CASE("global tranche resolves all eight fallback thunks",
          "[binding][contract][global][surface]") {
  Fixture fixture;
  REQUIRE(fixture.run(R"(
local implemented = {
    'DrawCircle','DrawLine','DrawLinePop','SetArmyColorIndex',
    'SubmitXMLArmyStats','FlushIntelInRect','IssueFactoryAssist','SplitProp',
    'CheatsEnabled','IsBlip','IssuePause','IssueDestroySelf','IssueTeleportToBeacon',
}
for _, name in implemented do assert(type(rawget(_G,name)) == 'function') end
local deleted = {'SimConExecute'}
for _, name in deleted do assert(rawget(_G,name) == nil) end
)"));
}

TEST_CASE(
    "global value and presentation bindings preserve state relations",
    "[binding][contract][global][relation]") {
  Fixture fixture;
  auto &brain = fixture.sim.add_army("ARMY_1", "ARMY_1");
  fixture.sim.set_game_colors({{"FFe80a0a", "DarkGreen"}, {}, {}});
  REQUIRE_FALSE(fixture.sim.cheats_enabled());
  REQUIRE_FALSE(fixture.sim.xml_army_stats_submission_requested());

  REQUIRE(fixture.run(R"(
assert(CheatsEnabled() == false)
assert(IsBlip({_c_entity_id=7}) == false)
assert(IsBlip({_c_entity_id=7,_c_blip=true}) == true)
DrawLine({1,2,3},{4,5,6},'112233')
DrawCircle({7,8,9},5.0,'80402010')
DrawLinePop({10,11,12},{13,14,15},'abcdef')
SetArmyColorIndex('ARMY_1', 1)
assert(not pcall(SetArmyColorIndex, 'ARMY_1', 2))
SubmitXMLArmyStats()
)"));

  const auto &draw = fixture.sim.debug_draw_primitives();
  REQUIRE(draw.size() == 4); // line + circle + line-pop's line and endpoint
  CHECK(draw[0].kind == osc::sim::SimDebugDrawPrimitive::Kind::Line);
  CHECK(draw[0].from.x == 1.0f);
  CHECK(draw[0].to.z == 6.0f);
  CHECK(draw[1].kind == osc::sim::SimDebugDrawPrimitive::Kind::Circle);
  CHECK(draw[1].radius == 2.5f);
  CHECK(draw[3].radius == 1.0f);
  CHECK(draw[1].color[3] == Catch::Approx(128.0 / 255.0));

  CHECK(brain.color() == osc::sim::ArmyColor{0, 100, 0}); // it counts from 0
  CHECK(fixture.sim.xml_army_stats_submission_requested());

  fixture.sim.set_cheats_enabled(true);
  REQUIRE(fixture.run("assert(CheatsEnabled() == true)"));
}

TEST_CASE("IssueFactoryAssist is retail command type 15, behind what is there",
          "[binding][contract][global][issue]") {
  Fixture fixture;
  fixture.sim.add_army("ARMY_1", "ARMY_1");
  const auto worker_id = publish_unit(fixture, "worker", 0);
  const auto target_id =
      publish_unit(fixture, "factory", 0, {20.0f, 0.0f, 30.0f});
  auto *worker = static_cast<osc::sim::Unit *>(
      fixture.sim.entity_registry().find(worker_id));
  REQUIRE(worker != nullptr);
  // One factory helps another, and nothing else does.
  for (const auto id : {worker_id, target_id}) {
    auto *factory = static_cast<osc::sim::Unit *>(
        fixture.sim.entity_registry().find(id));
    factory->add_category("FACTORY");
    factory->add_command_cap("RULEUCC_Guard");
  }
  osc::sim::UnitCommand old;
  old.type = osc::sim::CommandType::Move;
  worker->push_command(old, true);

  REQUIRE(fixture.run("IssueFactoryAssist({worker}, factory)"));
  // It goes behind the others, like every Issue* (exe 0x006fa034).
  REQUIRE(worker->command_queue().size() == 2);
  CHECK(worker->command_queue().front().type == osc::sim::CommandType::Move);
  CHECK(worker->command_queue().back().type == osc::sim::CommandType::Guard);
  CHECK(static_cast<int>(worker->command_queue().back().type) == 15);
  CHECK(worker->command_queue().back().target_id == target_id);
}

TEST_CASE("SplitProp maps each source bone world transform to one child",
          "[binding][contract][global][prop]") {
  Fixture fixture;
  REQUIRE(fixture.run("source=CreateProp({10,20,30},'/props/source_prop.bp')"));
  lua_State *L = fixture.lua.raw();
  lua_getglobal(L, "source");
  lua_pushstring(L, "_c_object");
  lua_rawget(L, -2);
  auto *source = static_cast<osc::sim::Entity *>(lua_touserdata(L, -1));
  lua_pop(L, 2);
  REQUIRE(source != nullptr);
  const auto source_id = source->entity_id();

  osc::sim::BoneData bones;
  osc::sim::BoneInfo first;
  first.name = "First";
  first.world_position = {1.0f, 2.0f, 3.0f};
  bones.bones.push_back(first);
  osc::sim::BoneInfo second;
  second.name = "Second";
  second.world_position = {-4.0f, 5.0f, 6.0f};
  bones.bones.push_back(second);
  source->set_bone_data(&bones);

  REQUIRE(fixture.run("fragments=SplitProp(source,'/props/child_prop.bp')\n"
                      "assert(table.getn(fragments)==2)"));
  CHECK(fixture.sim.entity_registry().find(source_id) == nullptr);

  lua_getglobal(L, "fragments");
  for (int index = 1; index <= 2; ++index) {
    lua_rawgeti(L, -1, index);
    lua_pushstring(L, "_c_object");
    lua_rawget(L, -2);
    auto *child = static_cast<osc::sim::Entity *>(lua_touserdata(L, -1));
    REQUIRE(child != nullptr);
    const auto &expected = bones.bones[static_cast<size_t>(index - 1)];
    CHECK(child->position().x ==
          Catch::Approx(10.0f + expected.world_position.x));
    CHECK(child->position().y ==
          Catch::Approx(20.0f + expected.world_position.y));
    CHECK(child->position().z ==
          Catch::Approx(30.0f + expected.world_position.z));
    lua_pop(L, 2);
  }
  lua_pop(L, 1);
}

TEST_CASE("FlushIntelInRect invalidates only retained records in its rect",
          "[binding][contract][global][intel]") {
  Fixture fixture;
  fixture.sim.add_army("ARMY_1", "ARMY_1");
  fixture.sim.add_army("ARMY_2", "ARMY_2");
  fixture.sim.set_victory_condition("sandbox");
  fixture.sim.set_fog_of_war("unexplored");
  osc::map::Heightmap heightmap(256, 256, 0.1f,
                                std::vector<osc::u16>(257 * 257, 0));
  fixture.sim.set_terrain(
      std::make_unique<osc::map::Terrain>(std::move(heightmap), 0.0f, false));
  fixture.sim.build_visibility_grid();

  const auto scout_id = publish_unit(fixture, "scout", 0, {64.0f, 0.0f, 64.0f});
  auto *scout = static_cast<osc::sim::Unit *>(
      fixture.sim.entity_registry().find(scout_id));
  scout->init_intel("Vision", 40.0f);
  scout->enable_intel("Vision");
  const auto inside = publish_unit(fixture, "inside", 1, {68.0f, 0.0f, 64.0f});
  const auto outside =
      publish_unit(fixture, "outside", 1, {90.0f, 0.0f, 64.0f});
  for (const auto id : {inside, outside})
    fixture.sim.entity_registry().find(id)->add_category("VISIBLETORECON");
  fixture.sim.tick();
  fixture.sim.tick_recon(0);
  REQUIRE(fixture.sim.get_blip_snapshot(inside, 0) != nullptr);
  REQUIRE(fixture.sim.get_blip_snapshot(outside, 0) != nullptr);

  REQUIRE(fixture.run("FlushIntelInRect(60,60,75,70)"));
  CHECK(fixture.sim.get_blip_snapshot(inside, 0) == nullptr);
  CHECK(fixture.sim.get_blip_snapshot(outside, 0) != nullptr);
}
