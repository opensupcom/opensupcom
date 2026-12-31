// What is drawn between two ticks.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "one_tick.hpp"

#include "lua/bindings/moho_internal.hpp"
#include "renderer/render_transform.hpp"
#include "renderer/unit_renderer.hpp"
#include "sim/bone_data.hpp"
#include "sim/decoy.hpp"
#include "sim/entity.hpp"
#include "sim/mat4.hpp"
#include "sim/manipulator.hpp"
#include "sim/projectile.hpp"
#include "sim/prop.hpp"
#include "sim/sim_state.hpp"
#include "sim/shield.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"
#include "sim/weapon.hpp"

#include "drawn_match.hpp"

#include <array>
#include <cstring>
#include <memory>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

using Catch::Approx;
using osc::renderer::RenderTransformInterpolator;
using osc::renderer::build_render_model_matrix;
using osc::renderer::is_world_mesh_presentation;
using osc::renderer::shadow_pass_admits;
using osc::renderer::sort_mesh_draw_groups_for_submission;
using osc::renderer::world_mesh_presentation_transform;
using osc::sim::Entity;
using osc::sim::Projectile;
using osc::sim::SimState;
using osc::sim::Unit;
using osc::sim::Weapon;
using osc::test::DrawnMatch;

namespace {

struct Fixture {
    lua_State* L = lua_open();
    SimState sim{L, nullptr};
    Unit* unit = nullptr;

    Fixture() {
        auto created = std::make_unique<Unit>();
        created->set_position({0.0f, 0.0f, 0.0f});
        const auto id = sim.entity_registry().register_entity(std::move(created));
        unit = static_cast<Unit*>(sim.entity_registry().find(id));
    }

    ~Fixture() { lua_close(L); }
};

// -- What jumps --
// When the engine puts something elsewhere at once it has to say so
// (snap_presentation_transform), or it would glide there. By the simulation's own code. There
// has to be a tick in between, because without one nothing is drawn between.

struct SnapFixture {
    lua_State* L = lua_open();
    SimState sim{L, nullptr};
    DrawnMatch history;

    ~SnapFixture() { lua_close(L); }

    osc::sim::EntityRegistry& reg() { return sim.entity_registry(); }
};

std::array<osc::f32, 16> matrix_for(const RenderTransformInterpolator& history,
                                    const Unit& unit) {
    std::array<osc::f32, 16> matrix{};
    build_render_model_matrix(matrix.data(), history.transform(unit),
                              1.0f, 1.0f, 1.0f);
    return matrix;
}

} // namespace

TEST_CASE("a false contact moves between the ticks like a real one", "[renderer][interpolation]") {
    Fixture fixture;
    const auto id = fixture.sim.entity_registry().register_entity(
        std::make_unique<osc::sim::Decoy>(*fixture.unit, osc::sim::Vector3{5, 0, 0}));
    const auto& decoy = *fixture.sim.entity_registry().find(id);
    DrawnMatch history;
    history.begin_frame(fixture.sim, 0.0f);
    fixture.unit->set_position({10.0f, 0.0f, 0.0f});
    fixture.sim.tick(); // it goes after its unit
    REQUIRE(decoy.position().x == 15.0f);
    history.begin_frame(fixture.sim, 0.5f);
    CHECK(history.position(decoy).x == Approx(10.0f));
    CHECK(history.position(decoy).x - history.position(*fixture.unit).x == Approx(5.0f));
}

