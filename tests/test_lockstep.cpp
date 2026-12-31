// Two simulations in one program that go on together: they agree to the last bit, wait when the
// other's frame is missing, and notice when they differ. Without a network and without the
// game.

#include <catch2/catch_test_macros.hpp>

#include "sim/army_brain.hpp"
#include "sim/lockstep_session.hpp"
#include "sim/manipulator.hpp"
#include "sim/net_transport.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"

extern "C" {
#include <lua.h>
}

#include <algorithm>
#include <memory>
#include <vector>

using osc::sim::CommandType;
using osc::sim::LockstepSession;
using osc::sim::LoopbackHub;
using osc::sim::LoopbackTransport;
using osc::sim::SimState;
using osc::sim::Unit;
using osc::sim::UnitCommand;

namespace {

struct LuaGuard {
    lua_State* L = lua_open();
    ~LuaGuard() { lua_close(L); }
};

osc::u32 spawn_mover(SimState& sim, osc::f32 speed) {
    if (sim.army_count() == 0) sim.add_army("ARMY_1", "ARMY_1");
    auto u = std::make_unique<Unit>();
    u->set_army(0);
    u->set_max_speed(speed);
    u->set_motion_type("RULEUMT_Land");
    u->set_position({0.0f, 0.0f, 0.0f});
    return sim.entity_registry().register_entity(std::move(u));
}

UnitCommand move_to(osc::f32 x, osc::f32 z) {
    UnitCommand c;
    c.type = CommandType::Move;
    c.target_pos = {x, 0.0f, z};
    return c;
}

} // namespace

TEST_CASE("Two lockstep peers stay in sync over a transport", "[lockstep]") {
    LuaGuard ga, gb;
    SimState a(ga.L, nullptr);
    SimState b(gb.L, nullptr);
    osc::u32 ida = spawn_mover(a, 5.0f);
    osc::u32 idb = spawn_mover(b, 5.0f);
    REQUIRE(ida == idb);

    LoopbackHub hub;
    LoopbackTransport ta(hub, hub.add_endpoint());
    LoopbackTransport tb(hub, hub.add_endpoint());
    LockstepSession sa(a, ta, 0, {0, 1});
    LockstepSession sb(b, tb, 1, {0, 1});

    for (int round = 0; round < 30; ++round) {
        if (round == 0) sa.submit_local({ida}, move_to(500.0f, 0.0f), true);
        sa.send_frame();
        sb.send_frame();
        sa.receive_and_advance();
        sb.receive_and_advance();

        CHECK(a.tick_count() == b.tick_count());
        CHECK(a.compute_sync_checksum() == b.compute_sync_checksum());
    }

    CHECK(a.tick_count() == 30);
    CHECK_FALSE(sa.desynced());
    CHECK_FALSE(sb.desynced());
    // An order at A has its effect at B.
    auto* ub = static_cast<Unit*>(b.entity_registry().find(idb));
    CHECK(ub->position().x > 0.0f);
}

TEST_CASE("A peer stalls until every participant confirms the frame", "[lockstep]") {
    LuaGuard ga, gb;
    SimState a(ga.L, nullptr);
    SimState b(gb.L, nullptr);
    spawn_mover(a, 5.0f);
    spawn_mover(b, 5.0f);

    LoopbackHub hub;
    LoopbackTransport ta(hub, hub.add_endpoint());
    LoopbackTransport tb(hub, hub.add_endpoint());
    LockstepSession sa(a, ta, 0, {0, 1});
    LockstepSession sb(b, tb, 1, {0, 1});

    // B has sent nothing yet.
    sa.send_frame();
    sa.receive_and_advance();
    CHECK(a.tick_count() == 0); // stalled — waiting for peer 1

    // Now it has.
    sb.send_frame();
    sa.receive_and_advance();
    CHECK(a.tick_count() == 1);
}

