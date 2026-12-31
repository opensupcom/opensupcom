/// What everybody asks of the crowd round him on every tick is asked in a short way. The answer has
/// to be the one that looking at everybody gives, whatever has just died, moved, grown or changed
/// its layer: another answer is another match.
#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "sim/decoy.hpp"
#include "sim/entity_registry.hpp"
#include "sim/manipulator.hpp" // Unit's unique_ptr members need the complete type
#include "sim/projectile.hpp"
#include "sim/surface_contact.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
}

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <random>
#include <utility>
#include <vector>

using namespace osc::sim;
using osc::f32;
using osc::i32;
using osc::u32;

namespace {

/// The same units twice: with the grid, and without one, where every unit is looked at.
struct Crowd {
    explicit Crowd(unsigned seed) : random(seed) { gridded.init_spatial_grid(kSide, kSide); }

    static constexpr u32 kSide = 256;
    std::mt19937 random;
    EntityRegistry gridded, plain;

    f32 any(f32 lo, f32 hi) { return std::uniform_real_distribution<f32>(lo, hi)(random); }
    bool one_in(u32 n) { return random() % n == 0; }

    template <typename F>
    void both(u32 id, F&& change) {
        for (EntityRegistry* reg : {&gridded, &plain})
            if (auto* e = reg->find(id)) change(static_cast<Unit&>(*e));
    }
    Vector3 place() { return {any(-20, kSide + 20), any(0, 9), any(-20, kSide + 20)}; }
    CollisionShape shape() {
        if (one_in(9)) return {};
        if (one_in(8)) return {CollisionShapeType::SPHERE, 0, 1, 0, any(.3f, 4), 0, 0};
        const f32 large = one_in(20) ? 4.f : 1.f;
        return {CollisionShapeType::BOX, any(-.5f, .5f), 1, any(-.5f, .5f),
                any(.2f, 2) * large, any(.2f, 1), any(.2f, 2) * large};
    }
    const char* layer() {
        constexpr const char* kLayers[] = {"Land", "Land", "Land", "Air", "Water", "Seabed", "Sub"};
        return kLayers[random() % std::size(kLayers)];
    }
    void add() {
        const auto at = place();
        const auto body = shape();
        const auto turn = osc::euler_to_quat(any(-3, 3), 0, 0);
        const f32 size = static_cast<f32>(1 + random() % 5);
        const auto* layer_name = layer();
        const u32 dice = random();
        for (EntityRegistry* reg : {&gridded, &plain}) {
            auto u = std::make_unique<Unit>();
            u->set_position(at);
            u->set_orientation(turn);
            u->set_collision_shape(body);
            u->set_blueprint_size(size, 1, size);
            u->set_footprint_size(size, size);
            u->set_footprint_flags(dice % 7 == 0);
            u->set_motion_type("RULEUMT_Land");
            u->set_layer(layer_name);
            u->set_max_speed(dice % 11 == 0 ? 0.f : 3.f);
            u->set_army(static_cast<i32>(dice % 3));
            if (dice % 13 == 0) u->set_unit_state("WaitingForTransport", true);
            u->add_category(dice % 2 ? "TANK" : "GUN");
            if (dice % 5 == 0) u->add_category("COMMAND");
            if (dice % 17 == 0) u->add_category("ROCK"); // no weapon asks for it
            else u->add_category("MOBILE");
            reg->register_entity(std::move(u));
        }
    }
    u32 anybody() {
        const auto ids = plain.ordered_unit_ids();
        return ids[random() % ids.size()];
    }
    void something_happens() {
        const u32 id = anybody();
        switch (random() % 8) {
        case 0: gridded.unregister_entity(id), plain.unregister_entity(id); return add();
        case 1: return both(id, [](Unit& u) { u.mark_killed(); });
        case 2: return both(id, [&, body = shape()](Unit& u) { u.set_collision_shape(body); });
        case 3: return both(id, [&, name = layer()](Unit& u) { u.set_layer(name); });
        case 4: return both(id, [&, on = anybody()](Unit& u) { u.set_transport_id(u.transport_id() ? 0 : on); });
        case 5: return both(id, [&](Unit& u) { u.publish_sim_position(); }); // it stands
        default: return both(id, [&, at = place()](Unit& u) { u.set_position(at); });
        }
    }
};

std::vector<u32> ids_of(const std::vector<Entity*>& found) {
    std::vector<u32> ids;
    for (const Entity* e : found) ids.push_back(e->entity_id());
    return ids;
}

} // namespace