TEST_CASE("two render frames inside one sim tick have different model matrices",
          "[renderer][interpolation]") {
    Fixture fixture;
    DrawnMatch history;

    history.begin_frame(fixture.sim, 0.0f);
    fixture.sim.tick();
    fixture.unit->set_position({10.0f, 0.0f, 0.0f});

    history.begin_frame(fixture.sim, 0.25f);
    const auto first = matrix_for(history, *fixture.unit);
    history.begin_frame(fixture.sim, 0.75f);
    const auto second = matrix_for(history, *fixture.unit);

    CHECK(first[12] == Approx(2.5f));
    CHECK(second[12] == Approx(7.5f));
    CHECK(std::memcmp(first.data(), second.data(), sizeof(first)) != 0);

    // If the share of the tick stayed at 0 two frames would be alike.
    Fixture pinned_fixture;
    DrawnMatch pinned;
    pinned.begin_frame(pinned_fixture.sim, 0.0f);
    pinned_fixture.sim.tick();
    pinned_fixture.unit->set_position({10.0f, 0.0f, 0.0f});
    pinned.begin_frame(pinned_fixture.sim, 0.0f);
    const auto pinned_first = matrix_for(pinned, *pinned_fixture.unit);
    pinned.begin_frame(pinned_fixture.sim, 0.0f);
    const auto pinned_second = matrix_for(pinned, *pinned_fixture.unit);
    CHECK(std::memcmp(pinned_first.data(), pinned_second.data(),
                      sizeof(pinned_first)) == 0);

    // Of two ways round the shorter one is taken, as in retail (exe 0x004f2580).
    Fixture turning_fixture;
    DrawnMatch turning;
    turning.begin_frame(turning_fixture.sim, 0.0f);
    turning_fixture.sim.tick();
    turning_fixture.unit->set_orientation(
        {0.0f, -0.70710678f, 0.0f, -0.70710678f});
    turning.begin_frame(turning_fixture.sim, 0.5f);
    const auto halfway = turning.transform(*turning_fixture.unit).orientation;
    CHECK(halfway.y == Approx(0.38268343f));
    CHECK(halfway.w == Approx(0.92387953f));

    turning.begin_frame(turning_fixture.sim, 2.0f);
    const auto clamped = turning.transform(*turning_fixture.unit).orientation;
    CHECK(clamped.y == Approx(0.70710678f));
    CHECK(clamped.w == Approx(0.70710678f));
}

TEST_CASE("discontinuities and non-adjacent snapshots snap",
          "[renderer][interpolation]") {
    Fixture fixture;
    DrawnMatch history;
    history.begin_frame(fixture.sim, 0.0f);

    fixture.sim.tick();
    fixture.unit->set_position({100.0f, 0.0f, 0.0f});
    fixture.unit->snap_presentation_transform();
    history.begin_frame(fixture.sim, 0.25f);
    CHECK(history.position(*fixture.unit).x == Approx(100.0f));

    fixture.sim.tick();
    fixture.sim.tick(); // renderer missed an entire authoritative tick
    fixture.unit->set_position({200.0f, 0.0f, 0.0f});
    history.begin_frame(fixture.sim, 0.5f);
    CHECK(history.position(*fixture.unit).x == Approx(200.0f));
}

TEST_CASE("interpolation is digest-invisible presentation state",
          "[renderer][interpolation][determinism]") {
    Fixture fixture;
    const auto before = fixture.sim.compute_sync_digest();

    DrawnMatch history;
    history.begin_frame(fixture.sim, 0.0f);
    fixture.sim.tick();
    fixture.unit->set_position({4.0f, 0.0f, 0.0f});
    history.begin_frame(fixture.sim, 0.5f);
    (void)matrix_for(history, *fixture.unit);

    const auto after = fixture.sim.compute_sync_digest();
    CHECK(after.aggregate() != before.aggregate()); // the SIM tick/move changed

    const auto stable = fixture.sim.compute_sync_digest();
    history.begin_frame(fixture.sim, 0.75f);
    (void)matrix_for(history, *fixture.unit);
    CHECK(fixture.sim.compute_sync_digest().aggregate() == stable.aggregate());
}

