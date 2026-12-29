#include <catch2/catch_test_macros.hpp>

#include "registered_entity.hpp"
#include "sim/aa_stats.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "sim/entity.hpp"
#include "sim/sim_state.hpp"
#include "sim/weapon.hpp"
#include <cmath>
#include <catch2/catch_approx.hpp>

extern "C" {
#include <lua.h>
}

TEST_CASE("engagement health observes delayed loss and Kill before removal",
          "[combat][census][engagement]") {
    osc::sim::EntityRegistry registry;
    auto owned = std::make_unique<osc::sim::Entity>();
    owned->set_health(100);
    const auto id = registry.register_entity(std::move(owned));
    auto* target = registry.find(id);
    auto& stats = osc::sim::AaStats::instance();
    stats.reset();
    stats.begin_engagement(id, 10, target->health());
    // A loss of health counts, whoever has caused it.
    target->set_health(80);
    target->set_health(85);
    target->set_health(75);
    osc::sim::Entity foreign;
    foreign.set_health(500);
    foreign.set_health(0);
    target->set_health(-100); // Effective loss 75, not nominal overkill 175.
    registry.set_current_tick(25);
    REQUIRE(target->mark_killed());
    registry.set_current_tick(30);
    CHECK_FALSE(target->mark_killed());
    target->set_health(999); // Post-mortem writes cannot inflate the ledger.
    registry.set_current_tick(40);
    registry.unregister_entity(id);
    const auto e = stats.end_engagement(50);
    CHECK(e.initial_hp == 100);
    CHECK(e.final_hp == 0);
    CHECK(e.hp_lost == 105);
    CHECK(e.hp_gained == 5);
    CHECK(e.loss_writes == 3);
    CHECK(e.killed);
    CHECK(e.kill_tick - e.start_tick == 15);
    CHECK(e.removed);
    CHECK(e.removal_tick == 40);
    CHECK(e.end_tick == 50);
    CHECK(e.final_hp == Catch::Approx(e.initial_hp + e.hp_gained - e.hp_lost));
    stats.reset();
}

TEST_CASE("engagement removal and zero HP alone are not a kill",
          "[combat][census][engagement]") {
    osc::sim::EntityRegistry registry;
    auto& stats = osc::sim::AaStats::instance();
    stats.reset();
    for (bool remove : {false, true}) {
        auto owned = std::make_unique<osc::sim::Entity>();
        owned->set_health(10);
        const auto id = registry.register_entity(std::move(owned));
        stats.begin_engagement(id, 100, 10);
        registry.find(id)->set_health(0);
        registry.set_current_tick(105);
        if (remove) registry.unregister_entity(id);
        const auto e = stats.end_engagement(110);
        CHECK_FALSE(e.killed);
        CHECK(e.removed == remove);
        CHECK(e.hp_lost == 10);
        CHECK(e.end_tick - e.start_tick == 10);
    }
    stats.reset();
    // Nothing is counted when nobody watches.
    stats.observe_target_health(1, 999, 0);
    CHECK(stats.end_engagement(200).hp_lost == 0);
}

TEST_CASE("engagement observation does not enter the sim digest",
          "[combat][census][engagement][determinism]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    auto owned = std::make_unique<osc::sim::Entity>();
    owned->set_health(100);
    const auto id = sim.entity_registry().register_entity(std::move(owned));
    auto* target = sim.entity_registry().find(id);
    auto& stats = osc::sim::AaStats::instance();
    stats.reset();
    const auto initial = sim.compute_sync_digest().aggregate();
    target->set_health(70);
    const auto unwatched = sim.compute_sync_digest().aggregate();
    CHECK(unwatched != initial); // This digest actually covers target health.
    target->set_health(100);
    REQUIRE(sim.compute_sync_digest().aggregate() == initial);
    stats.begin_engagement(id, 0, 100);
    CHECK(sim.compute_sync_digest().aggregate() == initial);
    target->set_health(70);
    CHECK(sim.compute_sync_digest().aggregate() == unwatched);
    CHECK(stats.end_engagement(1).hp_lost == 30);
    CHECK(sim.compute_sync_digest().aggregate() == unwatched);
    stats.reset();
}

TEST_CASE("moving-target intercept uses the initialized retail angle constant",
          "[combat][lead]") {
    // By the formula itself (Moho 0x1021ad40, FAF 0x006312b0), with the angle PI/2 - dot, for a
    // target that crosses, comes, goes and moves at an angle.
    const osc::Vector3 from{0, 0, 0}, target{30, 0, 0};
    for (const osc::Vector3 velocity : {osc::Vector3{0, 0, 4}, {4, 0, 0},
                                      {-4, 0, 0}, {2, 0, 3}}) {
        const auto aim = osc::sim::lead_intercept_closed_form(from, target, velocity, 20);
        const double v2 = velocity.x*velocity.x + velocity.z*velocity.z;
        const double flight_time = ((aim.x-target.x)*velocity.x +
                                    (aim.z-target.z)*velocity.z) / v2;
        REQUIRE(flight_time > 0);
        CHECK(std::abs(aim.x - target.x - velocity.x*flight_time) < 1e-5);
        CHECK(std::abs(aim.z - target.z - velocity.z*flight_time) < 1e-5);
        const double angle = static_cast<float>(4*std::atan(1.0))*0.5 +
                             velocity.x/std::sqrt(v2);
        const double sine = angle*(1 - 0.16605*angle*angle +
                                   0.00761*std::pow(angle, 4));
        const double b = sine * 30 * std::sqrt(v2);
        // What is left over, by the square of the distance.
        CHECK(std::abs(((v2-400)*flight_time*flight_time -
                        2*b*flight_time + 900)/900) < 1e-5);
    }
}

