// Who knows of a decal that was made in the match. The decals come from the script functions,
// the sight from scouts and real ticks, as in a game.
#include <catch2/catch_test_macros.hpp>

#include "registered_entity.hpp"

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "map/decal_geometry.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "picture/decal_sight.hpp"
#include "picture/effects_maker.hpp"
#include "picture/names.hpp"
#include "picture/picture.hpp"
#include "sim/army_brain.hpp"
#include "sim/ieffect.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
}

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace osc;

namespace {

constexpr i32 kOwner = 0, kFriend = 1, kEnemy = 2, kEnemysFriend = 3;
constexpr u32 kArmies = 4;

struct Field {
    lua::LuaState lua;
    sim::SimState sim{lua.raw(), nullptr};
    picture::DecalSight sight;
    picture::EffectsMaker effects;
    picture::Names names;

    Field() {
        // Ground at 10, water at 20 on the whole map.
        sim.set_terrain(std::make_unique<map::Terrain>(
            map::Heightmap(256, 256, 1.0f / 128.0f,
                           std::vector<u16>(257u * 257u, 1280)),
            20.0f, true));
        for (u32 i = 1; i <= kArmies; ++i)
            sim.add_army("ARMY_" + std::to_string(i), "a");
        sim.set_alliance(kOwner, kFriend, sim::Alliance::Ally);
        sim.set_alliance(kEnemy, kEnemysFriend, sim::Alliance::Ally);
        for (const i32 ours : {kOwner, kFriend})
            for (const i32 theirs : {kEnemy, kEnemysFriend})
                sim.set_alliance(ours, theirs, sim::Alliance::Enemy);
        sim.set_fog_of_war("unexplored");
        sim.build_visibility_grid();
        lua::register_moho_bindings(lua, sim);
        lua::register_sim_bindings(lua, sim);
        step();
    }

    void look() { sight.update(sim, *effects.make(sim, names)); }
    /// One tick and one frame.
    void step(int ticks = 1) {
        for (int i = 0; i < ticks; ++i) {
            sim.tick();
            look();
        }
    }

    u32 make(const std::string& call) {
        const auto result = lua.do_string(call);
        INFO(call << (result.ok() ? "" : ": " + result.error().message));
        REQUIRE(result.ok());
        REQUIRE_FALSE(sim.effect_registry().all().empty());
        const u32 id = sim.effect_registry().all().back()->id();
        look(); // the frame before the next tick
        return id;
    }
    // A 12 by 12 tarmac centred on (128, 128), and a scorch mark there.
    u32 tarmac(i32 script_army, int seconds = 0, f32 y = 20.0f) {
        return make("CreateDecal({128, " + std::to_string(y) +
                    ", 128}, 0, 'Tarmacs/a.dds', '', 'Albedo', 12, 12, 200, " +
                    std::to_string(seconds) + ", " +
                    std::to_string(script_army) + ", 0)");
    }
    u32 scorch(i32 script_army, int seconds) {
        return make("CreateSplat({128, 20, 128}, 0, 'scorch.dds', 12, 12, 200, " +
                    std::to_string(seconds) + ", " +
                    std::to_string(script_army) + ")");
    }

    sim::Entity& scout(i32 army, f32 x, const char* sense = "Vision") {
        auto& eye = test::registered<sim::Entity>(sim);
        eye.set_army(army);
        eye.set_position({x, 20, 128});
        eye.init_intel(sense, 10.0f);
        eye.enable_intel(sense);
        return eye;
    }

    std::string who(u32 id) const {
        std::string out;
        for (i32 army = 0; army < static_cast<i32>(kArmies); ++army)
            if (sight.shown(id, army)) out += static_cast<char>('0' + army);
        return out;
    }
};

} // namespace