TEST_CASE("bone pose advances between sim ticks and settles after stop",
          "[renderer][interpolation][animation]") {
    Fixture fixture;
    osc::sim::BoneData bones;
    osc::sim::BoneInfo root;
    root.name = "root";
    root.parent_index = -1;
    bones.bones.push_back(root);
    bones.name_to_index.emplace("root", 0);
    fixture.unit->set_bone_data(&bones);
    fixture.unit->init_animated_bones();

    DrawnMatch history;
    history.begin_frame(fixture.sim, 0.0f);

    // Bones move between two ticks as well.
    fixture.sim.tick();
    osc::sim::mat4_from_quat_pos(
        fixture.unit->pose_local()[0].data(),
        {0.0f, 0.70710678f, 0.0f, 0.70710678f},
        {10.0f, 0.0f, 0.0f});
    fixture.unit->compose_pose();
    const auto digest = fixture.sim.compute_sync_digest().aggregate();

    history.begin_frame(fixture.sim, 0.25f);
    const auto quarter = history.bone_matrices(*fixture.unit);
    const auto quarter_axis = history.bone_axis(*fixture.unit, 0, 0);
    history.begin_frame(fixture.sim, 0.75f);
    const auto three_quarters = history.bone_matrices(*fixture.unit);
    const auto three_quarters_axis = history.bone_axis(*fixture.unit, 0, 0);
    CHECK(quarter_axis.x == Approx(0.92978835f));
    CHECK(three_quarters_axis.x == Approx(0.36809483f));
    CHECK(quarter_axis.z == Approx(quarter[0][2]));
    CHECK(three_quarters_axis.z == Approx(three_quarters[0][2]));
    REQUIRE(quarter.size() == 1);
    REQUIRE(three_quarters.size() == 1);
    CHECK(quarter[0][12] == Approx(2.5f));
    CHECK(three_quarters[0][12] == Approx(7.5f));
    // In a straight line and then to length one, as in retail, so a quarter is not exactly 22.5
    // degrees.
    CHECK(quarter[0][0] == Approx(0.92978835f));
    CHECK(three_quarters[0][0] == Approx(0.36809483f));
    CHECK(std::memcmp(quarter[0].data(), three_quarters[0].data(),
                      sizeof(quarter[0])) != 0);
    CHECK(fixture.sim.compute_sync_digest().aggregate() == digest);

    // While the simulation waits for others in a network match nothing goes back.
    history.begin_frame(fixture.sim, 0.10f);
    const auto rewound = history.bone_matrices(*fixture.unit);
    REQUIRE(rewound.size() == 1);
    CHECK(rewound[0][12] == Approx(10.0f));

    // A unit that has stopped does not move any more.
    fixture.sim.tick();
    history.begin_frame(fixture.sim, 0.25f);
    const auto stopped_first = history.bone_matrices(*fixture.unit);
    history.begin_frame(fixture.sim, 0.75f);
    const auto stopped_second = history.bone_matrices(*fixture.unit);
    REQUIRE(stopped_first.size() == 1);
    REQUIRE(stopped_second.size() == 1);
    CHECK(stopped_first[0][12] == Approx(10.0f));
    CHECK(stopped_second[0][12] == Approx(10.0f));
    CHECK(std::memcmp(stopped_first[0].data(), stopped_second[0].data(),
                      sizeof(stopped_first[0])) == 0);
}

namespace {
/// root - arm - hand, each a model unit further along x than the one before.
osc::sim::BoneData three_bones() {
    osc::sim::BoneData bones;
    for (int i = 0; i < 3; ++i) {
        osc::sim::BoneInfo bone;
        bone.name = i == 0 ? "root" : i == 1 ? "arm" : "hand";
        bone.parent_index = i - 1;
        bone.inverse_bind_pose[12] = -static_cast<osc::f32>(i);
        bones.name_to_index.emplace(bone.name, i);
        bones.bones.push_back(bone);
    }
    return bones;
}
} // namespace