TEST_CASE("a weapon whose blueprint states no speed aims at the target itself",
          "[combat][lead]") {
    // Without a MuzzleVelocity it is 0 (exe 0x005260a2, FAF 0x0051f5a2), and then a target is
    // not led. Most beams have none.
    const osc::sim::Weapon beam;
    const osc::Vector3 from{0, 5, 0};
    for (const osc::Vector3 target : {osc::Vector3{30, 0, 0}, {4, 12, 7}, {-20, 25, 3}})
        for (const osc::Vector3 velocity : {osc::Vector3{3, 0, 1}, {-14, -3, 2}, {2, 9, -11}, {0.5f, 0, -0.2f}}) {
            const auto aim = osc::sim::lead_intercept_closed_form(from, target, velocity,
                                                                  beam.muzzle_velocity);
            CHECK(aim.x == target.x);
            CHECK(aim.y == target.y);
            CHECK(aim.z == target.z);
            // The same at a speed is led.
            const auto led = osc::sim::lead_intercept_closed_form(from, target, velocity, 25);
            CHECK((led.x - target.x) * velocity.x + (led.y - target.y) * velocity.y +
                      (led.z - target.z) * velocity.z > 0);
        }
}

TEST_CASE("a ballistic lead meets the shell a settled barrel fires",
          "[combat][lead]") {
    // A shell leaves (0,0,0) at 14 along a barrel raised by `loft` and is back on the ground
    // after `flight`. A target that will be right there by then has to be led to that very
    // spot, on the low arc and on the high one, near the gun's full range (45 degrees) as well.
    // Not steeper: at 70 the search stops too early, in retail too.
    for (const double loft : {20., 44., 46., 55.}) {
        const double rise = std::sin(loft * 3.14159265 / 180) * 14;
        const double along = std::cos(loft * 3.14159265 / 180) * 14;
        const double flight = 2 * rise / 4.9;
        const osc::Vector3 forward{static_cast<float>(along / 14),
                                   static_cast<float>(rise / 14), 0};
        for (const osc::Vector3 v : {osc::Vector3{0, 0, 3.2f}, {2.2f, 0, 2.2f},
                                     {-3.2f, 0, 0}}) {
            const osc::Vector3 now{
                static_cast<float>(along * flight - v.x * flight), 0,
                static_cast<float>(-v.z * flight)};
            const auto aim = osc::sim::lead_intercept_ballistic(
                {0, 0, 0}, forward, now, v, 14);
            // It stops when the time moves by less than a tenth of a second.
            const double speed = std::hypot(v.x, v.z);
            CAPTURE(loft, v.x, v.z, flight, aim.x, aim.z);
            CHECK(std::hypot(aim.x - along * flight, aim.z) < speed * .2);
        }
    }
}

TEST_CASE("combat census separates contact, damage and unresolved shots",
          "[combat][census]") {
    auto& stats = osc::sim::AaStats::instance();
    stats.reset();
    auto shot = [&](osc::u32 id) {
        stats.record_shot(id, "shooter", "gun", 3, 15, 0,
                          {}, {}, 30, {}, {}, "target", false);
    };
    shot(1); // Contact alone is not damage, even if Damage() was called.
    stats.record_impact(1, true, 0);
    stats.begin_impact_scope(1);
    stats.record_damage_credit(1);
    stats.record_health_loss(100, 100);
    stats.end_impact_scope();
    stats.finalize(1);
    shot(2); // Splash may damage without a direct contact.
    stats.record_impact(2, false, 1);
    stats.begin_impact_scope(2);
    stats.record_health_loss(100, 90);
    stats.record_health_loss(90, 80); // Multiple victims/writes count once.
    stats.end_impact_scope();
    stats.finalize(2);
    shot(3); // An uncredited terminal miss.
    stats.record_impact(3, false, 1);
    stats.record_health_loss(100, 0); // Outside OnImpact: not this projectile.
    stats.finalize(3);
    stats.finalize(3); // Retirement is idempotent.
    shot(4); // Still flying: never silently added to misses.
    const auto& counts = stats.combat_counts();
    CHECK(counts.launched == 4);
    CHECK(counts.resolved == 3);
    CHECK(counts.health_loss == 1);
    CHECK(counts.contact_without_health_loss == 1);
    CHECK(counts.no_contact_or_health_loss == 1);
    CHECK(counts.resolved == counts.health_loss +
          counts.contact_without_health_loss + counts.no_contact_or_health_loss);
    stats.reset();
}

TEST_CASE("combat census observes real health bindings without changing health",
          "[combat][census][lua]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::lua::register_moho_bindings(lua, sim);
    auto& entity = osc::test::registered<osc::sim::Entity>(sim);
    entity.set_max_health(100); // a binding gives no more than that
    entity.set_health(100);
    lua_newtable(lua.raw());
    lua_pushstring(lua.raw(), "_c_object");
    lua_pushlightuserdata(lua.raw(), &entity);
    lua_rawset(lua.raw(), -3);
    lua_setglobal(lua.raw(), "target");
    auto& stats = osc::sim::AaStats::instance();
    stats.set_enabled();
    stats.reset();
    for (osc::u32 id : {1u, 2u}) {
        stats.record_shot(id, "shooter", "gun", 3, 15, 0,
                          {}, {}, 30, {}, {}, "target", false);
        stats.begin_impact_scope(id);
        REQUIRE(lua.do_string(id == 1
            ? "moho.entity_methods.AdjustHealth(target, target, -10)"
            : "moho.entity_methods.SetHealth(target, target, 80)"));
        stats.end_impact_scope();
        stats.finalize(id);
    }
    CHECK(entity.health() == 80);
    CHECK(stats.combat_counts().health_loss == 2);
    stats.reset();
}