TEST_CASE("who stands on a place or on a way is found as if everybody were looked at",
          "[determinism][motion][crowd]") {
    Crowd crowd(341);
    for (int i = 0; i < 260; ++i) crowd.add();
    int on_way = 0, on_place = 0, ways = 0;
    for (int round = 0; round < 3000; ++round) {
        crowd.something_happens();
        const u32 who = crowd.anybody();
        const Vector3 from = crowd.place(), to = round % 4 == 0 ? Vector3{from.x, 0, crowd.any(0, 256)}
                                                : round % 4 == 1 ? Vector3{from.x + crowd.any(-9, 9), 0, from.z}
                                                                 : crowd.place();
        const bool passing = round % 2 == 0;
        const auto ask = [&](const EntityRegistry& reg) {
            const auto& unit = static_cast<const Unit&>(*reg.find(who));
            // The plain way, over all that obstacles_near returns.
            const f32 dx = to.x - from.x, dz = to.z - from.z, length = std::sqrt(dx * dx + dz * dz);
            const Vector3 along{dx / length, 0, dz / length};
            const ContactBox way{{(from.x + to.x) * .5f, 0, (from.z + to.z) * .5f},
                                 {{{along.z, 0, -along.x}, {0, 1, 0}, along}},
                                 {unit.blueprint_size().x * 0.555555582f, 1000.f, length * .5f}};
            bool taken = false;
            for (const Obstacle& o : obstacles_near(unit, reg, way.center.x, way.center.z,
                                                    length * .5f + way.extent[0], passing)) {
                const f32 x = o.box.center.x - way.center.x, z = o.box.center.z - way.center.z;
                const f32 a = std::max(std::abs(x * along.z - z * along.x) - way.extent[0], 0.f);
                const f32 b = std::max(std::abs(x * along.x + z * along.z) - way.extent[2], 0.f);
                taken = taken || (o.round ? a * a + b * b <= o.half.x * o.half.x
                                          : box_surface_contact(o.box, way).intersects);
            }
            CHECK(surface_way_occupied(unit, reg, from, to, passing) == taken);

            const auto body = unit.footprint();
            const auto at = body.origin(from.x, from.z);
            const f32 half = std::max(body.size_x, body.size_z) * .5f;
            const auto near = obstacles_near(unit, reg, at.x + half, at.z + half, half * 1.41421356f, passing);
            const bool stood_on = std::any_of(near.begin(), near.end(), [&](const Obstacle& o) {
                return obstacle_on(body, at, o);
            });
            CHECK(surface_footprint_occupied(unit, reg, from, passing) == stood_on);
            on_way += taken;
            on_place += stood_on;
            ++ways;
            return std::pair(taken, stood_on);
        };
        REQUIRE(ask(crowd.gridded) == ask(crowd.plain));
        const auto turn = osc::euler_to_quat(crowd.any(-3, 3), 0, 0);
        const ContactBox leg{{(from.x + to.x) * .5f, 5, (from.z + to.z) * .5f},
                             {{osc::quat_rotate(turn, {1, 0, 0}), {0, 1, 0}, osc::quat_rotate(turn, {0, 0, 1})}},
                             {crowd.any(1, 40), crowd.any(3, 100), crowd.any(1, 40)}};
        for (u32 id : crowd.gridded.ordered_unit_ids()) {
            const Entity& e = *crowd.gridded.find(id);
            REQUIRE(collision_box_in(e, leg) == box_surface_contact(world_collision_box(e), leg).intersects);
        }
        const f32 reach = crowd.any(0, 30);
        REQUIRE(ids_of(crowd.gridded.units_touching(from.x, from.z, reach)) ==
                ids_of(crowd.plain.units_touching(from.x, from.z, reach)));
        // Balls from further off: the others alone, and the balls alone.
        auto apart = crowd.gridded.units_touching(from.x, from.z, reach + 10);
        const auto alone = ids_of(crowd.gridded.units_touching(from.x, from.z, reach));
        std::erase_if(apart, [&](const Entity* e) {
            return e->collision_shape().type != CollisionShapeType::SPHERE &&
                   std::find(alone.begin(), alone.end(), e->entity_id()) == alone.end();
        });
        REQUIRE(ids_of(crowd.gridded.units_touching(from.x, from.z, reach, reach + 10)) == ids_of(apart));
    }
    CHECK((on_way > ways / 20 && on_way < ways * 19 / 20));
    CHECK(on_place > 50);
}

