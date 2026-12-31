/// The sounds of units and of a fight far away: `--unitsound-test`.

#include "diagnostics/suite_tools.hpp"
#include "diagnostics/integration_tests.hpp"

#include "audio/sound_manager.hpp"
#include "core/math_types.hpp"
#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "map/terrain.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace osc::test {

namespace {
/// As in the frame loop: what the match has said is played.
void tick(TestContext& ctx) {
    ctx.sim.tick();
    ctx.sound->hear(ctx.sim.take_sounds());
}
} // namespace

// == Sounds of units ==

/// A fight of two other armies in the middle of the map, and how loud it is where the camera
/// looks. The mix is measured, a tenth of a second of it after every tick. Returns the number
/// of failures.
static int measure_far_fight(TestContext& ctx, osc::audio::SoundManager& mgr) {
    constexpr int kTicks = 80;
    struct Level { size_t voices; f32 db; f32 peak; };
    const auto run = [&](const char* lua) {
        const auto r = ctx.lua_state.do_string(lua);
        if (!r) spdlog::error("[FAIL] unit sound scene: {}", r.error().message);
        return r.ok();
    };
    const auto quiet = [&](int ticks) {
        for (int i = 0; i < ticks; ++i) tick(ctx);
        mgr.stop_all();
        mgr.mix(osc::audio::SoundManager::kMixRate / 10);
    };
    const auto look = [&](Vector3 at, f32 zoom) {
        at.y = ctx.sim.terrain()->get_surface_height(at.x, at.z) + zoom;
        mgr.set_listener_position(at, zoom);
    };
    const auto fight = [&](Vector3 at, f32 zoom) {
        if (const auto error = scripts::run(ctx.L, script::suite_sound_fight))
            spdlog::error("[FAIL] unit sound scene: {}", *error);
        look(at, zoom);
        const size_t before = mgr.plays_accepted();
        f64 energy = 0;
        f32 peak = 0;
        size_t samples = 0;
        for (int i = 0; i < kTicks; ++i) {
            tick(ctx);
            for (const f32 v : mgr.mix(osc::audio::SoundManager::kMixRate / 10)) {
                energy += f64{v} * v;
                peak = std::max(peak, std::fabs(v));
                ++samples;
            }
        }
        const size_t voices = mgr.plays_accepted() - before;
        run("for _, u in __osc_fight do if not u:BeenDestroyed() then u:Destroy() end end __osc_fight = nil");
        quiet(10);
        const f32 rms = static_cast<f32>(std::sqrt(energy / static_cast<f64>(samples)));
        const auto db = [](f32 v) { return v > 1e-6f ? 20.0f * std::log10(v) : -120.0f; };
        return Level{voices, db(rms), db(peak)};
    };

    run("SetAlliance(2, 3, 'Enemy') SetAlliance(1, 2, 'Enemy') SetAlliance(1, 3, 'Enemy')");
    ctx.sim.set_focus_army(0);
    Vector3 home{};
    ctx.sim.entity_registry().for_each_unit([&](const auto& unit) {
        if (unit.army() == 0 && unit.has_category("COMMAND")) home = unit.position();
    });
    const Vector3 there{510, 0, 513}, middle{512, 0, 512};
    quiet(1);
    std::map<std::string, Level> level;
    for (const bool seen : {false, true}) {
        if (seen) {
            watch_everything(ctx.sim, 0, "Vision");
            quiet(5);
        }
        const std::string how = seen ? "in sight" : "in the fog";
        level[how + ", camera at home"] = fight(home, 60);
        level[how + ", camera at the fight"] = fight(there, 60);
        level[how + ", camera far out"] = fight(middle, 1000);
    }
    for (const auto& [what, l] : level)
        spdlog::info("[sound-level] {:32} {:4} sounds, {:7.1f} dB, peak {:7.1f} dB", what,
                     l.voices, l.db, l.peak);

    int fail = 0;
    const auto check = [&](bool ok, const char* what) {
        fail += !ok;
        spdlog::log(ok ? spdlog::level::info : spdlog::level::err, "[{}] unit sound: {}",
                    ok ? "PASS" : "FAIL", what);
    };
    check(level["in the fog, camera at the fight"].voices == 0 &&
              level["in the fog, camera far out"].voices == 0,
          "a fight in the fog is not heard");
    check(level["in sight, camera at the fight"].voices > 0, "one in sight is");
    check(level["in sight, camera at home"].db < level["in sight, camera at the fight"].db - 6,
          "from the other end of the map it is less than half as loud");
    check(level["in sight, camera far out"].db < level["in sight, camera at the fight"].db,
          "and it is quieter from high up than from near");
    return fail;
}

