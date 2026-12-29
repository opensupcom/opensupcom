/// Ships, paths, and units that keep apart: `--naval-test`, and a part of `--smoke-test`.

#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"

#include "boot_context.hpp"
#include "core/types.hpp"
#include "diagnostics/integration_tests.hpp"
#include "lua/lua_state.hpp"
#include "map/footprint.hpp"
#include "map/pathfinder.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/terrain.hpp"
#include "sim/entity.hpp"
#include "sim/route.hpp"
#include "sim/sim_state.hpp"
#include "sim/surface_contact.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace osc::diagnostics {

// == Ships ==
// On real water (SCMP_020): they move ahead and not sideways, they fight, and one does not push
// another. What they have to reach comes from their blueprints. Without ships it fails.
int run_naval_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] naval: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    const auto* terrain = sim_state->terrain();
    int failures = 0;

    const osc::f32 water = terrain->water_elevation();
    const bool has_water = terrain->has_water();
    spdlog::info("[naval] map {:.0f}x{:.0f} water_elevation={:.1f} has_water={}",
                 static_cast<osc::f32>(terrain->map_width()),
                 static_cast<osc::f32>(terrain->map_height()), water,
                 has_water ? "yes" : "no");
    if (!has_water || water <= 0.0f) {
        spdlog::error("[FAIL] naval: this map has no water — the fixture "
                      "measured nothing. Run it on a water map (SCMP_020).");
        return 1;
    }

    auto str = [&](const char* chunk) {
        auto rr = sim_lua_state->do_string(chunk);
        std::string v = (rr && lua_type(gL, -1) == LUA_TSTRING)
                            ? lua_tostring(gL, -1) : "";
        lua_pop(gL, 1);
        return v;
    };
    auto num = [&](const char* chunk) {
        auto rr = sim_lua_state->do_string(chunk);
        osc::f32 v = rr ? static_cast<osc::f32>(lua_tonumber(gL, -1)) : -1.0f;
        lua_pop(gL, 1);
        return v;
    };

    // Deep in the middle and around it.
    auto deep_water = [&](osc::f32 x, osc::f32 z, osc::f32 span,
                          osc::f32 min_depth) {
        for (osc::f32 d = -span; d <= span + 0.001f; d += span)
            if (terrain->get_terrain_height(x + d, z) >
                water - min_depth)
                return false;
        for (osc::f32 d = -span; d <= span + 0.001f; d += span)
            if (terrain->get_terrain_height(x, z + d) >
                water - min_depth)
                return false;
        return true;
    };

    auto water_site = [&](osc::f32 x0, osc::f32 z0, osc::f32 max_r,
                          osc::f32& ox, osc::f32& oz) {
        for (osc::f32 r = 0; r <= max_r; r += 8)
            for (osc::f32 a = 0; a < 6.2832f; a += 0.4f) {
                const osc::f32 x = x0 + std::cos(a) * r;
                const osc::f32 z = z0 + std::sin(a) * r;
                if (x < 48 || x > terrain->map_width() - 48) continue;
                if (z < 48 || z > terrain->map_height() - 48) continue;
                if (deep_water(x, z, 10.0f, 4.0f)) { ox = x; oz = z; return true; }
            }
        return false;
    };

    // There the water is deep.
    osc::f32 cx = terrain->map_width() * 0.5f;
    osc::f32 cz = terrain->map_height() * 0.5f;
    osc::f32 w1x = 0, w1z = 0, w2x = 0, w2z = 0, w3x = 0, w3z = 0;
    const bool ok1 = water_site(cx, cz, 200.0f, w1x, w1z);
    const bool ok2 = ok1 && water_site(w1x + 280.0f, w1z, 200.0f, w2x, w2z);
    const bool ok3 = ok1 && water_site(w1x - 80.0f, w1z + 40.0f, 160.0f, w3x, w3z);
    if (!ok1 || !ok2 || !ok3) {
        spdlog::error("[FAIL] naval: no deep-water site found on this map "
                      "(w1={} w2={} w3={}) — the fixture needs real water. "
                      "Run it on SCMP_020.", ok1, ok2, ok3);
        return 1;
    }
    spdlog::info("[naval] water sites: W1=({:.0f},{:.0f}) W2=({:.0f},{:.0f}) "
                 "W3=({:.0f},{:.0f})", w1x, w1z, w2x, w2z, w3x, w3z);

    // The fastest ship, and two with guns of the longest reach.
    if (!ask(gL, script::gate_naval_census)) {
        spdlog::error("[FAIL] naval: blueprint scan failed");
        return 1;
    }
    const std::string fast_id = str("return __osc_naval_ids.fast");
    const osc::f32 fast_speed = num(
        "return __osc_naval_ids.fast_speed");
    const int gun_candidates = static_cast<int>(num(
        "local n = 0 for _ in __osc_naval_guns do n = n + 1 end return n"));
    spdlog::info("[naval] subjects: fast={} (MaxSpeed {:.1f}) "
                 "gun-candidates={} ({})",
                 fast_id, fast_speed, gun_candidates,
                 str("local out = {} for id, r in __osc_naval_guns do "
                     "out[table.getn(out)+1] = id..'@'..r end "
                     "return table.concat(out, ', ')"));
    if (fast_id.empty() || fast_speed <= 0 || gun_candidates == 0) {
        spdlog::error("[FAIL] naval: blueprint discovery found no naval "
                      "subjects (fast='{}' gun-candidates={}) — the census "
                      "is empty, which is a failure, not a pass.",
                      fast_id, gun_candidates);
        return 1;
    }

    // == M: moving ==
    // It gets ahead at a good part of its MaxSpeed, and does not drift sideways.
    {
        char setup[512];
        std::snprintf(setup, sizeof setup,
            "__osc_m = CreateUnit('%s', 1, %f, GetSurfaceHeight(%f, %f), %f)\n"
            "return __osc_m and true or false",
            fast_id.c_str(), w1x, w1x, w1z, w1z);
        auto rr = sim_lua_state->do_string(setup);
        bool created = rr && lua_toboolean(gL, -1) != 0;
        lua_settop(gL, 0);
        if (!created) {
            spdlog::error("[FAIL] naval M: could not create '{}' on deep "
                          "water at ({:.0f},{:.0f}) — naval spawn on water "
                          "is broken, everything downstream is unmeasurable.",
                          fast_id, w1x, w1z);
            failures++;
        } else {
            // By the scripts' IssueMove.
            const osc::f32 seg = std::sqrt((w2x - w1x) * (w2x - w1x) +
                                           (w2z - w1z) * (w2z - w1z));
            char order[256];
            std::snprintf(order, sizeof order,
                "IssueMove({__osc_m}, {%f, GetSurfaceHeight(%f, %f), %f})\n"
                "return true", w2x, w2x, w2z, w2z);
            auto ro = sim_lua_state->do_string(order);
            lua_settop(gL, 0);
            if (!ro) {
                spdlog::error("[FAIL] naval M: IssueMove raised — the shipped "
                              "movement order path rejected a water move.");
                failures++;
            } else {
                osc::f32 sx = w1x, sz = w1z;
                osc::f32 path = 0.0f;
                const osc::f32 px = w2x - w1x, pz = w2z - w1z;
                const osc::f32 line_len =
                    std::sqrt(px * px + pz * pz);
                const osc::f32 unix_ = px / line_len, uniz = pz / line_len;
                // By the time it takes, against the blueprint's MaxSpeed.
                const int window = 1500;
                // At 45 %: it needs time to gather speed, and 78 % is what is measured.
                const osc::f32 arrival_bound_ticks =
                    (seg / (fast_speed * 0.45f)) * 10.0f;
                int arrival_tick = -1;
                osc::f32 max_off_line = 0.0f;
                for (int i = 0; i < window; ++i) {
                    sim_state->tick();
                    if (i % 10) continue;
                    auto rp = sim_lua_state->do_string(
                        "local p = __osc_m:GetPosition() return p[1], p[3]");
                    if (!rp) break;
                    const osc::f32 x = static_cast<osc::f32>(
                        lua_tonumber(gL, -2));
                    const osc::f32 z = static_cast<osc::f32>(
                        lua_tonumber(gL, -1));
                    lua_pop(gL, 2);
                    path += std::sqrt((x - sx) * (x - sx) +
                                      (z - sz) * (z - sz));
                    // how far beside the line
                    const osc::f32 t = ((x - w1x) * unix_ +
                                        (z - w1z) * uniz);
                    const osc::f32 cxp = w1x + unix_ * t;
                    const osc::f32 czp = w1z + uniz * t;
                    const osc::f32 off = std::sqrt((x - cxp) * (x - cxp) +
                                                   (z - czp) * (z - czp));
                    max_off_line = std::max(max_off_line, off);
                    const osc::f32 d_arr = std::sqrt(
                        (x - w2x) * (x - w2x) + (z - w2z) * (z - w2z));
                    if (arrival_tick < 0 && d_arr <= 5.0f)
                        arrival_tick = i;
                    sx = x; sz = z;
                }
                auto rpos = sim_lua_state->do_string(
                    "local p = __osc_m:GetPosition() return p[1], p[3]");
                osc::f32 ex = sx, ez = sz;
                if (rpos) {
                    ex = static_cast<osc::f32>(lua_tonumber(gL, -2));
                    ez = static_cast<osc::f32>(lua_tonumber(gL, -1));
                    lua_pop(gL, 2);
                }
                const osc::f32 net = std::sqrt((ex - w1x) * (ex - w1x) +
                                               (ez - w1z) * (ez - w1z));
                const osc::f32 ratio_floor = 0.7f;
                const osc::f32 path_ratio =
                    path > 0.0f ? net / path : 0.0f;
                spdlog::info("[naval] M: net={:.1f} path={:.1f} "
                             "(ratio {:.2f}) arrival_tick={} "
                             "bound={:.0f} max-off-line={:.1f}",
                             net, path, path_ratio, arrival_tick,
                             arrival_bound_ticks, max_off_line);
                if (arrival_tick < 0) {
                    spdlog::error("[FAIL] naval M: the ship never arrived "
                                  "at the ordered water point within {} "
                                  "ticks (net {:.1f} of {:.1f} ogrids) — "
                                  "water movement failed outright.",
                                  window, net, seg);
                    failures++;
                } else if (static_cast<osc::f32>(arrival_tick) >
                           arrival_bound_ticks) {
                    spdlog::error("[FAIL] naval M: arrival took {} ticks; "
                                  "the blueprint's MaxSpeed {:.1f} bounds "
                                  "it at {:.0f} ticks at 60% speed. Water "
                                  "movement does not deliver the "
                                  "blueprint's speed.", arrival_tick,
                                  fast_speed, arrival_bound_ticks);
                    failures++;
                } else if (path_ratio < ratio_floor) {
                    // A long way and little gain: it drifts.
                    spdlog::error("[FAIL] naval M: net {:.1f} of {:.1f} "
                                  "ogrids of path (ratio {:.2f} < {:.2f}) "
                                  "— the hull translated sideways while "
                                  "manoeuvring.", net, path,
                                  path_ratio, ratio_floor);
                    failures++;
                } else {
                    spdlog::info("[PASS] naval M: {:.1f} ogrids of net "
                                 "progress, path ratio {:.2f} — water "
                                 "movement is heading-consistent.",
                                 net, path_ratio);
                }
            }
            sim_lua_state->do_string(
                "if __osc_m and not __osc_m:BeenDestroyed() then "
                "__osc_m:Destroy() end return true");
            lua_settop(gL, 0);
            for (int i = 0; i < 3; i++) sim_state->tick();
        }
    }

    // == E: fighting ==
    // Two ships within reach of each other have to fire and do damage within 300 ticks. The
    // first pair that does counts; if none does it fails.
    osc::test::watch_everything(*sim_state, 0); // they shoot beyond their sight
    osc::test::watch_everything(*sim_state, 1);
    {
        const int n_guns = static_cast<int>(num(
            "local n = 0 for _ in __osc_naval_guns do n = n + 1 end return n"));
        bool engaged = false;
        int tried = 0;
        osc::f32 e_dealt = 0, e_sep = 0, e_rate = 0;
        std::string e_id;
        for (int gi = 0; gi < n_guns && !engaged && tried < 5; ++gi) {
            const std::string gid = str(
                ("local i = 0 for id, r in __osc_naval_guns do "
                 "i = i + 1 if i == " + std::to_string(gi + 1) + " then "
                 "return id end end return ''").c_str());
            const osc::f32 grange = num(
                ("return __osc_naval_guns['" + gid + "']").c_str());
            if (gid.empty() || grange <= 0) continue;
            ++tried;
            const osc::f32 sep = std::min(grange * 0.6f, 120.0f);
            osc::f32 gx2 = 0, gz2 = 0;
            if (!water_site(w1x + sep, w1z, 80.0f, gx2, gz2)) continue;
            if (!ask(gL, script::gate_put_unit, "__osc_g1", gid, 1, w1x, w1z).id() ||
                !ask(gL, script::gate_put_unit, "__osc_g2", gid, 2, gx2, gz2).id())
                continue;
            sim_lua_state->do_string("__osc_h0 = __osc_g2:GetHealth()");

            osc::f32 closest = -1.0f;
            int proj_seen = 0;
            const int window = 300;
            for (int i = 0; i < window; ++i) {
                sim_state->tick();
                auto& areg = sim_state->entity_registry();
                for (const osc::u32 eid : areg.ordered_ids()) {
                    auto* e = areg.find(eid);
                    if (!e || !e->is_projectile() || e->destroyed()) continue;
                    const auto p = e->position();
                    if (std::abs(p.x - w1x) > sep + 200.0f ||
                        std::abs(p.z - w1z) > 200.0f)
                        continue;
                    ++proj_seen;
                }
                auto rp = sim_lua_state->do_string(
                    "local a = __osc_g1:GetPosition()\n"
                    "local b = __osc_g2:GetPosition()\n"
                    "local dx, dz = a[1]-b[1], a[3]-b[3]\n"
                    "return math.sqrt(dx*dx+dz*dz)");
                if (rp) {
                    const osc::f32 d = static_cast<osc::f32>(
                        lua_tonumber(gL, -1));
                    lua_pop(gL, 1);
                    closest = closest < 0.0f ? d : std::min(closest, d);
                } else {
                    lua_settop(gL, 0);
                }
            }
            const osc::f32 hp2 = num("return __osc_g2:GetHealth()");
            const osc::f32 hp0 = num("return __osc_h0");
            const osc::f32 dealt = hp0 - hp2;
            spdlog::info("[naval] E: candidate {} (range {:.0f}, sep {:.0f}): "
                         "projectiles={} dealt={:.0f} closest={:.1f}",
                         gid, grange, sep, proj_seen, dealt, closest);
            if (proj_seen > 0 && dealt > 0) {
                engaged = true;
                e_dealt = dealt;
                e_sep = sep;
                e_rate = dealt / (window / 10.0f);
                e_id = gid;
            }
            sim_lua_state->do_string(
                "for _, u in ipairs({__osc_g1, __osc_g2}) do\n"
                "  if u and not u:BeenDestroyed() then u:Destroy() end\n"
                "end return true");
            lua_settop(gL, 0);
            for (int i = 0; i < 3; i++) sim_state->tick();
        }

        if (!engaged) {
            spdlog::error("[FAIL] naval E: NO gun candidate engaged across "
                          "{} tried ({} candidates discovered) — "
                          "ship-vs-ship engagement on water does not work "
                          "for any discovered naval weapon platform.",
                          tried, n_guns);
            failures++;
        } else {
            spdlog::info("[PASS] naval E: ship-vs-ship engagement via {} — "
                         "dealt {:.0f} damage in 300 ticks ({:.1f}/s) at "
                         "{:.0f} ogrids.", e_id, e_dealt, e_rate, e_sep);
        }
    }

    // == S: a ship pushes no ship ==
    // A makes a short move and stops, and B is sent past that place. Retail's ships do not push
    // each other (exe 0x0059e7cb, FAF 0x00597cfb), so A must stay where it is. How near B
    // passes is only logged.
    {
        const bool created = ask(gL, script::gate_put_unit, "__osc_s1", fast_id, 1, w3x, w3z).id() &&
                             ask(gL, script::gate_put_unit, "__osc_s2", fast_id, 1, w3x - 6.0f, w3z).id();
        sim_lua_state->do_string("__osc_rest, __osc_last = false, {}");
        if (!created) {
            spdlog::error("[FAIL] naval S: could not create the stopped-ship "
                          "pair on deep water — spawn failed.");
            failures++;
        } else {
            if (!ask(gL, script::gate_drive, "__osc_s1", w3x + 14.0f, w3z) ||
                !ask(gL, script::gate_drive, "__osc_s2", w3x + 20.0f, w3z)) {
                spdlog::error("[FAIL] naval S: IssueMove raised for the "
                              "through-order.");
                failures++;
            } else {
                const int window = 600;
                osc::f32 min_pair = -1.0f, drift = -1.0f, ahead = 0.0f;
                for (int i = 0; i < window; ++i) {
                    sim_state->tick();
                    // The distance of the two, how far A has moved since it
                    // came to rest (-1 before that), how far B is past it.
                    auto rmin = sim_lua_state->do_string(
                        "local a = __osc_s1:GetPosition()\n"
                        "local b = __osc_s2:GetPosition()\n"
                        "local d, last = -1, __osc_last\n"
                        "__osc_last = {a[1], a[3]}\n"
                        "if __osc_rest then d = VDist2(a[1], a[3], "
                        "__osc_rest[1], __osc_rest[2])\n"
                        "elseif __osc_s1:IsIdleState() and last[1] == a[1] "
                        "and last[2] == a[3] then __osc_rest = last end\n"
                        "return VDist2(a[1], a[3], b[1], b[3]), d, b[1]-a[1]");
                    if (rmin) {
                        const auto d = static_cast<osc::f32>(lua_tonumber(gL, -3));
                        drift = std::max(drift, static_cast<osc::f32>(lua_tonumber(gL, -2)));
                        ahead = static_cast<osc::f32>(lua_tonumber(gL, -1));
                        min_pair = min_pair < 0.0f ? d : std::min(min_pair, d);
                    }
                    lua_settop(gL, 0);
                }
                spdlog::info("[naval] S: ship B passed ship A at rest; min pair "
                             "distance = {:.1f} ogrids, B ends {:.1f} past it, "
                             "A moved {:.3f}", min_pair, ahead, drift);
                if (drift < 0.0f || ahead <= 0.0f) {
                    spdlog::error("[FAIL] naval S: A never came to rest or B never "
                                  "passed it, so the probe measured nothing "
                                  "(A moved {:.3f}, B {:.1f} past it).", drift, ahead);
                    failures++;
                } else if (drift > 0.01f) {
                    spdlog::error("[FAIL] naval S: ship B pushed ship A {:.3f} "
                                  "ogrids from where it lay; a ship pushes "
                                  "nobody.", drift);
                    failures++;
                } else {
                    spdlog::info("[PASS] naval S: ship A lay still while B passed "
                                 "(it moved {:.3f} ogrids).", drift);
                }
            }
            sim_lua_state->do_string(
                "for _, u in ipairs({__osc_s1, __osc_s2}) do\n"
                "  if u and not u:BeenDestroyed() then u:Destroy() end\n"
                "end return true");
            lua_settop(gL, 0);
            for (int i = 0; i < 3; i++) sim_state->tick();
        }
    }

    spdlog::info("[naval] asserted 3 mechanism phases, {} failed", failures);
    if (failures == 0) spdlog::info("[PASS] naval gates");
    else spdlog::error("[FAIL] naval gates ({} failures)", failures);
    return failures == 0 ? 0 : 1;
}

