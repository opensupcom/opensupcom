// The functions of retail's Entity, 65 of them. The scripts of the games call 57; the other
// eight are named. How many arguments each takes is checked for all, and what they do in small
// worlds made here.

#include <catch2/catch_approx.hpp>

#include "registered_entity.hpp"
#include <catch2/catch_test_macros.hpp>

#include "lua/bindings/moho_internal.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "sim/bone_data.hpp"
#include "sim/entity.hpp"
#include "sim/manipulator.hpp"
#include "sim/projectile.hpp"
#include "sim/sim_state.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <memory>
#include <set>
#include <sstream>
#include <string>

namespace {

using osc::lua::MethodEntry;

struct Fixture {
  osc::lua::LuaState lua;
  osc::sim::SimState sim{lua.raw(), nullptr};
  Fixture() { osc::lua::register_moho_bindings(lua, sim); }
};

void publish_entity(lua_State *L, const char *name, osc::sim::Entity *entity) {
  lua_newtable(L);
  lua_pushstring(L, "_c_object");
  lua_pushlightuserdata(L, entity);
  lua_rawset(L, -3);
  lua_setglobal(L, name);
}

std::set<std::string> names_from(const char *text) {
  std::istringstream stream(text);
  std::set<std::string> result;
  for (std::string name; stream >> name;)
    result.insert(std::move(name));
  return result;
}

std::set<std::string> contract_names(std::size_t &total) {
  std::set<std::string> result;
  total = 0;
  for (const MethodEntry *method = osc::lua::entity_methods; method->name;
       ++method) {
    if (!method->retail_contract)
      continue;
    ++total;
    CHECK(method->retail_arity_mask != 0);
    CHECK(std::string(method->retail_contract).size() >= 12);
    CHECK(result.insert(method->name).second);
  }
  return result;
}

const MethodEntry *find_method(const char *name) {
  for (const MethodEntry *method = osc::lua::entity_methods; method->name;
       ++method) {
    if (std::string(method->name) == name)
      return method;
  }
  return nullptr;
}

void push_method(lua_State *L, const char *name) {
  lua_getglobal(L, "moho");
  lua_pushstring(L, "entity_methods");
  lua_rawget(L, -2);
  lua_pushstring(L, name);
  lua_rawget(L, -2);
  lua_remove(L, -2);
  lua_remove(L, -2);
}

double table_component(lua_State *L, int table, int component) {
  if (table < 0)
    table = lua_gettop(L) + table + 1;
  lua_rawgeti(L, table, component);
  const double result = lua_tonumber(L, -1);
  lua_pop(L, 1);
  return result;
}

void check_registered_arities(lua_State *L) {
  for (const MethodEntry *method = osc::lua::entity_methods; method->name;
       ++method) {
    if (!method->retail_contract)
      continue;

    push_method(L, method->name);
    REQUIRE(lua_pcall(L, 0, LUA_MULTRET, 0) != 0);
    const char *error = lua_tostring(L, -1);
    REQUIRE(error != nullptr);
    CHECK(std::string(error).find("takes this many arguments") !=
          std::string::npos);
    lua_settop(L, 0);

    for (int count = 1; count < 64; ++count) {
      if ((method->retail_arity_mask & (osc::u64{1} << count)) == 0)
        continue;
      push_method(L, method->name);
      lua_newtable(L); // receiver-shaped dead handle
      for (int argument = 1; argument < count; ++argument)
        lua_pushnumber(L, 0);
      const int status = lua_pcall(L, count, LUA_MULTRET, 0);
      if (status != 0) {
        const char *accepted_error = lua_tostring(L, -1);
        REQUIRE(accepted_error != nullptr);
        // Another error is fine: the number of arguments was right.
        CHECK(std::string(accepted_error).find("takes this many arguments") ==
              std::string::npos);
      }
      lua_settop(L, 0);
    }
  }
}

} // namespace