TEST_CASE("a weapon takes the target that it would take if it looked at everybody",
          "[determinism][weapon][crowd]") {
    osc::lua::LuaState lua;
    lua_State* L = lua.raw();
    Crowd crowd(77);
    for (int i = 0; i < 220; ++i) crowd.add();
    const auto say = [&](std::initializer_list<const char*> names) {
        lua_newtable(L);
        int n = 0;
        for (const char* name : names) lua_pushstring(L, name), lua_rawseti(L, -2, ++n);
    };
    int taken = 0, other_than_nearest = 0;
    for (int round = 0; round < 3000; ++round) {
        crowd.something_happens();
        if (round % 50 == 0) { // a decoy counts for its unit
            const u32 id = crowd.anybody();
            for (EntityRegistry* reg : {&crowd.gridded, &crowd.plain}) {
                auto decoy = std::make_unique<Decoy>(static_cast<const Unit&>(*reg->find(id)), Vector3{3, 0, 4});
                reg->register_entity(std::move(decoy));
            }
        }
        Weapon weapon;
        weapon.max_range = crowd.any(5, 60);
        if (crowd.one_in(3)) weapon.min_range = weapon.max_range * .3f;
        if (crowd.one_in(3)) weapon.tracking_radius = 1.4f;
        if (crowd.one_in(4)) weapon.heading_arc_range = 70;
        if (crowd.one_in(5)) weapon.fire_target_layer_caps = 0x10; // aircraft
        weapon.turreted = crowd.one_in(2);
        weapon.auto_initiate_attack = crowd.one_in(4);
        if (crowd.one_in(2)) weapon.target_entity_id = crowd.anybody();
        if (crowd.one_in(5)) weapon.given_up.push_back({crowd.anybody(), 10});
        if (crowd.one_in(3)) say({"COMMAND", "TANK", "MOBILE"});
        else if (crowd.one_in(2)) say({"MOBILE"});
        else say({"GUN", "TANK"});
        weapon.set_targeting_priorities(L, lua_gettop(L));
        lua_pop(L, 1);

        const u32 who = crowd.anybody();
        const auto& reg = crowd.gridded;
        const auto& owner = static_cast<const Unit&>(*reg.find(who));
        const Vector3 at = owner.position(), forward = osc::quat_rotate(owner.orientation(), {0, 0, 1});
        u32 best = 0, nearest = 0;
        i32 best_place = 9999;
        auto best_status = Weapon::RangeStatus::TooFar;
        f32 best_score = std::numeric_limits<f32>::infinity(), nearest_at = best_score;
        for (u32 id : reg.ordered_ids()) {
            const Entity& e = *reg.find(id);
            const Vector3 back{at.x - e.position().x, at.y - e.position().y, at.z - e.position().z};
            const f32 flat = back.x * back.x + back.z * back.z;
            const Unit* unit = taken_for(e);
            if (flat > weapon.sweep_radius() * weapon.sweep_radius() || !unit || unit->is_killed() ||
                e.army() == owner.army())
                continue;
            if (std::any_of(weapon.given_up.begin(), weapon.given_up.end(),
                            [&](const Weapon::GivenUp& g) { return g.target == id; }))
                continue;
            const i32 place = weapon.priority_place(*unit, L);
            if (place < 0 || place > best_place) continue;
            if (e.is_decoy()) { // found with its unit
                const f32 x = at.x - unit->position().x, z = at.z - unit->position().z;
                const f32 looks = owner.lookout(L);
                if (x * x + z * z > looks * looks) continue;
            }
            const auto status = weapon.range_status(owner, e.position());
            if ((unit->layer() == "Air" && unit->transport_id() != 0) || !weapon.is_valid_target(e, L) ||
                ((status == Weapon::RangeStatus::TooClose || status == Weapon::RangeStatus::OutOfArc) &&
                 !(owner.is_mobile() && weapon.auto_initiate_attack)) ||
                (best != 0 && status > best_status))
                continue;
            f32 score = flat;
            if (weapon.turreted) {
                const f32 length = std::sqrt(back.x * back.x + back.y * back.y + back.z * back.z);
                const f32 inverse = length > 0 ? 1.0f / length : 0.0f;
                score = (back.x * forward.x + back.y * forward.y + back.z * forward.z) * inverse;
            }
            if (status != Weapon::RangeStatus::InRange && !weapon.auto_initiate_attack)
                score = weapon.turreted ? score + 4.0f : score * 4.0f;
            if (flat < nearest_at) nearest = id, nearest_at = flat;
            const u32 present = weapon.target_entity_id;
            if (place < best_place || (present == 0 ? score < best_score
                                                    : best != present && (score < best_score || id == present))) {
                best = id, best_place = place, best_status = status, best_score = score;
            }
        }
        REQUIRE(weapon.pick_unit(owner, crowd.gridded, L, nullptr, nullptr) == best);
        REQUIRE(weapon.pick_unit(static_cast<const Unit&>(*crowd.plain.find(who)), crowd.plain, L, nullptr,
                                 nullptr) == best);
        taken += best != 0;
        other_than_nearest += best != nearest;
    }
    CHECK(taken > 500);
    CHECK(other_than_nearest > 100);
}