TEST_CASE("a bone that jumps is not seen on its way, nor is any after it",
          "[renderer][interpolation][animation]") {
    Fixture fixture;
    auto bones = three_bones();
    bones.model_scale = 0.5f;
    fixture.unit->set_bone_data(&bones);
    fixture.unit->init_animated_bones();
    DrawnMatch history;
    history.begin_frame(fixture.sim, 0.0f);

    const auto slide = [&](osc::i32 bone, osc::f32 x, osc::f32 speed) {
        auto* slider = static_cast<osc::sim::SlideManipulator*>(
            fixture.unit->add_manipulator(std::make_unique<osc::sim::SlideManipulator>()));
        slider->set_bone_index(bone);
        slider->set_goal(x, 0, 0);
        slider->set_speed(speed);
        return slider;
    };
    const auto* root = slide(0, 0, 10);
    auto* arm = slide(1, 0, 10);
    auto* hand = slide(2, 4, 10);
    fixture.sim.tick();
    fixture.unit->tick_manipulators(0.1f, fixture.L);
    history.begin_frame(fixture.sim, 0.5f);
    const auto x_of = [&](int bone) { return history.bone_matrices(*fixture.unit)[bone][12]; };
    const auto reached = hand->current().x; // ogrids
    CHECK(reached > 0);
    CHECK(x_of(1) == Approx(0));
    CHECK(x_of(2) == Approx(0.5f * reached / bones.model_scale)); // half way

    // Now the arm jumps by six, back into the gun, while the hand goes on.
    arm->set_goal(-6, 0, 0);
    arm->set_speed(-1);
    fixture.sim.tick();
    fixture.unit->tick_manipulators(0.1f, fixture.L);
    CHECK(arm->is_at_goal());
    CHECK(arm->current().x == Approx(-3)); // six of the model, in ogrids
    CHECK(root->is_at_goal());
    for (const osc::f32 blend : {0.1f, 0.9f}) {
        history.begin_frame(fixture.sim, blend);
        CHECK(x_of(0) == Approx(0));
        CHECK(x_of(1) == Approx(-6));
        CHECK(x_of(2) == Approx(-6 + hand->current().x / bones.model_scale));
    }
}

TEST_CASE("a wreck lies as its unit died, with what was hidden still hidden",
          "[renderer]") {
    Fixture fixture;
    const auto bones = three_bones(), same = three_bones();
    auto other = three_bones();
    other.bones[2].parent_index = 0;
    CHECK(bones.same_skeleton(same));
    CHECK_FALSE(bones.same_skeleton(other));

    auto created = std::make_unique<osc::sim::Prop>();
    created->set_position({5, 1, 5});
    created->set_bone_data(&same);
    auto* wreck = created.get();
    fixture.sim.entity_registry().register_entity(std::move(created));
    CHECK(wreck->copied_pose() == nullptr);

    const osc::sim::Vector3 where{7, 3, 9};
    const osc::sim::Quaternion turned{0, 1, 0, 0};
    auto pose = std::make_shared<osc::sim::CopiedPose>();
    pose->unit_place = {where, turned};
    pose->prop_place = {wreck->position(), wreck->orientation()};
    wreck->set_copied_pose(std::move(pose));
    // It is seen where the unit was, until it is moved itself.
    DrawnMatch drawn;
    const auto seen_at = [&] {
        drawn.capture_sim_tick(fixture.sim);
        return world_mesh_presentation_transform(drawn.thing(*wreck), *drawn.picture, drawn);
    };
    CHECK(seen_at().position == where);
    CHECK(seen_at().orientation == turned);
    wreck->set_position({6, 1, 5});
    CHECK(seen_at().position == wreck->position());
}

TEST_CASE("a pose is the same whoever asked for it before",
          "[renderer][interpolation][animation]") {
    // Poses are worked out when somebody asks. One view asks in every frame, the other
    // now and then, as for a unit that comes onto the screen.
    Fixture fixture;
    osc::sim::BoneData bones;
    osc::sim::BoneInfo bone;
    bone.name = "root";
    bone.parent_index = -1;
    bones.bones.push_back(bone);
    bone.name = "arm";
    bone.parent_index = 0;
    bone.inverse_bind_pose[12] = -1.0f;
    bones.bones.push_back(bone);
    bones.name_to_index = {{"root", 0}, {"arm", 1}};
    fixture.unit->set_bone_data(&bones);
    fixture.unit->init_animated_bones();

    DrawnMatch always, sometimes;
    int asked = 0;
    for (int tick = 0; tick < 12; ++tick) {
        fixture.sim.tick();
        if (tick % 4 != 3) { // it moves for three ticks and stands still for one
            osc::sim::mat4_from_quat_pos(
                fixture.unit->pose_local()[1].data(), {0.0f, 0.0f, 0.0f, 1.0f},
                {static_cast<osc::f32>(tick), 1.0f, 0.0f});
            fixture.unit->compose_pose();
        }
        for (auto* view : {&always, &sometimes}) view->capture_sim_tick(fixture.sim);
        for (const osc::f32 blend : {0.0f, 0.3f, 0.7f}) {
            for (auto* view : {&always, &sometimes}) view->begin_frame(fixture.sim, blend);
            const auto skin = always.bone_matrices(*fixture.unit);
            const auto at = always.bone_position(*fixture.unit, 1);
            if ((tick * 3 + static_cast<int>(blend * 10)) % 5 != 0) continue;
            ++asked;
            INFO("tick " << tick << " blend " << blend);
            CHECK(sometimes.bone_matrices(*fixture.unit) == skin);
            CHECK(sometimes.bone_position(*fixture.unit, 1).x == at.x);
            if (tick > 0 && tick % 4 == 1) CHECK(at.x == Approx(tick - 1 + blend));
        }
    }
    CHECK(asked > 3);
}

