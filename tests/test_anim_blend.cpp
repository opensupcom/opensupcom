#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "core/types.hpp"
#include "sim/manipulator.hpp"
#include "sim/unit.hpp"
#include "sim/bone_data.hpp"
#include "sim/anim_cache.hpp"
#include "sim/sca_parser.hpp"

using namespace osc;
using namespace osc::sim;
using Catch::Matchers::WithinAbs;

// -- A skeleton of one bone, and animations for it --

static BoneData make_one_bone() {
    BoneData bd;
    BoneInfo bi;
    bi.name = "root";
    bi.parent_index = -1;
    bi.local_position = {0, 0, 0};
    bi.local_rotation = {0, 0, 0, 1};
    bi.world_position = {0, 0, 0};
    bi.world_rotation = {0, 0, 0, 1};
    // its matrix changes nothing
    bi.inverse_bind_pose = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    bd.bones.push_back(bi);
    bd.name_to_index["root"] = 0;
    return bd;
}

/// Two frames that take the bone from `start` to `end`.
static SCAData make_linear_sca(const Vector3& start, const Vector3& end,
                                f32 duration) {
    SCAData sca;
    sca.num_frames = 2;
    sca.num_bones = 1;
    sca.duration = duration;
    sca.bone_names.push_back("root");
    sca.parent_indices.push_back(-1);

    Quaternion identity = {0, 0, 0, 1};

    SCAFrame f0;
    f0.time = 0.0f;
    f0.bones.push_back({start, identity});
    sca.frames.push_back(f0);

    SCAFrame f1;
    f1.time = duration;
    f1.bones.push_back({end, identity});
    sca.frames.push_back(f1);

    return sca;
}

// -- By itself a change takes 0.2 s --
TEST_CASE("AnimManipulator default blend time is 0.2s", "[anim]") {
    AnimManipulator anim;
    CHECK_THAT(anim.blend_time(), WithinAbs(0.2, 0.001));
}

// -- SetBlendTime --
TEST_CASE("AnimManipulator SetBlendTime changes duration", "[anim]") {
    AnimManipulator anim;
    anim.set_blend_time(0.5f);
    CHECK_THAT(anim.blend_time(), WithinAbs(0.5, 0.001));
}

TEST_CASE("Cross-fade blends bone matrices over time", "[anim]") {
    BoneData bd = make_one_bone();
    Unit unit;
    unit.set_bone_data(&bd);
    unit.init_animated_bones();
    REQUIRE(unit.animated_bone_count() == 1);

    // a goes from (0,0,0) to (1,0,0) in a second, b from (0,0,0) to (0,2,0).
    AnimCache cache(nullptr);
    cache.inject("/anim_a.sca", make_linear_sca({0, 0, 0}, {1, 0, 0}, 1.0f));
    cache.inject("/anim_b.sca", make_linear_sca({0, 0, 0}, {0, 2, 0}, 1.0f));

    AnimManipulator anim;
    anim.set_owner(&unit);
    anim.set_bone_index(0);
    anim.set_blend_time(0.4f);

    // to its end, x = 1
    anim.play_anim("/anim_a.sca", false, &cache);
    anim.set_rate(1.0f);
    // Tick 1.0s to reach the end of anim_a
    anim.tick(1.0f);
    anim.apply_pose();
    unit.compose_pose();
    CHECK_THAT(anim.animation_fraction(), WithinAbs(1.0, 0.001));

    // The place is in [12], [13], [14].
    {
        auto& mat = unit.animated_bone_matrices()[0];
        CHECK_THAT(static_cast<double>(mat[12]), WithinAbs(1.0, 0.01));
        CHECK_THAT(static_cast<double>(mat[13]), WithinAbs(0.0, 0.01));
    }

    // From here on it goes over from the pose it had.
    anim.play_anim("/anim_b.sca", false, &cache);
    anim.set_rate(1.0f);

    // After 0.1 of 0.4 s three quarters are still the old pose: x = 0.75, and y a quarter of
    // b's 0.2.
    anim.tick(0.1f);
    anim.apply_pose();
    unit.compose_pose();

    {
        auto& mat = unit.animated_bone_matrices()[0];
        CHECK_THAT(static_cast<double>(mat[12]), WithinAbs(0.75, 0.01));
        CHECK_THAT(static_cast<double>(mat[13]), WithinAbs(0.05, 0.01));
    }

    anim.tick(0.3f);
    anim.apply_pose();
    unit.compose_pose();
    {
        auto& mat = unit.animated_bone_matrices()[0];
        CHECK_THAT(static_cast<double>(mat[12]), WithinAbs(0.0, 0.01));
        CHECK_THAT(static_cast<double>(mat[13]), WithinAbs(0.8, 0.01));
    }
}

