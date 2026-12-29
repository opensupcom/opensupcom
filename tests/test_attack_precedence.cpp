#include <catch2/catch_test_macros.hpp>
#include "sim/entity_registry.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/manipulator.hpp"
#include "sim/weapon.hpp"
#include "any_target.hpp"

#include <memory>

TEST_CASE("an eligible ordered target preempts an automatic lock for the lifetime of the order",
          "[combat][attack-precedence]") {
    using namespace osc;
    for (const char* layer : {"Land", "Water", "Air"}) {
        DYNAMIC_SECTION(layer) {
            sim::EntityRegistry registry;
            auto spawn = [&](int army, float z) {
                auto p = std::make_unique<sim::Unit>();
                auto* u = p.get();
                u->set_army(army); u->set_layer(layer);
                u->set_position({100, 0, z});
                u->set_health(100); u->set_max_health(100);
                registry.register_entity(std::move(p));
                return u;
            };
            auto* owner = spawn(0, 100);
            auto* near = spawn(1, 105);
            auto* ordered = spawn(1, 120);
            auto* replacement = spawn(1, 125);
            REQUIRE(registry.count() == 4);
            auto weapon = std::make_unique<sim::Weapon>();
            auto& gun = *weapon;
            owner->add_weapon(std::move(weapon));
            gun.max_range = 30; gun.damage = 1;
            const std::unique_ptr<lua_State, decltype(&lua_close)> state(
                lua_open(), &lua_close);
            lua_State* L = state.get();
            takes_any_unit(gun, L);
            sim::SimContext ctx{registry, L, nullptr, nullptr, nullptr, nullptr, nullptr};
            auto tick = [&] { gun.update(0.1, *owner, registry, L); };
            tick();
            REQUIRE(gun.target_entity_id == near->entity_id());
            auto attack = [&](sim::Unit* target) {
                sim::UnitCommand cmd;
                cmd.type = sim::CommandType::Attack;
                cmd.target_id = target->entity_id();
                owner->push_command(cmd, true);
                // The weapons have it when the unit has closed in (exe 0x005fa4fe).
                REQUIRE(owner->attack(cmd.target_id, {}, nullptr, 0.1, ctx));
            };
            attack(ordered);
            for (int i=0; i<20; ++i) {
                tick();
                CHECK(gun.target_entity_id == ordered->entity_id());
            }
            attack(replacement);
            tick();
            CHECK(gun.target_entity_id == replacement->entity_id());
            // A weapon that cannot hit the ordered target does not fire at it, but may take
            // another one.
            replacement->set_position({100, 0, 300});
            tick();
            CHECK(gun.target_entity_id == near->entity_id());
            // It goes back to the order as soon as it can.
            replacement->set_position({100, 0, 125});
            tick();
            CHECK(gun.target_entity_id == replacement->entity_id());
            sim::UnitCommand move;
            move.type = sim::CommandType::Move;
            move.target_id = ordered->entity_id(); // irrelevant to Move
            owner->push_command(move, true);
            tick();
            CHECK(gun.target_entity_id == near->entity_id());
            attack(replacement);
            tick();
            CHECK(gun.target_entity_id == replacement->entity_id());
            replacement->mark_destroyed();
            tick();
            CHECK(gun.target_entity_id == near->entity_id());
            owner->push_command(move, true);
            tick();
            CHECK(gun.target_entity_id == near->entity_id());
        }
    }
}
