// The commander's own skeleton and its walk from the game's files, through the same code as in
// the program: the names of the bones are right, the animation finds them, and they move.
// Skipped without the game.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "sim/manipulator.hpp"
#include "sim/unit.hpp"
#include "sim/bone_data.hpp"
#include "sim/anim_cache.hpp"
#include "sim/scm_parser.hpp"
#include "sim/sca_parser.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using namespace osc;
using namespace osc::sim;
using Catch::Matchers::WithinAbs;

namespace {

std::vector<char> read_file(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return {};
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    std::vector<char> data(static_cast<size_t>(sz));
    std::fread(data.data(), 1, data.size(), f);
    std::fclose(f);
    return data;
}

// By FA_PATH; empty without it, and then the tests are skipped.
std::string units_scd_path() {
    const char* fa = std::getenv("FA_PATH");
    return (fa && *fa)
               ? (std::filesystem::path(fa) / "gamedata" / "units.scd").string()
               : std::string();
}

// Taken out of the archive here, because the tests have no archive of their own.
const std::string kScmFile =
    (std::filesystem::temp_directory_path() / "osc_uel0001_lod0.scm").string();
const std::string kScaFile =
    (std::filesystem::temp_directory_path() / "osc_uel0001_a001.sca").string();

bool ensure_extracted() {
    // Both files at once.
    auto scd = read_file(units_scd_path().c_str());
    if (scd.empty()) return false;

    auto extract = [&](const char* full_name, const std::string& out_path) -> bool {
        size_t nlen_target = std::strlen(full_name);
        for (size_t i = 0; i + 30 + nlen_target < scd.size(); i++) {
            if (std::memcmp(scd.data() + i, "PK\x03\x04", 4) != 0) continue;
            u16 nlen;
            std::memcpy(&nlen, scd.data() + i + 26, 2);
            if (nlen != nlen_target) continue;
            if (std::memcmp(scd.data() + i + 30, full_name,
                            nlen_target) != 0)
                continue;
            u32 csize;
            u16 method, elen;
            std::memcpy(&csize, scd.data() + i + 18, 4);
            std::memcpy(&method, scd.data() + i + 8, 2);
            std::memcpy(&elen, scd.data() + i + 28, 2);
            if (method != 0) return false; // stored only (scd files are stored)
            size_t off = i + 30 + nlen + elen;
            FILE* o = std::fopen(out_path.c_str(), "wb");
            if (!o) return false;
            std::fwrite(scd.data() + off, 1, csize, o);
            std::fclose(o);
            return true;
        }
        return false;
    };

    return extract("units/UEL0001/UEL0001_LOD0.scm", kScmFile) &&
           extract("units/UEL0001/UEL0001_A001.sca", kScaFile);
}

} // namespace

TEST_CASE("Retail UEL0001 bone names parse correctly (NAME header skipped)",
          "[anim][retail]") {
    if (!ensure_extracted()) {
        WARN("FA install not present, skipping retail anim test");
        return;
    }
    auto scm = read_file(kScmFile);
    auto bones = parse_scm_bones(scm);
    REQUIRE(bones.has_value());
    // 29 bones, of which 19 move the mesh. The others are places for shots, feet and cargo.
    REQUIRE(bones->bones.size() == 29);
    // The names are behind a header of 16 bytes.
    CHECK(bones->bones[0].name == "UEL0001");
    CHECK(bones->bones[1].name == "Torso");
    CHECK(bones->bones[2].name == "Right_Leg_B01");
    CHECK(bones->find_bone("uel0001") == 0);
    CHECK(bones->find_bone("torso") == 1);
    CHECK(bones->find_bone("right_leg_b01") == 2);
    // Bones from 19 on can be found, too.
    CHECK(bones->find_bone("attachpoint") == 19);
    CHECK(bones->find_bone("left_footfall") == 24);
    CHECK(bones->find_bone("right_arm_muzzle") == 26);

    // The matrices are stored by columns: the place is in [12] to [14], and [3], [7], [11] are
    // 0.
    const auto& torso = bones->bones[1].inverse_bind_pose;
    CHECK_THAT(torso[12], WithinAbs(-0.015f, 0.01f));
    CHECK_THAT(torso[13], WithinAbs(-12.479f, 0.01f));
    CHECK_THAT(torso[14], WithinAbs(-0.082f, 0.01f));
    CHECK_THAT(torso[3], WithinAbs(0.0f, 1e-4f));
    CHECK_THAT(torso[7], WithinAbs(0.0f, 1e-4f));
    CHECK_THAT(torso[11], WithinAbs(0.0f, 1e-4f));
    CHECK_THAT(torso[15], WithinAbs(1.0f, 1e-4f));
}

