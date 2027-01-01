// What a script does to an emitter reaches its particles: ScaleEmitter, OffsetEmitter,
// SetEmitterParam and SetEmitterCurveParam. And what the blueprint says of when an emitter
// runs, who has to see it, what is drawn over what, which way a quad faces, and the water line.
// As in the game: a .bp on the disk, the real functions, ParticleSystem, and the numbers for
// the GPU. The rules are the original's, see sim/emitter_params.hpp.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "drawn_match.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <random>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "particle_stage.hpp"

#include "core/game_profile.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "map/heightmap.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "renderer/camera.hpp"
#include "renderer/emitter_blueprint.hpp"
#include "renderer/particle_system.hpp"
#include "sim/entity.hpp"
#include "sim/entity_registry.hpp"
#include "sim/ieffect.hpp"
#include "sim/sim_state.hpp"
#include "ui/console_var.hpp"

extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

using Catch::Approx;
using osc::f32;
using namespace osc::renderer;

namespace {

/// One emitter in a real sim, drawn by a real ParticleSystem.
struct EmitterFixture {
    osc::lua::LuaState lua{osc::lua::StandardLibraries::OsIo};
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::sim::Entity* entity = nullptr;
    EmitterBlueprintCache cache;
    osc::test::DrawnEffects particles;
    std::string blueprint;

    explicit EmitterFixture(const std::string& body,
                            const std::string& script = "") {
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
        entity = sim.entity_registry().find(sim.entity_registry().register_entity(
            std::make_unique<osc::sim::Entity>()));
        entity->set_position({100.0f, 0.0f, 100.0f});

        static int serial = 0;
        blueprint = (std::filesystem::temp_directory_path() /
                     ("osc_785_" + std::to_string(std::random_device{}()) + "_" +
                      std::to_string(serial++) + ".bp"))
                        .generic_string();
        FILE* f = std::fopen(blueprint.c_str(), "w");
        REQUIRE(f != nullptr);
        std::fputs(("EmitterBlueprint {\n" + body + "}\n").c_str(), f);
        std::fclose(f);

        lua_State* L = lua.raw();
        lua_newtable(L);
        lua_pushstring(L, "_c_object");
        lua_pushlightuserdata(L, entity);
        lua_rawset(L, -3);
        lua_setglobal(L, "entity");
        REQUIRE(run("fx = CreateAttachedEmitter(entity, -1, 1, '" + blueprint +
                    "')" + script) == "");
    }
    ~EmitterFixture() { std::remove(blueprint.c_str()); }

    /// A second emitter of this blueprint on the same entity.
    void another(const std::string& script) {
        REQUIRE(run("fx = CreateAttachedEmitter(entity, -1, 1, '" + blueprint +
                    "')" + script) == "");
    }
    /// The game's camera, `distance` above the emitter and looking down.
    void look_from(f32 distance, f32 x = 100.0f) {
        Camera camera;
        camera.init(1024, 1024);
        camera.set_target(x, 100.0f);
        camera.set_fov(0.785398f);
        camera.set_distance(distance);
        particles.set_view(EmitterView{Frustum(camera.view_proj(kAspect)),
                                       camera.lod_plane(kAspect)});
    }
    static constexpr f32 kAspect = 16.0f / 9.0f;

    /// Runs Lua; returns the error message, empty when there was none.
    std::string run(const std::string& code) {
        lua_State* L = lua.raw();
        std::string error;
        if (luaL_loadbuffer(L, code.c_str(), code.size(), "=t") != 0 ||
            lua_pcall(L, 0, 0, 0) != 0) {
            error = lua_tostring(L, -1);
            lua_pop(L, 1);
        }
        return error;
    }

    void advance(f32 ticks) {
        particles.sync_effects(sim, cache, lua.raw());
        particles.update(ticks * 0.1f);
    }
    std::span<const ParticleInstance> drawn() {
        return particles.build_instances(0, 0, 0);
    }
    /// The youngest drawn particle.
    const ParticleInstance& newest() {
        const auto& all = drawn();
        REQUIRE_FALSE(all.empty());
        const ParticleInstance* best = &all.front();
        for (const auto& p : all)
            if (p.life_fraction < best->life_fraction) best = &p;
        return *best;
    }
};

std::string curve(const char* name, f32 height, f32 size = 0.0f) {
    return std::string(name) + " = { XRange = 1000, Keys = { { x=0, y=" +
           std::to_string(height) + ", z=" + std::to_string(size) + " } } },\n";
}

const std::string kEndless =
    "Lifetime = -1,\nRepeattime = 1000,\nTexture = 'a',\nRampTexture = 'b',\n"
    "TextureFramecount = 1,\nTextureStripcount = 1,\n";

} // namespace

TEST_CASE("ScaleEmitter multiplies every length of an effect and nothing "
          "else",
          "[particles][emitter]") {
    const std::string body =
        kEndless + "Gravity = true,\n" + curve("EmitRateCurve", 1) +
        curve("LifetimeCurve", 50) + curve("XPosCurve", 0.5f) +
        curve("YDirectionCurve", 0.25f) + curve("VelocityCurve", 2) +
        curve("ZAccelCurve", 0.125f) + curve("StartSizeCurve", 1) +
        curve("EndSizeCurve", 2) + curve("InitialRotationCurve", 30) +
        curve("RotationRateCurve", 5);
    constexpr f32 kScale = 3.0f;
    constexpr f32 kOffset = 7.0f;

    EmitterFixture plain(body, ":OffsetEmitter(7, 0, 0)");
    EmitterFixture scaled(body, ":ScaleEmitter(3):OffsetEmitter(7, 0, 0)");
    plain.advance(1);
    scaled.advance(1);
    for (int tick = 1; tick < 6; ++tick) {
        INFO("tick " << tick);
        const auto a = plain.drawn().front();
        const auto b = scaled.drawn().front();
        CHECK(b.size == Approx(a.size * kScale));
        const f32 x = plain.entity->position().x + kOffset;
        CHECK(b.pos_x - x == Approx((a.pos_x - x) * kScale));
        CHECK(b.pos_z - 100.0f ==
              Approx((a.pos_z - 100.0f) * kScale).margin(1e-4));
        // Gravity is the same pull at any scale.
        const f32 age = a.life_fraction * 50.0f;
        const f32 fall = -0.5f * 0.02f * age * age;
        CHECK(b.pos_y - fall == Approx((a.pos_y - fall) * kScale).margin(1e-4));
        CHECK(b.rotation == Approx(a.rotation));
        CHECK(b.life_fraction == Approx(a.life_fraction));
        plain.advance(1);
        scaled.advance(1);
    }
}