TEST_CASE("tranche 3 covers exactly 57 shipped-call Entity rows",
          "[binding][contract][entity]") {
  const auto expected = names_from(R"(
AddPingPongScroller AddThreadScroller AdjustHealth AttachBoneTo
AttachBoneToEntityBone AttachTo BeenDestroyed CreateProjectile
CreateProjectileAtBone CreatePropAtBone Destroy DetachAll DetachFrom
DisableIntel EnableIntel FallDown GetAIBrain GetArmy GetBlueprint GetBoneCount
GetBoneDirection GetBoneName GetCollisionExtents GetEntityId
GetFractionComplete GetHeading GetHealth GetIntelRadius GetMaxHealth
GetOrientation GetParent GetPosition GetPositionXYZ InitIntel IsIntelEnabled
IsValidBone Kill PlaySound RemoveScroller RequestRefreshUI SetAmbientSound
SetCollisionShape SetDrawScale SetHealth SetIntelRadius SetMaxHealth SetMesh
SetOrientation SetParentOffset SetPosition SetScale SetVizToAllies
SetVizToEnemies SetVizToFocusPlayer SetVizToNeutrals ShakeCamera SinkAway
)");
  const auto residual = names_from(R"(
AddLocalImpulse AddManualScroller AddShooter AddWorldImpulse GetScale PushOver
ReachedMaxShooters RemoveShooter
)");

  std::size_t count = 0;
  const auto actual = contract_names(count);
  CHECK(count == 57);
  CHECK(expected.size() == 57);
  CHECK(residual.size() == 8);
  CHECK(actual == expected);

  for (const auto &name : residual) {
    const MethodEntry *method = find_method(name.c_str());
    CHECK((method == nullptr || method->retail_contract == nullptr));
  }
  REQUIRE(find_method("AddManualScroller") != nullptr);
  CHECK(find_method("AddManualScroller")->retail_arity_mask == 0);

  // Units have these two, and projectiles the first; no other entity.
  CHECK(find_method("GetVelocity") == nullptr);
  CHECK(find_method("SetCustomName") == nullptr);
}

TEST_CASE("audited Entity methods enforce retail stack counts",
          "[binding][contract][entity][arity]") {
  Fixture fixture;
  check_registered_arities(fixture.lua.raw());
}

TEST_CASE("Entity bone queries use the posed world transform",
          "[binding][contract][entity][transform]") {
  Fixture fixture;
  osc::sim::BoneData bones;
  bones.model_scale = 0.5f;
  osc::sim::BoneInfo bone;
  bone.name = "Muzzle";
  bone.world_position = {2.0f, 3.0f, 4.0f};
  bone.world_rotation = osc::sim::euler_to_quat(1.57079632679f, 0.0f, 0.0f);
  bones.bones.push_back(bone);
  bones.name_to_index["muzzle"] = 0;

  auto& entity = osc::test::registered<osc::sim::Entity>(fixture.sim);
  entity.set_position({10.0f, 20.0f, 30.0f});
  entity.set_bone_data(&bones);
  publish_entity(fixture.lua.raw(), "e", &entity);

  REQUIRE(fixture.lua
              .do_string("setmetatable(e,{__index=moho.entity_methods})\n"
                         "x,y,z=e:GetPositionXYZ('Muzzle')\n"
                         "dx,dy,dz=e:GetBoneDirection('Muzzle')\n")
              .ok());
  lua_State *L = fixture.lua.raw();
  lua_getglobal(L, "x");
  lua_getglobal(L, "y");
  lua_getglobal(L, "z");
  CHECK(lua_tonumber(L, -3) == Catch::Approx(11.0));
  CHECK(lua_tonumber(L, -2) == Catch::Approx(21.5));
  CHECK(lua_tonumber(L, -1) == Catch::Approx(32.0));
  lua_pop(L, 3);

  lua_getglobal(L, "dx");
  lua_getglobal(L, "dy");
  lua_getglobal(L, "dz");
  CHECK(lua_tonumber(L, -3) == Catch::Approx(1.0).margin(1e-5));
  CHECK(lua_tonumber(L, -2) == Catch::Approx(0.0).margin(1e-5));
  CHECK(lua_tonumber(L, -1) == Catch::Approx(0.0).margin(1e-5));
  lua_pop(L, 3);
}