TEST_CASE("physical halt dispatches Stopped while a task remains",
          "[animation][motion]") {
    Fixture fixture;
    lua_State* L = fixture.L;
    REQUIRE(lua_dostring(L, R"(
        __motion_events = { Moving = 0, Stopped = 0, Cruise = 0,
                            TopSpeed = 0, Stopping = 0 }
        __motion_unit = {
            OnMotionHorzEventChange = function(self, new, old)
                __motion_events[new] = __motion_events[new] + 1
            end,
        }
    )") == 0);
    lua_getglobal(L, "__motion_unit");
    fixture.unit->set_lua_table_ref(luaL_ref(L, LUA_REGISTRYINDEX));
    fixture.unit->set_max_speed(10.0f);
    osc::sim::UnitCommand move;
    move.type = osc::sim::CommandType::Move;
    move.target_pos = {20.0f, 0.0f, 0.0f};
    fixture.unit->push_command(move, true);

    osc::sim::SimContext ctx{fixture.sim.entity_registry(), L, nullptr,
                             nullptr, nullptr, nullptr, &fixture.sim};
    one_tick(*fixture.unit, 0.1, ctx);
    const auto moving_position = fixture.unit->position();
    CHECK(fixture.unit->navigator().is_moving());
    CHECK(moving_position.x > 0.0f);

    // Stunned it keeps its order, but it does not move, and its legs stand still.
    fixture.unit->set_stunned_seconds(1.0f);
    one_tick(*fixture.unit, 0.1, ctx);
    CHECK(fixture.unit->navigator().is_moving());
    CHECK(fixture.unit->position().x == Approx(moving_position.x));

    lua_getglobal(L, "__motion_events");
    auto count = [&](const char* name) {
        lua_pushstring(L, name);
        lua_gettable(L, -2);
        const int n = static_cast<int>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        return n;
    };
    // One Cruise or TopSpeed, and one Stopped. There is no 'Moving'.
    CHECK(count("Moving") == 0);
    CHECK(count("Cruise") + count("TopSpeed") == 1);
    CHECK(count("Stopped") == 1);
    lua_pop(L, 1);
}

TEST_CASE("a re-cast collision beam does not blend between casts",
          "[renderer][interpolation][beam]") {
    // A beam is cast anew and does not move.
    SnapFixture f;

    auto created_shooter = std::make_unique<Unit>();
    created_shooter->set_army(0);
    created_shooter->set_position({10.0f, 0.0f, 0.0f});
    created_shooter->set_orientation(osc::sim::orientation_facing({1, 0, 0}));
    auto weapon = std::make_unique<Weapon>();
    weapon->weapon_index = 0;
    weapon->max_range = 100.0f;
    weapon->beam_collision_delay = 0.0f; // cast every tick
    weapon->maximum_beam_length = 100.0f;
    created_shooter->add_weapon(std::move(weapon));
    const auto shooter_id = f.reg().register_entity(std::move(created_shooter));
    auto* shooter = f.reg().find(shooter_id);

    auto created = std::make_unique<Entity>();
    created->set_collision_beam(true);
    created->set_beam_launcher_id(shooter_id);
    created->set_beam_weapon_index(0);
    created->set_beam_enabled(true);
    const auto beam_id = f.reg().register_entity(std::move(created));
    auto* beam = f.reg().find(beam_id);

    f.history.begin_frame(f.sim, 0.0f); // born at the origin, snapped by birth

    f.sim.tick(); // cast 1
    f.history.begin_frame(f.sim, 0.5f);
    REQUIRE(beam->beam_endpoint().x == Approx(110.0f)); // it did cast
    CHECK(f.history.position(*beam).x == Approx(10.0f)); // blended: 5

    shooter->set_position({60.0f, 0.0f, 0.0f});
    f.sim.tick(); // cast 2, from fifty farther on
    f.history.begin_frame(f.sim, 0.5f);
    REQUIRE(beam->beam_endpoint().x == Approx(160.0f));
    // Blended this would read 35, off the muzzle the beam is drawn from.
    const auto rendered = f.history.transform(*beam);
    CHECK(rendered.position.x == Approx(beam->beam_origin().x));
    CHECK(rendered.position.y == Approx(beam->beam_origin().y));
    CHECK(rendered.position.z == Approx(beam->beam_origin().z));
}

TEST_CASE("an instant-impact projectile does not blend from the muzzle",
          "[renderer][interpolation][projectile]") {
    // A weapon without a projectile hits at once.
    SnapFixture f;

    auto victim = std::make_unique<Unit>();
    victim->set_army(1);
    victim->set_position({80.0f, 0.0f, 0.0f});
    const auto victim_id = f.reg().register_entity(std::move(victim));

    auto created = std::make_unique<Projectile>();
    created->set_position({0.0f, 0.0f, 0.0f});
    created->instant_impact = true;
    created->target_entity_id = victim_id;
    created->set_lifetime(10.0f, 0);
    const auto proj_id = f.reg().register_entity(std::move(created));

    f.history.begin_frame(f.sim, 0.0f); // born at the muzzle, snapped by birth

    f.sim.tick();
    auto* projectile = f.reg().find(proj_id);
    REQUIRE(projectile != nullptr);
    REQUIRE(projectile->position().x == Approx(80.0f)); // it did teleport

    f.history.begin_frame(f.sim, 0.5f);
    // It does not fly.
    CHECK(f.history.position(*projectile).x == Approx(80.0f));
}

TEST_CASE("SetOrientation honours retail's immediate argument",
          "[renderer][interpolation][bindings]") {
    // SetOrientation(..., true) is at once as well.
    SnapFixture f;

    auto created = std::make_unique<Unit>();
    created->set_position({0.0f, 0.0f, 0.0f});
    const auto id = f.reg().register_entity(std::move(created));
    auto* unit = f.reg().find(id);

    // The binding looks the table's `_c_object` up in the state's sim.
    lua_pushstring(f.L, "osc_sim_state");
    lua_pushlightuserdata(f.L, &f.sim);
    lua_rawset(f.L, LUA_REGISTRYINDEX);
    lua_newtable(f.L);
    lua_pushstring(f.L, "_c_object");
    lua_pushlightuserdata(f.L, unit);
    lua_rawset(f.L, -3);

    f.history.begin_frame(f.sim, 0.0f);
    f.sim.tick();

    // 90 degrees and not 45.
    lua_newtable(f.L);                   // arg 2: quaternion
    const osc::f32 q[4] = {0.0f, 0.70710678f, 0.0f, 0.70710678f};
    for (int i = 0; i < 4; ++i) {
        lua_pushnumber(f.L, static_cast<double>(q[static_cast<size_t>(i)]));
        lua_rawseti(f.L, -2, i + 1);
    }
    lua_pushboolean(f.L, 1);             // arg 3: immediate
    REQUIRE(lua_gettop(f.L) == 3);       // self, orientation, immediate
    osc::lua::entity_SetOrientation(f.L);

    REQUIRE(unit->orientation().y == Approx(0.70710678f)); // the sim did rotate

    f.history.begin_frame(f.sim, 0.5f);
    const auto rendered = f.history.transform(*unit).orientation;
    CHECK(rendered.y == Approx(0.70710678f));
    CHECK(rendered.w == Approx(0.70710678f));

    lua_settop(f.L, 0);
}

TEST_CASE("bone -1 is the middle of the body",
          "[renderer][shield][presentation]") {
    // Half of SizeY up, whatever its collision body is (exe 0x006b1101).
    Unit owner;
    owner.set_position({100.0f, 20.0f, 300.0f});
    owner.set_blueprint_size(3.0f, 8.0f, 5.0f);
    osc::sim::CollisionShape box;
    box.type = osc::sim::CollisionShapeType::BOX;
    box.cx = 1.5f;
    box.cy = 1.0f;
    box.cz = -2.0f;
    box.sx = box.sy = box.sz = 1.0f;
    owner.set_collision_shape(box);

    const osc::renderer::RenderTransform root{owner.position(),
                                               owner.orientation()};
    const auto anchor = osc::renderer::presentation_bone_position(
        owner, -1, root);
    CHECK(anchor.x == Approx(100.0f));
    CHECK(anchor.y == Approx(24.0f));
    CHECK(anchor.z == Approx(300.0f));
    // -2 is the origin of the body, not its middle.
    CHECK(osc::renderer::presentation_bone_position(owner, -2, root).y == Approx(20.0f));
}

TEST_CASE("What hangs on a unit is drawn where the simulation has it",
          "[renderer][presentation]") {
    lua_State* L = lua_open();
    SimState sim{L, nullptr};
    // A skeleton whose root lies on its side, as in a quarter of the shipped models.
    osc::sim::BoneData bones;
    bones.model_scale = 0.5f;
    for (int i = 0; i < 2; ++i) {
        osc::sim::BoneInfo bone;
        bone.name = i ? "arm" : "root";
        bone.parent_index = i - 1;
        bone.world_position = {0.0f, 2.0f + 6.0f * static_cast<float>(i), 1.0f};
        bone.world_rotation = i ? osc::sim::Quaternion{0.0f, 0.6f, 0.0f, 0.8f}
                                  : osc::sim::Quaternion{-0.70710678f, 0.0f, 0.0f, 0.70710678f};
        bones.bones.push_back(bone);
    }
    auto unit = std::make_unique<Unit>();
    unit->set_position({40.0f, 5.0f, 70.0f});
    unit->set_orientation({0.0f, 0.38268343f, 0.0f, 0.92387953f});
    unit->set_blueprint_size(1.0f, 6.0f, 1.0f);
    unit->set_bone_data(&bones);
    auto* owner = unit.get();
    const osc::u32 owner_id = sim.entity_registry().register_entity(std::move(unit));
    auto hung = std::make_unique<Entity>();
    hung->set_mesh_override("/meshes/something_mesh");
    auto* child = hung.get();
    sim.entity_registry().register_entity(std::move(hung));

    DrawnMatch transforms;
    for (const int bone : {-2, -1, 0, 1}) {
        CAPTURE(bone);
        child->set_parent(owner_id, bone);
        CHECK(child->parent_offset().z == 0.0f); // the last one's is gone
        child->set_parent_offset({1.0f, 2.0f, 3.0f});
        const auto due = osc::sim::attached_place(*owner, *child);
        transforms.capture_sim_tick(sim);
        const auto drawn = world_mesh_presentation_transform(transforms.thing(*child), *transforms.picture, transforms);
        CHECK(drawn.position.x == Approx(due.position.x));
        CHECK(drawn.position.y == Approx(due.position.y));
        CHECK(drawn.position.z == Approx(due.position.z));
        const auto& a = drawn.orientation;
        const auto& b = due.orientation;
        CHECK(std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w) == Approx(1.0f));
        // Upright on the body, along the bone on a bone.
        const float up = due.position.y - 5.0f;
        CHECK(up == Approx(bone == -2 ? 2.0f : bone == -1 ? 5.0f : bone == 0 ? 4.0f : 6.0f));
    }
    lua_close(L);
}