TEST_CASE("an effect is there at the steps of Fidelity that its blueprint names",
          "[particles][emitter]") {
    osc::ui::console_vars_reset();
    const auto* fidelity = osc::ui::find_console_var("graphics_Fidelity");
    REQUIRE(fidelity);
    const std::string body = kEndless + curve("EmitRateCurve", 1) + curve("LifetimeCurve", 50) +
                             curve("StartSizeCurve", 1) + curve("EndSizeCurve", 1);
    const std::array<std::string, 3> name{"LowFidelity", "MedFidelity", "HighFidelity"};
    for (size_t step = 0; step < name.size(); ++step) {
        INFO("at " << step);
        osc::ui::console_var_apply(*fidelity, std::to_string(step));
        for (size_t off = 0; off <= name.size(); ++off) { // the last leaves out none
            EmitterFixture f(body + (off < name.size() ? name[off] + " = false,\n" : ""));
            f.advance(1);
            f.advance(1);
            CHECK(f.drawn().empty() == (off == std::max<size_t>(step, 1))); // no Low
        }
    }
    osc::ui::console_vars_reset();
}

TEST_CASE("ScaleEmitter widens the spawn radius",
          "[particles][emitter]") {
    const std::string body = kEndless + curve("EmitRateCurve", 100) +
                             curve("LifetimeCurve", 50) +
                             curve("StartSizeCurve", 1) +
                             curve("EndSizeCurve", 1) + curve("SizeCurve", 2);
    const auto widest = [&](const char* script) {
        EmitterFixture f(body, script);
        for (int i = 0; i < 5; ++i) f.advance(1);
        f32 reach = 0;
        for (const auto& p : f.drawn())
            reach = std::max(reach, std::hypot(p.pos_x - 100.0f,
                                               p.pos_z - 100.0f));
        return reach;
    };
    // 500 throws of a radius drawn evenly from half the authored width.
    CHECK(widest("") == Approx(1.0f).epsilon(0.05));
    CHECK(widest(":ScaleEmitter(4)") == Approx(4.0f).epsilon(0.05));
}

TEST_CASE("a script may rescale an effect that is already running",
          "[particles][emitter]") {
    EmitterFixture f(kEndless + curve("EmitRateCurve", 1) +
                     curve("LifetimeCurve", 50) + curve("StartSizeCurve", 1) +
                     curve("EndSizeCurve", 1));
    f.advance(1);
    f.advance(1);
    CHECK(f.newest().size == Approx(1.0f));
    REQUIRE(f.run("fx:ScaleEmitter(2.5)") == "");
    f.advance(1);
    f.advance(1);
    CHECK(f.newest().size == Approx(2.5f));
    CHECK(f.drawn().front().size == Approx(1.0f)); // the old one keeps its own
}

TEST_CASE("SetEmitterCurveParam replaces a curve with height and range",
          "[particles][emitter]") {
    const std::string body =
        kEndless + curve("EmitRateCurve", 20) + curve("LifetimeCurve", 50) +
        curve("StartSizeCurve", 1) + curve("EndSizeCurve", 1) +
        curve("XPosCurve", 50) + curve("ZPosCurve", 60);
    // As the teleport and build effects call it: height 0, a width.
    EmitterFixture f(body, ":SetEmitterCurveParam('X_POSITION_CURVE', 4, 2)"
                           ":SetEmitterCurveParam('Z_POSITION_CURVE', 0, 0)");
    for (int i = 0; i < 10; ++i) f.advance(1);
    f32 low = 1e9f, high = -1e9f;
    for (const auto& p : f.drawn()) {
        low = std::min(low, p.pos_x - 100.0f);
        high = std::max(high, p.pos_x - 100.0f);
        CHECK(p.pos_z == Approx(100.0f));
    }
    CHECK(low >= 3.0f);
    CHECK(high <= 5.0f);
    CHECK(high - low > 1.5f); // `size` is the whole range
}

TEST_CASE("ResizeEmitterCurve lets a curve run its course in other ticks",
          "[particles][emitter]") {
    // Size at birth climbs by one per tick of emitter time, and stays at the end.
    const char* course = " = { XRange = 40, Keys = { { x=0, y=1, z=0 }, { x=20, y=21, z=0 },"
                         " { x=40, y=41, z=0 } } },\n";
    const std::string body = kEndless + curve("EmitRateCurve", 1) + curve("LifetimeCurve", 100) +
                             "StartSizeCurve" + course + "EndSizeCurve" + course;
    const auto resized = [](const std::string& ticks) {
        return ":ResizeEmitterCurve('BEGINSIZE_CURVE', " + ticks + ")"
               ":ResizeEmitterCurve('ENDSIZE_CURVE', " + ticks + ")";
    };
    const auto sizes = [&](const std::string& script) {
        EmitterFixture f(body, script.c_str());
        std::vector<f32> all;
        for (int i = 0; i < 60; ++i) {
            f.advance(1);
            all.push_back(f.newest().size);
        }
        return all;
    };
    const auto plain = sizes(""), quick = sizes(resized("10")), slow = sizes(resized("80"));
    for (size_t i = 0; i < 9; ++i) CHECK(quick[i] == Approx(plain[i * 4]).epsilon(0.01));
    CHECK(quick.back() == Approx(plain.back()));
    for (size_t i = 0; i < 30; ++i) CHECK(slow[i * 2] == Approx(plain[i]).epsilon(0.01));
    // The last word counts, and it is said about the curve of the blueprint.
    CHECK(sizes(resized("80") + resized("10")) == quick);

    // One value for all time has no length, and one that is given later takes the place.
    const std::string flat = ":SetEmitterCurveParam('BEGINSIZE_CURVE', 5, 0)"
                             ":SetEmitterCurveParam('ENDSIZE_CURVE', 5, 0)";
    for (const auto& script : {flat + resized("10"), resized("10") + flat})
        for (f32 size : sizes(script)) CHECK(size == Approx(5.0f));
}