TEST_CASE("GetPosition refreshes the same per-entity table only on query",
          "[binding][contract][entity][position-cache]") {
  Fixture f;
  auto owned = std::make_unique<osc::sim::Entity>();
  auto* e = owned.get();
  f.sim.entity_registry().register_entity(std::move(owned));
  e->set_position({10, 20, 30});
  publish_entity(f.lua.raw(), "e", e);
  publish_entity(f.lua.raw(), "alias", e);
  auto other = std::make_unique<osc::sim::Entity>();
  other->set_position({70, 80, 90});
  publish_entity(f.lua.raw(), "other", other.get());
  f.sim.entity_registry().register_entity(std::move(other));
  REQUIRE(f.lua.do_string(
      "getpos=moho.entity_methods.GetPosition\n"
      "p=getpos(e); snapshot={p[1],p[2],p[3]}\n"
      "assert(rawequal(p,getpos(alias)))\n").ok());
  REQUIRE(f.lua.do_string("q=getpos(other); assert(not rawequal(p,q))").ok());
  e->set_position({40, 50, 60});
  REQUIRE(f.lua.do_string(
      "assert(p[1]==10 and p[2]==20 and p[3]==30)\n"
      "co=coroutine.create(function() return getpos(e) end)\n"
      "ok,result=coroutine.resume(co); assert(ok and rawequal(p,result))\n"
      "assert(p[1]==40 and p[2]==50 and p[3]==60)\n"
      "assert(q[1]==70 and q[2]==80 and q[3]==90)\n"
      "assert(snapshot[1]==10 and snapshot[2]==20 and snapshot[3]==30)\n"
      "p[1]=999\n").ok());
  CHECK(e->position().x == 40);
  REQUIRE(f.lua.do_string("assert(getpos(e)[1]==40 and p[1]==40)").ok());
}

TEST_CASE("bone position snapshots do not refresh the origin cache",
          "[binding][contract][entity][position-cache]") {
  Fixture f;
  osc::sim::BoneData bones;
  osc::sim::BoneInfo bone;
  bone.name = "Root";
  bones.bones.push_back(bone);
  auto owned = std::make_unique<osc::sim::Entity>();
  auto* e = owned.get();
  f.sim.entity_registry().register_entity(std::move(owned));
  e->set_bone_data(&bones);
  e->set_position({10, 20, 30});
  publish_entity(f.lua.raw(), "e", e);
  REQUIRE(f.lua.do_string(
      "getpos=moho.entity_methods.GetPosition\n"
      "p=getpos(e); bonepos=getpos(e,0)\n"
      "assert(not rawequal(p,bonepos))\n"
      "assert(not rawequal(bonepos,getpos(e,0)))\n").ok());
  e->set_position({40, 50, 60});
  REQUIRE(f.lua.do_string(
      "assert(getpos(e,0)[1]==40)\n"
      "assert(moho.entity_methods.GetPositionXYZ(e)==40)\n"
      "assert(p[1]==10 and bonepos[1]==10)\n"
      "assert(getpos(e)[1]==40 and bonepos[1]==10)\n").ok());
}

TEST_CASE("cached position refresh preserves normal Lua setter semantics",
          "[binding][contract][entity][position-cache]") {
  Fixture f;
  auto owned = std::make_unique<osc::sim::Entity>();
  auto* e = owned.get();
  f.sim.entity_registry().register_entity(std::move(owned));
  e->set_position({10, 20, 30});
  publish_entity(f.lua.raw(), "e", e);
  REQUIRE(f.lua.do_string(
      "getpos=moho.entity_methods.GetPosition; p=getpos(e)\n"
      "p[2]=nil; writes=0\n"
      "setmetatable(p,{__newindex=function(t,k,v)\n"
      " writes=writes+1; assert(k==2); rawset(t,k,v) end})\n"
      "assert(rawequal(p,getpos(e)) and writes==1 and p[2]==20)\n").ok());
}