// -- Without a time for the change --
TEST_CASE("No blend when blend_time is 0", "[anim]") {
    BoneData bd = make_one_bone();
    Unit unit;
    unit.set_bone_data(&bd);
    unit.init_animated_bones();

    AnimCache cache(nullptr);
    cache.inject("/anim_a.sca", make_linear_sca({0, 0, 0}, {1, 0, 0}, 1.0f));
    cache.inject("/anim_b.sca", make_linear_sca({0, 0, 0}, {0, 2, 0}, 1.0f));

    AnimManipulator anim;
    anim.set_owner(&unit);
    anim.set_bone_index(0);
    anim.set_blend_time(0.0f); // No blending

    anim.play_anim("/anim_a.sca", false, &cache);
    anim.set_rate(1.0f);
    anim.tick(1.0f);
    anim.apply_pose();
    unit.compose_pose();

    anim.play_anim("/anim_b.sca", false, &cache);
    anim.set_rate(1.0f);
    anim.tick(0.1f);
    anim.apply_pose();
    unit.compose_pose();

    // all of b at once: y = 0.2, x = 0
    {
        auto& mat = unit.animated_bone_matrices()[0];
        CHECK_THAT(static_cast<double>(mat[12]), WithinAbs(0.0, 0.01));
        CHECK_THAT(static_cast<double>(mat[13]), WithinAbs(0.2, 0.05));
    }
}

// -- What was there before is gone --
TEST_CASE("Identity reset clears stale bone data", "[anim]") {
    // compose_pose() writes every bone, from its place at rest on.
    BoneData bd = make_one_bone();
    Unit unit;
    unit.set_bone_data(&bd);
    unit.init_animated_bones();
    REQUIRE(unit.animated_bone_count() == 1);

    auto& mat = unit.animated_bone_matrices()[0];
    mat[12] = 99.0f;
    mat[13] = 88.0f;
    mat[14] = 77.0f;

    // Nothing moves it, so it is at rest.
    unit.compose_pose();

    auto& result = unit.animated_bone_matrices()[0];
    CHECK_THAT(static_cast<double>(result[12]), WithinAbs(0.0, 0.001));
    CHECK_THAT(static_cast<double>(result[13]), WithinAbs(0.0, 0.001));
    CHECK_THAT(static_cast<double>(result[14]), WithinAbs(0.0, 0.001));
    CHECK_THAT(static_cast<double>(result[0]),  WithinAbs(1.0, 0.001));
    CHECK_THAT(static_cast<double>(result[5]),  WithinAbs(1.0, 0.001));
    CHECK_THAT(static_cast<double>(result[10]), WithinAbs(1.0, 0.001));
    CHECK_THAT(static_cast<double>(result[15]), WithinAbs(1.0, 0.001));
}

// The pose is worked out again only when a bone has moved or was hidden, and is always what
// working it out would give.
TEST_CASE("a unit whose bones hold still keeps its pose", "[anim]") {
    BoneData bones = make_one_bone();
    bones.bones.push_back(bones.bones[0]);
    bones.bones[1].name = "turret";
    bones.bones[1].parent_index = 0;
    // The turret is 2 above the root; this is the way back down.
    bones.bones[1].inverse_bind_pose[13] = -2;
    bones.name_to_index["turret"] = 1;
    Unit unit;
    unit.set_bone_data(&bones);
    unit.init_animated_bones();

    auto turning = std::make_unique<RotateManipulator>();
    auto* turret = turning.get();
    turret->set_owner(&unit);
    turret->set_bone_index(1);
    turret->set_goal(30);
    turret->set_speed(100); // there after 3 ticks
    unit.add_manipulator(std::move(turning));

    const auto as_composed_anew = [&] {
        const auto world = unit.world_pose();
        const auto palette = unit.animated_bone_matrices();
        unit.compose_pose();
        return world == unit.world_pose() && palette == unit.animated_bone_matrices();
    };
    u32 composed = 0;
    for (int tick = 0; tick < 10; ++tick) {
        const u32 before = unit.pose_revision();
        unit.tick_manipulators(0.1f, nullptr);
        composed += unit.pose_revision() - before;
        INFO("tick " << tick);
        CHECK(as_composed_anew());
    }
    CHECK(turret->current_angle() == 30);
    CHECK(composed == 3);

    unit.hide_bone(1);
    unit.tick_manipulators(0.1f, nullptr);
    CHECK(unit.animated_bone_matrices()[1][0] == 0.0f);
    CHECK(as_composed_anew());
    unit.show_bone(1);
    unit.tick_manipulators(0.1f, nullptr);
    CHECK(unit.animated_bone_matrices()[1][0] != 0.0f);
}