TEST_CASE("LIFETIME counts ticks, on both sides, from creation",
          "[particles][emitter]") {
    const auto ticks_alive = [](const std::string& body, const char* script) {
        EmitterFixture f(body, script);
        int ticks = 0;
        const auto id = f.sim.effect_registry().all().back()->id();
        while (f.sim.effect_registry().find(id) && ticks < 60) {
            f.sim.tick();
            ++ticks;
        }
        return ticks;
    };
    const std::string rest = "Repeattime = 1000,\nTexture = 'a',\n"
                             "RampTexture = 'b',\n" +
                             curve("EmitRateCurve", 1) +
                             curve("LifetimeCurve", 1);
    // An endless blueprint gets an end, a short one a later end.
    CHECK(ticks_alive("Lifetime = -1,\n" + rest, "") == 60);
    CHECK(ticks_alive("Lifetime = -1,\n" + rest,
                      ":SetEmitterParam('LIFETIME', 12)") == 12);
    CHECK(ticks_alive("Lifetime = 3,\n" + rest,
                      ":SetEmitterParam('LIFETIME', 12)") == 12);
    // FAF writes it 'Lifetime'; the registry does not mind.
    CHECK(ticks_alive("Lifetime = 3,\n" + rest,
                      ":SetEmitterParam('Lifetime', 12)") == 12);
    CHECK(ticks_alive("Lifetime = 3,\n" + rest,
                      ":SetEmitterParam('LIFETIME', -1)") == 60);

    // The renderer throws particles for exactly as long.
    EmitterFixture f("Lifetime = -1,\n" + rest,
                     ":SetEmitterParam('LIFETIME', 12)");
    for (int i = 0; i < 11; ++i) f.advance(1);
    CHECK(f.particles.active_emitter_count() == 1);
    f.advance(1.5f);
    CHECK(f.particles.active_emitter_count() == 0);
}

TEST_CASE("REPEATTIME is the period the curves cycle with",
          "[particles][emitter]") {
    // Size at birth climbs by one per tick of emitter time.
    const std::string body =
        "Lifetime = -1,\nRepeattime = 40,\nTexture = 'a',\nRampTexture = 'b',\n"
        "StartSizeCurve = { XRange = 40, Keys = { { x=0, y=1, z=0 },"
        " { x=40, y=41, z=0 } } },\n"
        "EndSizeCurve = { XRange = 40, Keys = { { x=0, y=1, z=0 },"
        " { x=40, y=41, z=0 } } },\n" +
        curve("EmitRateCurve", 1) + curve("LifetimeCurve", 100);
    EmitterFixture authored(body);
    EmitterFixture shortened(body, ":SetEmitterParam('REPEATTIME', 8)");
    f32 largest_authored = 0, largest_shortened = 0;
    for (int i = 0; i < 30; ++i) {
        authored.advance(1);
        shortened.advance(1);
        largest_authored = std::max(largest_authored, authored.newest().size);
        largest_shortened = std::max(largest_shortened, shortened.newest().size);
    }
    CHECK(largest_authored > 25.0f);
    CHECK(largest_shortened > 6.0f);
    CHECK(largest_shortened <= 9.0f);
}

TEST_CASE("OffsetEmitter adds, SetEmitterParam('POSITION_Z') replaces",
          "[particles][emitter]") {
    const std::string body = kEndless + curve("EmitRateCurve", 1) +
                             curve("LifetimeCurve", 50) +
                             curve("StartSizeCurve", 1) +
                             curve("EndSizeCurve", 1);
    EmitterFixture f(body, ":OffsetEmitter(1, 2, 3):OffsetEmitter(0.5, 0, 1)");
    f.advance(1);
    CHECK(f.newest().pos_x == Approx(101.5f));
    CHECK(f.newest().pos_y == Approx(2.0f));
    CHECK(f.newest().pos_z == Approx(104.0f));
    REQUIRE(f.run("fx:SetEmitterParam('POSITION_Z', -2)") == "");
    f.advance(1);
    f.advance(1);
    CHECK(f.newest().pos_x == Approx(101.5f));
    CHECK(f.newest().pos_z == Approx(98.0f));
}

TEST_CASE("a name the engine does not have raises, as in retail",
          "[particles][emitter]") {
    EmitterFixture f(kEndless);
    CHECK(f.run("fx:SetEmitterParam('SIZE_OF_IT', 1)").find(
              "an effect has no parameter 'SIZE_OF_IT'") != std::string::npos);
    CHECK(f.run("fx:SetEmitterCurveParam('SCALE', 1, 0)").find(
              "an emitter has no curve 'SCALE'") != std::string::npos);
    CHECK(f.run("fx:ResizeEmitterCurve('SCALE', 1)").find(
              "an emitter has no curve 'SCALE'") != std::string::npos);
    // The name tables line up with the enums at both ends.
    CHECK(osc::sim::emitter_param_by_name("position") ==
          osc::sim::EmitterParam::PositionX);
    CHECK(osc::sim::emitter_param_by_name("PARTICLERESISTANCE") ==
          osc::sim::EmitterParam::ParticleResistance);
    CHECK(osc::sim::emitter_param_by_name("scale") ==
          osc::sim::EmitterParam::Scale);
    CHECK(osc::sim::emitter_curve_by_name("RAMPSELECTION_CURVE") ==
          osc::sim::EmitterCurveId::RampSelection);
    CHECK(osc::sim::emitter_curve_by_name("BEGINSIZE_CURVE") ==
          osc::sim::EmitterCurveId::BeginSize);
}

