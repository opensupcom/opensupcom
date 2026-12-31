// What the match hands over to whoever draws it: src/picture.

#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "map/heightmap.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "picture/picture_difference.hpp"
#include "picture/picture_maker.hpp"
#include "picture/picture_source.hpp"
#include "sim/bone_data.hpp"
#include "sim/ieffect.hpp"
#include "sim/manipulator.hpp"
#include "sim/mat4.hpp"
#include "sim/projectile.hpp"
#include "sim/prop.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"

#include <algorithm>
#include <memory>
#include <random>
#include <set>
#include <thread>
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
        // What accepts_order() asks for.
        u.set_motion_type("RULEUMT_Land");
        u.add_category("RECLAIM");
        u.add_command_cap("RULEUCC_Guard");
        return u;
    }
    sim::IEffect& effect(sim::EffectType type, u32 on = 0, u32 to = 0) {
        auto& fx = *sim.effect_registry().create();
        fx.set_type(type);
        fx.set_entity_id(on);
        fx.set_target_entity_id(to);
        return fx;
    }
    void order(u32 unit, sim::CommandType type, Vector3 at, u32 target = 0) {
        sim::UnitCommand cmd;
        cmd.type = type;
        cmd.target_pos = at;
        cmd.target_id = target;
        sim.route_command({unit}, cmd, false);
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

TEST_CASE("a picture says of each effect what a script has set", "[picture][effects]") {
    using What = picture::Effect::What;
    Match m;
    auto& tank = m.unit(20, 30, 0);
    auto& tree = m.put<sim::Prop>(60, 60);
    auto& smoke = m.effect(sim::EffectType::ATTACHED_EMITTER, tank.entity_id());
    smoke.set_blueprint_path("/smoke.bp");
    smoke.set_bone_index(1);
    smoke.set_offset(1, 2, 3);
    smoke.set_army(2);
    smoke.set_emitter_param(sim::EmitterParam::Lifetime, 7);
    auto& beam = m.effect(sim::EffectType::BEAM_ENTITY_TO_ENTITY, tank.entity_id(), tree.entity_id());
    beam.set_param("THICKNESS", 0);
    auto& mark = m.effect(sim::EffectType::SPLAT);
    mark.set_param("WIDTH", 12);
    mark.set_birth_time(0.3);
    auto& gone = m.effect(sim::EffectType::DECAL);
    gone.mark_destroyed();

    PictureMaker maker;
    const auto one = maker.make(m.sim, 0);
    REQUIRE(one->effects->pieces.size() == 1);
    const auto& piece = *one->effects->pieces[0];
    REQUIRE((piece.emitters.size() == 1 && piece.beams.size() == 1 && piece.marks.size() == 1));
    const auto& e = *piece.emitters[0];
    CHECK((e.id == smoke.id() && e.what == What::Emitter && e.blueprint.str() == "/smoke.bp"));
    CHECK((e.on == tank.entity_id() && e.bone == 1 && e.offset == Vector3{1, 2, 3}));
    CHECK(e.army == 1); // scripts count from one
    CHECK(e.params == smoke.emitter_params());
    CHECK((piece.beams[0]->thickness == 0.0f && !piece.beams[0]->length)); // set, and set to nothing
    CHECK((piece.marks[0]->width == 12 && piece.marks[0]->made == 3u && piece.marks[0]->what == What::Splat));
    CHECK(one->newest_effect == gone.id());
    // What a beam leads to can be asked about, also when it is a tree.
    REQUIRE(one->find(tree.entity_id()));
    CHECK(one->find(tree.entity_id())->place.position == tree.position());

    // What has not changed is the same object.
    CHECK(maker.make(m.sim, 0)->effects == one->effects);
    smoke.set_scale(2);
    const auto two = maker.make(m.sim, 0);
    CHECK(two->effects->pieces[0]->emitters[0]->params.size() == 2);
    CHECK(two->effects->pieces[0]->emitters[0]->revision != e.revision);
    CHECK(two->effects->pieces[0]->beams[0] == piece.beams[0]);
    CHECK(e.params.size() == 1);

    // Of many only the piece that has changed is another.
    for (u32 i = 0; i < 5 * picture::Effects::PIECE; ++i) m.effect(sim::EffectType::DECAL);
    const auto many = maker.make(m.sim, 0);
    beam.mark_destroyed();
    const auto fewer = maker.make(m.sim, 0);
    REQUIRE(fewer->effects->pieces.size() == many->effects->pieces.size());
    CHECK(fewer->effects->pieces[0] != many->effects->pieces[0]);
    for (size_t i = 1; i < many->effects->pieces.size(); ++i)
        CHECK(fewer->effects->pieces[i] == many->effects->pieces[i]);
}

TEST_CASE("what an army sees is what the grids say", "[picture][fog]") {
    std::mt19937 random(7);
    const auto any = [&](int n) { return static_cast<int>(random() % static_cast<unsigned>(n)); };
    map::VisibilityGrid grid(300, 200); // no side is a whole number of squares
    const u32 army = 1;
    grid.set_sharing(army, 1u << 3);
    picture::SightMaker maker;
    struct Eye { u32 army; map::IntelLayer layer; f32 x, z; u32 radius; };
    std::vector<Eye> eyes;
    const auto anywhere = [&](int size) { return static_cast<f32>(any(size * 10 + 200)) / 10 - 10; };
    size_t seen = 0;
    std::shared_ptr<const picture::Sight> before;
    for (int beat = 0; beat < 60; ++beat) {
        const auto paint = [&](const Eye& e, bool add) { grid.raster(e.army, e.layer, e.x, e.z, e.radius, add); };
        if (eyes.size() > 8) {
            paint(eyes.front(), false);
            eyes.erase(eyes.begin());
        }
        eyes.push_back({static_cast<u32>(any(4)), any(3) ? map::IntelLayer::Vision : map::IntelLayer::WaterVision,
                        anywhere(300), anywhere(200), static_cast<u32>(any(60))});
        paint(eyes.back(), true);
        grid.set_fog(beat != 30);
        if (beat == 40) grid.set_sharing(army, 1u << 0);
        const auto sight = maker.make(grid, army);
        CHECK(maker.make(grid, army) == sight);
        CHECK(*sight == *picture::SightMaker{}.make(grid, army));
        for (int i = 0; i < 400; ++i) {
            const f32 x = anywhere(300), z = anywhere(200);
            INFO("beat " << beat << " at " << x << ", " << z);
            const bool there = grid.has_vision(x, z, army);
            seen += there;
            CHECK(sight->has_vision(x, z) == there);
            CHECK(sight->has_layer_vision(x, z, true) == grid.has_layer_vision(x, z, army, true));
            CHECK(sight->has_layer_vision(x, z, false) == grid.has_layer_vision(x, z, army, false));
            CHECK(sight->ever_seen(x, z) == grid.ever_seen(x, z, army));
        }
        before = sight;
    }
    CHECK((seen > 2000 && seen < 20000)); // both were asked about

    // Of a rectangle as a whole, against cell by cell (exe 0x005c4b50).
    int some = 0;
    for (int i = 0; i < 2000; ++i) {
        const int x0 = any(300), z0 = any(200), x1 = std::min(x0 + any(14) - 1, 300), z1 = std::min(z0 + any(14) - 1, 200);
        const bool below = any(2) != 0;
        const int cell = below ? map::VisibilityGrid::CELL_SIZE : map::VisibilityGrid::FOG_CELL_SIZE;
        bool found = false;
        for (int z = z0 / cell * cell; z < z1; z += cell)
            for (int x = x0 / cell * cell; x < x1; x += cell)
                found |= grid.has_layer_vision(static_cast<f32>(x), static_cast<f32>(z), army, below);
        INFO(x0 << ", " << z0 << " to " << x1 << ", " << z1 << (below ? " below" : " above"));
        CHECK(grid.has_layer_vision_in(x0, z0, x1, z1, army, below) == found);
        some += found;
    }
    CHECK((some > 200 && some < 1800));
}

TEST_CASE("a picture leads each order where the player may know it leads", "[picture][orders]") {
    using Goal = picture::Order::Goal;
    using Type = sim::CommandType;
    Match m;
    auto& tank = m.unit(20, 30, 0);
    auto& ally = m.unit(24, 30, 2);
    auto& hidden = m.unit(110, 110, 1);
    auto& tree = m.put<sim::Prop>(60, 60);
    tree.add_category("RECLAIMABLE");
    auto& idle = m.unit(28, 30, 0);
    auto& theirs = m.unit(112, 110, 1);
    auto& rock = m.put<sim::Prop>(100, 20);
    rock.add_category("RECLAIMABLE");
    tank.init_intel("Vision", 60); // the tree, and nothing else that is not its own
    tank.enable_intel("Vision");
    m.sim.tick();
    m.order(tank.entity_id(), Type::Move, {40, 0, 40});
    m.order(tank.entity_id(), Type::Guard, {}, ally.entity_id());
    m.order(tank.entity_id(), Type::Reclaim, {}, tree.entity_id());
    m.order(tank.entity_id(), Type::Attack, {}, hidden.entity_id());
    m.order(tank.entity_id(), Type::Reclaim, {101, 0, 21}, rock.entity_id());
    m.order(theirs.entity_id(), Type::Move, {40, 0, 40});

    PictureMaker maker;
    const auto one = maker.make(m.sim, 0);
    const auto orders = one->find_unit(tank.entity_id())->orders;
    REQUIRE((orders && orders->queue.size() == 5 && orders->shown));
    const auto& q = orders->queue;
    CHECK((q[0].goal == Goal::Place && q[0].place == Vector3{40, 0, 40} && std::string(q[0].name) == "Move"));
    CHECK((q[1].goal == Goal::Thing && q[1].thing == ally.entity_id() && q[1].goes_round)); // wherever it is drawn
    CHECK((q[2].goal == Goal::Place && q[2].place == tree.position()));
    CHECK(q[3].goal == Goal::Nowhere); // nobody has seen it
    CHECK((q[4].goal == Goal::Place && q[4].place == Vector3{101, 0, 21})); // where the order was given
    CHECK(q[0].id != q[1].id);
    CHECK_FALSE(one->find_unit(idle.entity_id())->orders);
    CHECK_FALSE(one->find_unit(theirs.entity_id())->orders); // not the player's to know
    CHECK(picture::picture_of(m.sim, -1)->find_unit(theirs.entity_id())->orders);

    CHECK(maker.make(m.sim, 0)->find_unit(tank.entity_id())->orders == orders);
    m.order(tank.entity_id(), Type::Move, {50, 0, 40});
    CHECK(maker.make(m.sim, 0)->find_unit(tank.entity_id())->orders->queue.size() == 6);
    CHECK(orders->queue.size() == 5);
}

TEST_CASE("a picture has the ranges of a unit as they are", "[picture][ranges]") {
    Match m;
    auto& tower = m.unit(20, 30, 0);
    auto gun = std::make_unique<sim::Weapon>();
    gun->min_range = 2;
    gun->max_range = 30;
    auto* const barrel = gun.get();
    tower.add_weapon(std::move(gun));
    tower.init_intel("Radar", 77);
    tower.init_intel("CloakField", 5);
    tower.init_intel("SonarStealthField", 9);
    PictureMaker maker;
    const auto ranges = [&] { return maker.make(m.sim, 0)->find_unit(tower.entity_id())->ranges; };
    const auto one = ranges();
    REQUIRE(one);
    CHECK(one->weapons == std::vector<std::array<f32, 2>>{{2, 30}});
    CHECK((one->radar == 77 && one->sonar == 0 && one->stealth == 9 && !one->intel_off));
    CHECK(ranges() == one);

    barrel->max_range = 35;
    CHECK(ranges()->weapons[0][1] == 35);
    tower.set_intel_radius("Radar", 80);
    CHECK(ranges()->radar == 80);
    tower.set_script_bit(3, true);
    CHECK_FALSE(ranges()->intel_off); // it has no such switch
    tower.add_toggle_cap("RULEUTC_IntelToggle");
    CHECK(ranges()->intel_off);
    CHECK((one->radar == 77 && one->weapons[0][1] == 30));
    // Only one's own are ever shown.
    CHECK_FALSE(picture::picture_of(m.sim, 1)->find_unit(tower.entity_id())->ranges);
}

TEST_CASE("a copy of the ground follows it from picture to picture", "[picture][terrain]") {
    Match m;
    std::mt19937 random(3);
    const auto any = [&](int n) { return static_cast<int>(random() % static_cast<unsigned>(n)); };
    PictureMaker maker;
    CHECK_FALSE(maker.make(m.sim, 0)->heights);
    map::Terrain copy = *m.sim.terrain();
    const auto& map = m.sim.terrain()->heightmap();
    std::shared_ptr<const picture::Heights> has;
    int followed = 0, kept = 0;
    for (int beat = 0; beat < 40; ++beat) {
        for (int i = any(3); i > 0; --i) {
            const int x = any(140) - 8, z = any(140) - 8;
            m.sim.terrain()->flatten_rect(x, z, x + any(20), z + any(20), static_cast<f32>(any(90)) / 10);
        }
        const auto now = maker.make(m.sim, 0);
        if (any(3) == 0) continue; // a picture may be passed over
        for (size_t i = 0; now->heights && i < now->heights->squares.size(); ++i) {
            const auto& square = now->heights->squares[i];
            if (has && square == has->squares[i]) { kept += square != nullptr; continue; }
            if (square) copy.follow_heights(picture::Heights::part(i, map.grid_width(), map.grid_height()), *square);
            ++followed;
        }
        has = now->heights;
        CHECK(copy.heightmap().samples() == map.samples());
    }
    CHECK((followed > 10 && kept > 10)); // most squares are the same object
    CHECK(maker.make(m.sim, 0)->heights == maker.make(m.sim, 0)->heights);
    // To level the same ground again changes nothing.
    const auto before = maker.make(m.sim, 0)->heights;
    m.sim.terrain()->flatten_rect(20, 20, 30, 30, 3);
    const auto once = maker.make(m.sim, 0)->heights;
    m.sim.terrain()->flatten_rect(20, 20, 30, 30, 3);
    CHECK(maker.make(m.sim, 0)->heights->squares == once->squares);
    CHECK(once->squares != before->squares);
}

TEST_CASE("what lasts for one tick is in the pictures of that tick", "[picture]") {
    Match m;
    m.sim.tick();
    m.sim.add_camera_shake({30, 40, 25, 2, 1, 0.5f});
    m.sim.queue_debug_circle({1, 2, 3}, 4, {1, 0, 0, 1});
    PictureMaker maker;
    const auto now = maker.make(m.sim, 0);
    REQUIRE((now->shakes.size() == 1 && now->drawn.size() == 1));
    CHECK((now->shakes[0].where.radius == 25 && now->shakes[0].most == 2 && now->shakes[0].least == 1));
    CHECK((now->drawn[0].circle && now->drawn[0].radius == 4));
    m.sim.tick();
    const auto next = maker.make(m.sim, 0);
    CHECK((next->shakes.empty() && next->drawn.empty()));
}

TEST_CASE("a source makes a picture when there is something new", "[picture]") {
    Match m;
    auto& tank = m.unit(20, 30, 0);
    picture::PictureSource source(m.sim);
    const auto one = source.now(0);
    CHECK(source.now(0) == one);
    CHECK(source.now(1) != one); // for somebody else
    const auto again = source.now(0);
    sim::UnitCommand cmd;
    cmd.type = sim::CommandType::Move;
    cmd.target_pos = {50, 0, 50};
    m.sim.send_input({.unit_ids = {tank.entity_id()}, .what = sim::SimInput::Order{cmd, false}});
    const auto ordered = source.now(0); // in the same frame
    CHECK(ordered != again);
    CHECK(ordered->find_unit(tank.entity_id())->orders);
    m.sim.tick();
    CHECK(source.now(0) != ordered);
    const auto last = source.now(0);
    tank.set_health(3);
    CHECK(source.now(0) == last); // nobody has told it
    source.look_again();
    CHECK(source.now(0)->find(tank.entity_id())->health == 3);
}

TEST_CASE("when the match is ahead each picture waits for its time, and an order is seen at once", "[picture]") {
    Match m;
    auto& tank = m.unit(20, 30, 0);
    auto& other = m.unit(60, 60, 1);
    const u32 id = tank.entity_id();
    picture::PictureSource source(m.sim);
    source.go_ahead(true);
    const auto beat = [&](f32 x) { // as the thread does it
        source.set_match_rests(false);
        m.sim.tick();
        tank.set_position({x, 0, 30});
        source.look_again();
        source.wait_for_its_time(source.now(0));
        source.set_match_rests(true);
    };
    const auto first = source.to_draw(0);
    beat(21);
    CHECK(source.to_draw(0) == first); // one beat behind the match
    CHECK((source.waiting() == 1 && source.to_draw(0)->find(id)->place.position.x == 20));
    source.show_next();
    CHECK((source.waiting() == 0 && source.to_draw(0)->find(id)->place.position.x == 21));

    beat(22);
    const auto drawn = source.to_draw(0);
    REQUIRE_FALSE(drawn->find_unit(id)->orders);
    const auto go = [&](f32 x) {
        sim::UnitCommand move;
        move.type = sim::CommandType::Move;
        move.target_pos = {x, 0, 50};
        m.sim.send_input({.unit_ids = {id}, .what = sim::SimInput::Order{move, false}});
    };
    const auto leads_to = [&] {
        std::vector<f32> to;
        if (const auto& orders = source.to_draw(0)->find_unit(id)->orders)
            for (const auto& order : orders->queue) to.push_back(order.place.x);
        return to;
    };
    go(50);
    CHECK(leads_to() == std::vector<f32>{50}); // in the same frame, and all else as it was
    CHECK((source.to_draw(0)->tick == drawn->tick && source.to_draw(0)->find(id)->place.position.x == 21));
    CHECK_FALSE(drawn->find_unit(id)->orders); // whoever has the one before keeps it as it is
    go(70);
    CHECK((source.waiting() == 1 && leads_to() == std::vector<f32>{50, 70}));
    source.show_next();
    CHECK((leads_to() == std::vector<f32>{50, 70} && source.to_draw(0)->find(id)->place.position.x == 22));

    // Several of a fast replay, in their order.
    for (const f32 x : {23.0f, 24.0f, 25.0f}) beat(x);
    for (const f32 x : {23.0f, 24.0f, 25.0f}) {
        source.show_next();
        CHECK(source.to_draw(0)->find(id)->place.position.x == x);
    }

    // Who looks at another army sees it at once, and nothing of the old view afterwards.
    beat(26);
    CHECK(source.to_draw(1)->viewer == 1);
    CHECK((source.waiting() == 0 && source.to_draw(1)->find(id)->place.position.x == 26));

    // While the match is calculated nobody looks at it.
    source.set_match_rests(false);
    const auto shown = source.to_draw(1);
    other.set_position({1, 0, 1});
    source.look_again();
    CHECK(source.to_draw(1) == shown);
    source.go_ahead(false);
    source.set_match_rests(true);
    CHECK(source.to_draw(1)->find(other.entity_id())->place.position.x == 1);
}

TEST_CASE("the memory of a picture is used again when nobody has it any more", "[picture]") {
    Match m;
    for (int i = 0; i < 50; ++i) m.unit(static_cast<f32>(10 + i), 30, 0);
    PictureMaker maker;
    auto first = maker.make(m.sim, 0);
    m.sim.tick();
    auto second = maker.make(m.sim, 0);
    const auto* rows = first->units.data();
    const size_t room = first->units.capacity();
    std::set<const void*> kept{first->units.data(), second->units.data()};
    for (int beat = 0; beat < 20; ++beat) { // both are still in somebody's hands
        m.sim.tick();
        CHECK_FALSE(kept.contains(maker.make(m.sim, 0)->units.data()));
    }
    CHECK((first->units.size() == 50 && first->units[7].id == second->units[7].id));
    // Whoever lets go of it last, and wherever.
    std::thread([given = std::move(first)]() mutable { given.reset(); }).join();
#ifndef OSC_SANITIZERS
    // Were its memory given up, one of these would have it.
    std::vector<std::vector<picture::Unit>> others(16);
    for (auto& other : others) other.reserve(room);
    bool again = false;
    for (int beat = 0; beat < 3; ++beat) {
        m.sim.tick();
        again |= maker.make(m.sim, 0)->units.data() == rows;
    }
    CHECK(again);
#endif
    // One outlives its maker.
    auto last = std::make_unique<PictureMaker>()->make(m.sim, 0);
    CHECK(last->units.size() == 50);
    last.reset();
}

TEST_CASE("a picture that was carried on equals one that is made anew", "[picture]") {
    Match m;
    std::mt19937 random(20261231);
    const auto any = [&](int n) { return static_cast<int>(random() % static_cast<unsigned>(n)); };
    const auto place = [&] { return Vector3{static_cast<f32>(any(128)), static_cast<f32>(any(9)), static_cast<f32>(any(128))}; };
    const char* const names[] = {"a", "b", "a_blueprint_with_a_name_that_is_long", ""};
    std::vector<u32> units, props, others, effects;
    PictureMaker carried;
    std::vector<std::shared_ptr<const picture::Picture>> kept;
    int differences = 0, ordered = 0;
    for (int beat = 0; beat < 300; ++beat) {
        for (int i = any(4); i > 0; --i) {
            const auto at = place();
            switch (any(3)) {
            case 0: {
                auto& u = m.unit(at.x, at.z, any(3), names[any(3)]);
                u.init_intel(any(4) ? "Vision" : "WaterVision", static_cast<f32>(4 + any(20)));
                u.enable_intel(any(4) ? "Vision" : "WaterVision");
                u.add_weapon(std::make_unique<sim::Weapon>());
                units.push_back(u.entity_id());
                break;
            }
            case 1: props.push_back(m.put<sim::Prop>(at.x, at.z, -1, names[any(3)]).entity_id()); break;
            default: others.push_back(m.put<sim::Shield>(at.x, at.z, any(3), names[any(3)]).entity_id());
            }
        }
        for (int i = any(6); i > 0; --i) {
            const auto someone = [&](const std::vector<u32>& ids) {
                return ids.empty() ? 0 : ids[static_cast<size_t>(any(static_cast<int>(ids.size())))];
            };
            auto& fx = m.effect(static_cast<sim::EffectType>(any(10)), any(2) ? someone(units) : someone(props),
                                any(3) ? 0 : someone(props));
            effects.push_back(fx.id());
        }
        for (int i = 0; i < 8 && !effects.empty(); ++i) {
            auto* fx = m.sim.effect_registry().find(effects[static_cast<size_t>(any(static_cast<int>(effects.size())))]);
            if (!fx) continue;
            const f32 n = static_cast<f32>(any(9));
            switch (any(12)) {
            case 0: fx->set_offset(n, 1, 2); break;
            case 1: fx->set_emitter_param(sim::EmitterParam::Scale, n); break;
            case 2: fx->set_emitter_curve(sim::EmitterCurveId::EmitRate, n, 1); break;
            case 3: fx->set_param("THICKNESS", n); break;
            case 4: fx->set_param("ROTATION", n); break;
            case 5: fx->set_army(any(4) - 1); break;
            case 6: fx->set_blueprint_path(names[any(4)]); break;
            case 7: fx->set_glow_texture(names[any(4)]); break;
            case 8: fx->set_light_size(n); break;
            case 9: fx->set_bone_index(any(3) - 2); break;
            case 10: fx->set_frame({{n, n, n}, {}}); break;
            default: fx->mark_destroyed();
            }
        }
        for (int i = 0; i < 3 && !units.empty(); ++i) {
            const u32 id = units[static_cast<size_t>(any(static_cast<int>(units.size())))];
            auto& u = static_cast<sim::Unit&>(*m.sim.entity_registry().find(id));
            switch (any(5)) {
            case 0: m.order(id, sim::CommandType::Move, place()); break;
            case 1: m.order(id, sim::CommandType::Attack, place(), units[0]); break;
            case 2: u.clear_commands(); break;
            case 3: u.weapons()[0]->max_range = static_cast<f32>(any(30)); break;
            default: u.set_intel_radius("Vision", static_cast<f32>(4 + any(20)));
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
        for (const auto& u : now->units) ordered += u.orders != nullptr;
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
    CHECK((differences > 20 && ordered > 50));
    CHECK(props.size() > 20);
}
