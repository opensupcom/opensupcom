// What a right click on a thing is, for whom (exe 0x008247a0).

#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "sim/manipulator.hpp"
#include "sim/projectile.hpp"
#include "sim/prop.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"
#include "ui/command_mode.hpp"

#include <memory>

namespace {

using namespace osc;
enum Army { Mine, Ally, Enemy, Neutral };

struct World {
    lua::LuaState lua;
    sim::SimState sim{lua.raw(), nullptr};

    World() {
        for (const char* name : {"ARMY_1", "ARMY_2", "ARMY_3", "ARMY_4"}) sim.add_army(name, name);
        sim.set_alliance(Mine, Ally, sim::Alliance::Ally);
        sim.set_alliance(Mine, Enemy, sim::Alliance::Enemy);
        sim.set_alliance(Mine, Neutral, sim::Alliance::Neutral);
    }
    sim::Unit& unit(int army, std::initializer_list<const char*> caps = {},
                    std::initializer_list<const char*> categories = {"RECLAIMABLE"}, bool mobile = true) {
        auto u = std::make_unique<sim::Unit>();
        u->set_army(army);
        u->set_position({static_cast<f32>(10 * ++count_), 0, 0});
        u->set_motion_type(mobile ? "RULEUMT_Land" : "RULEUMT_None");
        u->set_max_health(100);
        u->set_health(100);
        for (const char* cap : caps) u->add_command_cap(std::string("RULEUCC_") + cap);
        for (const char* category : categories) u->add_category(category);
        const u32 id = sim.entity_registry().register_entity(std::move(u));
        return static_cast<sim::Unit&>(*sim.entity_registry().find(id));
    }
    sim::Unit& tank(int army, uint8_t shoots_at = 0xFF, f32 range = 5, bool mobile = true) {
        auto& u = unit(army, {"Move", "Attack", "Guard"}, {"RECLAIMABLE"}, mobile);
        auto w = std::make_unique<sim::Weapon>();
        w->fire_target_layer_caps = shoots_at;
        w->max_range = range;
        u.add_weapon(std::move(w));
        return u;
    }
    sim::Unit& engineer(int army = Mine) {
        return unit(army, {"Move", "Guard", "Repair", "Reclaim", "Capture"});
    }
    /// The order without its RULEUCC_, checked to be on the thing itself.
    std::string on(const sim::Entity& target, std::initializer_list<const sim::Entity*> selected) {
        std::vector<u32> ids;
        for (const auto* e : selected) ids.push_back(e->entity_id());
        const auto order = ui::right_mouse_order(sim, Mine, ids, target.entity_id());
        CHECK(order.target_id == (order.name.empty() || order.name == "RULEUCC_Move" ? 0 : target.entity_id()));
        return order.name.empty() ? "" : order.name.substr(8);
    }

private:
    int count_ = 0;
};

} // namespace

TEST_CASE("a right click on an enemy", "[ui][input]") {
    World w;
    auto &tank = w.tank(Mine), &engineer = w.engineer(), &enemy = w.tank(Enemy);
    CHECK(w.on(enemy, {&tank}) == "Attack");
    CHECK(w.on(enemy, {&engineer}) == "Capture");
    CHECK(w.on(enemy, {&engineer, &tank}) == "Attack");
    CHECK(w.on(enemy, {&w.unit(Mine, {"Move"})}) == "Move");

    // Who has no weapon for it is told so, unless somebody else can do something.
    auto& flak = w.tank(Mine, sim::layer_to_bit("Air"));
    CHECK(w.on(enemy, {&flak}) == "Invalid");
    CHECK(w.on(enemy, {&flak, &engineer}) == "Capture");
    enemy.set_layer("Air");
    CHECK(w.on(enemy, {&flak}) == "Attack");
    enemy.set_layer("Land");

    // What stands still has to reach it.
    const f32 far = enemy.position().x - tank.position().x;
    auto &near_tower = w.tank(Mine, 0xFF, 1, false), &tower = w.tank(Mine, 0xFF, 10 * far, false);
    CHECK(w.on(enemy, {&near_tower}) == "Invalid");
    CHECK(w.on(enemy, {&tower}) == "Attack");

    enemy.set_capturable(false);
    CHECK(w.on(enemy, {&engineer}) == "Reclaim");
    enemy.set_capturable(true);
    enemy.set_is_being_built(true);
    CHECK(w.on(enemy, {&engineer}) == "Reclaim");
    CHECK(w.on(w.unit(Enemy, {}, {}), {&engineer}) == "Capture");

    // What is carried can only be shot at.
    auto& cargo = w.tank(Enemy);
    cargo.set_transport_id(enemy.entity_id());
    CHECK(w.on(cargo, {&engineer}) == "Move");
    CHECK(w.on(cargo, {&tank}) == "Attack");
}