// -- When it runs, and how it is drawn --

TEST_CASE("an emitter throws whole particles per tick at any frame rate",
          "[particles][emitter]") {
    const std::string rest =
        "Repeattime = 1000,\nTexture = 'a',\nRampTexture = 'b',\n" +
        curve("LifetimeCurve", 500) + curve("StartSizeCurve", 1) +
        curve("EndSizeCurve", 1);
    // Many emitters live for one tick and throw one particle, so that one must come whatever
    // the frame rate is.
    for (const int frames : {1, 2, 6, 7}) {
        INFO(frames << " frames per tick");
        for (const int life : {1, 3}) {
            for (const f32 rate : {1.0f, 0.5f, 4.0f}) {
                INFO("Lifetime " << life << ", rate " << rate);
                EmitterFixture f("Lifetime = " + std::to_string(life) + ",\n" +
                                 rest + curve("EmitRateCurve", rate));
                for (int i = 0; i < (life + 2) * frames; ++i)
                    f.advance(1.0f / static_cast<f32>(frames));
                CHECK(f.particles.particle_count() ==
                      static_cast<osc::u32>(static_cast<f32>(life) * rate));
            }
        }
    }
}

TEST_CASE("InterpolateEmission spreads a tick's particles over the tick "
          "and the path",
          "[particles][emitter]") {
    const std::string body = kEndless + curve("EmitRateCurve", 4) +
                             curve("LifetimeCurve", 100) +
                             curve("StartSizeCurve", 1) +
                             curve("EndSizeCurve", 1);
    for (const bool spread : {true, false}) {
        INFO("InterpolateEmission " << spread);
        EmitterFixture f(body + "InterpolateEmission = " +
                         (spread ? "true" : "false") + ",\n");
        f.advance(1);
        // The entity crosses 8 ogrids during the second tick.
        f.entity->set_position({108.0f, 0.0f, 100.0f});
        f.advance(1);
        std::set<long> ages, places;
        for (const auto& p : f.drawn()) {
            const f32 age = p.life_fraction * 100.0f;
            if (age > 1.001f) continue; // the first tick's
            ages.insert(std::lround(age * 100));
            places.insert(std::lround((p.pos_x - 100.0f) * 100));
            // Born where the emitter was when it was born.
            CHECK(p.pos_x - 100.0f == Approx(8.0f * (1.0f - age)).margin(1e-3));
        }
        CHECK(ages.size() == (spread ? 4u : 1u));
        CHECK(places.size() == (spread ? 4u : 1u));
    }
}

TEST_CASE("LODCutoff is a view width, and holds only while EmitIfVisible",
          "[particles][emitter]") {
    // The plane first: half the metric either side of a point, across the
    // screen, is the screen's edge.
    Camera camera;
    camera.init(1024, 1024);
    camera.set_target(300, 400);
    camera.set_distance(180);
    const f32 aspect = EmitterFixture::kAspect;
    const auto plane = camera.lod_plane(aspect);
    const auto eyes = camera.view_constants(aspect);
    for (const std::array<f32, 3> at :
         {std::array<f32, 3>{300, 0, 400}, {330, 20, 380}}) {
        const f32 width = at[0] * plane[0] + at[1] * plane[1] +
                          at[2] * plane[2] + plane[3];
        const auto ndc_x = [&](f32 shift) {
            const auto& m = eyes.view_proj;
            const f32 x = at[0] + eyes.right[0] * shift,
                      y = at[1] + eyes.right[1] * shift,
                      z = at[2] + eyes.right[2] * shift;
            return (m[0] * x + m[4] * y + m[8] * z + m[12]) /
                   (m[3] * x + m[7] * y + m[11] * z + m[15]);
        };
        CHECK(std::fabs(ndc_x(width / 2) - ndc_x(-width / 2)) == Approx(2.0f));
    }

    const auto thrown = [](const std::string& fields, f32 distance,
                           const char* script = "") {
        EmitterFixture f(kEndless + fields + curve("EmitRateCurve", 1) +
                             curve("LifetimeCurve", 100),
                         script);
        f.look_from(distance);
        for (int i = 0; i < 5; ++i) f.advance(1);
        return f.particles.particle_count();
    };
    // At a distance of 60 this view is 88 ogrids wide, at 100 it is 147.
    CHECK(thrown("LODCutoff = 120,\n", 60) == 5);
    CHECK(thrown("LODCutoff = 120,\n", 100) == 0);
    CHECK(thrown("LODCutoff = -1,\n", 100) == 5);
    CHECK(thrown("LODCutoff = 120,\nEmitIfVisible = false,\n", 100) == 5);
    // What nukes and shields set from script.
    CHECK(thrown("LODCutoff = 120,\n", 100,
                 ":SetEmitterParam('LODCUTOFF', 200)") == 5);
    CHECK(thrown("LODCutoff = 120,\n", 100,
                 ":SetEmitterParam('EMITIFVISIBLE', 0)") == 5);
    CHECK(thrown("LODCutoff = 120,\n", 60,
                 ":SetEmitterParam('LODCUTOFF', 40)") == 0);
}

TEST_CASE("an emitter coming into view makes up at most 24 ticks",
          "[particles][emitter]") {
    for (const f32 life : {6.0f, 100.0f}) {
        INFO("particle lifetime " << life);
        EmitterFixture f(kEndless + curve("EmitRateCurve", 1) +
                         curve("LifetimeCurve", life));
        f.look_from(60, 600); // far to the side
        for (int i = 0; i < 40; ++i) f.advance(1);
        CHECK(f.particles.particle_count() == 0);
        f.look_from(60);
        f.advance(1);
        // As many as an emitter seen all along would show (ages 1 to 5 of 6),
        // up to 24 and this tick's own.
        CHECK(f.particles.particle_count() == (life < 24 ? 5u : 25u));
        f.advance(1);
        CHECK(f.particles.particle_count() == (life < 24 ? 5u : 26u));
    }
    // The skipped ticks count toward LIFETIME all the same.
    EmitterFixture f(kEndless + curve("EmitRateCurve", 1) +
                         curve("LifetimeCurve", 100),
                     ":SetEmitterParam('LIFETIME', 10)");
    f.look_from(60, 600);
    for (int i = 0; i < 12; ++i) f.advance(1);
    CHECK(f.particles.active_emitter_count() == 0);
}