/// Searching for a path again and again, and units that keep apart. With a Pathfinder of its
/// own, so that the match's searches do not count.
int run_pathfinding_separation_gate(const osc::BootContext& ctx) {
    auto& sim_state = ctx.sim_state;
    auto& sim_lua_state = ctx.sim_lua_state;

    spdlog::info("=== Pathfinding / separation gate (B10, B7b) ===");
    auto* grid = sim_state->pathfinding_grid();
    auto& registry = sim_state->entity_registry();
    int gate_fail = 0;

    // Open land with room for all of it.
    int ogx = 0, ogz = 0;
    bool have_open = false;
    const int pad = 52;
    for (int gz = pad; gz + pad < static_cast<int>(grid->grid_height()) && !have_open; gz += 6) {
        for (int gx = pad; gx + pad < static_cast<int>(grid->grid_width()) && !have_open; gx += 6) {
            bool ok = true;
            for (int z = gz - pad; z <= gz + pad && ok; ++z)
                for (int x = gx - pad; x <= gx + pad && ok; ++x)
                    ok = tank_ground(*grid, x, z);
            if (ok) { ogx = gx; ogz = gz; have_open = true; }
        }
    }

    if (!have_open) {
        spdlog::error("[FAIL] pathfinding gate: no open land on this map");
        gate_fail++;
    } else {
        const osc::f32 cx = static_cast<osc::f32>(ogx) + .5f, cz = static_cast<osc::f32>(ogz) + .5f;
        const auto tank_at = [&](osc::f32 x, osc::f32 z) -> osc::sim::Unit* {
            auto made = sim_lua_state->do_string(fmt::format(
                "return CreateUnit('uel0201', GetFocusArmy(), {0}, GetSurfaceHeight({0},{1}), {1}, "
                "0,0,0):GetEntityId()", x, z).c_str());
            lua_State* L = sim_lua_state->raw();
            const osc::u32 id = made ? static_cast<osc::u32>(lua_tonumber(L, -1)) : 0;
            lua_settop(L, 0);
            auto* e = registry.find(id);
            return e && e->is_unit() ? static_cast<osc::sim::Unit*>(e) : nullptr;
        };
        // Nobody's ground, taken as a building takes it.
        const osc::u32 kNobody = 0xfffffff0u;

        // -- out of a building --
        // A factory is placed over the builder that made it, which must still be able to leave.
        if (auto* tank = tank_at(cx, cz)) {
            sim_state->claim_ground(kNobody, {{{ogx - 5, ogz - 5, ogx + 6, ogz + 6}},
                                              osc::map::kLayerLand});
            const auto body = tank->footprint();
            const auto here = [&] { return body.origin(tank->position().x, tank->position().z); };
            const bool inside = !grid->may_stand(body, here());
            tank->navigator().set_goal({cx + 40.0f, 0, cz});
            int t = 0;
            for (; t < 400 && tank->navigator().is_moving(); ++t) {
                sim_state->tick();
                tank->navigator().set_goal({cx + 40.0f, 0, cz});
                if (here() == body.origin(cx + 40.0f, cz)) break;
            }
            const bool there = here() == body.origin(cx + 40.0f, cz);
            sim_state->release_ground(kNobody);
            if (inside && there) {
                spdlog::info("[PASS] B10: a unit inside a building footprint walks out of "
                             "it and to its goal, {} ticks", t);
            } else {
                spdlog::error("[FAIL] B10: a unit inside a building footprint did not get "
                              "out (inside={} arrived={})", inside, there);
                gate_fail++;
            }
            tank->mark_destroyed();
        } else {
            spdlog::error("[FAIL] B10: no tank for the fixture");
            gate_fail++;
        }

        // -- the same order at every tick --
        // To a place that cannot be reached. It must not be searched for every time.
        if (auto* tank = tank_at(cx + 40.0f, cz + 40.0f)) {
            osc::sim::SimState::GroundClaim ring;
            ring.caps = osc::map::kLayerLand;
            ring.rects = {{ogx - 16, ogz - 16, ogx + 17, ogz - 14}, {ogx - 16, ogz + 15, ogx + 17, ogz + 17},
                          {ogx - 16, ogz - 16, ogx - 14, ogz + 17}, {ogx + 15, ogz - 16, ogx + 17, ogz + 17}};
            sim_state->claim_ground(kNobody, ring);
            const int kGateTicks = 200;
            for (int i = 0; i < kGateTicks; ++i) {
                tank->navigator().set_goal({cx, 0, cz});
                sim_state->tick();
            }
            const auto* route = tank->navigator().route();
            const osc::u32 asked = route ? route->requests() : 0;
            const osc::f32 left = std::max(std::abs(tank->position().x - cx),
                                           std::abs(tank->position().z - cz));
            sim_state->release_ground(kNobody);
            if (asked > 0 && asked <= static_cast<osc::u32>(kGateTicks) / 10 && left < 24.0f && left > 14.0f) {
                spdlog::info("[PASS] B10: {} orders to an unreachable goal ran {} searches, "
                             "and the unit stands {:.1f} from the goal, at the wall",
                             kGateTicks, asked, left);
            } else {
                spdlog::error("[FAIL] B10: {} orders to an unreachable goal ran {} searches, "
                              "and the unit stands {:.1f} from the goal",
                              kGateTicks, asked, left);
                gate_fail++;
            }
            tank->mark_destroyed();
        } else {
            spdlog::error("[FAIL] B10: no tank for the fixture");
            gate_fail++;
        }

        // -- units and buildings keep apart --
        // Several tanks in one place and a factory on top of one, all sent to the same point.
        const int kSepUnits = 6;
        // OSC_B7B_OPEN_GROUND puts the factory out of the way, for comparison.
        const bool open_ground = std::getenv("OSC_B7B_OPEN_GROUND") &&
            std::string_view(std::getenv("OSC_B7B_OPEN_GROUND")) == "1";
        spdlog::info("B7b topology: {} (six coincident tanks; shared target)",
                     open_ground ? "open route, factory 40 units off-route"
                                 : "factory on route");
        osc::f32 sy = sim_state->terrain()
                          ? sim_state->terrain()->get_surface_height(cx, cz)
                          : 0.0f;
        lua_State* gL = sim_lua_state->raw();
        const Answer crowd = ask(gL, script::gate_put_crowd, kSepUnits, cx, sy, cz, cx + 20.0f,
                                 cz + (open_ground ? 40.0f : 0.0f));
        const osc::u32 bld_id = crowd.id();
        std::vector<osc::u32> sep_ids;
        for (std::size_t i = 1; i < crowd.values.size(); ++i) sep_ids.push_back(crowd.id(i));

        if (sep_ids.size() != static_cast<size_t>(kSepUnits) || bld_id == 0) {
            spdlog::error("[FAIL] B7b: could not spawn separation fixtures");
            gate_fail++;
        } else {
            // Through the middle of the building.
            osc::sim::UnitCommand mv{};
            mv.type = osc::sim::CommandType::Move;
            mv.target_pos = {cx + 40.0f, sy, cz};
            // Units with the same order may overlap, as in retail, so the number of the order
            // decides whether they are pushed. Here they have none. OSC_B7B_CMDID=1 gives them
            // one together, 2 one each.
            int cmdid_mode = 0;
            if (const char* ev = std::getenv("OSC_B7B_CMDID"))
                cmdid_mode = std::atoi(ev);
            const osc::u32 shared_cmd = sim_state->next_command_id();
            osc::f32 max_speed = 0.0f;
            for (osc::u32 id : sep_ids) {
                auto* e = registry.find(id);
                if (e && e->is_unit()) {
                    auto* u = static_cast<osc::sim::Unit*>(e);
                    max_speed = std::max(max_speed, u->max_speed());
                    if (cmdid_mode == 1) mv.command_id = shared_cmd;
                    else if (cmdid_mode == 2) mv.command_id = sim_state->next_command_id();
                    u->push_command(mv, true);
                }
            }

            auto* bld_e = registry.find(bld_id);
            auto* bld = bld_e && bld_e->is_unit()
                            ? static_cast<osc::sim::Unit*>(bld_e) : nullptr;

            // Three things:
            // B7b.1 the building: nobody ever stands on its ogrids;
            // B7b.2 the push: none moves further in one tick than 0.2 * MaxSpeed, the
            // original's limit (Moho 0x10297480). Pushing them apart at once would;
            // B7b.3 in the end they are apart and stay so. That one is only reported
            // (tests/check_smoke_gate.cmake).
            const osc::f32 kTol = 0.05f;
            const int kSettleTicks = 20; // kept only for the historical number
            int kRunTicks = 200;
            if (const char* ev = std::getenv("OSC_B7B_TICKS")) {
                const int v = std::atoi(ev);
                if (v > 0) kRunTicks = v;
            }

            // How far two bodies are inside each other, by their boxes, as the solver asks.
            // Circles would count tanks that stand side by side.
            const auto inside = [](const osc::sim::Unit& a, const osc::sim::Unit& b) {
                const auto contact = osc::sim::box_surface_contact(
                    osc::sim::world_collision_box(a), osc::sim::world_collision_box(b));
                return contact.intersects ? contact.depth : 0.0f;
            };

            // They have to begin in one place.
            osc::f32 spawn_gap = 0.0f, want_pair = 0.0f;
            int pair_count = 0;
            for (size_t i = 0; i < sep_ids.size(); ++i) {
                auto* ea = registry.find(sep_ids[i]);
                if (!ea || !ea->is_unit()) continue;
                auto* ua = static_cast<osc::sim::Unit*>(ea);
                for (size_t j = i + 1; j < sep_ids.size(); ++j) {
                    auto* eb = registry.find(sep_ids[j]);
                    if (!eb || !eb->is_unit()) continue;
                    auto* ub = static_cast<osc::sim::Unit*>(eb);
                    const osc::f32 dx = ua->position().x - ub->position().x;
                    const osc::f32 dz = ua->position().z - ub->position().z;
                    spawn_gap = std::max(spawn_gap, std::sqrt(dx * dx + dz * dz));
                    want_pair = std::max(want_pair, inside(*ua, *ub));
                    ++pair_count;
                }
            }

            std::vector<osc::sim::Vector3> p0;
            for (osc::u32 id : sep_ids) {
                auto* e = registry.find(id);
                p0.push_back(e ? e->position() : osc::sim::Vector3{});
            }
            const bool dump_series = std::getenv("OSC_B7B_ENDSTATE") != nullptr;
            osc::f32 worst_overlap = 0;   // deepest unit/unit interpenetration
            int on_building = 0;   // unit-ticks with a footprint on the building's
            int at_building = 0;   // unit-ticks within an ogrid of it
            osc::f32 widest_t0 = 0;       // B7b.2 evidence: widest pair at t=0
            osc::f32 step_t0 = 0;         // B7b.2: largest body displacement at t=0
            std::vector<osc::f32> series(static_cast<size_t>(kRunTicks), 0.0f);
            for (int t = 0; t < kRunTicks; ++t) {
                sim_state->tick();
                if (dump_series && t % 25 == 0) {
                    std::string pos;
                    for (osc::u32 id : sep_ids) {
                        auto* e = registry.find(id);
                        if (!e || !e->is_unit()) continue;
                        auto* u = static_cast<osc::sim::Unit*>(e);
                        char buf[140];
                        std::snprintf(buf, sizeof buf, " [%u (%.2f,%.2f) p%d "
                                     "pt%u v(%.2f,%.2f) q%zu %s]", id,
                                     u->position().x, u->position().z,
                                     u->pushed() ? 1 : 0, u->pushed_ticks(),
                                     u->velocity().x, u->velocity().z,
                                     u->command_queue().size(),
                                     u->navigator().is_moving() ? "MOV"
                                                                : "IDLE");
                        pos += buf;
                    }
                    spdlog::info("sep t{}{}", t, pos);
                }
                if (t == 0) {
                    // For B7b.2: how far each was pushed.
                    for (size_t k = 0; k < sep_ids.size(); ++k) {
                        auto* e = registry.find(sep_ids[k]);
                        if (!e || !e->is_unit()) continue;
                        const osc::f32 ddx = e->position().x - p0[k].x;
                        const osc::f32 ddz = e->position().z - p0[k].z;
                        step_t0 = std::max(step_t0,
                                           std::sqrt(ddx * ddx + ddz * ddz));
                    }
                }
                for (size_t i = 0; i < sep_ids.size(); ++i) {
                    auto* ea = registry.find(sep_ids[i]);
                    if (!ea || ea->destroyed() || !ea->is_unit()) continue;
                    auto* ua = static_cast<osc::sim::Unit*>(ea);
                    for (size_t j = i + 1; j < sep_ids.size(); ++j) {
                        auto* eb = registry.find(sep_ids[j]);
                        if (!eb || eb->destroyed() || !eb->is_unit()) continue;
                        auto* ub = static_cast<osc::sim::Unit*>(eb);
                        osc::f32 dx = ua->position().x - ub->position().x;
                        osc::f32 dz = ua->position().z - ub->position().z;
                        osc::f32 have = std::sqrt(dx * dx + dz * dz);
                        const osc::f32 overlap = inside(*ua, *ub);
                        series[static_cast<size_t>(t)] = std::max(
                            series[static_cast<size_t>(t)], overlap);
                        // By the one that has moved most. The ones that overlap most may have
                        // been pushed in the same direction.
                        if (t == 0) widest_t0 = std::max(widest_t0, have);
                        if (t >= kSettleTicks)
                            worst_overlap = std::max(worst_overlap, overlap);
                    }
                    if (bld && !bld->destroyed()) {
                        // The original's own question (exe 0x00631560), in whole
                        // ogrids; how near a body comes is not limited otherwise.
                        const auto stands = [&](osc::f32 dx, osc::f32 dz) {
                            auto p = ua->position();
                            p.x += dx;
                            p.z += dz;
                            return !ua->formation_terrain_available(*grid, p);
                        };
                        on_building += stands(0, 0);
                        at_building += stands(1, 0) || stands(-1, 0) ||
                                       stands(0, 1) || stands(0, -1);
                    }
                }
                if (dump_series && t >= kRunTicks - 12)
                    spdlog::info("sep ov t{} = {:.3f}", t,
                                 series[static_cast<size_t>(t)]);
                if (dump_series && t >= kRunTicks - 12) {
                    std::string pos;
                    for (osc::u32 id : sep_ids) {
                        auto* e = registry.find(id);
                        if (!e || !e->is_unit()) continue;
                        auto* u = static_cast<osc::sim::Unit*>(e);
                        char buf[96];
                        std::snprintf(buf, sizeof buf, " [%u (%.2f,%.2f) p%d "
                                     "v(%.2f,%.2f)]", id, u->position().x,
                                     u->position().z, u->pushed() ? 1 : 0,
                                     u->velocity().x, u->velocity().z);
                        pos += buf;
                    }
                    spdlog::info("sep pos t{} {}", t, pos);
                }
            }

            // -- B7b.1 --
            // And for the log: how many pairs there were, how many had the same order, and how
            // many pushes. In a line of its own, because the test reads the line of B7b.3.
            {
                osc::u64 s_checks = 0, s_same = 0, s_imp = 0, s_pushed = 0;
                for (osc::u32 id : sep_ids) {
                    auto* e = registry.find(id);
                    if (!e || !e->is_unit()) continue;
                    const auto& c =
                        static_cast<osc::sim::Unit*>(e)->navigator().separation_counts();
                    s_checks += c.checks;
                    s_same += c.sameorder;
                    s_imp += c.impulses;
                    s_pushed += c.pushed_overlap;
                }
                spdlog::info("separation solver counters over {} ticks: {} pair "
                             "observations, {} exempted by same-command rule, "
                             "{} impulses applied, {} overlapping pairs "
                             "including already-pushed bodies",
                             kRunTicks, s_checks, s_same, s_imp, s_pushed);
            }
            if (open_ground) {
                // The building is out of the way in this case.
                spdlog::info("B7b.1 not scored: off-route factory control; "
                             "{} unit-ticks on it", on_building);
            } else if (on_building == 0 && at_building > 0) {
                spdlog::info("[PASS] B7b.1 building: {} units were sent through "
                             "a structure's centre; over {} ticks they stood "
                             "beside it for {} unit-ticks and on it for none",
                             kSepUnits, kRunTicks, at_building);
            } else {
                spdlog::error("[FAIL] B7b.1 building: units stood on the "
                              "structure for {} unit-ticks and beside it for {}",
                              on_building, at_building);
                gate_fail++;
            }

            // -- B7b.2 --
            // 0.2 * MaxSpeed in a tick (Moho 0x1029782b), and no step of their own in a tick
            // with a push.
            const osc::f32 kStepCap = 0.2f * max_speed;
            if (pair_count != kSepUnits * (kSepUnits - 1) / 2 ||
                spawn_gap > 1e-3f || want_pair <= 0.0f) {
                spdlog::error("[FAIL] B7b.2 rate: the fixture is not a "
                              "coincident stack ({} pairs, worst spawn gap "
                              "{:.4f}, want {:.3f}) -- B7b.2 would measure "
                              "nothing",
                              pair_count, spawn_gap, want_pair);
                gate_fail++;
            } else if (step_t0 <= 0.0f) {
                // If none has moved the limit says nothing.
                spdlog::error("[FAIL] B7b.2 rate: not one of the {} bodies "
                              "moved on the first tick, so the {:.4f} bound "
                              "was measured over nothing",
                              kSepUnits, kStepCap);
                gate_fail++;
            } else if (step_t0 <= kStepCap) {
                spdlog::info("[PASS] B7b.2 rate: separating {} coincident pairs "
                             "moved no body more than {:.4f} on the first tick, "
                             "within the {:.4f} that AddImpulse's 0.2*MaxSpeed "
                             "per-tick clamp allows (MaxSpeed "
                             "{:.3f}, widest pair {:.4f}, want {:.3f})",
                             pair_count, step_t0, kStepCap, max_speed,
                             widest_t0, want_pair);
            } else {
                spdlog::error("[FAIL] B7b.2 rate: separation moved a body "
                              "{:.4f} in ONE tick, past the {:.4f} that "
                              "AddImpulse's 0.2*MaxSpeed per-tick clamp "
                              "allows (MaxSpeed {:.3f}, widest "
                              "pair {:.4f}) -- that is a POSITIONAL solve, not "
                              "retail's impulse solver",
                              step_t0, kStepCap, max_speed, widest_t0);
                gate_fail++;
            }

            // -- B7b.3 --
            int settle = -1;
            for (int t = kRunTicks - 1; t >= 0; --t) {
                if (series[static_cast<size_t>(t)] > kTol) { settle = t + 1; break; }
                if (t == 0) settle = 0;
            }
            osc::f32 min_overlap = series[0];
            int min_tick = 0;
            for (int t = 0; t < kRunTicks; ++t)
                if (series[static_cast<size_t>(t)] < min_overlap) {
                    min_overlap = series[static_cast<size_t>(t)];
                    min_tick = t;
                }
            if (settle >= 0 && settle < kRunTicks) {
                spdlog::info("[PASS] B7b.3 separation: {} coincident units "
                             "settled at tick {} of {} and stayed apart "
                             "(worst overlap after settling {:.3f}, tolerance "
                             "{:.3f}, historical worst over ticks {}..{} "
                             "{:.3f})",
                             kSepUnits, settle, kRunTicks,
                             series[static_cast<size_t>(kRunTicks - 1)], kTol,
                             kSettleTicks, kRunTicks - 1, worst_overlap);
            } else {
                // No semicolon in this line: CMake would split it there.
                spdlog::error("[FAIL] B7b.3 separation: {} coincident units "
                              "never settled in {} ticks (want {:.3f}, best "
                              "overlap {:.3f} at tick {}, final {:.3f}, worst "
                              "over ticks {}..{} {:.3f}, tolerance {:.3f})",
                              kSepUnits, kRunTicks, want_pair, min_overlap,
                              min_tick,
                              series[static_cast<size_t>(kRunTicks - 1)],
                              kSettleTicks, kRunTicks - 1, worst_overlap, kTol);
                gate_fail++;
            }
        }
    }
    spdlog::info("=== Pathfinding / separation gate: {} ===",
                 gate_fail == 0 ? "all checks passed" : "FAILURES");
    // The caller adds this to the result of the test that follows.
    return gate_fail > 0 ? 1 : 0;
}

} // namespace osc::diagnostics
