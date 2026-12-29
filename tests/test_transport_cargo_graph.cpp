// A transport cannot carry itself, nor one that carries it. FAF's scripts do try to, and their
// FlagCargo goes through the cargo of the cargo, so it would never end. Retail refuses it.

#include <catch2/catch_test_macros.hpp>

#include "sim/bone_data.hpp"
#include "sim/entity_registry.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "hostile_bytes.hpp"

extern "C" {
#include <lua.h>
}

using osc::sim::EntityRegistry;
using osc::sim::Unit;

namespace {

struct LuaGuard {
    lua_State* L = lua_open();
    ~LuaGuard() { lua_close(L); }
};

/// With room.
Unit* make_transport(EntityRegistry& reg, osc::f32 x) {
    auto u = std::make_unique<Unit>();
    u->set_army(0);
    u->set_position({x, 0.0f, 0.0f});
    u->set_transport_capacity(4);
    return static_cast<Unit*>(reg.find(reg.register_entity(std::move(u))));
}

} // namespace

TEST_CASE("a unit cannot be loaded into itself") {
    LuaGuard lua;
    EntityRegistry reg;
    auto* a = make_transport(reg, 0.0f);

    const osc::u64 before = osc::sim::transport_cycles_refused();
    a->attach_to_transport(a, reg, lua.L);

    // It carries nothing, and nobody carries it.
    CHECK(a->cargo_ids().empty());
    CHECK(a->transport_id() == 0);
    CHECK(osc::sim::transport_cycles_refused() - before == 1);
}

TEST_CASE("nested transports still load") {
    LuaGuard lua;
    EntityRegistry reg;
    auto* a = make_transport(reg, 0.0f);
    auto* b = make_transport(reg, 10.0f);
    auto* c = make_transport(reg, 20.0f);

    // A transport in a transport is allowed.
    const osc::u64 before = osc::sim::transport_cycles_refused();
    b->attach_to_transport(a, reg, lua.L);
    c->attach_to_transport(b, reg, lua.L);

    CHECK(a->cargo_ids().size() == 1);
    CHECK(b->cargo_ids().size() == 1);
    CHECK(b->transport_id() == a->entity_id());
    CHECK(c->transport_id() == b->entity_id());
    CHECK(osc::sim::transport_cycles_refused() == before);
}

TEST_CASE("a transitive cycle is refused") {
    LuaGuard lua;
    EntityRegistry reg;
    auto* a = make_transport(reg, 0.0f);
    auto* b = make_transport(reg, 10.0f);
    auto* c = make_transport(reg, 20.0f);

    b->attach_to_transport(a, reg, lua.L);
    c->attach_to_transport(b, reg, lua.L);

    // Round over three it is refused as well.
    const osc::u64 before = osc::sim::transport_cycles_refused();
    a->attach_to_transport(c, reg, lua.L);

    CHECK(c->cargo_ids().empty());
    CHECK(a->transport_id() == 0);
    CHECK(osc::sim::transport_cycles_refused() - before == 1);
}

// And before that: a transport is of class 10, for which there is no place at all, as in
// retail. FAF's AI hands over all units of a platoon, its transports too.
TEST_CASE("a transport is not cargo: class 10 is refused a slot") {
    LuaGuard lua;
    EntityRegistry reg;

    // With real places.
    osc::sim::BoneData bones;
    bones.bones.resize(3);
    bones.bones[0].name = "Root";
    bones.bones[1].name = "Attachpoint01";
    bones.bones[2].name = "Attachpoint02";
    bones.name_to_index = {
        {"root", 0}, {"attachpoint01", 1}, {"attachpoint02", 2}};

    auto* carrier = make_transport(reg, 0.0f);
    carrier->set_bone_data(&bones);
    REQUIRE(carrier->has_attach_point_bones());

    // An ordinary unit has one.
    auto* passenger = make_transport(reg, 10.0f);
    passenger->set_transport_class(1);
    osc::sim::Unit::TransportSlot slot;
    CHECK(passenger->find_transport_slot(*carrier, reg, slot));

    // A transport has none, and it does not get as far as the search for circles.
    auto* chinook = make_transport(reg, 20.0f);
    chinook->set_transport_class(10);
    const osc::u64 before = osc::sim::transport_cycles_refused();
    osc::sim::Unit::TransportSlot none;
    CHECK_FALSE(chinook->find_transport_slot(*carrier, reg, none));

    // Nor for itself.
    CHECK_FALSE(chinook->find_transport_slot(*chinook, reg, none));
    CHECK(osc::sim::transport_cycles_refused() - before == 0);
}