TEST_CASE("CreateIfVisible decides once, on the first tick",
          "[particles][emitter]") {
    const std::string body = kEndless + "CreateIfVisible = true,\n"
                                        "EmitIfVisible = false,\n" +
                             curve("EmitRateCurve", 1) +
                             curve("LifetimeCurve", 100);
    EmitterFixture unseen(body);
    unseen.look_from(60, 600);
    unseen.advance(1);
    unseen.look_from(60);
    for (int i = 0; i < 5; ++i) unseen.advance(1);
    CHECK(unseen.particles.particle_count() == 0);

    EmitterFixture seen(body);
    seen.look_from(60);
    seen.advance(1);
    seen.look_from(60, 600);
    for (int i = 0; i < 5; ++i) seen.advance(1);
    CHECK(seen.particles.particle_count() == 6);
}

TEST_CASE("an emitter that ends for the picture does not end for the scripts",
          "[particles][emitter]") {
    // The scripts keep effects in their tables, and who looks where must not be in those.
    EmitterFixture f(kEndless + "CreateIfVisible = true,\n" + curve("EmitRateCurve", 1) +
                     curve("LifetimeCurve", 1));
    const auto id = f.sim.effect_registry().all().back()->id();
    f.look_from(60, 600);
    f.advance(1);
    REQUIRE(f.particles.active_emitter_count() == 0);
    f.sim.tick();
    CHECK(f.sim.effect_registry().find(id));
    f.look_from(60); // and it does not begin again
    for (int i = 0; i < 3; ++i) f.advance(1);
    CHECK(f.particles.emitter_count() == 0);
}

TEST_CASE("batches are drawn by SortOrder, equals by blend mode, and the "
          "lowest under the water",
          "[particles][emitter]") {
    EmitterFixture f(kEndless + "SortOrder = 5,\n" + curve("EmitRateCurve", 1) +
                     curve("LifetimeCurve", 100));
    // BLENDMODE only marks which emitter a batch came from.
    f.another(":SetEmitterParam('SORTORDER', -10):SetEmitterParam('BLENDMODE', 1)");
    f.another(":SetEmitterParam('BLENDMODE', 2)");
    f.another(":SetEmitterParam('SORTORDER', -102):SetEmitterParam('BLENDMODE', 3)");
    f.another(":SetEmitterParam('SORTORDER', 0):SetEmitterParam('BLENDMODE', 4)");
    REQUIRE(f.run("CreateLightParticle(entity, -1, 1, 3, 50, 'glow', 'ramp')") ==
            "");
    f.advance(1);
    f.drawn();
    std::vector<osc::u32> order;
    std::vector<bool> under;
    for (const auto& g : f.particles.instance_groups()) {
        order.push_back(g.depth_test ? g.blendmode : 99u);
        under.push_back(g.below_water);
    }
    // The light (99) is one that adds, with the order 0: mode 4 comes after it.
    CHECK(order == std::vector<osc::u32>{3, 1, 99, 4, 0, 2});
    CHECK(under == std::vector<bool>{true, false, false, false, false, false});
}

TEST_CASE("a batch holds every emitter that draws alike", "[particles][emitter]") {
    // One particle each, as large as the emitter's number: the first has none.
    EmitterFixture f(kEndless + curve("EmitRateCurve", 1) + curve("LifetimeCurve", 100) +
                     curve("StartSizeCurve", 1) + curve("EndSizeCurve", 1));
    constexpr int kEmitters = 12;
    REQUIRE(f.run("fx:SetEmitterParam('BLENDMODE', 2)") == ""); // the last mode is made first
    for (int i = 1; i < kEmitters; ++i)
        f.another(":ScaleEmitter(" + std::to_string(i + 1) + "):SetEmitterParam('BLENDMODE', " +
                  std::to_string(2 - i % 3) + ")" + (i == 5 ? ":SetEmitterParam('SORTORDER', 1)" : ""));
    f.advance(1);
    const auto sizes = [&](const InstanceGroup& g) {
        std::vector<int> out;
        const auto& all = f.drawn();
        for (osc::u32 i = 0; i < g.instance_count; ++i)
            out.push_back(static_cast<int>(all[g.instance_offset + i].size + 0.5f));
        return out;
    };
    f.drawn();
    auto groups = f.particles.instance_groups();
    REQUIRE(groups.size() == 4); // three blend modes, and one on top of them all
    CHECK(sizes(groups[0]) == std::vector<int>{3, 9, 12}); // each as they were made
    CHECK(sizes(groups[1]) == std::vector<int>{2, 5, 8, 11});
    CHECK(sizes(groups[2]) == std::vector<int>{1, 4, 7, 10});
    CHECK(sizes(groups[3]) == std::vector<int>{6});

    // A script may still change what an emitter draws like.
    REQUIRE(f.run("fx:SetEmitterParam('BLENDMODE', 2)") == "");
    f.particles.sync_effects(f.sim, f.cache, f.lua.raw());
    f.drawn();
    groups = f.particles.instance_groups();
    REQUIRE(groups.size() == 4);
    CHECK(sizes(groups[0]) == std::vector<int>{3, 9});
    CHECK(sizes(groups[2]) == std::vector<int>{1, 4, 7, 10, 12});
}