TEST_CASE("position caches release on unregister without erasing retained samples",
          "[binding][contract][entity][position-cache]") {
  Fixture f;
  auto owned = std::make_unique<osc::sim::Entity>();
  auto* e = owned.get();
  const auto id = f.sim.entity_registry().register_entity(std::move(owned));
  e->set_position({10, 20, 30});
  publish_entity(f.lua.raw(), "e", e);
  REQUIRE(f.lua.do_string("e.EntityId=" + std::to_string(id)).ok());
  REQUIRE(f.lua.do_string(
      "p=moho.entity_methods.GetPosition(e)\n"
      "weak=setmetatable({p},{__mode='v'})\n").ok());
  CHECK(e->lua_position_ref() >= 0);
  f.sim.entity_registry().unregister_entity(id);
  CHECK(e->lua_position_ref() < 0);
  f.sim.entity_registry().flush_destroyed();
  REQUIRE(f.lua.do_string(
      "assert(p[1]==10 and p[2]==20 and p[3]==30)\n"
      "zero=moho.entity_methods.GetPosition(e)\n"
      "assert(zero[1]==0 and zero[2]==0 and zero[3]==0 and p[1]==10)\n"
      "assert(not rawequal(zero,moho.entity_methods.GetPosition(e)))\n"
      "p=nil; e=nil; collectgarbage(); collectgarbage()\n"
      "assert(weak[1]==nil)\n").ok());
}

TEST_CASE("session teardown releases native position cache roots",
          "[binding][contract][entity][position-cache]") {
  osc::lua::LuaState lua;
  {
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::register_moho_bindings(lua, sim);
    auto owned = std::make_unique<osc::sim::Entity>();
    auto* e = owned.get();
    sim.entity_registry().register_entity(std::move(owned));
    publish_entity(lua.raw(), "e", e);
    REQUIRE(lua.do_string(
        "weak=setmetatable({moho.entity_methods.GetPosition(e)},{__mode='v'})\n"
        "collectgarbage(); assert(weak[1]~=nil)\n").ok());
  }
  REQUIRE(lua.do_string("e=nil; collectgarbage(); collectgarbage(); assert(weak[1]==nil)").ok());
}

TEST_CASE("position cache contents participate in the Lua determinism digest",
          "[binding][contract][entity][position-cache]") {
  Fixture f;
  auto owned = std::make_unique<osc::sim::Entity>();
  auto* e = owned.get();
  f.sim.entity_registry().register_entity(std::move(owned));
  publish_entity(f.lua.raw(), "e", e);
  const auto unallocated = f.sim.compute_sync_digest();
  REQUIRE(f.lua.do_string("moho.entity_methods.GetPosition(e)").ok());
  const auto before = f.sim.compute_sync_digest();
  // No table yet is something else than one with noughts.
  CHECK(std::string(unallocated.first_difference(before)) == "lua_state");
  lua_rawgeti(f.lua.raw(), LUA_REGISTRYINDEX, e->lua_position_ref());
  lua_pushnumber(f.lua.raw(), 17);
  lua_rawseti(f.lua.raw(), -2, 1);
  lua_pop(f.lua.raw(), 1);
  const auto after = f.sim.compute_sync_digest();
  CHECK(std::string(before.first_difference(after)) == "lua_state");
  CHECK(e->position().x == 0);
}