TEST_CASE("lockstep transports formation metadata without sharing pointers", "[lockstep][formation]") {
    LuaGuard ga, gb;
    SimState a(ga.L, nullptr), b(gb.L, nullptr);
    const auto id = spawn_mover(a, 5);
    REQUIRE(spawn_mover(b, 5) == id);
    const auto id2 = spawn_mover(a, 5);
    REQUIRE(spawn_mover(b, 5) == id2);
    LoopbackHub hub;
    LoopbackTransport ta(hub, hub.add_endpoint()), tb(hub, hub.add_endpoint());
    LockstepSession sa(a, ta, 0, {0,1}), sb(b, tb, 1, {0,1});
    auto command = move_to(500, 0);
    command.formation_name = "AttackFormation";
    command.formation_heading = 123.5f;
    command.command_id = 720;
    sa.submit_local({id,id2}, command, true);
    sa.send_frame(); sb.send_frame();
    sa.receive_and_advance(); sb.receive_and_advance();
    auto *ua = static_cast<Unit*>(a.entity_registry().find(id));
    auto *ub = static_cast<Unit*>(b.entity_registry().find(id));
    REQUIRE_FALSE(ua->command_queue().empty());
    REQUIRE_FALSE(ub->command_queue().empty());
    const auto &ca = ua->command_queue().front(), &cb = ub->command_queue().front();
    CHECK(cb.formation_name == command.formation_name);
    CHECK(cb.formation_heading == command.formation_heading);
    REQUIRE(ca.formation);
    REQUIRE(cb.formation);
    CHECK(ca.formation != cb.formation);
    CHECK(a.compute_sync_checksum() == b.compute_sync_checksum());
}

TEST_CASE("lockstep rejects the old unversioned frame layout", "[lockstep]") {
    LuaGuard g;
    SimState sim(g.L, nullptr);
    LoopbackHub hub;
    LoopbackTransport old(hub, hub.add_endpoint()), current(hub, hub.add_endpoint());
    LockstepSession session(sim, current, 1, {0,1});
    old.broadcast(std::vector<osc::u8>(24, 0));
    session.receive_and_advance();
    CHECK(session.desynced());
    CHECK(sim.tick_count() == 0);
}

TEST_CASE("Exchanged checksums flag a desync", "[lockstep]") {
    LuaGuard ga, gb;
    SimState a(ga.L, nullptr);
    SimState b(gb.L, nullptr);
    spawn_mover(a, 5.0f);
    spawn_mover(b, 5.0f);
    // A has a unit more.
    spawn_mover(a, 5.0f);

    LoopbackHub hub;
    LoopbackTransport ta(hub, hub.add_endpoint());
    LoopbackTransport tb(hub, hub.add_endpoint());
    LockstepSession sa(a, ta, 0, {0, 1});
    LockstepSession sb(b, tb, 1, {0, 1});

    for (int round = 0; round < 4; ++round) {
        sa.send_frame();
        sb.send_frame();
        sa.receive_and_advance();
        sb.receive_and_advance();
    }

    CHECK(a.compute_sync_checksum() != b.compute_sync_checksum());
    CHECK((sa.desynced() || sb.desynced())); // divergence detected in-protocol
}

TEST_CASE("LockstepSession times out a silent peer", "[lockstep][drop]") {
    LoopbackHub hub;
    LuaGuard ga, gb;
    SimState a(ga.L, nullptr), b(gb.L, nullptr);
    LoopbackTransport ta(hub, hub.add_endpoint());
    LoopbackTransport tb(hub, hub.add_endpoint());
    LockstepSession sa(a, ta, 0, {0, 1});
    LockstepSession sb(b, tb, 1, {0, 1});
    sa.set_drop_timeout(5);

    // A few that go well.
    for (int r = 0; r < 3; ++r) {
        sa.send_frame();
        sb.send_frame();
        sa.receive_and_advance();
        sb.receive_and_advance();
    }
    REQUIRE(sa.take_dropped().empty());

    // B says nothing any more, and after about 5 rounds A goes on without it.
    bool dropped = false;
    for (int r = 0; r < 30 && !dropped; ++r) {
        sa.send_frame();
        sa.receive_and_advance();
        auto d = sa.take_dropped();
        if (std::find(d.begin(), d.end(), 1u) != d.end()) dropped = true;
    }
    REQUIRE(dropped);
    REQUIRE(sa.has_dropped(1));

    // It does.
    osc::u32 before = a.tick_count();
    sa.send_frame();
    sa.receive_and_advance();
    REQUIRE(a.tick_count() > before);

    // And what still comes from B does not bring it back.
    sb.send_frame(); // B (already dropped by A) emits one more frame
    osc::u32 t2 = a.tick_count();
    sa.send_frame();
    sa.receive_and_advance();
    REQUIRE(a.tick_count() > t2); // A ignored B's late frame and kept advancing
    REQUIRE(sa.has_dropped(1));
}

