// What the match hands over to whoever draws it: src/picture.

#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "map/heightmap.hpp"
#include "map/terrain.hpp"
#include "picture/picture_difference.hpp"
#include "picture/picture_maker.hpp"
#include "sim/bone_data.hpp"
#include "sim/manipulator.hpp"
#include "sim/mat4.hpp"
#include "sim/projectile.hpp"
#include "sim/prop.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <algorithm>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace osc;
using picture::first_difference;
using picture::PictureMaker;

namespace {

/// Two armies and an ally on a flat map, in the fog.
struct Match {
    lua::LuaState lua;
    sim::SimState sim{lua.raw(), nullptr};
    sim::BoneData bones;

    Match() {
        sim.set_terrain(std::make_unique<map::Terrain>(
            map::Heightmap(128, 128, 0.1f, std::vector<u16>(129 * 129, 0)), 0.0f, false));
        for (const char* army : {"ARMY_1", "ARMY_2", "ARMY_3"}) sim.add_army(army, army);
        sim.set_alliance(0, 2, sim::Alliance::Ally);
        sim.set_alliance(0, 1, sim::Alliance::Enemy);
        sim.build_spatial_grid();
        sim.build_visibility_grid();
        sim.set_fog_of_war("unexplored");
        sim.set_fog_presentation_enabled(true);
        for (int i = 0; i < 2; ++i) {
            sim::BoneInfo bone;
            bone.name = i ? "arm" : "root";
            bone.parent_index = i - 1;
            bones.bones.push_back(bone);
        }
    }

    template <class T> T& put(f32 x, f32 z, i32 army = -1, const char* blueprint = "thing") {
        auto made = std::make_unique<T>();
        made->set_army(army);
        made->set_blueprint_id(blueprint);
        made->set_position({x, 0, z});
        const u32 id = sim.entity_registry().register_entity(std::move(made));
        return static_cast<T&>(*sim.entity_registry().find(id));
    }
    sim::Unit& unit(f32 x, f32 z, i32 army, const char* blueprint = "unit") {
        auto& u = put<sim::Unit>(x, z, army, blueprint);
        u.add_category("VISIBLETORECON");
        u.set_max_health(100);
        u.set_health(80);
        u.set_bone_data(&bones);
        u.init_animated_bones();
        return u;
    }
    /// Its second bone goes there.
    void pose(sim::Unit& u, f32 x) {
        sim::mat4_from_quat_pos(u.pose_local()[1].data(), {}, {x, 0, 0});
        u.compose_pose();
    }
};

const picture::Prop* prop_in(const picture::Picture& p, u32 id) {
    for (const auto& cell : p.props->cells)
        if (cell)
            for (const auto& prop : cell->props)
                if (prop.id == id) return &prop;
    return nullptr;
}

} // namespace