TEST_CASE("UI position fallback cannot consume or mutate a sim VM cache",
          "[binding][contract][entity][position-cache]") {
  Fixture f;
  osc::lua::LuaState ui;
  osc::lua::register_moho_bindings(ui, f.sim);
  auto owned = std::make_unique<osc::sim::Unit>();
  auto* e = owned.get();
  f.sim.entity_registry().register_entity(std::move(owned));
  e->set_position({10, 20, 30});
  publish_entity(f.lua.raw(), "e", e);
  osc::lua::push_unit_for_ui(ui.raw(), e);
  lua_setglobal(ui.raw(), "e");
  REQUIRE(ui.do_string("function ui_getpos(u) return u:GetPosition() end").ok());
  // The interface first: a copy each time.
  REQUIRE(ui.do_string(
      "p=ui_getpos(e); assert(p[1]==10)\n"
      "assert(not rawequal(p,ui_getpos(e)))\n").ok());
  CHECK(e->lua_position_ref() < 0);
  REQUIRE(f.lua.do_string("p=moho.entity_methods.GetPosition(e); assert(p[1]==10)").ok());
  const auto cache_ref = e->lua_position_ref();
  CHECK(cache_ref >= 0);
  e->set_position({40, 50, 60});
  const auto before = f.sim.compute_sync_digest();
  // The simulation first: the interface reads the new place and leaves the simulation's table
  // alone.
  REQUIRE(ui.do_string("assert(ui_getpos(e)[1]==40 and p[1]==10)").ok());
  REQUIRE(f.lua.do_string("assert(p[1]==10)").ok());
  const auto after = f.sim.compute_sync_digest();
  CHECK(before.lua_state == after.lua_state);
  CHECK(e->lua_position_ref() == cache_ref);
  REQUIRE(f.lua.do_string("assert(moho.entity_methods.GetPosition(e)[1]==40 and p[1]==40)").ok());
  REQUIRE(ui.do_string("assert(p[1]==10)").ok());
}

TEST_CASE("Entity collision extents share the live collision body",
          "[binding][contract][entity][collision]") {
  Fixture fixture;
  auto& entity = osc::test::registered<osc::sim::Entity>(fixture.sim);
  entity.set_position({10.0f, 20.0f, 30.0f});
  osc::sim::CollisionShape shape;
  shape.type = osc::sim::CollisionShapeType::BOX;
  shape.cx = 1.0f;
  shape.cy = 2.0f;
  shape.cz = 3.0f;
  shape.sx = 4.0f;
  shape.sy = 5.0f;
  shape.sz = 6.0f;
  entity.set_collision_shape(shape);
  publish_entity(fixture.lua.raw(), "e", &entity);

  REQUIRE(fixture.lua
              .do_string("setmetatable(e,{__index=moho.entity_methods})\n"
                         "extent=e:GetCollisionExtents()\n")
              .ok());
  lua_State *L = fixture.lua.raw();
  lua_getglobal(L, "extent");
  REQUIRE(lua_istable(L, -1));
  lua_pushstring(L, "Min");
  lua_rawget(L, -2);
  lua_pushstring(L, "Max");
  lua_rawget(L, -3);
  REQUIRE(lua_istable(L, -2));
  REQUIRE(lua_istable(L, -1));
  CHECK(table_component(L, -2, 1) == Catch::Approx(7.0));
  CHECK(table_component(L, -2, 2) == Catch::Approx(17.0));
  CHECK(table_component(L, -2, 3) == Catch::Approx(27.0));
  CHECK(table_component(L, -1, 1) == Catch::Approx(15.0));
  CHECK(table_component(L, -1, 2) == Catch::Approx(27.0));
  CHECK(table_component(L, -1, 3) == Catch::Approx(39.0));
  lua_pop(L, 3);
}

TEST_CASE("CreatePropAtBone preserves the source bone transform",
          "[binding][contract][entity][prop]") {
  Fixture fixture;
  osc::sim::BoneData bones;
  bones.model_scale = 0.5f;
  osc::sim::BoneInfo bone;
  bone.name = "Fragment";
  bone.world_position = {2.0f, 3.0f, 4.0f};
  bone.world_rotation = osc::sim::euler_to_quat(1.57079632679f, 0.0f, 0.0f);
  bones.bones.push_back(bone);
  bones.name_to_index["fragment"] = 0;

  auto& source = osc::test::registered<osc::sim::Entity>(fixture.sim);
  source.set_position({10.0f, 20.0f, 30.0f});
  source.set_bone_data(&bones);
  publish_entity(fixture.lua.raw(), "source", &source);

  REQUIRE(fixture.lua
              .do_string("setmetatable(source,{__index=moho.entity_methods})\n"
                         "fragment=source:CreatePropAtBone("
                         "'Fragment','/props/test_prop.bp')\n")
              .ok());
  lua_State *L = fixture.lua.raw();
  lua_getglobal(L, "fragment");
  REQUIRE(lua_istable(L, -1));
  lua_pushstring(L, "_c_object");
  lua_rawget(L, -2);
  auto *created = static_cast<osc::sim::Entity *>(lua_touserdata(L, -1));
  lua_pop(L, 2);
  REQUIRE(created != nullptr);
  CHECK(created->blueprint_id() == "/props/test_prop.bp");
  CHECK(created->position().x == Catch::Approx(11.0));
  CHECK(created->position().y == Catch::Approx(21.5));
  CHECK(created->position().z == Catch::Approx(32.0));
  const auto forward =
      osc::sim::quat_rotate(created->orientation(), {0.0f, 0.0f, 1.0f});
  CHECK(forward.x == Catch::Approx(1.0).margin(1e-5));
  CHECK(forward.y == Catch::Approx(0.0).margin(1e-5));
  CHECK(forward.z == Catch::Approx(0.0).margin(1e-5));
}