TEST_CASE("LockstepSession: a peer whose match never started times out as well", "[lockstep][drop]") {
    LoopbackHub hub;
    LuaGuard ga;
    SimState a(ga.L, nullptr);
    LoopbackTransport ta(hub, hub.add_endpoint());
    LoopbackTransport tb(hub, hub.add_endpoint()); // nobody plays there
    LockstepSession sa(a, ta, 0, {0, 1});
    sa.set_drop_timeout(5);
    sa.set_first_frame_timeout(40);

    const auto rounds = [&](int n) {
        for (int r = 0; r < n; ++r) {
            sa.send_frame();
            sa.receive_and_advance();
        }
    };
    rounds(30); // it may still be loading
    CHECK_FALSE(sa.has_dropped(1));
    CHECK(a.tick_count() == 0);
    rounds(20);
    CHECK(sa.has_dropped(1));
    CHECK(sa.take_dropped() == std::vector<osc::u32>{1});
    CHECK(a.tick_count() > 0);
}

TEST_CASE("lockstep: an order that is given another target, or taken out, is so for both",
          "[lockstep]") {
    LuaGuard ga, gb;
    SimState a(ga.L, nullptr), b(gb.L, nullptr);
    const std::vector<osc::u32> ids{spawn_mover(a, 5), spawn_mover(a, 5)};
    for (const osc::u32 id : ids) REQUIRE(spawn_mover(b, 5) == id);
    LoopbackHub hub;
    LoopbackTransport ta(hub, hub.add_endpoint()), tb(hub, hub.add_endpoint());
    LockstepSession sa(a, ta, 0, {0, 1}), sb(b, tb, 1, {0, 1});
    a.set_network_sink([&](const osc::sim::SimInput& input) {
        const auto& order = std::get<osc::sim::SimInput::Order>(input.what);
        sa.submit_local(input.unit_ids, order.command, order.clear_existing, order.count);
    });
    const auto play = [&](int rounds) {
        for (int i = 0; i < rounds; ++i) {
            sa.send_frame();
            sb.send_frame();
            sa.receive_and_advance();
            sb.receive_and_advance();
            REQUIRE(a.compute_sync_checksum() == b.compute_sync_checksum());
        }
    };
    const auto say = [&](const UnitCommand& c, bool clear) {
        a.send_input({.unit_ids = ids, .what = osc::sim::SimInput::Order{c, clear}});
    };
    const auto queue = [&](SimState& sim, osc::u32 id) -> const auto& {
        return static_cast<Unit*>(sim.entity_registry().find(id))->command_queue();
    };
    say(move_to(500, 0), true);
    say(move_to(500, 500), false);
    play(5);
    REQUIRE(queue(b, ids[0]).size() == 2);
    const osc::u64 first = queue(b, ids[0])[0].made, second = queue(b, ids[0])[1].made;
    const osc::f32 went = b.entity_registry().find(ids[0])->position().z;

    auto to = move_to(0, 400);
    to.type = CommandType::SetTarget;
    to.command_id = static_cast<osc::u32>(first);
    say(to, false);
    CHECK(queue(a, ids[0])[0].target_pos.x == 500); // not before it is so for everybody
    play(20);
    for (auto* sim : {&a, &b})
        for (const osc::u32 id : ids) {
            const auto& q = queue(*sim, id);
            REQUIRE(q.size() == 2);
            CHECK(q[0].made == first);
            CHECK(q[0].target_pos.x == 0);
            CHECK(q[0].target_pos.z == 400);
            CHECK(sim->entity_registry().find(id)->position().z > went + 1);
        }

    UnitCommand out;
    out.type = CommandType::Withdraw;
    out.command_id = static_cast<osc::u32>(first);
    say(out, false);
    play(2);
    for (auto* sim : {&a, &b})
        for (const osc::u32 id : ids) {
            REQUIRE(queue(*sim, id).size() == 1);
            CHECK(queue(*sim, id)[0].made == second);
        }
    CHECK_FALSE(sa.desynced());
    CHECK_FALSE(sb.desynced());
}