TEST_CASE("Retail UEL0001 walk anim produces non-identity bone matrices",
          "[anim][retail]") {
    if (!ensure_extracted()) {
        WARN("FA install not present, skipping retail anim test");
        return;
    }
    auto scm = read_file(kScmFile);
    auto sca = read_file(kScaFile);

    auto bones = parse_scm_bones(scm);
    REQUIRE(bones.has_value());

    // There is some movement in the file. Against the middle, because a walk ends as it begins.
    auto sca_data = parse_sca(sca);
    REQUIRE(sca_data.has_value());
    REQUIRE(sca_data->num_frames > 1);
    {
        bool any_motion = false;
        const auto& f0 = sca_data->frames.front();
        const auto& f1 = sca_data->frames[sca_data->num_frames / 2];
        for (size_t i = 0; i < f0.bones.size(); i++) {
            float dp = std::abs(f1.bones[i].position.x - f0.bones[i].position.x) +
                       std::abs(f1.bones[i].position.y - f0.bones[i].position.y) +
                       std::abs(f1.bones[i].position.z - f0.bones[i].position.z);
            float dr = std::abs(f1.bones[i].rotation.x - f0.bones[i].rotation.x) +
                       std::abs(f1.bones[i].rotation.y - f0.bones[i].rotation.y) +
                       std::abs(f1.bones[i].rotation.z - f0.bones[i].rotation.z) +
                       std::abs(f1.bones[i].rotation.w - f0.bones[i].rotation.w);
            if (dp + dr > 0.001f) any_motion = true;
        }
        REQUIRE(any_motion);
    }

    // The same in the program's own way.
    Unit unit;
    unit.set_bone_data(&*bones);
    unit.init_animated_bones();
    REQUIRE(unit.animated_bone_count() == 29);

    AnimCache cache(nullptr);
    cache.inject("/units/uel0001/uel0001_a001.sca", *sca_data);

    AnimManipulator anim;
    anim.set_owner(&unit);
    anim.play_anim("/units/uel0001/uel0001_a001.sca", true, &cache);
    anim.set_rate(1.0f);

    // At several times every matrix is a sound one: its last row is (0,0,0,1), and no bone is
    // further than 50 away.
    f32 total_dev = 0.0f;
    for (int step = 0; step < 8; step++) {
        anim.tick(0.3f);
        anim.apply_pose();
        unit.compose_pose();
        for (const auto& m : unit.animated_bone_matrices()) {
            // the last row
            CHECK_THAT(m[3], WithinAbs(0.0f, 1e-3f));
            CHECK_THAT(m[7], WithinAbs(0.0f, 1e-3f));
            CHECK_THAT(m[11], WithinAbs(0.0f, 1e-3f));
            CHECK_THAT(m[15], WithinAbs(1.0f, 1e-3f));
            // how far
            f32 tmag = std::sqrt(m[12] * m[12] + m[13] * m[13] + m[14] * m[14]);
            CHECK(tmag < 50.0f);
            total_dev += std::abs(m[0] - 1.0f) + std::abs(m[5] - 1.0f) +
                         std::abs(m[10] - 1.0f);
        }
    }
    // And something has moved.
    CHECK(total_dev > 0.01f);
}