TEST_CASE("SetDrawScale is uniform and returns no values",
          "[binding][contract][entity][scale]") {
  Fixture fixture;
  auto& entity = osc::test::registered<osc::sim::Entity>(fixture.sim);
  publish_entity(fixture.lua.raw(), "e", &entity);
  REQUIRE(fixture.lua
              .do_string("setmetatable(e,{__index=moho.entity_methods})\n"
                         "values={e:SetDrawScale(2.25)}\n")
              .ok());
  CHECK(entity.scale_x() == Catch::Approx(2.25));
  CHECK(entity.scale_y() == Catch::Approx(2.25));
  CHECK(entity.scale_z() == Catch::Approx(2.25));
  lua_getglobal(fixture.lua.raw(), "values");
  REQUIRE(lua_istable(fixture.lua.raw(), -1));
  CHECK(luaL_getn(fixture.lua.raw(), -1) == 0);
  lua_pop(fixture.lua.raw(), 1);
}

TEST_CASE("Entity attachment and intel optional arguments keep their order",
          "[binding][contract][entity][arguments]") {
  Fixture fixture;
  osc::sim::BoneData owner_bones;
  osc::sim::BoneInfo owner_bone;
  owner_bone.name = "Piece";
  owner_bones.bones.push_back(owner_bone);
  owner_bones.name_to_index["piece"] = 0;

  osc::sim::BoneData child_bones;
  osc::sim::BoneInfo child_bone;
  child_bone.name = "Root";
  child_bones.bones.push_back(child_bone);
  child_bones.name_to_index["root"] = 0;

  auto owner_value = std::make_unique<osc::sim::Entity>();
  owner_value->set_bone_data(&owner_bones);
  const auto owner_id =
      fixture.sim.entity_registry().register_entity(std::move(owner_value));
  auto child_value = std::make_unique<osc::sim::Entity>();
  child_value->set_bone_data(&child_bones);
  const auto child_id =
      fixture.sim.entity_registry().register_entity(std::move(child_value));
  auto *owner = fixture.sim.entity_registry().find(owner_id);
  auto *child = fixture.sim.entity_registry().find(child_id);
  REQUIRE(owner != nullptr);
  REQUIRE(child != nullptr);
  publish_entity(fixture.lua.raw(), "owner", owner);
  publish_entity(fixture.lua.raw(), "child", child);

  REQUIRE(fixture.lua
              .do_string(
                  "setmetatable(owner,{__index=moho.entity_methods})\n"
                  "setmetatable(child,{__index=moho.entity_methods})\n"
                  "owner:AttachBoneToEntityBone('Piece',child,'Root',false)\n"
                  "owner:InitIntel(1,'Radar')\n")
              .ok());
  CHECK(child->parent_entity_id() == owner_id);
  CHECK(child->parent_bone() == 0);
  CHECK(child->attached_bone() == 0);
  REQUIRE(owner->children().size() == 1);
  CHECK(owner->children().front().entity_id == child_id);
  CHECK(owner->children().front().bone == 0);
  CHECK(owner->intel_army() == 0);
  CHECK(owner->get_intel_radius("Radar") == Catch::Approx(0.0));
}