TEST_CASE("a picture says of each thing what the thing says", "[picture]") {
    Match m;
    auto& tank = m.unit(20, 30, 0, "tank");
    tank.set_orientation({0, 0.6f, 0, 0.8f});
    tank.set_scale(2, 3, 4);
    tank.set_work_progress(0.25f);
    tank.set_fuel_ratio(0.5f);
    tank.set_shield_ratio(0.75f);
    tank.set_custom_name("Ann");
    tank.set_strategic_underlay("star");
    tank.set_mesh_override("/tank_dressed_mesh");
    tank.set_footprint_size(3, 5);
    tank.hide_bone(1);
    tank.set_is_being_built(true);
    auto& shield = m.put<sim::Shield>(20, 30, 0, "shield");
    shield.size = 14;
    shield.set_parent(tank.entity_id(), -1);
    shield.set_parent_offset({0, 1, 0});
    auto& shot = m.put<sim::Projectile>(25, 30, 1, "shell");
    shot.in_water = true;
    auto& tree = m.put<sim::Prop>(60, 60, -1, "/tree_prop.bp");
    tree.set_fraction_complete(0.5f);

    const auto p = picture::picture_of(m.sim, 0);
    const auto agrees = [](const picture::Thing& t, const sim::Entity& e) {
        INFO(e.blueprint_id());
        CHECK(t.id == e.entity_id());
        CHECK(t.army == e.army());
        CHECK(t.blueprint.str() == e.blueprint_id());
        CHECK(t.mesh.str() == e.mesh_override());
        CHECK((t.place.position == e.position() && t.place.orientation == e.orientation()));
        CHECK(t.scale == std::array<f32, 3>{e.scale_x(), e.scale_y(), e.scale_z()});
        CHECK((t.health == e.health() && t.max_health == e.max_health()));
        CHECK(t.fraction_complete == e.fraction_complete());
        CHECK((t.parent == e.parent_entity_id() && t.parent_bone == e.parent_bone()));
        CHECK(t.parent_offset == e.parent_offset());
        CHECK(t.bones == e.bone_data());
    };
    REQUIRE((p->units.size() == 1 && p->others.size() == 2));
    const auto& unit = p->units[0];
    agrees(unit, tank);
    CHECK((unit.work == tank.work_progress() && unit.fuel == tank.fuel_ratio() && unit.shield == tank.shield_ratio()));
    CHECK((unit.custom_name.str() == "Ann" && unit.underlay.str() == "star" && unit.being_built));
    CHECK(unit.footprint_x == tank.footprint_size_x());
    CHECK(unit.hidden_bones == 2); // the second bit
    REQUIRE(unit.pose);
    CHECK(unit.pose->local == tank.pose_local());
    CHECK(unit.bone_count == tank.animated_bone_count());

    REQUIRE(p->find(shield.entity_id()));
    agrees(*p->find(shield.entity_id()), shield);
    CHECK(p->find(shield.entity_id())->kind == picture::Kind::Shield);
    CHECK(p->find(shield.entity_id())->radius == shield.radius());
    REQUIRE(p->find(shot.entity_id()));
    agrees(*p->find(shot.entity_id()), shot);
    CHECK((p->find(shot.entity_id())->is_shot() && p->find(shot.entity_id())->in_water));
    REQUIRE(prop_in(*p, tree.entity_id()));
    agrees(*prop_in(*p, tree.entity_id()), tree);

    CHECK((p->is_ally(0, 2) && p->is_enemy(0, 1) && p->is_ally(1, 1) && !p->is_ally(0, 1)));
    CHECK((p->friendly(0) && p->friendly(2) && !p->friendly(1) && !p->friendly(-1)));
    CHECK_FALSE(p->find(99999));
}

TEST_CASE("a picture shows its viewer what the army knows", "[picture][fog]") {
    Match m;
    auto& mine = m.unit(20, 30, 0);
    auto& near = m.unit(26, 30, 1);
    auto& far = m.unit(100, 100, 1, "secret");
    mine.init_intel("Vision", 12);
    mine.enable_intel("Vision");
    auto& radar = m.unit(90, 100, 0);
    radar.init_intel("Radar", 40);
    radar.enable_intel("Radar");
    for (int i = 0; i < 4; ++i) m.sim.tick();

    const auto seen = picture::picture_of(m.sim, 0);
    CHECK((seen->find(near.entity_id())->in_sight && !seen->find_unit(near.entity_id())->as_blip));
    const auto* contact = seen->find_unit(far.entity_id());
    REQUIRE((contact && contact->detected && !contact->in_sight && contact->as_blip));
    const auto* blip = seen->find_blip(far.entity_id());
    REQUIRE(blip);
    CHECK((blip->shown == picture::Blip::Shown::Contact && !blip->seen && blip->blueprint.empty()));
    CHECK(blip->source_blueprint.str() == "secret");

    const auto theirs = picture::picture_of(m.sim, 1);
    CHECK(theirs->find(far.entity_id())->in_sight);
    CHECK((theirs->viewer == 1 && theirs->friendly(1)));
    const auto nobodys = picture::picture_of(m.sim, -1);
    CHECK((nobodys->blips.empty() && !nobodys->in_fog && !nobodys->find_unit(far.entity_id())->as_blip));
}

TEST_CASE("what has not changed is the same object in the next picture, and an older one stays as it was", "[picture]") {
    Match m;
    auto& moves = m.unit(20, 30, 0);
    auto& stands = m.unit(40, 30, 0);
    auto& tree = m.put<sim::Prop>(10, 10);
    auto& rock = m.put<sim::Prop>(100, 100);
    PictureMaker maker;
    const auto one = maker.make(m.sim, 0);
    const auto pose = one->find_unit(moves.entity_id())->pose->local;

    m.sim.tick();
    m.pose(moves, 5);
    moves.set_position({21, 0, 30});
    tree.set_scale(3, 3, 3);
    const auto two = maker.make(m.sim, 0);
    CHECK(two->find_unit(stands.entity_id())->pose == one->find_unit(stands.entity_id())->pose);
    CHECK(two->find_unit(moves.entity_id())->pose != one->find_unit(moves.entity_id())->pose);
    CHECK(two->props != one->props);
    const auto cell_with = [](const picture::Picture& p, u32 id) {
        for (const auto& cell : p.props->cells)
            if (cell && std::any_of(cell->props.begin(), cell->props.end(), [&](const auto& t) { return t.id == id; })) return cell;
        return std::shared_ptr<const picture::PropCell>{};
    };
    CHECK(cell_with(*two, rock.entity_id()) == cell_with(*one, rock.entity_id()));
    CHECK(cell_with(*two, tree.entity_id()) != cell_with(*one, tree.entity_id()));

    // Nobody writes into one that somebody still has.
    CHECK(one->find(moves.entity_id())->place.position.x == 20);
    CHECK(one->find_unit(moves.entity_id())->pose->local == pose);
    CHECK(prop_in(*one, tree.entity_id())->scale[0] == 1);
    m.sim.tick();
    CHECK(maker.make(m.sim, 0)->props == two->props);
}