TEST_CASE("a weapon's own rule about targets, as names", "[ui][input]") {
    World w;
    auto &guns = w.tank(Mine), &enemy = w.tank(Enemy), &ship = w.unit(Enemy, {}, {"RECLAIMABLE", "NAVAL", "TECH1"});
    auto& weapon = *guns.weapons().front();
    weapon.disallowed = sim::Weapon::Names{{{"NAVAL", "TECH2"}}};
    CHECK(w.on(ship, {&guns}) == "Attack");
    weapon.disallowed = sim::Weapon::Names{{{"HOVER"}, {"NAVAL", "TECH1"}}};
    CHECK(w.on(ship, {&guns}) == "Invalid");
    CHECK(w.on(enemy, {&guns}) == "Attack");
    weapon.disallowed.reset();
    weapon.only_allowed = sim::Weapon::Names{{{"NAVAL"}}};
    CHECK(w.on(ship, {&guns}) == "Attack");
    CHECK(w.on(enemy, {&guns}) == "Invalid");
}

TEST_CASE("a right click on what is no enemy", "[ui][input]") {
    World w;
    auto &tank = w.tank(Mine), &engineer = w.engineer();
    for (const int army : {Mine, Ally}) {
        auto& friendly = w.tank(army);
        CHECK(w.on(friendly, {&tank}) == "Guard");
        CHECK(w.on(friendly, {&engineer}) == "Guard");
        friendly.set_health(50);
        CHECK(w.on(friendly, {&engineer}) == "Guard");
        CHECK(w.on(friendly, {&w.unit(Mine, {"Move", "Repair"})}) == "Repair");
        friendly.set_is_being_built(true);
        CHECK(w.on(friendly, {&engineer}) == "Repair");
        CHECK(w.on(friendly, {&tank}) == "Guard");
        CHECK(w.on(friendly, {&w.unit(Mine, {"Move"})}) == "Move");
        CHECK(w.on(friendly, {&w.unit(Mine)}).empty());
    }
    // An unfinished building is finished; a factory and a silo are guarded.
    auto &generator = w.unit(Mine, {}, {"RECLAIMABLE"}, false), &factory = w.unit(Mine, {}, {"FACTORY"}, false),
         &silo = w.unit(Mine, {}, {"SILO"}, false);
    for (auto* building : {&generator, &factory, &silo}) building->set_is_being_built(true);
    CHECK(w.on(generator, {&engineer}) == "Repair");
    CHECK(w.on(factory, {&engineer}) == "Guard");
    CHECK(w.on(silo, {&engineer}) == "Guard");

    CHECK(w.on(tank, {&tank}) == "Move");
    CHECK(w.on(tank, {&tank, &engineer}) == "Guard");
    CHECK(w.on(w.unit(Mine, {}, {"CAMPAIGNGATE"}), {&tank}) == "Move");
    CHECK(w.on(w.unit(Mine, {}, {"RECLAIMABLE", "RECLAIMFRIENDLY"}), {&engineer}) == "Reclaim");

    auto& neutral = w.tank(Neutral);
    CHECK(w.on(neutral, {&engineer}) == "Capture");
    CHECK(w.on(neutral, {&tank}) == "Guard");
}

TEST_CASE("a right click on a wreck and on nothing", "[ui][input]") {
    World w;
    auto &tank = w.tank(Mine), &engineer = w.engineer();
    const auto prop = [&](const char* category) -> const sim::Entity& {
        auto p = std::make_unique<sim::Prop>();
        p->set_army(-1);
        if (category) p->add_category(category);
        return *w.sim.entity_registry().find(w.sim.entity_registry().register_entity(std::move(p)));
    };
    CHECK(w.on(prop("RECLAIMABLE"), {&engineer}) == "Reclaim");
    CHECK(w.on(prop("RECLAIMABLE"), {&tank}) == "Move");
    CHECK(w.on(prop(nullptr), {&engineer}) == "Move");
    // Neither a shot in flight nor a shield is anything to an order, whosever it is.
    const auto other = [&](std::unique_ptr<sim::Entity> e, int army) -> const sim::Entity& {
        e->set_army(army);
        return *w.sim.entity_registry().find(w.sim.entity_registry().register_entity(std::move(e)));
    };
    for (const int army : {Mine, Enemy}) {
        CHECK(w.on(other(std::make_unique<sim::Projectile>(), army), {&tank, &engineer}) == "Move");
        CHECK(w.on(other(std::make_unique<sim::Shield>(), army), {&tank, &engineer}) == "Move");
    }
    CHECK(ui::right_mouse_order(w.sim, Mine, {tank.entity_id()}, 0).name == "RULEUCC_Move");
    CHECK(ui::right_mouse_order(w.sim, Mine, {}, 0).name.empty());
    CHECK(ui::right_mouse_order(w.sim, -1, {tank.entity_id()}, 0).name.empty());
}
