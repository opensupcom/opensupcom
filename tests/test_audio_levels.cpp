// How loud a sound is, and whether the player hears it at all. The banks are made here, a tone
// and a few cues, so that every expectation is worked out from the bytes that were written;
// what comes out of the mixer is measured.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "registered_entity.hpp"

#include "audio/sound_manager.hpp"
#include "audio/xgs_parser.hpp"
#include "audio/xsb_parser.hpp"
#include "lua/lua_state.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "sim/army_brain.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <type_traits>
#include <vector>

using namespace osc;
using audio::SoundManager;
using Catch::Approx;

namespace {

/// A file as it grows. A u32 can be left open and filled in when it is known.
struct File {
    std::vector<u8> bytes;

    template <typename T> File& put(T value) {
        static_assert(std::is_trivially_copyable_v<T>);
        const auto* p = reinterpret_cast<const u8*>(&value);
        bytes.insert(bytes.end(), p, p + sizeof(T));
        return *this;
    }
    File& text(const std::string& s, size_t size) {
        for (size_t i = 0; i < size; ++i) put<u8>(i < s.size() ? static_cast<u8>(s[i]) : 0);
        return *this;
    }
    File& zeros(size_t count) { return text("", count); }
    template <typename T> void set(size_t at, T value) {
        std::memcpy(bytes.data() + at, &value, sizeof(T));
    }
    u32 here() const { return static_cast<u32>(bytes.size()); }
    void save(const fs::path& path) const {
        std::ofstream(path, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
    }
};

struct Curve {
    std::string variable;
    std::vector<std::pair<f32, f32>> points;
};

const std::vector<std::string> kVariables = {"Distance", "Angle", "Duck", "DuckLength",
                                             "AttackTime", "ReleaseTime", "Near"};
constexpr f32 kDuckLength = 0.5f, kNear = 300.0f;
const std::vector<Curve> kCurves = {
    {"Distance", {{0, 0}, {1000, -2000}, {4000, -9600}}},
    {"Angle", {{0, 0}, {90, -1800}, {180, 0}}},
    {"Duck", {{0, 0}, {1, -1000}}},
    {"ReleaseTime", {{0, 0}, {1000, -9600}}},
};
constexpr u8 kGlobal = 230, kWorld = 200, kMenu = 120; // volume bytes of the categories

/// SupCom.xgs, and at what offset each curve is in it.
std::vector<u32> write_settings(const fs::path& dir) {
    File f;
    f.text("XGSF", 4).zeros(0x4E + 64 - 4);
    const std::vector<std::string> categories = {"Global", "World", "Interface"};
    f.set<u16>(0x13, static_cast<u16>(categories.size()));
    f.set<u16>(0x15, static_cast<u16>(kVariables.size()));
    f.set<u16>(0x1B, static_cast<u16>(kCurves.size()));
    f.set<u32>(0x21, f.here());
    const u8 volumes[] = {kGlobal, kWorld, kMenu};
    for (size_t i = 0; i < categories.size(); ++i)
        f.put<u8>(0xFF).zeros(5).put<u16>(i ? 0 : 0xFFFF).put<u8>(volumes[i]).put<u8>(2);
    f.set<u32>(0x25, f.here());
    for (const auto& name : kVariables)
        f.put<u8>(1).put<f32>(name == "DuckLength" ? kDuckLength : name == "Near" ? kNear : 0)
            .put<f32>(-1e6f).put<f32>(1e6f);
    const auto names = [&](size_t index_at, const std::vector<std::string>& all) {
        std::vector<u32> where;
        for (const auto& name : all) { where.push_back(f.here()); f.text(name, name.size() + 1); }
        f.set<u32>(index_at, f.here());
        for (const u32 at : where) f.put<u32>(at).put<u16>(0xFFFF);
    };
    names(0x2D, categories);
    names(0x35, kVariables);
    f.set<u32>(0x41, f.here());
    std::vector<u32> codes;
    for (const auto& curve : kCurves) {
        codes.push_back(f.here());
        const auto variable = std::find(kVariables.begin(), kVariables.end(), curve.variable);
        f.put<u16>(static_cast<u16>(variable - kVariables.begin()));
        f.put<u8>(static_cast<u8>(curve.points.size())).put<u16>(0);
        for (const auto& [x, y] : curve.points) f.put<f32>(x).put<f32>(y).put<u8>(0);
    }
    f.save(dir / "SupCom.xgs");
    return codes;
}

struct Cue {
    std::string name;
    u16 category;
    u8 volume, track;
    std::vector<u32> codes, track_codes;
    u8 from = 0, to = 0; ///< the track's volume drawn between them, if not both 0
    u16 waves = 1;       ///< to choose from: the first of the bank, and the next ones
};

constexpr u32 kRate = SoundManager::kMixRate;
constexpr f32 kTone = 0.25f; // amplitude of wave 0, and each next one has half of that

void write_banks(const fs::path& dir, const std::vector<Cue>& cues) {
    File w; // the waves: a second of a tone, mono, 16 bits
    constexpr u32 kWaves = 2, kSize = kRate * 2;
    w.text("WBND", 4).put<u32>(43).put<u32>(42).zeros(40);
    const u32 bank = w.here();
    w.put<u32>(0).put<u32>(kWaves).text("Tone", 64).put<u32>(24).put<u32>(64).put<u32>(4)
        .zeros(12);
    const u32 entries = w.here();
    for (u32 i = 0; i < kWaves; ++i)
        w.put<u32>(kRate << 4).put<u32>(1u << 2 | kRate << 5 | 2u << 23 | 1u << 31)
            .put<u32>(i * kSize).put<u32>(kSize).put<u32>(0).put<u32>(0);
    const u32 data = w.here();
    for (u32 i = 0; i < kWaves; ++i)
        for (u32 s = 0; s < kRate; ++s)
            w.put<i16>(static_cast<i16>(32767.0f * kTone / static_cast<f32>(1u << i) *
                                        std::sin(6.2831853f * 480.0f * s / kRate)));
    const u32 segments[5][2] = {{bank, entries - bank}, {entries, kWaves * 24},
                                {0, 0}, {0, 0}, {data, kWaves * kSize}};
    for (u32 i = 0; i < 5; ++i) {
        w.set<u32>(12 + i * 8, segments[i][0]);
        w.set<u32>(16 + i * 8, segments[i][1]);
    }
    w.save(dir / "Tone.xwb");

    File f;
    f.text("SDBK", 4).put<u16>(43).zeros(0x4A + 64 - 6);
    f.set<u16>(0x15, static_cast<u16>(cues.size()));
    f.set<u16>(0x19, static_cast<u16>(cues.size()));
    f.set<u8>(0x1B, 1);
    f.set<u32>(0x22, 0xFFFFFFFF);
    f.set<u32>(0x3A, f.here());
    f.text("Tone", 64);
    f.set<u32>(0x2A, f.here());
    for (const auto& cue : cues) f.text(cue.name, cue.name.size() + 1);
    std::vector<u32> sounds;
    for (const auto& cue : cues) {
        const u32 at = f.here();
        sounds.push_back(at);
        const u8 curves = static_cast<u8>((cue.codes.empty() ? 0 : 2) |
                                          (cue.track_codes.empty() ? 0 : 4));
        f.put<u8>(1 | curves).put<u16>(cue.category).put<u8>(cue.volume).put<i16>(0)
            .put<u8>(0).put<u16>(0).put<u8>(1);
        if (curves) {
            const u32 block = f.here();
            f.put<u16>(0);
            for (const auto* codes : {&cue.codes, &cue.track_codes}) {
                if (codes->empty()) continue;
                f.put<u8>(static_cast<u8>(codes->size()));
                for (const u32 code : *codes) f.put<u32>(code);
            }
            f.set<u16>(block, static_cast<u16>(f.here() - block));
        }
        f.put<u8>(cue.track);
        f.put<u32>(f.here() + 4); // its events, right after this
        const bool drawn = cue.from || cue.to;
        const u32 type = cue.waves > 1 ? (drawn ? 6 : 3) : (drawn ? 4 : 1);
        f.put<u8>(1).put<u32>(type).put<u16>(0).put<u8>(0xFF).put<u8>(0x0C);
        if (cue.waves == 1) f.put<u16>(0).put<u8>(0);
        f.put<u8>(0).put<u16>(0).put<u16>(36000);
        if (drawn) f.put<i16>(0).put<i16>(0).put<u8>(cue.from).put<u8>(cue.to).put<u8>(0x80);
        if (cue.waves > 1) {
            f.put<u16>(cue.waves).put<u16>(3).put<u32>(0xFFFFFFFF);
            for (u16 i = 0; i < cue.waves; ++i) f.put<u16>(i).put<u8>(0).put<u8>(0).put<u8>(0xFF);
        }
    }
    f.set<u32>(0x26, f.here());
    for (const u32 sound : sounds)
        f.put<u8>(5).put<u32>(sound).put<u32>(0).put<u8>(0xFF).put<u32>(0).put<u8>(0);
    f.save(dir / "Tone.xsb");
}

/// A sounds folder with these cues, and a manager that plays them into memory. Two tests that run at the same
/// time each have their own.
struct Bank {
    fs::path dir;
    std::vector<u32> code; ///< of kCurves
    std::unique_ptr<SoundManager> mgr;

