// The digest tells two games apart that differ in what will happen next.
#include <catch2/catch_test_macros.hpp>

#include "core/game_profile.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/decoy.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"

#include <memory>

using namespace osc;
using namespace osc::sim;

namespace {
struct Game {
    SimState sim{nullptr, nullptr};
    Unit* unit;
    Game() {
        sim.add_army("ARMY_1", "ARMY_1");
        sim.add_army("ARMY_2", "ARMY_2");
        auto made = std::make_unique<Unit>();
        made->set_army(0);
        made->set_layer("Land");
        made->set_position({10, 0, 10});
        const u32 id = sim.entity_registry().register_entity(std::move(made));
        unit = static_cast<Unit*>(sim.entity_registry().find(id));
    }
    u64 digest() { return sim.compute_sync_digest().aggregate(); }
};
} // namespace

TEST_CASE("the digest knows when a site was last worked on", "[digest]") {
    Game a, b;
    for (Game* game : {&a, &b}) game->unit->set_is_being_built(true);
    REQUIRE(a.digest() == b.digest());
    a.unit->worked_on(5);
    CHECK(a.digest() != b.digest());
}

TEST_CASE("the digest knows who came into the cells of the grid first", "[digest]") {
    struct Guard {
        GameProfile was = game_profile();
        ~Guard() { set_game_profile(was); }
    } guard;
    for (const auto profile : {GameProfile::VanillaExe, GameProfile::FafExe}) {
        set_game_profile(profile);
        Game a, b;
        Unit* others[2];
        int i = 0;
        for (Game* game : {&a, &b}) {
            auto made = std::make_unique<Unit>();
            made->set_army(1);
            made->set_layer("Land");
            made->set_position({11, 0, 10});
            auto& registry = game->sim.entity_registry();
            others[i++] = static_cast<Unit*>(registry.find(registry.register_entity(std::move(made))));
        }
        REQUIRE(a.digest() == b.digest());
        const CollisionShape body{CollisionShapeType::BOX, 0, .5f, 0, .5f, .5f, .5f};
        a.unit->set_collision_shape(body);
        others[0]->set_collision_shape(body);
        others[1]->set_collision_shape(body);
        b.unit->set_collision_shape(body);
        // Of these two a shot of vanilla's takes the one that came last, FAF's the nearer.
        CHECK((a.digest() == b.digest()) == (profile == GameProfile::FafExe));
    }
}

TEST_CASE("the digest knows whose false blip it is and what each army knows of it", "[digest]") {
    Game a, b;
    Decoy* decoys[2];
    int i = 0;
    for (Game* game : {&a, &b}) {
        const u32 id = game->sim.entity_registry().register_entity(
            std::make_unique<Decoy>(*game->unit, Vector3{5, 0, 5}));
        decoys[i++] = static_cast<Decoy*>(game->sim.entity_registry().find(id));
    }
    REQUIRE(a.digest() == b.digest());
    decoys[0]->set_recon(1, 1);
    CHECK(a.digest() != b.digest());
    decoys[1]->set_recon(1, 1);
    CHECK(a.digest() == b.digest());
}

TEST_CASE("the digest knows that an order has lost its blip", "[digest]") {
    Game a, b;
    UnitCommand order;
    order.type = CommandType::Attack;
    order.target_id = order.blip = 7;
    order.blip_lost = true; // it ends when its turn comes, and a new blip does not bring it back
    a.unit->push_command(order, false);
    order.blip_lost = false;
    b.unit->push_command(order, false);
    REQUIRE(a.unit->command_queue().size() == 1);
    REQUIRE(b.unit->command_queue().size() == 1);
    CHECK(a.digest() != b.digest());
}

TEST_CASE("the digest knows how far a launch has come", "[digest]") {
    Game a, b;
    const auto launch = [](Game& game) {
        UnitCommand order;
        order.type = CommandType::Tactical;
        order.target_pos = {30, 0, 10};
        SimContext ctx{game.sim.entity_registry(), nullptr, nullptr, nullptr, nullptr, nullptr, &game.sim};
        return game.unit->launch(order, 0.1, ctx);
    };
    for (Game* game : {&a, &b}) {
        auto silo = std::make_unique<Weapon>();
        silo->counted_projectile = true;
        silo->max_range = 100;
        game->unit->add_weapon(std::move(silo));
        game->unit->give_tactical_silo_ammo(1);
        game->unit->set_busy(true);
        REQUIRE(launch(*game)); // it waits until its unit has time
    }
    REQUIRE(a.digest() == b.digest());
    auto& registry = a.sim.entity_registry();
    registry.set_current_tick(5); // and one of them looks again later
    REQUIRE(launch(a));
    registry.set_current_tick(0);
    CHECK(a.digest() != b.digest());
}

TEST_CASE("the digest does not tell who watches", "[digest]") {
    // Scripts of both games start a thread for the watched army alone, to show or to say something.
    lua::LuaState watched, unwatched;
    SimState a(watched.raw(), nullptr), b(unwatched.raw(), nullptr);
    lua::register_moho_bindings(watched, a);
    lua::register_sim_bindings(watched, a);
    lua::register_moho_bindings(unwatched, b);
    lua::register_sim_bindings(unwatched, b);
    REQUIRE(watched.do_string("ForkThread(function() end)").ok());
    a.tick();
    b.tick();
    REQUIRE(a.thread_manager().total_forked() == b.thread_manager().total_forked() + 1);
    CHECK(a.compute_sync_digest().clock_rng_ids == b.compute_sync_digest().clock_rng_ids);
}