TEST_CASE("drag, both textures and the technique part a batch, in that order",
          "[particles][emitter]") {
    // Made in the opposite order of the one they are drawn in. The size tells them apart.
    ParticleSystem particles;
    const auto blueprint = [](const char* texture, const char* ramp) {
        EmitterBlueprintData bp;
        bp.texture_path = texture;
        bp.ramp_texture_path = ramp;
        return bp;
    };
    EmitterBlueprintData kinds[] = {blueprint("a", "a"), blueprint("a", "a"), blueprint("a", "b"),
                                    blueprint("b", "a"), blueprint("a", "a")};
    kinds[1].flat = true;                // TRampFlat after TRamp
    kinds[4].particle_resistance = true; // drag after all without
    for (int i = 4; i >= 0; --i)
        for (int twice = 0; twice < 2; ++twice)
            particles.seed_emitter_for_test(&kinds[i], static_cast<f32>(i), 0, 0);
    const auto all = particles.build_instances(0, 0, 0);
    const auto& groups = particles.instance_groups();
    REQUIRE(groups.size() == 5);
    for (osc::u32 i = 0; i < 5; ++i) {
        CHECK(groups[i].instance_count == 2);
        CHECK(all[groups[i].instance_offset].pos_x == static_cast<f32>(i));
        CHECK(all[groups[i].instance_offset + 1].pos_x == static_cast<f32>(i));
    }
}

TEST_CASE("the quads go into the room they are given when they fit",
          "[particles][emitter]") {
    EmitterFixture f(kEndless + curve("EmitRateCurve", 5) + curve("LifetimeCurve", 100) +
                     curve("XPosCurve", 0, 10) + curve("StartSizeCurve", 1) + curve("EndSizeCurve", 1));
    f.advance(1);
    const auto own = f.particles.build_instances(0, 0, 0);
    REQUIRE(own.size() == 5);
    const std::vector<ParticleInstance> expected(own.begin(), own.end());
    const auto same = [&](std::span<const ParticleInstance> got) {
        return got.size() == expected.size() &&
               std::memcmp(got.data(), expected.data(), got.size_bytes()) == 0;
    };
    ParticleInstance untouched{};
    untouched.size = -7;
    std::vector<ParticleInstance> room(8, untouched);
    const auto there = f.particles.build_instances(0, 0, 0, nullptr, room);
    CHECK(there.data() == room.data());
    CHECK(same(there));
    CHECK(room[5].size == -7);

    // Too little: nothing is written there, and nothing is missing.
    room.assign(4, untouched);
    const auto elsewhere = f.particles.build_instances(0, 0, 0, nullptr, room);
    CHECK(elsewhere.data() != room.data());
    CHECK(same(elsewhere));
    CHECK(room[0].size == -7);
}

TEST_CASE("a tick alone can hide an emitter that is on no entity, and show it",
          "[particles][emitter]") {
    EmitterFixture f(kEndless + curve("EmitRateCurve", 1) + curve("LifetimeCurve", 100));
    REQUIRE(f.run("fx:Destroy() fx = CreateEmitterAtEntity(entity, 2, '" + f.blueprint + "')") == "");
    // Another army's, so the place decides. The scripts do nothing from here on.
    osc::map::VisibilityGrid dark(256, 256), lit(256, 256);
    lit.paint_circle(0, 100, 100, 30, osc::map::VisFlag::Vision);
    osc::map::VisibilityGrid grid = lit;
    const auto frame = [&] {
        f.particles.sync_effects(f.sim, f.cache, f.lua.raw(), nullptr, 0, &grid, 0);
        f.particles.update(0.1f);
        return f.particles.particle_count();
    };
    CHECK(frame() == 1);
    grid = dark; // in the same object, as in a match
    f.sim.tick();
    CHECK(frame() == 0);
    grid = lit;
    f.sim.tick();
    CHECK(frame() > 0);
}

TEST_CASE("an emitter on no entity is looked at when something changed, and then at once",
          "[particles][emitter]") {
    EmitterFixture f(kEndless + curve("EmitRateCurve", 1) + curve("LifetimeCurve", 100));
    REQUIRE(f.run("fx:Destroy() fx = CreateEmitterAtEntity(entity, 1, '" + f.blueprint + "')") == "");
    f.sim.effect_registry().gc();
    const auto newest_x = [&] { return f.newest().pos_x; };
    f.advance(1);
    CHECK(newest_x() == Approx(100.0f));
    // No tick of the simulation passes between these frames.
    REQUIRE(f.run("fx:OffsetEmitter(7, 0, 0)") == "");
    f.advance(1);
    f.advance(1); // born on the way from there to here, then here
    CHECK(newest_x() == Approx(107.0f));
    const auto thrown = f.particles.particle_count();

    REQUIRE(f.run("fx:Destroy()") == "");
    f.advance(1);
    f.advance(1);
    CHECK(f.particles.particle_count() == thrown); // throws no more, and what is there stays
    CHECK(f.particles.active_emitter_count() == 0);

    // Another is noticed as well. In the next match ids begin at one again.
    REQUIRE(f.run("fx = CreateEmitterAtEntity(entity, 1, '" + f.blueprint + "')") == "");
    f.advance(1);
    CHECK(f.particles.active_emitter_count() == 1);
    osc::sim::SimState::increment_sim_generation();
    f.advance(1);
    CHECK(f.particles.emitter_count() == 1); // of the first match none is left
    CHECK(f.particles.particle_count() == 1);
}

TEST_CASE("SnapToWaterline and OnlyEmitOnWater hold particles at the "
          "surface",
          "[particles][emitter]") {
    constexpr f32 kWater = 5.0f;
    // Height of a thrown particle; -1000 when none came.
    const auto height = [&](const std::string& fields, f32 emitter_y,
                            bool has_water, f32 ground) {
        EmitterFixture f(kEndless + fields + curve("EmitRateCurve", 1) +
                         curve("LifetimeCurve", 100));
        osc::map::Heightmap map(
            256, 256, 0.1f,
            std::vector<osc::u16>(257 * 257,
                                  static_cast<osc::u16>(ground * 10)));
        f.sim.set_terrain(std::make_unique<osc::map::Terrain>(
            std::move(map), kWater, has_water));
        f.entity->set_position({100.0f, emitter_y, 100.0f});
        f.advance(1);
        const auto& all = f.drawn();
        return all.empty() ? -1000.0f : all.front().pos_y;
    };
    const std::string snap = "SnapToWaterline = true,\n";
    const std::string under = snap + "SortOrder = -102,\n";
    CHECK(height(snap, 2, true, 0) == Approx(kWater).margin(0.02));
    CHECK(height(snap, 2, true, 0) > kWater);
    CHECK(height(snap, 9, true, 0) == Approx(9.0f));
    CHECK(height(snap, 2, false, 0) == Approx(2.0f));
    CHECK(height("SnapToWaterline = false,\n", 2, true, 0) == Approx(2.0f));
    // Under-water effects are pressed down to it instead.
    CHECK(height(under, 9, true, 0) == Approx(kWater).margin(0.02));
    CHECK(height(under, 9, true, 0) < kWater);
    CHECK(height(under, 2, true, 0) == Approx(2.0f));

    const std::string only = "SnapToWaterline = false,\n"
                             "OnlyEmitOnWater = true,\n";
    CHECK(height(only, 9, true, 0) == Approx(kWater).margin(0.02));
    CHECK(height(only, 9, true, 7) == -1000.0f);
    CHECK(height(only, 9, false, 0) == -1000.0f);
}

