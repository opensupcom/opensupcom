/// Aircraft that are shot, and those that wait in the air: `--airwreck-test`,
/// `--airmove-test`.

#include "diagnostics/suite_tools.hpp"
#include "diagnostics/integration_tests.hpp"

#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "map/terrain.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "vfs/virtual_file_system.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace osc::test {

// What becomes of an aircraft that is shot in the air. In FAF it leaves a wreck, which its
// script puts on the ground (GetTerrainHeight), but only if the unit says that its layer is
// 'Air'. In vanilla it leaves none, because every aircraft has WreckageLayers.Air = false.
// 1. there are aircraft, and how many of them leave wrecks;
// 2. one in the air says 'Air';
// 3. there are wrecks (FAF), or none (vanilla);
// 4. each lies on the ground, also below water.
// Then what a transport carries.
int test_airwreck(TestContext& ctx) {
    spdlog::info("=== AIRWRECK TEST: wrecks of aircraft killed in flight ===");

    lua_State* L = ctx.L;
    int pass = 0, fail = 0;

    for (osc::u32 i = 0; i < 10; i++) ctx.sim.tick();

    // By their motion type, not by their names.
    const auto census = ask(L, script::suite_airwreck_blueprints);
    if (!census) {
        spdlog::error("[FAIL] Test 1: blueprint census failed: {}",
                      census.error);
        spdlog::info("Airwreck test: {}/{} passed", pass, pass + 1);
        return 1;
    }

    auto read_num = [&](const char* g) -> double {
        lua_pushstring(L, g);
        lua_rawget(L, LUA_GLOBALSINDEX);
        double v = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : -1;
        lua_pop(L, 1);
        return v;
    };
    const int air_bps = census.whole(0);
    const int wreck_bps = census.whole(1);
    const int air_layer_true = census.whole(2);

    spdlog::info("[AIRWRECK] corpus: {} air blueprints, {} declare "
                 "Wreckage.Blueprint, {} declare WreckageLayers.Air=true",
                 air_bps, wreck_bps, air_layer_true);

    // 1. There are any.
    if (air_bps > 0 && wreck_bps > 0) {
        pass++;
        spdlog::info("[PASS] Test 1: {} air blueprints, {} with a "
                     "wreck blueprint", air_bps, wreck_bps);
    } else {
        fail++;
        spdlog::error("[FAIL] Test 1: no air blueprints with wreckage "
                      "found — the rest of this gate would be vacuous");
        spdlog::info("Airwreck test: {}/{} passed", pass, pass + fail);
        return 1;
    }

    // By the scripts that are loaded: only vanilla's Unit.lua reads WreckageLayers.
    bool wreckage_layers_gate = false;
    if (auto src = ctx.vfs.read_file("/lua/sim/Unit.lua")) {
        wreckage_layers_gate =
            std::string_view(src->data(), src->size())
                .find("WreckageLayers") != std::string_view::npos;
    }
    const bool faf_rule = !wreckage_layers_gate;
    spdlog::info("[AIRWRECK] loaded /lua/sim/Unit.lua {} WreckageLayers — "
                 "applying the {} rule",
                 wreckage_layers_gate ? "READS" : "does NOT read",
                 faf_rule ? "FAF" : "vanilla");

    // In the air, over land and over water, at places that are searched for. Over water a wreck
    // belongs on the sea bed.
    const auto aircraft = ask(L, script::suite_airwreck_aircraft);
    if (!aircraft) {
        fail++;
        spdlog::error("[FAIL] Test 2: spawn failed: {}",
                      aircraft.error);
        spdlog::info("Airwreck test: {}/{} passed", pass, pass + fail);
        return 1;
    }
    for (osc::u32 i = 0; i < 2; i++) ctx.sim.tick();

    const int spawned = aircraft.whole(0);
    const int land_sites = aircraft.whole(1);
    const int water_sites = aircraft.whole(2);
    const std::string layers = aircraft.text(3);
    spdlog::info("[AIRWRECK] spawned {} aircraft at surface+30 over {} land "
                 "site(s) and {} water site(s); "
                 "GetCurrentLayer/self.Layer/FractionComplete = {}",
                 spawned, land_sites, water_sites, layers);

    // 2. The engine's answer and the scripts' own field `Layer`, which decides about the fall
    // and the wreck.
    {
        bool all_air = spawned > 0;
        const std::string want = "Air/Air/1";
        size_t pos = 0, seen = 0;
        while (pos < layers.size()) {
            size_t sp = layers.find(' ', pos);
            std::string tok = layers.substr(
                pos, sp == std::string::npos ? std::string::npos : sp - pos);
            if (!tok.empty()) {
                seen++;
                if (tok.compare(0, want.size(), want) != 0) all_air = false;
            }
            if (sp == std::string::npos) break;
            pos = sp + 1;
        }
        if (all_air && seen == static_cast<size_t>(spawned) && spawned > 0) {
            pass++;
            spdlog::info("[PASS] Test 2: all {} airborne units report "
                         "GetCurrentLayer()='Air', self.Layer='Air', "
                         "GetFractionComplete()=1", spawned);
        } else {
            fail++;
            spdlog::error("[FAIL] Test 2: an airborne unit does not "
                          "report Air on both surfaces: {}", layers);
        }
    }

    // What is there already, for the map has wrecks too.
    std::set<osc::u32> props_before;
    ctx.sim.entity_registry().for_each([&](const osc::sim::Entity& e) {
        if (e.is_prop() && !e.destroyed()) props_before.insert(e.entity_id());
    });

    ask(L, script::suite_kill_units, "__aw_units");

    // Time for the fall, the script's own delay and the wreck.
    for (osc::u32 i = 0; i < 400; i++) ctx.sim.tick();

    // Every new prop against the ground, not the surface: under water it lies on the bed.
    struct WreckRow { osc::u32 id; std::string bp; float y, terrain, surface; };
    std::vector<WreckRow> rows;
    auto* terrain = ctx.sim.terrain();
    ctx.sim.entity_registry().for_each([&](const osc::sim::Entity& e) {
        if (!e.is_prop() || e.destroyed()) return;
        if (props_before.count(e.entity_id())) return;
        const auto& p = e.position();
        rows.push_back({e.entity_id(), e.blueprint_id(), p.y,
                        terrain ? terrain->get_terrain_height(p.x, p.z) : 0.0f,
                        terrain ? terrain->get_surface_height(p.x, p.z)
                                : 0.0f});
    });
    std::sort(rows.begin(), rows.end(),
              [](const WreckRow& a, const WreckRow& b) { return a.id < b.id; });

    float worst = 0.0f;
    int airborne = 0, underwater = 0;
    for (const auto& r : rows) {
        const float d = r.y - r.terrain;
        if (d > 1.0f) {
            airborne++;
            if (d > worst) worst = d;
        }
        if (r.surface - r.terrain > 1.0f) underwater++;
    }
    spdlog::info("[AIRWRECK] {} prop(s) born from {} air kills ({} of them "
                 "under water); {} sit more than 1 ogrid above TERRAIN height "
                 "(worst +{:.2f})",
                 rows.size(), spawned, underwater, airborne, worst);
    for (size_t i = 0; i < rows.size() && i < 8; i++)
        spdlog::info("[AIRWRECK]   prop #{} {} y={:.2f} terrain={:.2f} "
                     "surface={:.2f} delta={:+.2f}", rows[i].id, rows[i].bp,
                     rows[i].y, rows[i].terrain, rows[i].surface,
                     rows[i].y - rows[i].terrain);

    // 3. How many there are.
    if (faf_rule) {
        if (!rows.empty()) {
            pass++;
            spdlog::info("[PASS] Test 3 (FAF): {} wreck prop(s) created "
                         "from {} air kills — FAF's CreateWreckage has no "
                         "WreckageLayers gate", rows.size(), spawned);
        } else {
            fail++;
            spdlog::error("[FAIL] Test 3 (FAF): {} air kills produced NO "
                          "wreck prop — Test 4 below would be vacuous",
                          spawned);
        }
    } else {
        // Vanilla: none.
        if (air_layer_true == 0 && rows.empty()) {
            pass++;
            spdlog::info("[PASS] Test 3 (vanilla): 0 of {} air "
                         "blueprints declare WreckageLayers.Air, and {} air "
                         "kills produced 0 wreck props — Unit.lua:1085's gate",
                         wreck_bps, spawned);
        } else {
            fail++;
            spdlog::error("[FAIL] Test 3 (vanilla): {} blueprint(s) "
                          "declare WreckageLayers.Air and {} wreck prop(s) "
                          "were created; vanilla's gate expects 0 and 0",
                          air_layer_true, rows.size());
        }
    }

    // 4. How high they lie. None in vanilla.
    if (airborne == 0) {
        pass++;
        spdlog::info("[PASS] Test 4: all {} wreck prop(s) sit at "
                     "terrain height", rows.size());
    } else {
        fail++;
        spdlog::error("[FAIL] Test 4: {} of {} wreck prop(s) hang above "
                      "the terrain (worst +{:.2f} ogrids)",
                      airborne, rows.size(), worst);
    }

    // 5. Both land and water were there, or 4 would say little.
    if (faf_rule) {
        if (underwater > 0 && static_cast<int>(rows.size()) > underwater) {
            pass++;
            spdlog::info("[PASS] Test 5: the kill covered both "
                         "terrains — {} wreck(s) under water, {} on dry land",
                         underwater, static_cast<int>(rows.size()) - underwater);
        } else {
            fail++;
            spdlog::error("[FAIL] Test 5: {} of {} wreck(s) are under "
                          "water — Test 4 exercised only one terrain, so the "
                          "seabed half of the rule is unasserted ({} land / "
                          "{} water sites found on this map)",
                          underwater, rows.size(), land_sites, water_sites);
        }
    } else {
        // In vanilla there are no wrecks, so by the places.
        if (land_sites > 0 && water_sites > 0) {
            pass++;
            spdlog::info("[PASS] Test 5 (vanilla): aircraft were killed "
                         "over both terrains ({} land / {} water sites) and "
                         "neither produced a wreck", land_sites, water_sites);
        } else {
            fail++;
            spdlog::error("[FAIL] Test 5 (vanilla): this map yielded {} "
                          "land and {} water sites — one terrain was never "
                          "exercised", land_sites, water_sites);
        }
    }

    ctx.lua_state.do_string(
        "rawset(_G, '__aw_units', nil)\n"
        "rawset(_G, '__aw_spawn', nil)\n");

    // -- What a transport carries --
    // A unit that is carried is in the layer of its carrier, as in retail, or its wreck would
    // stay in the air.
    {
        const auto dry = ask(L, script::suite_dry_ground);
        const auto setup =
            ask(L, script::suite_airwreck_transport, dry.number(0), dry.number(1));
        if (!setup) {
            fail++;
            spdlog::error("[FAIL] Test 6: transport setup failed: {}",
                          setup.error);
        } else {
            for (osc::u32 i = 0; i < 120; i++) ctx.sim.tick();

            // 6. It says 'Air' as well.
            const auto probe = ask(L, script::suite_airwreck_passengers);
            const int loaded = probe.whole(0);
            const int cargo_air = probe.whole(1);
            const std::string desc = probe.text(2);
            spdlog::info("[AIRWRECK] {} passenger(s) aboard; "
                         "GetCurrentLayer/self.Layer = {}", loaded, desc);
            if (!probe) {
                fail++;
                spdlog::error("[FAIL] Test 6: cargo probe failed: {}",
                              probe.error);
            } else if (loaded > 0 && cargo_air == loaded) {
                pass++;
                spdlog::info("[PASS] Test 6: all {} passenger(s) report "
                             "their carrier's layer 'Air' on both surfaces",
                             loaded);
            } else {
                fail++;
                spdlog::error("[FAIL] Test 6: {} of {} passenger(s) "
                              "report layer 'Air' — the field CreateWreckageProp "
                              "clamps on ({})", cargo_air, loaded, desc);
            }

            // 7. Killed while they are carried. First three of the same kind on the ground, to
            // show that these leave wrecks at all.
            std::set<osc::u32> ctl_before;
            ctx.sim.entity_registry().for_each(
                [&](const osc::sim::Entity& e) {
                    if (e.is_prop() && !e.destroyed())
                        ctl_before.insert(e.entity_id());
                });
            ask(L, script::suite_kill_units, "__aw_ctl");
            for (osc::u32 i = 0; i < 400; i++) ctx.sim.tick();
            int ctl_born = 0;
            ctx.sim.entity_registry().for_each(
                [&](const osc::sim::Entity& e) {
                    if (e.is_prop() && !e.destroyed() &&
                        !ctl_before.count(e.entity_id()))
                        ctl_born++;
                });
            spdlog::info("[AIRWRECK] control: 3 ground unit(s) of the same "
                         "blueprint left {} wreck prop(s)", ctl_born);

            // The transport must stay in the air, so it is sent somewhere, and its height is
            // checked.
            ctx.lua_state.do_string(
                "local tr = rawget(_G, '__aw_tr')\n"
                "local p = tr:GetPosition()\n"
                "IssueMove({tr}, {p[1] + 220, p[2], p[3] + 220})\n");
            for (osc::u32 i = 0; i < 30; i++) ctx.sim.tick();
            float carrier_alt = 0;
            {
                auto r = ctx.lua_state.do_string(
                    "local tr = rawget(_G, '__aw_tr')\n"
                    "local p = tr:GetPosition()\n"
                    "rawset(_G, '__aw_alt', p[2] - GetTerrainHeight(p[1], p[3]))\n");
                (void)r;
                carrier_alt = static_cast<float>(read_num("__aw_alt"));
            }
            spdlog::info("[AIRWRECK] carrier is {:.2f} ogrids above the "
                         "terrain when its passengers are killed", carrier_alt);

            std::set<osc::u32> before;
            ctx.sim.entity_registry().for_each(
                [&](const osc::sim::Entity& e) {
                    if (e.is_prop() && !e.destroyed())
                        before.insert(e.entity_id());
                });
            const auto killed = ask(L, script::suite_airwreck_kill_passengers);
            if (!killed)
                spdlog::warn("[AIRWRECK] cargo kill raised: {}", killed.error);
            else
                spdlog::info("[AIRWRECK] after Kill, "
                             "BeenDestroyed/Dead/killedInTransport = {}",
                             killed.text());
            for (osc::u32 i = 0; i < 400; i++) ctx.sim.tick();

            int born = 0, hanging = 0;
            float worst_t = 0;
            std::vector<std::string> shown;
            ctx.sim.entity_registry().for_each(
                [&](const osc::sim::Entity& e) {
                    if (!e.is_prop() || e.destroyed()) return;
                    if (before.count(e.entity_id())) return;
                    born++;
                    const auto& p = e.position();
                    const float t = terrain
                                        ? terrain->get_terrain_height(p.x, p.z)
                                        : 0.0f;
                    if (p.y - t > 1.0f) {
                        hanging++;
                        if (p.y - t > worst_t) worst_t = p.y - t;
                    }
                    if (shown.size() < 8)
                        shown.push_back(fmt::format(
                            "#{} y={:.2f} terrain={:.2f} delta={:+.2f}",
                            e.entity_id(), p.y, t, p.y - t));
                });
            for (const auto& s : shown)
                spdlog::info("[AIRWRECK]   passenger wreck {}", s);
            spdlog::info("[AIRWRECK] killing {} passenger(s) aboard a carrier "
                         "{:.2f} ogrids up left {} wreck prop(s), {} of them "
                         "airborne (worst +{:.2f})",
                         loaded, carrier_alt, born, hanging, worst_t);

            // None, in either game: the engine tells the script of one that was carried that it
            // was overkilled tenfold (exe 0x006aed4a), and both CreateWreckage leave nothing
            // then.
            constexpr int expected = 0;
            if (carrier_alt < 5.0f) {
                fail++;
                spdlog::error("[FAIL] Test 7: the carrier was only "
                              "{:.2f} ogrids up when its passengers died — a "
                              "wreck on the ground proves nothing from there, "
                              "so this run asserted NOTHING about the clamp",
                              carrier_alt);
            } else if (ctl_born < 3) {
                fail++;
                spdlog::error("[FAIL] Test 7: the CONTROL left only {} "
                              "of 3 wreck props, so this blueprint does not "
                              "leave one at all and the passenger count means "
                              "nothing", ctl_born);
            } else if (born != expected) {
                fail++;
                spdlog::error("[FAIL] Test 7: {} passenger(s) killed "
                              "{:.2f} ogrids up left {} wreck prop(s) and not "
                              "{} (control left {})",
                              loaded, carrier_alt, born, expected, ctl_born);
            } else if (hanging == 0) {
                pass++;
                spdlog::info("[PASS] Test 7: {} passenger(s) killed "
                             "{:.2f} ogrids up left {} wreck prop(s), the "
                             "ground units {}",
                             loaded, carrier_alt, born, ctl_born);
            } else {
                fail++;
                spdlog::error("[FAIL] Test 7: {} of {} wreck prop(s) "
                              "hang above the terrain (worst +{:.2f} ogrids)",
                              hanging, born, worst_t);
            }
        }
        ctx.lua_state.do_string(
            "rawset(_G, '__aw_tr', nil)\n"
            "rawset(_G, '__aw_cargo', nil)\n");
    }

    spdlog::info("Airwreck test: {}/{} passed", pass, pass + fail);
    return fail;
}