// PlayUnitSound and its like are the scripts' own functions: they read the blueprint's Audio
// and call entity:PlaySound. This goes that way with a real unit and counts the entries it has,
// the calls that return true, the sounds that are found in the banks, and those that were
// played.
int test_unitsound(TestContext& ctx) {
    spdlog::info("=== UNIT SOUND TEST (by the shipped scripts) ===");
    int pass = 0, fail = 0;

    auto* mgr = ctx.sound;
    if (!mgr) {
        spdlog::error("[FAIL] no sound manager");
        return 1;
    }

    for (osc::u32 i = 0; i < 10; i++) tick(ctx);

    // The first unit whose blueprint has sounds, and those of the unit itself in the order of
    // names. Weapons have their own.
    lua_State* L = ctx.L;
    const auto found = ask(L, script::suite_sound_unit);
    if (!found) {
        spdlog::error("[FAIL] probe-unit selection: {}", found.error);
        return 1;
    }
    const long probe_id = static_cast<long>(found.number());
    if (probe_id < 0) {
        spdlog::error("[FAIL] no army unit with a blueprint Audio table found — "
                      "the denominator is empty by construction");
        return 1;
    }
    spdlog::info("Using entity #{} for unit sound tests", probe_id);

    struct AudioEntry { std::string key, bank, cue; };
    std::vector<AudioEntry> audio;
    std::istringstream iss(found.text(1));
    for (std::string line; std::getline(iss, line);) {
        std::istringstream ls(line);
        AudioEntry ae;
        if (std::getline(ls, ae.key, '\t') && std::getline(ls, ae.bank, '\t') &&
            std::getline(ls, ae.cue, '\t')) {
            audio.push_back(std::move(ae));
        }
    }

    // There must be some.
    if (audio.empty()) {
        spdlog::error("[FAIL] blueprint Audio table is empty for entity #{} — "
                      "nothing to measure", probe_id);
        return 1;
    }

    // Not all, because each has to be decoded.
    constexpr size_t kSweepCap = 12;

    // -- 1: PlayUnitSound with each --
    size_t called = 0, returned_true = 0, resolved = 0;
    const size_t accepted_before = mgr->plays_accepted();
    for (size_t i = 0; i < audio.size() && i < kSweepCap; i++) {
        const auto& ae = audio[i];
        const auto r = ask(L, script::suite_sound_call, "PlayUnitSound", ae.key);
        if (!r) {
            fail++;
            spdlog::error("[FAIL] PlayUnitSound('{}') errored: {}", ae.key,
                          r.error);
            continue;
        }
        called++;
        if (r.yes()) returned_true++;
        if (mgr->cue_resolves(ae.bank, ae.cue)) resolved++;
    }
    mgr->hear(ctx.sim.take_sounds());
    const size_t accepted_oneshot = mgr->plays_accepted() - accepted_before;
    if (called > 0 && returned_true == called) {
        pass++;
        spdlog::info("[PASS] Test 1: shipped PlayUnitSound returned true for "
                     "{}/{} real Audio keys", returned_true, called);
    } else {
        fail++;
        spdlog::error("[FAIL] Test 1: PlayUnitSound true for {}/{} calls",
                      returned_true, called);
    }

    // -- 2: each is in the banks --
    if (called > 0 && resolved == called) {
        pass++;
        spdlog::info("[PASS] Test 2: {}/{} (bank, cue) pairs resolve against "
                     "this install", resolved, called);
    } else {
        fail++;
        spdlog::error("[FAIL] Test 2: only {}/{} (bank, cue) pairs resolve",
                      resolved, called);
    }

    // -- 3: each was played --
    // Only with a sound device; else it is only logged.
    if (!mgr->is_headless()) {
        if (accepted_oneshot == called && called > 0) {
            pass++;
            spdlog::info("[PASS] Test 3: SoundManager accepted {}/{} one-shot "
                         "plays", accepted_oneshot, called);
        } else {
            fail++;
            spdlog::error("[FAIL] Test 3: SoundManager accepted {}/{} one-shot "
                          "plays", accepted_oneshot, called);
        }
    } else {
        spdlog::info("[SKIP] Test 3: headless sound manager — acceptance not "
                     "measurable (Test 2 covers resolution)");
    }
    mgr->stop_all();

    // -- 4: a loop begins and ends --
    {
        const std::string& key = audio.front().key;
        const size_t accepted_amb0 = mgr->plays_accepted();
        const auto r1 = ask(L, script::suite_sound_call, "PlayUnitAmbientSound", key);
        tick(ctx); // a loop is heard from the end of the tick on
        const auto r2 = ask(L, script::suite_sound_call, "StopUnitAmbientSound", key);
        bool ok = !!r1 && !!r2;
        size_t ambient_accepted = mgr->plays_accepted() - accepted_amb0;
        if (!ok) {
            fail++;
            spdlog::error("[FAIL] Test 4: ambient start/stop errored: {}{}",
                          r1.error, r2.error);
        } else if (!mgr->is_headless() && ambient_accepted < 1) {
            fail++;
            spdlog::error("[FAIL] Test 4: ambient loop reached the manager "
                          "0 times");
        } else {
            pass++;
            spdlog::info("[PASS] Test 4: PlayUnitAmbientSound/"
                         "StopUnitAmbientSound ('{}', accepted={})", key,
                         ambient_accepted);
        }
    }
    mgr->stop_all();

    // -- 5: one that is not there: false and no error --
    {
        const auto r = ask(L, script::suite_sound_call, "PlayUnitSound", "__osc_no_such_sound__");
        const bool ret = r.yes();
        if (r && !ret) {
            pass++;
            spdlog::info("[PASS] Test 5: missing key answered false, no error");
        } else {
            fail++;
            spdlog::error("[FAIL] Test 5: missing key (err={}, ret={})",
                          r ? "none" : r.error, ret);
        }
    }

    // -- 6: the same for a loop --
    {
        const auto r1 = ask(L, script::suite_sound_call, "PlayUnitAmbientSound", "__osc_no_such_sound__");
        const auto r2 = ask(L, script::suite_sound_call, "StopUnitAmbientSound", "__osc_no_such_sound__");
        if (r1 && r2) {
            pass++;
            spdlog::info("[PASS] Test 6: ambient missing-key/idle-stop, no error");
        } else {
            fail++;
            spdlog::error("[FAIL] Test 6: ambient missing-key errored: {}{}",
                          r1.error, r2.error);
        }
    }
    ctx.lua_state.do_string("__osc_usound_unit = nil");
    fail += measure_far_fight(ctx, *mgr);

    // The test reads this line.
    spdlog::info("[unitsound] RESULT: entries={} called={} true={} resolved={} "
                 "accepted={} headless={}",
                 audio.size(), called, returned_true, resolved,
                 accepted_oneshot, mgr->is_headless());
    spdlog::info("Unit sound test: {}/{} passed", pass, pass + fail);
    return fail;
}

} // namespace osc::test