TEST_CASE("AlignRotation and AlignToBone turn a quad along its direction",
          "[particles][emitter][gpu]") {
    using osc::test::GpuProbe;
    using osc::test::ParticleStage;
    using osc::test::Rgba;
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    ParticleStage stage(*gpu, 255);

    // A quad of half-size 0.5 whose centre is 0.6 left of the pixel: the pixel
    // is outside it unless it is turned half a right angle.
    const std::string sprite =
        "Lifetime = -1,\nRepeattime = 1000,\nTexture = '/t.dds',\n"
        "RampTexture = '/ramp.dds',\nTextureFramecount = 1,\n"
        "TextureStripcount = 1,\nBlendmode = 3,\nSnapToWaterline = false,\n"
        "LocalVelocity = false,\n" +
        curve("EmitRateCurve", 1) + curve("LifetimeCurve", 100) +
        curve("StartSizeCurve", 0.5f) + curve("EndSizeCurve", 0.5f);
    const auto lit = [&](const std::string& fields, f32 centre_x) {
        EmitterFixture f(sprite + fields, ":OffsetEmitter(" +
                                              std::to_string(centre_x) +
                                              ", 0, 0)");
        f.entity->set_position({0, 0, 0});
        f.advance(1);
        return stage.over(f.particles, Rgba{0, 0, 0, 0}).r > 0.1f;
    };
    const auto going = [](f32 x, f32 y, f32 z) {
        return curve("VelocityCurve", 1e-4f) + curve("XDirectionCurve", x) +
               curve("YDirectionCurve", y) + curve("ZDirectionCurve", z);
    };
    CHECK_FALSE(lit(going(1, 1, 0), -0.6f)); // TRamp: faces the camera
    CHECK(lit("AlignRotation = true,\n" + going(1, 1, 0), -0.6f));
    CHECK_FALSE(lit("AlignRotation = true,\n" + going(1, 0, 0), -0.6f));
    // Foreshortened: a quad flying at the camera is thin along its path.
    CHECK(lit("AlignRotation = true,\n" + going(1, 0, 0), -0.4f));
    CHECK_FALSE(lit("AlignRotation = true,\n" + going(0.3f, 0, 1), -0.4f));
    // InitialRotationCurve has no say in it.
    CHECK_FALSE(lit("AlignRotation = true,\n" + going(1, 0, 0) +
                        curve("InitialRotationCurve", 45),
                    -0.6f));

    // AlignToBone: along the bone's forward axis, and it stays where it was
    // born. Flat takes the heading as a rotation instead.
    const f32 h = std::sqrt(0.5f);
    for (const bool flat : {false, true}) {
        INFO("Flat " << flat);
        EmitterFixture f(sprite + "AlignToBone = true,\n" +
                         (flat ? "Flat = true,\n" : "") +
                         curve("VelocityCurve", 3) +
                         curve("ZDirectionCurve", 1));
        f.entity->set_orientation({0, h, 0, h}); // +Z turned to +X
        for (int i = 0; i < 4; ++i) f.advance(1);
        const auto& p = f.drawn().front();
        if (flat) {
            CHECK(p.facing == f32(ParticleFacing_Flat));
            CHECK(p.rotation == Approx(-1.5707963f).margin(1e-4));
            CHECK(p.pos_z > 105.0f); // and still flies
        } else {
            CHECK(p.facing == f32(ParticleFacing_Aligned));
            CHECK(p.axis_x == Approx(1.0f));
            CHECK(p.axis_z == Approx(0.0f).margin(1e-4));
            CHECK(p.pos_x == Approx(100.0f));
            CHECK(p.pos_z == Approx(100.0f));
        }
    }
}

TEST_CASE("what a dead unit's effect threw lives out its time",
          "[particles][emitter][fow]") {
    EmitterFixture f("Lifetime = 3,\nRepeattime = 1000,\nTexture = 'a',\n"
                     "RampTexture = 'b',\n" +
                     curve("EmitRateCurve", 5) + curve("LifetimeCurve", 20) +
                     curve("StartSizeCurve", 1) + curve("EndSizeCurve", 1));
    f.sim.add_army("ARMY_1", "ARMY_1");
    f.sim.add_army("ARMY_2", "ARMY_2");
    osc::map::Heightmap map(256, 256, 0.1f,
                            std::vector<osc::u16>(257 * 257, 0));
    f.sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(map), 0.0f, false));
    f.sim.build_visibility_grid();
    auto* fog = f.sim.visibility_grid();
    REQUIRE(fog);
    // Army 1's unit explodes; the effect says so (1-based). Player 0 watches.
    f.entity->set_army(0);
    const auto frame = [&](osc::i32 player) {
        f.particles.sync_effects(f.sim, f.cache, f.lua.raw(), nullptr, 0.0f,
                                 fog, player);
        f.particles.update(0.1f);
        return f.drawn().size();
    };
    const auto thrown = frame(0);
    REQUIRE(thrown == 5);
    REQUIRE(f.run("CreateLightParticle(entity, -1, 1, 3, 12, 'glow', 'ramp')") ==
            "");
    REQUIRE(frame(0) == 2 * thrown + 1);
    f.sim.entity_registry().unregister_entity(f.entity->entity_id());
    f.sim.effect_registry().expire_orphaned([](osc::u32) { return false; });
    f.sim.effect_registry().gc();
    // The unit is gone and its effects with it; fire and flash are not.
    CHECK(frame(0) == 2 * thrown + 1);
    CHECK(f.particles.light_particle_count() == 1);
    CHECK(frame(0) == 2 * thrown + 1);
    // To the other army the place is dark.
    CHECK(frame(1) == 0);
}