// == Aircraft never stand still in the air ==
// Four of them fly somewhere and are left alone: an interceptor, a gunship, a transport, and
// one whose blueprint has no MinAirspeed. How many ticks they were in the air is counted, too.
int test_airmove(TestContext& ctx) {
    spdlog::info("=== AIRMOVE TEST: no air unit is stationary in the "
                 "air ===");
    int pass = 0, fail = 0;
    auto report = [&](bool ok, const std::string& msg) {
        if (ok) { pass++; spdlog::info("[PASS] {}", msg); }
        else    { fail++; spdlog::error("[FAIL] {}", msg); }
    };

    for (osc::u32 i = 0; i < 10; i++) ctx.sim.tick();
    auto* terrain = ctx.sim.terrain();
    if (!terrain) {
        spdlog::error("[FAIL] airmove: no terrain — nothing measured");
        spdlog::info("Airmove test: 0/1 passed");
        return 1;
    }

    // Both games have all four.
    struct Row { const char* bp; const char* what; };
    const Row kRows[] = {
        {"uea0101", "winged scout"},
        {"uea0102", "winged interceptor"},
        {"uea0203", "NON-WINGED GUNSHIP"},
        {"uea0104", "transport, Air.MinAirspeed ABSENT"},
    };

    ctx.lua_state.do_string("rawset(_G, '__am', {}) rawset(_G, '__am_ev', {})");
    std::string raised;
    for (int i = 0; i < 4 && raised.empty(); ++i)
        raised = ask(ctx.L, script::suite_air_watch, kRows[i].bp, 260 + i * 24, 260).error;
    if (!raised.empty()) {
        spdlog::error("[FAIL] airmove setup raised: {}", raised);
        spdlog::info("Airmove test: 0/1 passed");
        return 1;
    }

    // Only ours.
    std::vector<osc::u32> ids;
    ctx.sim.entity_registry().for_each([&](const osc::sim::Entity& e) {
        if (e.destroyed() || !e.is_unit()) return;
        const auto& u = static_cast<const osc::sim::Unit&>(e);
        if (!u.is_air_unit()) return;
        for (const auto& row : kRows)
            if (u.blueprint_id() == row.bp) { ids.push_back(u.entity_id()); return; }
    });

    // 30 ticks to get up. Then 1400, which is enough to arrive, wait and land.
    for (osc::u32 i = 0; i < 30; i++) ctx.sim.tick();

    struct Row2 { osc::u64 airborne = 0, stationary = 0; osc::u32 worst_run = 0; };
    std::map<std::string, Row2> by_bp;
    std::map<osc::u32, osc::u32> run;
    osc::u64 airborne_total = 0, stationary_total = 0;
    for (osc::u32 t = 0; t < 1400; t++) {
        ctx.sim.tick();
        for (osc::u32 id : ids) {
            auto* e = ctx.sim.entity_registry().find(id);
            if (!e || e->destroyed() || !e->is_unit()) continue;
            const auto& u = static_cast<const osc::sim::Unit&>(*e);
            if (u.is_killed()) continue;
            // By the layer, since one that has landed on water is still high above the bed.
            if (u.layer() != "Air" || u.current_altitude() <= 0.5f) {
                run[id] = 0; continue;
            }
            airborne_total++;
            auto& row = by_bp[u.blueprint_id()];
            row.airborne++;
            const auto& v = u.velocity();
            // Coming straight down is moving too.
            if (v.x * v.x + v.y * v.y + v.z * v.z > 1e-6f) {
                run[id] = 0; continue;
            }
            stationary_total++;
            row.stationary++;
            const osc::u32 n = ++run[id];
            if (n > row.worst_run) row.worst_run = n;
        }
    }

    for (auto id:ids) {
        auto* e=ctx.sim.entity_registry().find(id);
        if (!e || !e->is_unit()) continue;
        const auto& u=*static_cast<const osc::sim::Unit*>(e);
        const auto p=u.position(),target=u.navigator().air_hold_target();
        spdlog::info("[airmove] end bp={} pos={},{},{} target={},{},{} altitude={} layer={} landed={} moving={} idle={} commands={}",
            u.blueprint_id(),p.x,p.y,p.z,target.x,target.y,target.z,u.current_altitude(),u.layer(),
            u.navigator().air_landed(),u.navigator().is_moving(),u.air_idle_time(),u.command_queue().size());
    }
    for (const auto& kRow : kRows) {
        auto it = by_bp.find(kRow.bp);
        if (it == by_bp.end()) {
            spdlog::info("[airmove] {} ({}) never left the ground in this "
                         "corpus — not asserted", kRow.bp, kRow.what);
            continue;
        }
        spdlog::info("[airmove] {} ({}): airborne={} ticks, stationary={}, "
                     "longest motionless run={} ticks",
                     kRow.bp, kRow.what, it->second.airborne,
                     it->second.stationary, it->second.worst_run);
    }

    // First: they were in the air.
    report(airborne_total > 0,
           fmt::format("Test 1: the fixture actually flew — {} airborne "
                       "unit-ticks across {} aircraft (denominator; a zero here "
                       "would make Test 2 vacuous)",
                       airborne_total, by_bp.size()));
    if (airborne_total == 0) {
        spdlog::info("Airmove test: {}/{} passed", pass, pass + fail);
        return 1;
    }

    // One tick each, for when one task ends and the next begins.
    const osc::u64 slack = ids.size();
    report(stationary_total <= slack,
           fmt::format("Test 2: no aircraft held station in the air — "
                       "{} motionless of {} airborne unit-ticks (slack {} = one "
                       "task-handover tick per aircraft)",
                       stationary_total, airborne_total, slack));

    osc::u32 worst = 0;
    for (const auto& [bp, row] : by_bp) worst = std::max(worst, row.worst_run);
    report(worst <= 1,
           fmt::format("Test 3: no aircraft was motionless for two ticks "
                       "running — longest run {} tick(s)", worst));

    // -- The scripts have made the effects of TopSpeed --
    const auto verdict = ask(ctx.L, script::suite_air_events);
    if (!verdict) {
        report(false, fmt::format("Test 4: verdict Lua raised: {}",
                                  verdict.error));
    } else {
        spdlog::info("[airmove] per-hull events:{}", verdict.text(5));
        const int created = verdict.whole(0);
        const int topspeed = verdict.whole(1);
        const int qualifying = verdict.whole(2);
        const int consumer = verdict.whole(3);
        const int moving = verdict.whole(4);
        // First: they are there, and at least one of them has such effects.
        report(created > 0 && topspeed == created,
               fmt::format("Test 4: every created hull reached TopSpeed "
                           "— {} of {} (denominator: created > 0)",
                           topspeed, created));
        report(qualifying > 0 && consumer == qualifying,
               fmt::format("Test 5: shipped Lua filled the "
                           "TopSpeedEffectsBag — {} of {} qualifying hulls "
                           "(denominator: qualifying > 0)",
                           consumer, qualifying));
        report(moving == 0,
               fmt::format("Test 6: no 'Moving' events — retail has no "
                           "such state ({} seen)", moving));
    }

    ctx.lua_state.do_string(
        "rawset(_G, '__am', nil)\nrawset(_G, '__am_ev', nil)\n");
    spdlog::info("Airmove test: {}/{} passed", pass, pass + fail);
    return fail;
}

} // namespace osc::test