TEST_CASE("an enemy's tarmac is not seen through the fog",
          "[renderer][decal][fow]") {
    Field f;
    const u32 id = f.tarmac(kOwner + 1);
    CHECK(f.who(id) == "01");
    f.step(3 * kArmies);
    CHECK(f.who(id) == "01");
    CHECK(f.sight.shown(id, -1)); // an observer

    SECTION("whoever scouts it finds it, with its allies, and remembers it") {
        auto& eye = f.scout(kEnemy, 128);
        f.step(kArmies);
        CHECK(f.who(id) == "0123");
        eye.set_position({20, 20, 128});
        f.step(3 * kArmies);
        REQUIRE_FALSE(f.sim.visibility_grid()->has_vision(128, 128, kEnemy));
        CHECK(f.who(id) == "0123");
    }
    SECTION("a corner of it is enough") {
        // Sees up to x = 124; the footprint starts at 122, its centre is 128.
        f.scout(kEnemy, 114);
        f.step(kArmies);
        REQUIRE_FALSE(f.sim.visibility_grid()->has_vision(128, 128, kEnemy));
        CHECK(f.who(id) == "0123");
    }
    SECTION("radar does not find it") {
        f.scout(kEnemy, 128, "Radar");
        f.step(2 * kArmies);
        REQUIRE(f.sim.visibility_grid()->has_radar(128, 128, kEnemy));
        CHECK(f.who(id) == "01");
    }
    SECTION("it is gone for everybody when it is removed") {
        f.scout(kEnemy, 128);
        f.step(kArmies);
        f.sim.effect_registry().find(id)->mark_destroyed();
        f.step();
        CHECK(f.who(id).empty());
    }
}

TEST_CASE("a decal made in somebody's sight is found at once",
          "[renderer][decal][fow]") {
    Field f;
    f.scout(kEnemy, 128);
    f.step();
    CHECK(f.who(f.tarmac(kOwner + 1)) == "0123");
}

TEST_CASE("a decal of no army is everybody's",
          "[renderer][decal][fow]") {
    Field f;
    CHECK(f.who(f.tarmac(-1)) == "0123");
    CHECK(f.who(f.scorch(-1, 60)) == "0123");
}

TEST_CASE("without fog every decal is everybody's",
          "[renderer][decal][fow]") {
    Field f;
    f.sim.set_fog_of_war("none");
    f.step();
    CHECK(f.who(f.tarmac(kOwner + 1)) == "0123");
    CHECK(f.who(f.scorch(kOwner + 1, 60)) == "0123");
}

TEST_CASE("under water it takes eyes under water",
          "[renderer][decal][fow]") {
    Field f;
    const u32 id = f.tarmac(kOwner + 1, 0, 10.0f); // on the sea bed
    f.scout(kEnemy, 128);
    f.step(2 * kArmies);
    CHECK(f.who(id) == "01");
    f.scout(kEnemy, 128, "WaterVision");
    f.step(kArmies);
    CHECK(f.who(id) == "0123");
}

TEST_CASE("a splat is found while it is new or not at all",
          "[renderer][decal][fow]") {
    Field f;
    SECTION("in sight: within every army's turn") {
        f.scout(kEnemy, 128);
        f.step();
        const u32 id = f.scorch(kOwner + 1, 60);
        CHECK(f.who(id) == "01"); // making it shows it to its own side only
        f.step(kArmies);
        CHECK(f.who(id) == "0123");
    }
    SECTION("scouted after ten ticks: too late") {
        const u32 id = f.scorch(kOwner + 1, 60);
        f.step(10);
        f.scout(kEnemy, 128);
        f.step(4 * kArmies);
        REQUIRE(f.sim.visibility_grid()->has_vision(128, 128, kEnemy));
        CHECK(f.who(id) == "01");
        // A decal at the same place, just as old, is found.
        CHECK(f.who(f.tarmac(kOwner + 1)) == "0123");
    }
    SECTION("made to last for ever: its own side only") {
        f.scout(kEnemy, 128);
        f.step();
        const u32 id = f.scorch(kOwner + 1, 0);
        f.step(2 * kArmies);
        CHECK(f.who(id) == "01");
    }
}

/// By definition: everybody whose turn it is looks at every mark, on every tick.
struct EveryMark {
    std::map<u32, u32> armies; ///< who has found it, a bit for each
    u32 tick = 0;