TEST_CASE("a full particle budget loses particles, it does not "
          "owe them",
          "[particles][emitter]") {
    // Six ticks of this fill the budget three times over.
    EmitterFixture f(kEndless +
                     curve("EmitRateCurve", static_cast<f32>(ParticleSystem::most_particles()) / 2) +
                     curve("LifetimeCurve", 6));
    osc::u32 most = 0;
    for (int i = 0; i < 6; ++i) {
        f.advance(1);
        most = std::max(most, f.particles.particle_count());
    }
    CHECK(most == ParticleSystem::most_particles());
    CHECK(f.particles.dropped_particles() > 0);
    REQUIRE(f.run("fx:SetEmitterCurveParam('EMITRATE_CURVE', 10, 0)") == "");
    for (int i = 0; i < 8; ++i) f.advance(1);
    // Ten a tick for six ticks each, less the one that is six ticks old now.
    CHECK(f.particles.particle_count() == 59);
}

TEST_CASE("FAF has room for particles that the original would lose", "[particles][emitter]") {
    struct Guard {
        osc::GameProfile was = osc::game_profile();
        ~Guard() { osc::set_game_profile(was); }
    } guard;
    osc::set_game_profile(osc::GameProfile::VanillaExe);
    const auto original = ParticleSystem::most_particles();
    for (const auto profile : {osc::GameProfile::VanillaExe, osc::GameProfile::FafExe}) {
        osc::set_game_profile(profile);
        const bool faf = profile == osc::GameProfile::FafExe;
        CAPTURE(faf);
        EmitterFixture f(kEndless + curve("EmitRateCurve", static_cast<f32>(original) / 2) + curve("LifetimeCurve", 6));
        for (int i = 0; i < 5; ++i) f.advance(1);
        CHECK((f.particles.particle_count() > original) == faf);
        CHECK((f.particles.dropped_particles() == 0) == faf);
    }
}

TEST_CASE("an emitter that is not there is read once and makes nothing",
          "[particles][emitter]") {
    EmitterFixture f(kEndless);
    match_emitter_blueprints().clear();
    REQUIRE(f.run(R"(
        reads = 0
        local shipped = dofile
        function dofile(path) reads = reads + 1 return shipped(path) end
        function results(...) return arg.n end
        for _, make in {CreateAttachedEmitter, CreateEmitterAtBone, CreateTrail} do
            assert(results(make(entity, -1, 1, '/effects/emitters/none.bp')) == 0)
        end
        assert(results(CreateEmitterAtEntity(entity, 1, '/effects/emitters/none.bp')) == 0)
        assert(reads == 1, 'read ' .. reads .. ' times')
    )") == "");
    CHECK(f.sim.effect_registry().count() == 1); // the fixture's own

    // A beam is still made, and asks for its picture in every frame.
    for (int frame = 0; frame < 100; ++frame)
        CHECK(f.cache.get("/effects/emitters/none.bp", f.lua.raw()) == nullptr);
    CHECK(f.run("assert(reads == 2, 'read ' .. reads .. ' times')") == "");
}

TEST_CASE("what is made AT an entity stays there and burns out, what is made ON it goes with it",
          "[particles][emitter]") {
    // Four seconds of fire, one particle a tick, each two ticks long.
    const std::string fire =
        "Lifetime = 40,\nRepeattime = 40,\nTexture = 'a',\nRampTexture = 'b',\n"
        "TextureFramecount = 1,\nTextureStripcount = 1,\n" +
        curve("EmitRateCurve", 1) + curve("LifetimeCurve", 2);
    const osc::sim::Quaternion turned = osc::sim::euler_to_quat(1.2f, 0, 0);
    const auto ahead = osc::sim::quat_rotate(turned, {0, 0, 3});

    struct Case {
        const char* make; // the arguments before the army
        f32 x, z;         // where it burns, from the entity
        bool stays;
    };
    for (const Case& c : {Case{"CreateEmitterAtEntity(entity", 0, 3, true},
                          Case{"CreateEmitterAtBone(entity, -2", ahead.x, ahead.z, true},
                          Case{"CreateEmitterOnEntity(entity", ahead.x, ahead.z, false}}) {
        INFO(c.make);
        EmitterFixture f(fire);
        f.entity->set_orientation(turned);
        REQUIRE(f.run("fx:Destroy() fx = " + std::string(c.make) + ", 1, '" + f.blueprint +
                      "'):OffsetEmitter(0, 0, 3)") == "");
        f.sim.tick();
        f.advance(1);
        REQUIRE(f.drawn().size() == 1);
        CHECK(f.newest().pos_x == Approx(100 + c.x));
        CHECK(f.newest().pos_z == Approx(100 + c.z));

        // The shell goes on, and is gone.
        f.entity->set_position({140, 0, 100});
        for (int tick = 0; tick < 2; ++tick) { // what a tick throws is born at its start
            f.sim.tick();
            f.advance(1);
        }
        CHECK(f.newest().pos_x == Approx((c.stays ? 100 : 140) + c.x));
        f.sim.entity_registry().unregister_entity(f.entity->entity_id());
        int burnt = 0;
        for (int tick = 3; tick < 60; ++tick) {
            f.sim.tick();
            f.advance(1);
            burnt += !f.drawn().empty();
        }
        CHECK((c.stays ? burnt >= 36 && burnt <= 41 : burnt <= 2));
        CHECK(f.sim.effect_registry().count() == 0);
    }
}