TEST_CASE("shipped mesh-bearing entities reach the world mesh seam",
          "[renderer][shield][presentation]") {
    lua_State* L = lua_open();
    SimState sim{L, nullptr};

    auto owner_entity = std::make_unique<Unit>();
    owner_entity->set_position({40.0f, 5.0f, 70.0f});
    owner_entity->set_blueprint_size(1.0f, 6.0f, 1.0f);
    const osc::u32 owner_id = sim.entity_registry().register_entity(
        std::move(owner_entity));

    auto child_entity = std::make_unique<Entity>();
    child_entity->set_mesh_override(
        "/effects/entities/uefshield01/uefshield01_mesh");
    child_entity->set_parent(owner_id, -1, -1);
    child_entity->set_parent_offset({0.0f, -1.0f, 0.0f});
    auto* child = child_entity.get();
    sim.entity_registry().register_entity(std::move(child_entity));

    DrawnMatch drawn;
    drawn.capture_sim_tick(sim);
    REQUIRE(is_world_mesh_presentation(drawn.thing(*child)));
    const auto transform = world_mesh_presentation_transform(drawn.thing(*child), *drawn.picture, drawn);
    CHECK(transform.position.x == Approx(40.0f));
    CHECK(transform.position.y == Approx(7.0f));
    CHECK(transform.position.z == Approx(70.0f));

    auto& shield = *sim.entity_registry().find(
        sim.entity_registry().register_entity(std::make_unique<osc::sim::Shield>()));
    shield.set_mesh_override(
        "/effects/entities/uefshield01/uefshield01_mesh");
    // What shield.lua shows by SetMesh and ClearMesh, whatever the shield itself says.
    drawn.capture_sim_tick(sim);
    CHECK(is_world_mesh_presentation(drawn.thing(shield)));
    shield.set_mesh_override("");
    drawn.capture_sim_tick(sim);
    CHECK_FALSE(is_world_mesh_presentation(drawn.thing(shield)));

    lua_close(L);
}

