// A carrier has places inside (Transport.StorageSlots) besides the bones on which a transport
// carries. Retail asks for them apart: TransportHasSpaceFor by the bones (exe 0x006d7c70), and
// TransportHasAvailableStorage by the places (0x006d7e20, Moho 0x101d46c0): what it carries and
// what it has inside have to be fewer than StorageSlots, whatever their class. AddUnitToStorage
// asks the second first and raises an error without room (exe 0x006d4450). urs0303 has one bone
// and 50 places.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/bone_data.hpp"
#include "sim/entity_registry.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

#include <memory>
#include <string>

using osc::sim::EntityRegistry;
using osc::sim::Unit;

namespace {

struct LuaGuard {
    lua_State* L = lua_open();
    ~LuaGuard() { lua_close(L); }
};

Unit* make_unit(EntityRegistry& reg, osc::f32 x) {
    auto u = std::make_unique<Unit>();
    u->set_army(0);
    u->set_position({x, 0.0f, 0.0f});
    return static_cast<Unit*>(reg.find(reg.register_entity(std::move(u))));
}

/// One bone, as urs0303 has.
const osc::sim::BoneData& one_attach_bone() {
    static const osc::sim::BoneData bd = [] {
        osc::sim::BoneData b;
        b.bones.resize(2);
        b.bones[0].name = "Root";
        b.bones[1].name = "Attachpoint";
        b.name_to_index = {{"root", 0}, {"attachpoint", 1}};
        return b;
    }();
    return bd;
}

} // namespace

TEST_CASE("storage capacity is StorageSlots, counted one per unit") {
    EntityRegistry reg;
    auto* carrier = make_unit(reg, 0.0f);

    // Without the field there are none.
    CHECK(carrier->storage_slots() == 0);
    CHECK_FALSE(carrier->has_available_storage());

    carrier->set_storage_slots(3);
    CHECK(carrier->has_available_storage());

    // One place for each unit, whatever its class.
    LuaGuard lua;
    for (int i = 0; i < 3; ++i) {
        auto* cargo = make_unit(reg, 10.0f + static_cast<osc::f32>(i));
        cargo->set_transport_class(3);
        cargo->attach_to_transport(carrier, reg, lua.L, /*storage=*/true);
    }
    CHECK(carrier->cargo_ids().size() == 3);

    // The third would be one too many.
    CHECK_FALSE(carrier->has_available_storage());
}

TEST_CASE("the attach-bone count does not cap storage") {
    LuaGuard lua;
    EntityRegistry reg;

    // One bone and 50 places.
    auto* carrier = make_unit(reg, 0.0f);
    carrier->set_bone_data(&one_attach_bone());
    carrier->set_storage_slots(50);
    REQUIRE(carrier->has_attach_point_bones());

    const osc::u64 refused_before = osc::sim::transport_slots_refused();
    for (int i = 0; i < 10; ++i) {
        auto* cargo = make_unit(reg, 10.0f + static_cast<osc::f32>(i));
        cargo->set_transport_class(1);
        cargo->attach_to_transport(carrier, reg, lua.L, /*storage=*/true);
    }

    // Ten inside.
    CHECK(carrier->cargo_ids().size() == 10);
    CHECK(osc::sim::transport_slots_refused() == refused_before);
}

TEST_CASE("the TransportLoad path still obeys the bone model") {
    LuaGuard lua;
    EntityRegistry reg;

    // The same as a transport: there the bones count.
    auto* carrier = make_unit(reg, 0.0f);
    carrier->set_bone_data(&one_attach_bone());
    carrier->set_storage_slots(50);

    auto* first = make_unit(reg, 10.0f);
    first->set_transport_class(1);
    first->attach_to_transport(carrier, reg, lua.L);
    REQUIRE(carrier->cargo_ids().size() == 1);

    const osc::u64 refused_before = osc::sim::transport_slots_refused();
    auto* second = make_unit(reg, 20.0f);
    second->set_transport_class(1);
    second->attach_to_transport(carrier, reg, lua.L);

    CHECK(carrier->cargo_ids().size() == 1);
    CHECK(second->transport_id() == 0);
    CHECK(osc::sim::transport_slots_refused() - refused_before == 1);
}