TEST_CASE("re-attaching leaves the previous transport's cargo list") {
    LuaGuard lua;
    EntityRegistry reg;
    auto* a = make_transport(reg, 0.0f);
    auto* b = make_transport(reg, 10.0f);
    auto* cargo = make_transport(reg, 20.0f);

    cargo->attach_to_transport(a, reg, lua.L);
    cargo->attach_to_transport(b, reg, lua.L);

    // Nobody is in two at once.
    CHECK(a->cargo_ids().empty());
    CHECK(b->cargo_ids().size() == 1);
    CHECK(cargo->transport_id() == b->entity_id());
}

// Two plans of a script, one transport: the alarm of FAF's base takes the order to load from
// it, the thread that watches the load gives it again, and who had got to the first order stays
// there. The original has no end to that either (exe 0x0060683a to 0x0060685d). The log says
// who took the order, to tell it from a fault of ours.
TEST_CASE("the log says who took the order that a passenger still stands at") {
    using osc::sim::CommandType;
    using osc::sim::UnitCommand;
    LuaGuard lua;
    osc::sim::SimState sim(lua.L, nullptr);
    const auto make = [&](bool transport, osc::f32 x) {
        auto u = std::make_unique<Unit>();
        u->set_army(0);
        u->set_position({x, 0, 0});
        u->set_max_health(100);
        u->set_health(100);
        if (transport) {
            u->set_motion_type("RULEUMT_Air");
            u->add_command_cap("RULEUCC_Transport");
            u->snapshot_command_caps();
            u->set_layer("Air");
        } else {
            u->set_max_speed(1);
        }
        u->add_command_cap("RULEUCC_CallTransport");
        return static_cast<Unit*>(sim.entity_registry().find(sim.entity_registry().register_entity(std::move(u))));
    };
    auto *ship = make(true, 0), *other = make(true, 50), *here = make(false, 5), *late = make(false, 9);
    const auto load = [&](const Unit& transport, const std::vector<osc::u32>& units) {
        UnitCommand cmd{};
        cmd.type = CommandType::TransportLoad;
        cmd.target_id = transport.entity_id();
        sim.route_command(units, cmd, false);
    };
    const auto take = [&](const Unit& transport) {
        UnitCommand clear{};
        clear.type = CommandType::Stop;
        clear.only_clears = true;
        clear.source = "IssueClearCommands";
        sim.route_command({transport.entity_id()}, clear, false);
    };
    load(*other, {late->entity_id()});
    take(*other);
    load(*ship, {here->entity_id(), late->entity_id()});
    REQUIRE(ship->command_queue().size() == 1);
    REQUIRE(here->command_queue().size() == 1);
    REQUIRE(late->command_queue().size() == 2);
    const osc::test::LogLines log(spdlog::level::debug);
    for (int i = 0; i < 60; ++i) sim.tick();
    CHECK(log.naming("waits for #" + std::to_string(late->entity_id()), "is to board #" + std::to_string(other->entity_id()) + " first") == 1);

    take(*ship);
    load(*ship, {here->entity_id(), late->entity_id()});
    for (int i = 0; i < 60; ++i) sim.tick();
    CHECK(here->command_queue().size() == 2);
    CHECK(log.naming("waits for #" + std::to_string(here->entity_id()), "that IssueClearCommands took from it") == 1);
}