TEST_CASE("shield presentation meshes do not enter the shadow stage",
          "[renderer][shield][presentation]") {
    const auto sentinel = reinterpret_cast<const osc::renderer::GPUMesh*>(0x1);
    osc::renderer::MeshDrawGroup group{};
    group.mesh = sentinel;
    group.instance_count = 1;

    const auto* unit = osc::blueprints::find_technique("Unit");
    REQUIRE(unit != nullptr);
    group.render_stage = unit->render_stage;
    CHECK(shadow_pass_admits(group));

    for (const char* name : {"ShieldUEF", "ShieldFill", "ShieldImpact"}) {
        INFO(name);
        const auto* technique = osc::blueprints::find_technique(name);
        REQUIRE(technique != nullptr);
        group.render_stage = technique->render_stage;
        CHECK_FALSE(shadow_pass_admits(group));
    }
}

TEST_CASE("units are drawn after other meshes of the same SortOrder",
          "[renderer][presentation]") {
    osc::renderer::GPUMesh building{};
    osc::renderer::GPUMesh cube{};
    osc::renderer::GPUMesh under{};
    under.sort_order = -1.0f;
    std::vector<osc::renderer::MeshDrawGroup> groups(3);
    groups[0].mesh = &building;
    groups[0].of_units = true;
    groups[1].mesh = &cube;
    groups[2].mesh = &under;
    groups[2].of_units = true;
    sort_mesh_draw_groups_for_submission(groups);
    CHECK(groups[0].mesh == &under);
    CHECK(groups[1].mesh == &cube);
    CHECK(groups[2].mesh == &building);
}

TEST_CASE("shield fill precedes its visible surface by mesh SortOrder",
          "[renderer][shield][presentation]") {
    osc::renderer::GPUMesh ordinary_a{};
    osc::renderer::GPUMesh surface{};
    osc::renderer::GPUMesh fill{};
    osc::renderer::GPUMesh ordinary_b{};
    surface.sort_order = 1000.0f;
    fill.sort_order = 999.0f;

    std::vector<osc::renderer::MeshDrawGroup> groups(5);
    groups[0].mesh = &ordinary_a;
    groups[1].mesh = &surface;
    groups[2].mesh = &ordinary_b;
    groups[3].mesh = nullptr;
    groups[4].mesh = &fill;

    sort_mesh_draw_groups_for_submission(groups);

    // Those that say nothing of their order keep it.
    CHECK(groups[0].mesh == &ordinary_a);
    CHECK(groups[1].mesh == &ordinary_b);
    CHECK(groups[2].mesh == nullptr);
    CHECK(groups[3].mesh == &fill);
    CHECK(groups[4].mesh == &surface);
}