    explicit Bank(const std::string& name)
        : dir(fs::temp_directory_path() / ("osc_975_" + name + "-" + std::to_string(std::random_device{}()))) {
        fs::remove_all(dir);
        fs::create_directories(dir);
        code = write_settings(dir);
    }
    ~Bank() {
        mgr.reset();
        std::error_code ignored;
        fs::remove_all(dir, ignored);
    }
    SoundManager& with(const std::vector<Cue>& cues) {
        write_banks(dir, cues);
        mgr = std::make_unique<SoundManager>(dir, false, SoundManager::Output::Memory);
        REQUIRE_FALSE(mgr->is_headless());
        return *mgr;
    }
    std::vector<u32> placed() const { return {code[0], code[1]}; }
    std::vector<u32> ducked() const { return {code[0], code[1], code[2]}; }
};

/// How loud the next tenth of a second is on the left, 1 for the full tone.
f32 heard(SoundManager& mgr) {
    mgr.mix(kRate / 50); // miniaudio glides to a new volume in 7.5 ms
    const auto pcm = mgr.mix(kRate / 10);
    f64 sum = 0;
    for (size_t i = 0; i < pcm.size(); i += 2) sum += f64{pcm[i]} * pcm[i];
    return static_cast<f32>(std::sqrt(sum / (pcm.size() / 2) * 2)) / kTone;
}

f32 gain(f32 hundredths) { return std::pow(10.0f, hundredths / 2000.0f); }

f32 on(size_t curve, f32 x) {
    audio::RpcCurve c;
    for (const auto& [px, py] : kCurves[curve].points) c.points.push_back({px, py});
    return audio::XgsParser::evaluate(c, x);
}

f32 world() { return audio::volume_of_byte(kGlobal) * audio::volume_of_byte(kWorld); }

} // namespace

TEST_CASE("a volume byte counts by its square, up to +6 dB", "[audio]") {
    CHECK(audio::volume_of_byte(0) == 0.0f);
    CHECK(20 * std::log10(audio::volume_of_byte(255)) == Approx(6.0));
    for (const u8 b : {10, 60, 127})
        CHECK(audio::volume_of_byte(2 * b) / audio::volume_of_byte(b) == Approx(4.0));
}

TEST_CASE("a cue is as loud as its bytes and its categories say", "[audio]") {
    Bank bank("bytes");
    auto& mgr = bank.with({{"loud", 2, 255, 180, {}, {}}, {"soft", 2, 120, 90, {}, {}},
                           {"drawn", 2, 180, 10, {}, {}, 90, 180}});
    const f32 menu = audio::volume_of_byte(kGlobal) * audio::volume_of_byte(kMenu);
    const auto play = [&](const char* cue) {
        const auto sound = mgr.play("Tone", cue);
        REQUIRE(sound != audio::INVALID_SOUND);
        const f32 level = heard(mgr);
        CHECK(level == Approx(mgr.voice_volume(sound)).epsilon(0.02));
        mgr.stop(sound);
        return level;
    };
    CHECK(play("loud") == Approx(menu * audio::volume_of_byte(255) *
                                 audio::volume_of_byte(180)).epsilon(0.02));
    CHECK(play("soft") == Approx(menu * audio::volume_of_byte(120) *
                                 audio::volume_of_byte(90)).epsilon(0.02));

    // A track that varies is anywhere in its range instead of at its own volume.
    f32 least = 10, most = 0;
    for (int i = 0; i < 40; ++i) {
        const f32 track = play("drawn") / menu / audio::volume_of_byte(180);
        least = std::min(least, track);
        most = std::max(most, track);
    }
    CHECK(least > audio::volume_of_byte(90) * 0.97f);
    CHECK(most < audio::volume_of_byte(180) * 1.03f);
    CHECK(most > least * 1.2f);

    // A slider multiplies what the author set, in the category or above it.
    const f32 full = play("loud");
    mgr.set_category_volume("Interface", 0.5f);
    CHECK(play("loud") == Approx(full * 0.5f).epsilon(0.02));
    mgr.set_category_volume("Global", 0.5f);
    CHECK(play("loud") == Approx(full * 0.25f).epsilon(0.02));
}

TEST_CASE("a cue with several waves plays each of them", "[audio]") {
    Bank bank("waves");
    auto& mgr = bank.with({{"either", 2, 180, 180, {}, {}, 0, 0, 2}});
    int loud = 0, soft = 0;
    for (int i = 0; i < 40; ++i) {
        const auto sound = mgr.play("Tone", "either");
        const f32 wave = heard(mgr) / mgr.voice_volume(sound);
        mgr.stop(sound);
        loud += std::fabs(wave - 1.0f) < 0.05f;
        soft += std::fabs(wave - 0.5f) < 0.05f;
    }
    CHECK(loud > 0);
    CHECK(soft > 0);
    CHECK(loud + soft == 40);
}

TEST_CASE("music and clicks are as loud wherever the camera looks", "[audio]") {
    Bank bank("flat");
    auto& mgr = bank.with({{"click", 2, 180, 180, {}, {}}});
    const auto at = [&](Vector3 where) {
        mgr.set_listener_position(where, 60);
        const auto sound = mgr.play("Tone", "click");
        const f32 level = heard(mgr);
        mgr.stop(sound);
        return level;
    };
    const f32 corner = at({0, 0, 0});
    CHECK(corner > 0.01f);
    CHECK(at({500, 60, 500}) == Approx(corner).epsilon(0.02));
    CHECK(at({1000, 900, 20}) == Approx(corner).epsilon(0.02));
}

TEST_CASE("distance and angle make a far fight quiet", "[audio]") {
    Bank bank("place");
    auto& mgr = bank.with({{"gun", 1, 180, 180, bank.placed(), {}}});
    const f32 own = world() * audio::volume_of_byte(180) * audio::volume_of_byte(180);
    // Ahead, not to a side: half of it is in each ear.
    const auto level = [&](f32 away, f32 zoom) {
        mgr.set_listener_position({500, zoom, 500}, zoom);
        const Vector3 at{500, 0, 500 - away};
        const auto sound = mgr.play("Tone", "gun", &at);
        const f32 out = heard(mgr) * 2;
        mgr.stop(sound);
        const f32 up = zoom - 4, distance = std::hypot(up, away);
        const f32 angle = std::atan2(away, up) * 57.29578f;
        CHECK(out == Approx(own * gain(on(0, distance) + on(1, angle))).epsilon(0.03));
        return out;
    };
    const f32 near = level(0, 60), far = level(500, 60);
    CHECK(near > far * 4); // the camera at home, a fight far away
    CHECK(near > level(0, 1000));
    level(500, 1000);

    // Which side: what is to the right is louder on the right, turned or not.
    const Vector3 east{900, 0, 500};
    const auto left_over_right = [&](Vector3 right, Vector3 forward) {
        mgr.set_listener_position({500, 60, 500}, 60, right, forward);
        const auto sound = mgr.play("Tone", "gun", &east);
        mgr.mix(kRate / 50);
        const auto pcm = mgr.mix(kRate / 10);
        mgr.stop(sound);
        f64 l = 0, r = 0;
        for (size_t i = 0; i < pcm.size(); i += 2) { l += std::fabs(pcm[i]); r += std::fabs(pcm[i + 1]); }
        return l / r;
    };
    CHECK(left_over_right({1, 0, 0}, {0, 0, -1}) < 0.5);
    CHECK(left_over_right({-1, 0, 0}, {0, 0, 1}) > 2);
}

TEST_CASE("a loop follows the camera, a shot keeps the place it had", "[audio]") {
    Bank bank("moves");
    auto& mgr = bank.with({{"gun", 1, 180, 180, bank.placed(), {}}});
    const Vector3 at{500, 0, 500};
    mgr.set_listener_position({500, 60, 500}, 60);
    const auto shot = mgr.play("Tone", "gun", &at);
    const auto loop = mgr.play_loop("Tone", "gun", &at);
    const f32 then = mgr.voice_volume(shot);
    CHECK(mgr.voice_volume(loop) == Approx(then));
    mgr.set_listener_position({100, 60, 100}, 60);
    CHECK(mgr.voice_volume(shot) == Approx(then));
    CHECK(mgr.voice_volume(loop) < then * 0.5f);
}

TEST_CASE("the fight steps back while the computer speaks", "[audio]") {
    Bank bank("duck");
    auto& mgr = bank.with({{"gun", 1, 180, 180, bank.ducked(), {}}, {"voice", 2, 180, 180, {}, {}}});
    const Vector3 at{500, 0, 500};
    mgr.set_listener_position({500, 60, 500}, 60);
    const auto gun = mgr.play_loop("Tone", "gun", &at);
    const f32 before = mgr.voice_volume(gun);
    const auto wait = [&](f32 seconds) {
        for (f32 t = 0; t < seconds; t += 0.05f) {
            mgr.mix(kRate / 20);
            mgr.frame(0.05f);
        }
    };
    const auto voice = mgr.play("Tone", "voice"); // a second long
    wait(0.2f);
    CHECK(mgr.voice_volume(gun) == Approx(before));
    mgr.duck_while(voice);
    wait(kDuckLength / 2);
    CHECK(mgr.voice_volume(gun) < before);
    CHECK(mgr.voice_volume(gun) > before * gain(on(2, 1)));
    wait(kDuckLength / 2 + 0.05f);
    CHECK(mgr.voice_volume(gun) == Approx(before * gain(on(2, 1))));
    wait(1.0f + kDuckLength);
    CHECK_FALSE(mgr.is_playing(voice));
    CHECK(mgr.voice_volume(gun) == Approx(before));
}

TEST_CASE("a loop ends with the fade of its release curve", "[audio]") {
    Bank bank("release");
    auto& mgr = bank.with({{"fades", 1, 180, 180, {}, {bank.code[3]}},
                           {"stops", 1, 180, 180, {}, {}}});
    const auto fades = mgr.play_loop("Tone", "fades"), stops = mgr.play_loop("Tone", "stops");
    const f32 full = mgr.voice_volume(fades);
    mgr.release(fades);
    mgr.release(stops);
    CHECK_FALSE(mgr.is_active(stops));
    mgr.frame(0.25f);
    CHECK(mgr.voice_volume(fades) == Approx(full * gain(on(3, 250))));
    mgr.frame(0.9f);
    CHECK_FALSE(mgr.is_active(fades));
}

namespace {

constexpr i32 kPlayer = 0, kFriend = 1, kEnemy = 2;

/// A flat map in the fog, the player's army with one friend and one enemy, and a camera
/// near the ground at (128, 128).
struct Field {
    Bank bank{"fog"};
    SoundManager& mgr;
    lua::LuaState lua;
    sim::SimState sim{lua.raw(), nullptr};