TEST_CASE("the shipped carrier guard resolves and answers") {
    // As the script of UES0401 does it when it has finished a unit.
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    auto make = [&](const char* global, osc::i32 slots, int prefill) {
        auto u = std::make_unique<Unit>();
        u->set_storage_slots(slots);
        auto id = sim.entity_registry().register_entity(std::move(u));
        auto* raw = static_cast<Unit*>(sim.entity_registry().find(id));
        for (int i = 0; i < prefill; ++i)
            raw->add_cargo(1000u + static_cast<osc::u32>(i));
        lua_State* L = lua.raw();
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, raw);
        lua_rawset(L, -3);
        lua_setglobal(L, global);
        REQUIRE(lua.do_string(std::string("setmetatable(") + global +
                              ", {__index = moho.unit_methods})\nreturn true")
                    .ok());
        return raw;
    };

    make("carrier", 2, 0);   // ues0401's shape: room left
    make("full", 2, 2);      // at capacity
    make("ordinary", 0, 0);  // no StorageSlots at all — the other 563

    auto r = lua.do_string(R"(
        assert(carrier:TransportHasAvailableStorage() == true,
               'a carrier with room answers true')
        assert(full:TransportHasAvailableStorage() == false,
               'strictly-less-than: count == StorageSlots is full')
        assert(ordinary:TransportHasAvailableStorage() == false,
               'no StorageSlots means no storage')
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
}

TEST_CASE("AddUnitToStorage raises retail's refusal when full") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    auto reg_unit = [&](const char* global, osc::i32 slots) {
        auto u = std::make_unique<Unit>();
        u->set_storage_slots(slots);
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
        REQUIRE(lua.do_string(std::string("setmetatable(") + global +
                              ", {__index = moho.unit_methods})\nreturn true")
                    .ok());
        return raw;
    };

    auto* carrier = reg_unit("carrier", 0); // no storage: retail refuses
    reg_unit("plane", 0);

    auto r = lua.do_string(R"(
        local ok, err = pcall(function() carrier:AddUnitToStorage(plane) end)
        assert(ok == false, 'a full carrier must RAISE, not silently store')
        assert(string.find(err, 'the carrier is full'), 'another error: ' .. tostring(err))
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());
    CHECK(carrier->cargo_ids().empty()); // refused BEFORE any state was written

    // With room it works.
    carrier->set_storage_slots(1);
    auto r2 = lua.do_string("carrier:AddUnitToStorage(plane) return true");
    if (!r2) INFO(r2.error().message);
    REQUIRE(r2.ok());
    CHECK(carrier->cargo_ids().size() == 1);
}

TEST_CASE("storage still cannot close a cargo cycle") {
    LuaGuard lua;
    EntityRegistry reg;

    // A unit cannot be inside one that it carries itself.
    auto* carrier = make_unit(reg, 0.0f);
    carrier->set_storage_slots(50);

    const osc::u64 before = osc::sim::transport_cycles_refused();
    carrier->attach_to_transport(carrier, reg, lua.L, /*storage=*/true);

    CHECK(carrier->cargo_ids().empty());
    CHECK(carrier->transport_id() == 0);
    CHECK(osc::sim::transport_cycles_refused() - before == 1);
}

// What is stored hears OnAddToStorage(carrier) and OnRemoveFromStorage(carrier) (Moho
// 0x101d4420, 0x101d4530), and the carrier's OnTransportAttach is not called.
TEST_CASE("storage dispatch: OnAddToStorage arrives at the STORED unit, and "
          "the add/remove pair balances") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    auto reg_unit = [&](const char* global, osc::i32 slots) {
        auto u = std::make_unique<Unit>();
        u->set_storage_slots(slots);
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
        REQUIRE(lua.do_string(std::string("setmetatable(") + global +
                              ", {__index = moho.unit_methods})\nreturn true")
                    .ok());
        return raw;
    };

    auto* carrier = reg_unit("carrier", 2);
    auto* plane = reg_unit("plane", 0);

    // Both write down what they hear.
    auto r = lua.do_string(R"(
        log = {}
        function plane:OnAddToStorage(unit)
            table.insert(log, {'add', 'plane', unit._c_object ~= nil})
        end
        function plane:OnRemoveFromStorage(unit)
            table.insert(log, {'remove', 'plane', unit._c_object ~= nil})
        end
        function carrier:OnTransportAttach(bone, cargo)
            table.insert(log, {'attach', 'carrier'})
        end
        function carrier:OnTransportDetach(bone, cargo)
            table.insert(log, {'detach', 'carrier'})
        end
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());

    // In: the aircraft hears it, and the carrier does not.
    auto r2 = lua.do_string(R"(
        carrier:AddUnitToStorage(plane)
        assert(table.getn(log) == 1, 'exactly one callback on store, got '
               .. table.getn(log))
        assert(log[1][1] == 'add' and log[1][2] == 'plane',
               'OnAddToStorage must arrive at the STORED unit, got: '
               .. tostring(log[1][1]) .. '/' .. tostring(log[1][2]))
        assert(log[1][3] == true, 'OnAddToStorage argument must be a live '
               .. 'game object (the carrier), got: ' .. tostring(log[1][3]))
        return true
    )");
    if (!r2) INFO(r2.error().message);
    REQUIRE(r2.ok());
    REQUIRE(carrier->cargo_ids().size() == 1);

    // And out again.
    carrier->detach_cargo(plane->entity_id(), sim.entity_registry(), lua.raw());
    auto r3 = lua.do_string(R"(
        assert(table.getn(log) == 2, 'exactly one callback on unload, got '
               .. table.getn(log))
        assert(log[2][1] == 'remove' and log[2][2] == 'plane',
               'OnRemoveFromStorage must arrive at the STORED unit, got: '
               .. tostring(log[2][1]) .. '/' .. tostring(log[2][2]))
        assert(log[2][3] == true, 'OnRemoveFromStorage argument must be a '
               .. 'live game object (the carrier)')
        return true
    )");
    if (!r3) INFO(r3.error().message);
    REQUIRE(r3.ok());
    REQUIRE(carrier->cargo_ids().empty());
    CHECK_FALSE(plane->storage_engaged()); // the bit cleared with the pair
}