TEST_CASE("a picture that was carried on equals one that is made anew", "[picture]") {
    Match m;
    std::mt19937 random(20261231);
    const auto any = [&](int n) { return static_cast<int>(random() % static_cast<unsigned>(n)); };
    const auto place = [&] { return Vector3{static_cast<f32>(any(128)), static_cast<f32>(any(9)), static_cast<f32>(any(128))}; };
    const char* const names[] = {"a", "b", "a_blueprint_with_a_name_that_is_long", ""};
    std::vector<u32> units, props, others;
    PictureMaker carried;
    std::vector<std::shared_ptr<const picture::Picture>> kept;
    int differences = 0;
    for (int beat = 0; beat < 300; ++beat) {
        for (int i = any(4); i > 0; --i) {
            const auto at = place();
            switch (any(3)) {
            case 0: units.push_back(m.unit(at.x, at.z, any(3), names[any(3)]).entity_id()); break;
            case 1: props.push_back(m.put<sim::Prop>(at.x, at.z, -1, names[any(3)]).entity_id()); break;
            default: others.push_back(m.put<sim::Shield>(at.x, at.z, any(3), names[any(3)]).entity_id());
            }
        }
        for (auto* ids : {&units, &props, &others}) {
            for (int i = 0; i < 6 && !ids->empty(); ++i) {
                const size_t which = static_cast<size_t>(any(static_cast<int>(ids->size())));
                auto* e = m.sim.entity_registry().find((*ids)[which]);
                switch (any(14)) {
                case 0: e->set_position(place()); break;
                case 1: e->set_orientation({0, 0.6f, 0, 0.8f}); break;
                case 2: e->set_mesh_override(names[any(4)]); break;
                case 3: e->set_scale(static_cast<f32>(any(5)), 1, 1); break;
                case 4: e->set_fraction_complete(static_cast<f32>(any(5)) / 4); break;
                case 5: e->set_health(static_cast<f32>(any(100))); break;
                case 6: e->set_viz_enemies(any(2) ? sim::VizMode::NEVER : sim::VizMode::INTEL); break;
                case 7: e->set_blueprint_id(names[any(3)]); break;
                case 8:
                    if (ids == &others) e->set_parent(any(2) && !units.empty() ? units[0] : props.empty() ? 0 : props[0], -1);
                    break;
                case 11: e->mark_killed(); break;
                case 12: e->snap_presentation_transform(); break;
                case 9:
                    if (ids == &units) m.pose(static_cast<sim::Unit&>(*e), static_cast<f32>(any(9)));
                    break;
                case 10:
                    if (ids == &units) any(2) ? static_cast<sim::Unit*>(e)->hide_bone(any(2)) : static_cast<sim::Unit*>(e)->show_bone(any(2));
                    break;
                default:
                    if (any(4)) break;
                    m.sim.entity_registry().unregister_entity(e->entity_id());
                    ids->erase(ids->begin() + static_cast<std::ptrdiff_t>(which));
                }
            }
        }
        m.sim.tick();
        std::erase_if(others, [&](u32 id) { return !m.sim.entity_registry().find(id); });
        const i32 viewer = beat / 50 % 4 - 1;
        const auto now = carried.make(m.sim, viewer);
        const auto anew = picture::picture_of(m.sim, viewer);
        const auto found = first_difference(*now, *anew);
        INFO("beat " << beat << " of army " << viewer << ": " << found);
        CHECK(found.empty());
        // It does notice what is different.
        if (beat % 10 == 0 && !units.empty()) {
            m.sim.entity_registry().find(units[0])->set_health(static_cast<f32>(200 + beat));
            differences += !first_difference(*now, *picture::picture_of(m.sim, viewer)).empty();
        }
        // Somebody holds some of them for a while, as the drawing does.
        kept.push_back(now);
        if (kept.size() > static_cast<size_t>(1 + any(3))) kept.erase(kept.begin());
    }
    CHECK(differences > 20);
    CHECK(props.size() > 20);
}