    void update(const sim::SimState& sim) {
        const u32 now = sim.tick_count(), count = static_cast<u32>(sim.army_count());
        const u32 first = std::max(tick + 1, now - std::min(now, count + 10));
        const auto friends = [&](u32 a, u32 b) { return a == b || sim.is_ally(static_cast<i32>(a), static_cast<i32>(b)); };
        std::map<u32, u32> next;
        for (const auto& fx : sim.effect_registry().all()) {
            const bool splat = fx->type() == sim::EffectType::SPLAT;
            if (fx->destroyed() || (!splat && fx->type() != sim::EffectType::DECAL)) continue;
            const auto known = armies.find(fx->id());
            u32 found = known == armies.end() ? 0 : known->second;
            const i32 owner = fx->army() - 1; // scripts count from one
            const auto sees = [&](u32 army, u32 at) {
                if (splat && (fx->birth_time() < 0 || static_cast<u32>(std::lround(fx->birth_time() * 10)) + 10 <= at)) return false;
                if (friends(static_cast<u32>(owner), army)) return true;
                const auto area = map::decal_footprint_bounds(
                    sim.terrain()->heightmap(),
                    map::runtime_decal_footprint(fx->offset_x(), fx->offset_y(), fx->offset_z(),
                                                 static_cast<f32>(fx->get_param("ROTATION")), static_cast<f32>(fx->get_param("WIDTH")),
                                                 static_cast<f32>(fx->get_param("HEIGHT"))));
                return sim.visibility_grid()->has_layer_vision_in(area.min_x, area.min_z, area.max_x, area.max_z, army,
                                                                  fx->offset_y() < sim.terrain()->water_elevation());
            };
            const auto look = [&](u32 army, u32 at) {
                if (sim.army_at(army)->is_out_of_game() || !sees(army, at)) return;
                for (u32 other = 0; other < count; ++other)
                    if (friends(other, army)) found |= 1u << other;
            };
            if (known == armies.end()) {
                if (owner < 0) found = ~0u;
                else for (u32 army = 0; army < count; ++army) {
                    if (!splat) look(army, now); // also who has it from an ally by now
                    else if (friends(static_cast<u32>(owner), army)) found |= 1u << army;
                }
            }
            for (u32 at = first; at <= now; ++at)
                if ((found >> at % count & 1u) == 0) look(at % count, at);
            next[fx->id()] = found;
        }
        armies = std::move(next);
        tick = now;
    }
};

TEST_CASE("to pass over marks that nobody will find any more changes nothing", "[renderer][decal][fow]") {
    Field f;
    EveryMark every;
    every.tick = f.sim.tick_count();
    std::mt19937 random(5);
    const auto any = [&](int n) { return static_cast<int>(random() % static_cast<unsigned>(n)); };
    std::vector<sim::Entity*> scouts;
    for (const i32 army : {kOwner, kFriend, kEnemy, kEnemysFriend}) scouts.push_back(&f.scout(army, static_cast<f32>(30 + any(200))));
    size_t found = 0, hidden = 0, same = 0;
    std::shared_ptr<const std::vector<picture::MarksFound>> told;
    for (int beat = 0; beat < 400; ++beat) {
        for (int i = any(6); i > 0; --i) {
            const auto at = "{" + std::to_string(20 + any(210)) + ", 20, 128}, ";
            const auto life = std::to_string(any(3) == 0 ? 0 : 1 + any(20)), army = std::to_string(any(5));
            const auto made = f.lua.do_string(
                any(2) ? "CreateDecal(" + at + "0.5, 'Tarmacs/a.dds', '', 'Albedo', 12, 9, 200, " + life + ", " + army + ", 0)"
                       : "CreateSplat(" + at + "0, 'scorch.dds', 7, 12, 200, " + life + ", " + army + ")");
            REQUIRE(made.ok());
        }
        if (const auto& all = f.sim.effect_registry().all(); any(4) == 0 && !all.empty())
            all[static_cast<size_t>(any(static_cast<int>(all.size())))]->mark_destroyed();
        for (auto* eye : scouts)
            if (any(5) == 0) eye->set_position({static_cast<f32>(20 + any(210)), 20, 128});
        if (beat == 200) f.sim.set_alliance(kFriend, kEnemy, sim::Alliance::Ally);
        if (beat == 300) f.sim.army_at(kEnemysFriend)->set_out_of_game();
        // Mostly each tick, sometimes several at once, and sometimes the same again.
        for (int i = any(6) ? 1 : any(16); i > 0; --i) f.sim.tick();
        f.look();
        every.update(f.sim);

        for (const auto& [id, armies] : every.armies)
            for (i32 army = 0; army < static_cast<i32>(kArmies); ++army) {
                INFO("beat " << beat << ", mark " << id << ", army " << army);
                const bool sees = armies >> army & 1u;
                REQUIRE(f.sight.shown(id, army) == sees);
                ++(sees ? found : hidden);
            }
        // What a picture is told is the same.
        const i32 viewer = beat / 50 % 4;
        const auto now = f.sight.found_by(viewer);
        same += now == told;
        told = now;
        std::set<u32> ids;
        for (const auto& piece : *now)
            for (u32 bit = 0; bit < 32; ++bit)
                if (piece.ids >> bit & 1u) ids.insert(piece.number * 32 + bit);
        std::set<u32> wanted;
        for (const auto& [id, armies] : every.armies)
            if (armies >> viewer & 1u) wanted.insert(id);
        REQUIRE(ids == wanted);
    }
    CHECK((found > 5000 && hidden > 5000 && same > 5));
}