// TransportDetachAllUnits is no unloading for what is stored: it is told that it is destroyed
// on its transport, and is, whatever the argument (exe 0x005ef24b, 0x005ee20c).
TEST_CASE("what a carrier has stored does not outlast TransportDetachAllUnits",
          "[transport][carrier][storage]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);
    const auto make = [&](const char* name, osc::i32 slots) {
        auto unit = std::make_unique<Unit>();
        unit->set_storage_slots(slots);
        const auto id = sim.entity_registry().register_entity(std::move(unit));
        auto* raw = static_cast<Unit*>(sim.entity_registry().find(id));
        lua_State* L = lua.raw();
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, raw);
        lua_rawset(L, -3);
        lua_pushvalue(L, -1);
        raw->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
        lua_setglobal(L, name);
        REQUIRE(lua.do_string(std::string("setmetatable(") + name + ", {__index = moho.unit_methods})").ok());
        return id;
    };
    make("carrier", 2);
    const auto plane = make("plane", 0);
    const char* whether = GENERATE("false", "true");
    REQUIRE(lua.do_string(std::string(R"(
        heard = ''
        for _, name in {'OnRemoveFromStorage', 'DestroyedOnTransport', 'Kill'} do
            local as = name
            plane[as] = function() heard = heard .. as end
        end
        carrier.OnTransportDetach = function() heard = heard .. 'OnTransportDetach' end
        carrier:AddUnitToStorage(plane)
        carrier:TransportDetachAllUnits()") + whether + R"()
        assert(heard == 'DestroyedOnTransport', heard)
    )").ok());
    REQUIRE(sim.entity_registry().find(plane) != nullptr);
    CHECK(sim.entity_registry().find(plane)->destroyed());
}

// One that goes from one carrier to another hears that it has left the first.
TEST_CASE("storage dispatch: a re-attach still closes the pair") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim(lua.raw(), nullptr);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    auto reg_unit = [&](const char* global, osc::i32 slots) {
        auto u = std::make_unique<Unit>();
        u->set_storage_slots(slots);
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
        REQUIRE(lua.do_string(std::string("setmetatable(") + global +
                              ", {__index = moho.unit_methods})\nreturn true")
                    .ok());
        return raw;
    };

    auto* carrier_a = reg_unit("carrier_a", 2);
    auto* carrier_b = reg_unit("carrier_b", 2);
    auto* plane = reg_unit("plane", 0);

    auto r = lua.do_string(R"(
        log = {}
        function plane:OnAddToStorage(unit)
            table.insert(log, {'add'})
        end
        function plane:OnRemoveFromStorage(unit)
            table.insert(log, {'remove', unit == carrier_a})
        end
        return true
    )");
    if (!r) INFO(r.error().message);
    REQUIRE(r.ok());

    auto r2 = lua.do_string("carrier_a:AddUnitToStorage(plane) return true");
    if (!r2) INFO(r2.error().message);
    REQUIRE(r2.ok());
    REQUIRE(plane->storage_engaged());

    // Before it is told of the new one.
    plane->attach_to_transport(carrier_b, sim.entity_registry(), lua.raw(),
                               /*storage=*/false);

    REQUIRE(carrier_a->cargo_ids().empty());
    REQUIRE(carrier_b->cargo_ids().size() == 1);
    CHECK_FALSE(plane->storage_engaged());

    auto r3 = lua.do_string(R"(
        assert(table.getn(log) == 2, 'add then remove, got ' .. table.getn(log))
        assert(log[1][1] == 'add' and log[2][1] == 'remove',
               'pair must be add,remove; got ' .. tostring(log[1][1]) .. ','
               .. tostring(log[2][1]))
        assert(log[2][2] == true,
               'OnRemoveFromStorage must name the OLD carrier')
        return true
    )");
    if (!r3) INFO(r3.error().message);
    REQUIRE(r3.ok());
}