    Field() : mgr(bank.with({{"gun", 1, 180, 180, bank.placed(), {}},
                             {"other", 1, 180, 180, bank.placed(), {}}})) {
        sim.set_terrain(std::make_unique<map::Terrain>(
            map::Heightmap(256, 256, 1.0f / 128.0f, std::vector<u16>(257u * 257u, 1280)),
            20.0f, true));
        for (const char* name : {"ARMY_1", "ARMY_2", "ARMY_3"}) sim.add_army(name, "a");
        sim.set_alliance(kPlayer, kFriend, sim::Alliance::Ally);
        sim.set_alliance(kPlayer, kEnemy, sim::Alliance::Enemy);
        sim.set_alliance(kFriend, kEnemy, sim::Alliance::Enemy);
        sim.set_fog_of_war("explored");
        sim.build_visibility_grid();
        sim.set_fog_presentation_enabled(true);
        sim.set_focus_army(kPlayer);
        sim.set_listener(true);
        mgr.set_listener_position({128, 60, 128}, 60);
        tick();
    }
    void listen() { mgr.hear(sim.take_sounds()); }
    void tick() {
        sim.tick();
        listen();
    }

    sim::Unit& unit(i32 army, f32 x, const char* layer = "Land") {
        auto& u = test::registered<sim::Unit>(sim);
        u.set_army(army);
        u.set_position({x, 20, 128});
        u.set_layer(layer);
        return u;
    }
    sim::Entity& eye(i32 army, f32 x, const char* sense = "Vision") {
        auto& e = test::registered<sim::Entity>(sim);
        e.set_army(army);
        e.set_position({x, 20, 128});
        e.init_intel(sense, 10.0f);
        e.enable_intel(sense);
        tick();
        return e;
    }
    size_t shots(const sim::Entity& from) {
        const size_t before = mgr.active_voice_count();
        sim.play_sound(from, "Tone", "gun", "");
        listen();
        const size_t made = mgr.active_voice_count() - before;
        tick();
        return made;
    }
};

} // namespace

TEST_CASE("a fight the army does not see is not heard", "[audio][fow]") {
    Field f;
    auto& tank = f.unit(kEnemy, 60);
    CHECK(f.shots(tank) == 0);

    SECTION("until it sees it") {
        f.eye(kPlayer, 60);
        CHECK(f.shots(tank) == 1);
    }
    SECTION("nor by radar") {
        f.eye(kPlayer, 60, "Radar");
        CHECK(f.shots(tank) == 0);
    }
    SECTION("until a friend sees it") {
        f.eye(kFriend, 60);
        CHECK(f.shots(tank) == 1);
    }
    SECTION("but it is without the fog, and for an observer") {
        f.sim.set_fog_presentation_enabled(false);
        CHECK(f.shots(tank) == 1);
        f.sim.set_fog_presentation_enabled(true);
        CHECK(f.shots(tank) == 0);
        f.sim.set_focus_army(-1);
        CHECK(f.shots(tank) == 1);
    }
    SECTION("and what is under the water is a matter of the water's sight") {
        auto& boat = f.unit(kEnemy, 200, "Sub");
        f.eye(kPlayer, 200);
        CHECK(f.shots(boat) == 0);
        f.eye(kPlayer, 200, "WaterVision");
        CHECK(f.shots(boat) == 1);
    }
}

TEST_CASE("of the same shot there is one in a beat", "[audio]") {
    Field f;
    f.sim.set_fog_presentation_enabled(false);
    auto& a = f.unit(kPlayer, 120);
    auto& b = f.unit(kPlayer, 130);
    f.sim.play_sound(a, "Tone", "gun", "");
    f.sim.play_sound(b, "Tone", "gun", "");
    f.listen();
    CHECK(f.mgr.active_voice_count() == 1);
    f.sim.play_sound(b, "Tone", "other", "");
    f.listen();
    CHECK(f.mgr.active_voice_count() == 2);
    f.tick();
    f.sim.play_sound(b, "Tone", "gun", "");
    f.listen();
    CHECK(f.mgr.active_voice_count() == 3);
}

TEST_CASE("the loop of a unit is there while the unit is in sight", "[audio][fow]") {
    Field f;
    auto& factory = f.unit(kEnemy, 60);
    const auto set = [&](const char* cue) {
        f.sim.set_ambient_sound(factory, std::make_shared<SoundCue>(SoundCue{"Tone", cue, ""}));
        f.tick();
    };
    set("gun");
    CHECK(f.mgr.active_voice_count() == 0);

    auto& eye = f.eye(kPlayer, 60);
    f.tick();
    CHECK(f.mgr.active_voice_count() == 1);
    const size_t begun = f.mgr.plays_accepted();
    set("gun"); // the same again goes on
    CHECK(f.mgr.plays_accepted() == begun);
    set("other");
    CHECK(f.mgr.plays_accepted() == begun + 1);
    CHECK(f.mgr.active_voice_count() == 1);

    eye.set_position({200, 20, 128});
    f.tick();
    f.tick();
    CHECK(f.mgr.active_voice_count() == 0);
    eye.set_position({60, 20, 128});
    f.tick();
    f.tick();
    CHECK(f.mgr.active_voice_count() == 1);

    // It begins only with the camera near and on it, and goes on after that.
    f.mgr.stop_all();
    f.mgr.set_listener_position({128, 400, 128}, 400);
    f.tick();
    CHECK(f.mgr.active_voice_count() == 0);
    f.mgr.set_listener_position({128, 60, 128}, 60);
    f.mgr.set_view([](const Vector3&, f32) { return false; });
    f.tick();
    CHECK(f.mgr.active_voice_count() == 0);
    f.mgr.set_view([](const Vector3&, f32) { return true; });
    f.tick();
    CHECK(f.mgr.active_voice_count() == 1);
    f.mgr.set_view([](const Vector3&, f32) { return false; });
    f.tick();
    CHECK(f.mgr.active_voice_count() == 1);
}

TEST_CASE("what a match wants to be heard waits until somebody listens, in its order", "[audio]") {
    Field f;
    f.sim.set_fog_presentation_enabled(false);
    auto& factory = f.unit(kPlayer, 120);
    const auto begun = f.mgr.plays_accepted();
    f.sim.play_sound(factory, "Tone", "gun", "");
    f.sim.set_ambient_sound(factory, std::make_shared<SoundCue>(SoundCue{"Tone", "other", ""}));
    f.sim.tick();
    f.sim.set_ambient_sound(factory, nullptr);
    f.sim.tick();
    CHECK(f.mgr.plays_accepted() == begun);

    const auto said = f.sim.take_sounds();
    CHECK(f.sim.take_sounds().list.empty());
    REQUIRE(said.list.size() == 4);
    CHECK(std::holds_alternative<SoundOrders::Once>(said.list[0]));
    REQUIRE(std::holds_alternative<SoundOrders::Loops>(said.list[1]));
    CHECK(std::get<SoundOrders::Loops>(said.list[1]).all.size() == 1);
    CHECK(std::holds_alternative<SoundOrders::LoopEnds>(said.list[2]));
    CHECK(std::get<SoundOrders::Loops>(said.list[3]).all.empty());

    // The shot and the loop begin, and the loop ends again.
    f.mgr.hear(said);
    CHECK(f.mgr.plays_accepted() == begun + 2);
    CHECK(f.mgr.active_voice_count() == 1);
}

TEST_CASE("the loop of a unit ends when the unit is gone, between two beats as well", "[audio]") {
    Field f;
    f.sim.set_fog_presentation_enabled(false);
    auto& factory = f.unit(kPlayer, 120);
    f.sim.set_ambient_sound(factory, std::make_shared<SoundCue>(SoundCue{"Tone", "gun", ""}));
    f.tick();
    CHECK(f.mgr.active_voice_count() == 1);
    f.sim.entity_registry().unregister_entity(factory.entity_id());
    f.listen();
    CHECK(f.mgr.active_voice_count() == 0);
}

TEST_CASE("the loops of a match end with it, music does not", "[audio]") {
    Field f;
    f.sim.set_fog_presentation_enabled(false);
    auto& factory = f.unit(kPlayer, 120);
    f.mgr.play_loop("Tone", "gun");
    f.sim.set_ambient_sound(factory, std::make_shared<SoundCue>(SoundCue{"Tone", "other", ""}));
    f.tick();
    CHECK(f.mgr.active_voice_count() == 2);
    f.mgr.end_match();
    CHECK(f.mgr.active_voice_count() == 1);
}
