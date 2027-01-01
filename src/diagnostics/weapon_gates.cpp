/// Beams, magazines and overcharge: `--beam-damage-test`, `--magazine-test`,
/// `--overcharge-test`.

#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"

#include "boot_context.hpp"
#include "core/math_types.hpp"
#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "map/terrain.hpp"
#include "sim/collision_beam.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace osc::diagnostics {

/// Beams do damage. A beam weapon is one with BeamCollisionDelay and BeamLifetime, as
/// DefaultBeamWeapon asks. The log says how many there are.
int run_beam_damage_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] beam: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    int failures = 0;

    auto num = [&](const char* q) {
        auto r = sim_lua_state->do_string(q);
        osc::f32 v = (r && lua_isnumber(gL, -1))
                         ? static_cast<osc::f32>(lua_tonumber(gL, -1)) : -1.0f;
        lua_settop(gL, 0);
        return v;
    };
    auto str = [&](const char* q) {
        auto r = sim_lua_state->do_string(q);
        std::string v = (r && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "";
        lua_settop(gL, 0);
        return v;
    };

    // The one with the most damage, and an unarmed building with much health to shoot at.
    const int n_beams = ask(gL, script::gate_beam_census).whole(0, 0);
    spdlog::info("[beam] {} beam weapons in this corpus", n_beams);
    if (n_beams == 0) {
        spdlog::warn("[beam] no weapon carries BeamCollisionDelay+BeamLifetime "
                     "— SKIPPED, not passed");
        return 0;
    }
    const std::string dummy = str("return __osc_bdummy");
    if (dummy.empty()) {
        spdlog::warn("[beam] no unarmed structure to shoot at — SKIPPED");
        return 0;
    }

    // A miss would show most there.
    const int idx = static_cast<int>(num(
        "local best, bi = -1, 0\n"
        "for i, b in __osc_beams do if b.dmg > best then best = b.dmg; bi = i end end\n"
        "return bi"));
    if (idx <= 0) { spdlog::warn("[beam] no pick — SKIPPED"); return 0; }
    const std::string q = "return __osc_beams[" + std::to_string(idx) + "].";
    const std::string unit_id = str((q + "unit").c_str());
    const osc::f32 bp_dmg = num((q + "dmg").c_str());
    const osc::f32 delay = num((q + "delay").c_str());
    const osc::f32 reach = num((q + "len").c_str());

    // Well within reach.
    const osc::f32 dist = std::max(6.0f, reach * 0.5f);
    // On dry ground, since a building in deep water cannot be reached.
    const auto* terrain = sim_state->terrain();
    auto dry = [&](osc::f32 x, osc::f32 z) {
        for (osc::f32 dz = -8.0f; dz <= 8.0f; dz += 4.0f)
            for (osc::f32 dx = -8.0f; dx <= dist + 8.0f; dx += 4.0f)
                if (terrain->get_surface_height(x + dx, z + dz) >
                    terrain->get_terrain_height(x + dx, z + dz))
                    return false;
        return true;
    };
    osc::f32 cx = 0, cz = 0;
    for (osc::f32 z = 64; z < terrain->map_height() - 64 && cx == 0; z += 16)
        for (osc::f32 x = 64; x < terrain->map_width() - 64 && cx == 0; x += 16)
            if (dry(x, z)) { cx = x; cz = z; }
    if (cx == 0) {
        spdlog::error("[FAIL] beam: no dry site");
        return 1;
    }
    if (!ask(gL, script::gate_beam_put_pair, unit_id, dummy, cx, cz, cx + dist)) {
        spdlog::error("[FAIL] beam {}: setup failed", unit_id);
        return 1;
    }

    // Can it be drawn? Counted at every tick, because a beam is there only while its weapon
    // fires. The entity itself is at the point that is hit, so what counts are its two bones:
    // the muzzle and that point.
    osc::u64 beam_ticks = 0, root_extent = 0, drawable = 0;
    int n_beam_ents = 0, n_enabled = 0; // the most at once: a beam goes with its unit
    for (int i = 0; i < 600; i++) {
        sim_state->tick();
        int there = 0, on = 0;
        for (const osc::u32 eid : sim_state->entity_registry().ordered_ids()) {
            auto* e = sim_state->entity_registry().find(eid);
            if (!e || !e->is_collision_beam() || e->destroyed()) continue;
            n_beam_ents = std::max(n_beam_ents, ++there);
            if (!e->beam_enabled()) continue;
            n_enabled = std::max(n_enabled, ++on);
            ++beam_ticks;
            const auto& p = e->position();
            const auto& ep = e->beam_endpoint();
            const osc::f32 rx = p.x - ep.x, ry = p.y - ep.y, rz = p.z - ep.z;
            if (rx * rx + ry * ry + rz * rz > 1e-8f) ++root_extent;
            osc::Vector3 a{}, b{};
            if (osc::sim::beam_render_segment(*e, a, b)) ++drawable;
        }
    }
    spdlog::info("[beam] over 600 ticks: enabledBeamTicks={} rootExtent={} "
                 "drawable={}", beam_ticks, root_extent, drawable);

    const osc::f32 hp0 = num("return __osc_bhp0");
    const osc::f32 hp1 = num("return __osc_bt:GetHealth()");
    const osc::f32 dealt = hp0 - hp1;
    // Counted among the entities, and not by asking the scripts for the weapon.
    const osc::u64 casts = osc::sim::collision_beam_casts();
    const auto cs = osc::sim::collision_beam_cast_summary();
    if (dealt > 0) {
        spdlog::info("[PASS] beam {} ({:.0f} dmg, delay {:.2f}s, reach {:.0f}): "
                     "dealt {:.0f} over 600 ticks at {:.0f} ogrids, "
                     "beamEntities={} enabled={} sweepCasts={}",
                     unit_id, bp_dmg, delay, reach, dealt, dist,
                     n_beam_ents, n_enabled, casts);
        if (casts == 0) {
            spdlog::error("[FAIL] beam {}: damage landed but the sweep NEVER "
                          "REPORTED (0 casts) — whatever dealt that damage, it "
                          "was not the beam",
                          unit_id);
            failures++;
        }
        // A beam that hits a unit ten ogrids away has a length, so some of it must have been
        // drawable.
        if (cs.unit > 0 && drawable == 0) {
            spdlog::error("[FAIL] beam {}: the sweep struck a body {} time(s) "
                          "but NOT ONE of {} enabled beam-ticks had a drawable "
                          "muzzle->strike segment — the beam deals damage and "
                          "renders nothing",
                          unit_id, cs.unit, beam_ticks);
            failures++;
        }
        if (n_beam_ents == 0) {
            spdlog::error("[FAIL] beam {}: damage landed but NO CollisionBeam "
                          "entity ever existed — this gate cannot attribute it "
                          "to a beam, so the PASS above is not evidence",
                          unit_id);
            failures++;
        }
    } else {
        spdlog::error("[FAIL] beam {} dealt NO damage in 600 ticks "
                      "(dist {:.0f}, beamEntities={} enabled={} casts={}) — "
                      "the sweep reported unit={} terrain={} none={}",
                      unit_id, dist, n_beam_ents, n_enabled, casts,
                      cs.unit, cs.terrain, cs.none);
        failures++;
    }
    return failures;
}

/// weapon:CanFire() asks the magazine; UAB4302_script.lua and RackSalvoReloadState decide by
/// it.
/// A. a CountedProjectile weapon: false when empty, true when loaded;
/// B. every ready weapon without a magazine still answers true;
/// C. a launcher with one missile fires one, however long one waits;
/// D. the same for a missile defence, which fires by itself.
int run_magazine_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] magazine: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    auto* terrain = sim_state->terrain();
    int failures = 0;

    auto str = [&](const char* q) {
        auto r = sim_lua_state->do_string(q);
        if (!r) spdlog::error("[magazine] probe raised: {}", r.error().message);
        std::string v = (r && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "";
        lua_settop(gL, 0);
        return v;
    };

    // -- Who has a magazine --
    const Answer magazines = ask(gL, script::gate_magazine_census).logged("magazine");
    const int w_total = magazines.whole(2);
    const int w_counted = magazines.whole(3);
    const int w_auto = magazines.whole(4);

    struct MagRec {
        std::string id, label;
        int widx = -1;
        bool nuke = false, autofire = false;
    };
    std::vector<MagRec> recs;
    for (const std::string& row : pieces(magazines.text(0), ';')) {
        std::vector<std::string> f;
        for (std::size_t q = 0; q <= row.size();) {
            const std::size_t bar = row.find('|', q);
            if (bar == std::string::npos) { f.push_back(row.substr(q)); break; }
            f.push_back(row.substr(q, bar - q));
            q = bar + 1;
        }
        if (f.size() < 5) continue;
        MagRec m;
        m.id = f[0];
        m.widx = std::atoi(f[1].c_str());
        m.label = f[2];
        m.nuke = f[3] == "1";
        m.autofire = f[4] == "1";
        recs.push_back(m);
    }
    spdlog::info("[magazine] CENSUS: {} weapon entries in this corpus; {} are "
                 "CountedProjectile ({} with a magazine, {} without); {} of "
                 "those are reachable from AUTOMATIC fire (the rest are "
                 "ManualFire or Damage=0, which Weapon::update refuses, so only "
                 "an order can fire them)",
                 w_total, w_counted, recs.size(), w_total - w_counted, w_auto);
    if (recs.empty() || w_total == 0) {
        spdlog::error("[FAIL] magazine: the census found {} CountedProjectile "
                      "weapons in {} entries — every assertion below would be "
                      "vacuous", recs.size(), w_total);
        return 1;
    }
    if (w_auto == 0) {
        spdlog::error("[FAIL] magazine: NO CountedProjectile weapon is "
                      "reachable from automatic fire. Both shipped corpora have "
                      "four (the strategic missile defences); a zero means the "
                      "census read the wrong fields");
        failures++;
    }

    // -- A --
    std::vector<std::pair<osc::f32, osc::f32>> claimed;
    auto dry_spot = [&](osc::f32& ox, osc::f32& oz) {
        constexpr osc::f32 kSep = 60.0f;
        for (osc::f32 z = 60; z < static_cast<osc::f32>(terrain->map_height()) - 60; z += 10)
            for (osc::f32 x = 60; x < static_cast<osc::f32>(terrain->map_width()) - 60; x += 10) {
                bool ok = terrain->get_terrain_height(x, z) >
                          terrain->water_elevation() + 0.5f;
                for (const auto& s : claimed) {
                    if (!ok) break;
                    const osc::f32 dx = s.first - x, dz = s.second - z;
                    if (std::sqrt(dx * dx + dz * dz) < kSep) ok = false;
                }
                if (ok) { ox = x; oz = z; claimed.emplace_back(x, z); return true; }
            }
        return false;
    };

    int empty_pop = 0, empty_refused = 0;   // A, empty magazine
    int full_pop = 0, full_allowed = 0;     // A, full magazine
    int other_pop = 0, other_allowed = 0;   // B, weapons with no magazine
    int ineligible = 0;                     // A, excluded: not enabled / reloading
    for (const auto& m : recs) {
        osc::f32 cx = 0, cz = 0;
        if (!dry_spot(cx, cz)) {
            spdlog::error("[FAIL] magazine {}: no dry site left", m.id);
            failures++;
            continue;
        }
        const osc::u32 launcher = ask(gL, script::gate_put_launcher, m.id, cx, cz).logged("magazine").id();
        if (!launcher) {
            spdlog::error("[FAIL] magazine {}: could not stage", m.id);
            failures++;
            continue;
        }
        // Until its script has run.
        for (int t = 0; t < 20; ++t) sim_state->tick();

        auto can_fire = [&](int widx) {
            char q[256];
            std::snprintf(q, sizeof q,
                          "local w = __osc_mu:GetWeapon(%d)\n"
                          "if not w then return 'nil' end\n"
                          "return w:CanFire() and 'yes' or 'no'", widx + 1);
            return str(q);
        };

        // A weapon that is off or reloading answers false for another reason. Commanders'
        // missiles are off until they are upgraded. Those are left out and counted.
        auto* mu = sim_state->entity_registry().find(launcher);
        bool eligible = false;
        if (mu && mu->is_unit()) {
            auto& u = static_cast<osc::sim::Unit&>(*mu);
            if (auto* w = u.get_weapon(m.widx))
                eligible = w->enabled && w->fire_cooldown_ticks <= 0;
        }

        // Empty at first, which is checked.
        char q0[160];
        // GetNukeSiloAmmoCount or GetTacticalSiloAmmoCount.
        std::snprintf(q0, sizeof q0, "return tostring(__osc_mu:Get%sSiloAmmoCount())",
                      m.nuke ? "Nuke" : "Tactical");
        const double start_ammo = std::atof(str(q0).c_str());
        const std::string empty_answer = can_fire(m.widx);
        if (!eligible) {
            ++ineligible;
            spdlog::info("[magazine] {} '{}': EXCLUDED — the weapon is not "
                         "enabled or is reloading on a fresh unit, so CanFire "
                         "cannot be attributed to the magazine (answered '{}')",
                         m.id, m.label, empty_answer);
            sim_lua_state->do_string("if __osc_mu and not __osc_mu:BeenDestroyed() "
                                     "then __osc_mu:Destroy() end return true");
            lua_settop(gL, 0);
            sim_state->tick();
            continue;
        }
        ++empty_pop;
        if (start_ammo != 0) {
            spdlog::error("[FAIL] magazine {} '{}': a freshly created launcher "
                          "already holds {:.0f} missiles, so the EMPTY half of "
                          "this test measured a full magazine",
                          m.id, m.label, start_ammo);
            failures++;
        } else if (empty_answer == "no") {
            ++empty_refused;
        } else {
            spdlog::error("[FAIL] magazine {} '{}': CanFire() answered '{}' with "
                          "an EMPTY magazine. The shipped IdleState:OnGotTarget "
                          "guards a CountedProjectile weapon with exactly this "
                          "call, and RackSalvoReloadState re-enters the firing "
                          "cycle on it — so a weapon told it may fire launches a "
                          "free missile it does not have. FAF's own engine doc "
                          "lists ammo among CanFire's conditions",
                          m.id, m.label, empty_answer);
            failures++;
        }

        // Loaded.
        char q1[160];
        std::snprintf(q1, sizeof q1, "__osc_mu:Give%sSiloAmmo(2) return true",
                      m.nuke ? "Nuke" : "Tactical");
        sim_lua_state->do_string(q1);
        lua_settop(gL, 0);
        const std::string full_answer = can_fire(m.widx);
        ++full_pop;
        if (full_answer == "yes") {
            ++full_allowed;
        } else {
            spdlog::error("[FAIL] magazine {} '{}': CanFire() answered '{}' with "
                          "2 missiles in the magazine — the clause refuses a "
                          "weapon that CAN fire", m.id, m.label, full_answer);
            failures++;
        }

        sim_lua_state->do_string("if __osc_mu and not __osc_mu:BeenDestroyed() "
                                 "then __osc_mu:Destroy() end return true");
        lua_settop(gL, 0);
        sim_state->tick();
    }

    // -- B --
    // With all armed units of the game, for this is about every gun.
    {
        const std::vector<std::string> plain = pieces(magazines.text(1), ';');
        constexpr std::size_t kSample = 40;
        const std::size_t stride =
            plain.size() > kSample ? plain.size() / kSample : 1;
        spdlog::info("[magazine] {} unit blueprints carry weapons and NO "
                     "magazine; sampling every {}th", plain.size(), stride);
        int sampled = 0;
        for (std::size_t i = 0; i < plain.size() && sampled < static_cast<int>(kSample);
             i += stride) {
            osc::f32 cx = 0, cz = 0;
            if (!dry_spot(cx, cz)) break;
            const osc::u32 uid = ask(gL, script::gate_put_launcher, plain[i], cx, cz).logged("magazine").id();
            if (!uid) continue;
            ++sampled;
            for (int t = 0; t < 10; ++t) sim_state->tick();
            auto* ent = sim_state->entity_registry().find(uid);
            if (ent && ent->is_unit()) {
                auto& u = static_cast<osc::sim::Unit&>(*ent);
                for (osc::i32 wi = 0; wi < u.weapon_count(); ++wi) {
                    auto* w = u.get_weapon(wi);
                    if (!w || w->counted_projectile) continue;
                    if (!w->enabled || w->fire_cooldown_ticks > 0) continue;
                    // An aircraft that stands still is refused for that.
                    if (w->held_back(u)) continue;
                    ++other_pop;
                    char q[192];
                    std::snprintf(q, sizeof q,
                                  "local w = __osc_mu:GetWeapon(%d)\n"
                                  "if not w then return 'nil' end\n"
                                  "return w:CanFire() and 'yes' or 'no'", wi + 1);
                    if (str(q) == "yes") {
                        ++other_allowed;
                    } else {
                        spdlog::error("[FAIL] magazine {} '{}': a weapon with NO "
                                      "magazine was refused by CanFire() — the "
                                      "ammo clause is silencing ordinary "
                                      "weapons", plain[i], w->label);
                        failures++;
                    }
                }
            }
            sim_lua_state->do_string("if __osc_mu and not __osc_mu:BeenDestroyed() "
                                     "then __osc_mu:Destroy() end return true");
            lua_settop(gL, 0);
            sim_state->tick();
        }
    }

    // -- C --
    // After a shot the script asks again whether it can fire.
    int loop_pop = 0, loop_ok = 0, loop_excluded = 0, loop_nofire = 0;
    for (const auto& m : recs) {
        if (m.nuke || m.autofire) continue; // tactical launchers: the ordered case
        osc::f32 cx = 0, cz = 0;
        if (!dry_spot(cx, cz)) continue;
        const osc::u32 uid = ask(gL, script::gate_put_launcher, m.id, cx, cz, 30).logged("magazine").id();
        if (!uid) continue;
        for (int t = 0; t < 20; ++t) sim_state->tick();
        auto* pre = sim_state->entity_registry().find(uid);
        osc::u32 shots_before = 0;
        bool eligible = false;
        if (pre && pre->is_unit()) {
            auto& pu = static_cast<osc::sim::Unit&>(*pre);
            if (auto* w = pu.get_weapon(m.widx)) {
                shots_before = w->shots_fired;
                eligible = w->enabled;
            }
        }
        // As above: weapons that are off are left out.
        if (!eligible) {
            spdlog::info("[magazine] one-missile {} '{}': EXCLUDED — the weapon "
                         "is disabled on a fresh unit, so an order cannot fire "
                         "it and its zero measures nothing", m.id, m.label);
            sim_lua_state->do_string(
                "if __osc_mu and not __osc_mu:BeenDestroyed() then __osc_mu:Destroy() end\n"
                "if __osc_mt and not __osc_mt:BeenDestroyed() then __osc_mt:Destroy() end\n"
                "return true");
            lua_settop(gL, 0);
            sim_state->tick();
            ++loop_excluded;
            continue;
        }
        sim_lua_state->do_string("IssueTactical({__osc_mu}, __osc_mt) return true");
        lua_settop(gL, 0);
        // They reload in 10 to 20 s.
        for (int t = 0; t < 900; ++t) sim_state->tick();
        int shots = 0;
        auto* ent = sim_state->entity_registry().find(uid);
        const bool alive = ent && ent->is_unit() && !ent->destroyed();
        if (ent && ent->is_unit()) {
            auto& u = static_cast<osc::sim::Unit&>(*ent);
            if (auto* w = u.get_weapon(m.widx))
                shots = static_cast<int>(w->shots_fired - shots_before);
        }
        const double left =
            std::atof(str("return tostring(__osc_mu:GetTacticalSiloAmmoCount())").c_str());
        ++loop_pop;
        spdlog::info("[magazine] one-missile {} '{}': shots={} ammoLeft={:.0f} "
                     "launcherAlive={}", m.id, m.label, shots, left, alive);
        if (!alive) {
            // One that is gone cannot be asked.
            spdlog::error("[FAIL] magazine {} '{}': the launcher did not survive "
                          "the window, so its shot count measured nothing",
                          m.id, m.label);
            failures++;
        } else if (shots <= 1 && left == 1.0 - shots) {
            // As many shots as missiles used, and no more than one. One that has not fired at
            // all is counted by itself.
            ++loop_ok;
            if (shots == 0) ++loop_nofire;
        } else {
            spdlog::error("[FAIL] magazine {} '{}': one missile bought {} "
                          "shot(s) and left {:.0f} in the magazine. The shipped "
                          "RackSalvoReloadState re-enters the firing cycle on "
                          "`WeaponHasTarget() and CanFire()`, so a CanFire that "
                          "cannot see an empty magazine is a free missile every "
                          "reload",
                          m.id, m.label, shots, left);
            failures++;
        }
        sim_lua_state->do_string(
            "if __osc_mu and not __osc_mu:BeenDestroyed() then __osc_mu:Destroy() end\n"
            "if __osc_mt and not __osc_mt:BeenDestroyed() then __osc_mt:Destroy() end\n"
            "return true");
        lua_settop(gL, 0);
        sim_state->tick();
    }

    // -- D: missile defences --
    // Of the weapons with a magazine only these fire without an order, so here an empty one
    // could shoot for nothing.
    int smd_pop = 0, smd_empty_ok = 0, smd_full_fired = 0;
    {
        const std::string strat = ask(gL, script::gate_find_strategic_missile).logged("magazine").text();
        ask(gL, script::gate_define_send_missile).logged("magazine");
        if (strat.empty()) {
            spdlog::error("[FAIL] magazine: this corpus has no STRATEGIC+MISSILE "
                          "projectile blueprint, so the SMD half measured "
                          "nothing");
            failures++;
        }
        for (const auto& m : recs) {
            if (!m.autofire || strat.empty()) continue;
            for (int pass = 0; pass < 2; ++pass) { // 0 = empty, 1 = loaded
                osc::f32 cx = 0, cz = 0;
                if (!dry_spot(cx, cz)) break;
                const Answer staged = ask(gL, script::gate_put_missile_defence, m.id, strat, cx, cz,
                                          pass == 0 ? 0 : 2).logged("magazine");
                if (!staged.id()) {
                    spdlog::warn("[magazine] SMD {} pass {}: could not stage ({})",
                                 m.id, pass, staged ? staged.text() : "probe raised");
                    continue;
                }
                const osc::u32 did = staged.id();
                osc::u32 before = 0;
                if (auto* e = sim_state->entity_registry().find(did))
                    if (e->is_unit())
                        if (auto* w = static_cast<osc::sim::Unit*>(e)->get_weapon(m.widx))
                            before = w->shots_fired;
                for (int t = 0; t < 200; ++t) sim_state->tick();
                int shots = 0;
                if (auto* e = sim_state->entity_registry().find(did))
                    if (e->is_unit())
                        if (auto* w = static_cast<osc::sim::Unit*>(e)->get_weapon(m.widx))
                            shots = static_cast<int>(w->shots_fired - before);
                const double left = std::atof(
                    str("return tostring(__osc_d:GetTacticalSiloAmmoCount())").c_str());
                spdlog::info("[magazine] SMD {} '{}' magazine={}: shots={} "
                             "ammoLeft={:.0f}", m.id, m.label,
                             pass == 0 ? "EMPTY" : "loaded", shots, left);
                if (pass == 0) {
                    ++smd_pop;
                    if (shots == 0) {
                        ++smd_empty_ok;
                    } else {
                        spdlog::error("[FAIL] magazine {} '{}': an EMPTY "
                                      "strategic missile defence fired {} free "
                                      "interceptor(s) at an incoming warhead. "
                                      "`IdleState:OnGotTarget` guards a "
                                      "CountedProjectile weapon with "
                                      "`self:CanFire()`, and this is the only "
                                      "population automatic fire can reach", m.id, m.label, shots);
                        failures++;
                    }
                } else if (shots > 0) {
                    ++smd_full_fired;
                }
                sim_lua_state->do_string(
                    "if __osc_d and not __osc_d:BeenDestroyed() then __osc_d:Destroy() end\n"
                    "if __osc_s and not __osc_s:BeenDestroyed() then __osc_s:Destroy() end\n"
                    "return true");
                lua_settop(gL, 0);
                sim_state->tick();
            }
        }
    }
    if (smd_pop > 0 && smd_full_fired == 0) {
        // A loaded one has to fire, or "the empty one did not" would say nothing.
        spdlog::error("[FAIL] magazine: not one LOADED strategic missile "
                      "defence fired at an incoming warhead ({} were staged), "
                      "so the empty-magazine half of this test is vacuous — it "
                      "cannot tell a magazine gate from an interception that "
                      "never happens", smd_pop);
        failures++;
    }
    if (smd_pop == 0) {
        spdlog::error("[FAIL] magazine: no strategic missile defence was "
                      "staged, so the ONLY population automatic fire can reach "
                      "was never exercised");
        failures++;
    }
    spdlog::info("[magazine] SMD: {} of {} empty defences held their fire; {} "
                 "of {} loaded ones actually fired",
                 smd_empty_ok, smd_pop, smd_full_fired, smd_pop);

    spdlog::info("[magazine] RESULT: {} of {} magazine weapons refused CanFire "
                 "when EMPTY; {} of {} allowed it when FULL ({} excluded as "
                 "disabled/reloading); {} of {} weapons "
                 "with NO magazine were still allowed; {} of {} launchers "
                 "spent exactly as many missiles as they fired ({} excluded as "
                 "disabled, {} fired nothing at all)",
                 empty_refused, empty_pop, full_allowed, full_pop, ineligible,
                 other_allowed, other_pop, loop_ok, loop_pop, loop_excluded,
                 loop_nofire);
    if (empty_pop == 0 || full_pop == 0) {
        spdlog::error("[FAIL] magazine: no launcher was staged, so nothing was "
                      "measured");
        failures++;
    }
    if (other_pop == 0) {
        spdlog::error("[FAIL] magazine: NOT ONE weapon without a magazine was "
                      "checked, so the assertion that ordinary weapons keep "
                      "firing measured nothing — and that is the denominator "
                      "the whole change rests on");
        failures++;
    }
    if (loop_pop == 0 || loop_nofire == loop_pop) {
        spdlog::error("[FAIL] magazine: {} ordered launchers were exercised and "
                      "{} of them fired NOTHING, so the RackSalvoReloadState "
                      "loop was never actually driven — the accounting "
                      "identity held vacuously",
                      loop_pop, loop_nofire);
        failures++;
    }
    if (failures == 0) {
        spdlog::info("[PASS] magazine: {} of {} weapon entries carry a magazine "
                     "({} of them reachable from automatic fire); all {} refuse "
                     "CanFire when empty and allow it when full; all {} weapons "
                     "without a magazine still fire; all {} ordered launchers "
                     "spent exactly as many missiles as they fired, {} of them "
                     "firing",
                     w_counted, w_total, w_auto, empty_pop, other_pop, loop_pop,
                     loop_pop - loop_nofire);
    }
    return failures;
}

/// Overcharge is the scripts' own (OverchargeWeapon of FAF's defaultweapons.lua, and
/// /lua/shared/overcharge.lua for the damage). The engine has the functions below it.
/// In every game: the weapon has the class that the unit's script names, the pause can be set
/// and read, the aim manipulator is there, and OnEnableWeapon and OnDisableWeapon run. Only
/// where there is an OverchargeWeapon, which vanilla has not: EnergyRequired, CanOvercharge and
/// `enabled`. `corpusOC` asks the module and `ocClass` the weapon itself, and they must agree.
int run_overcharge_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] overcharge: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    int failures = 0;
    // The error goes into the log; it names what is missing.
    auto str = [&](const char* q) {
        auto r = sim_lua_state->do_string(q);
        if (!r) spdlog::error("[overcharge] probe raised: {}", r.error().message);
        std::string v = (r && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "";
        lua_settop(gL, 0);
        return v;
    };

    // The commanders with an OverChargeWeapon in this game.
    const Answer commanders = ask(gL, script::gate_overcharge_census).logged("overcharge");
    const std::vector<std::string> oc_units = pieces(commanders.text(0), ',');
    const std::string acu = oc_units.empty() ? "" : oc_units.front();
    const std::string oclabel = commanders.text(1);
    if (acu.empty()) {
        spdlog::warn("[overcharge] no COMMAND unit with an OverChargeWeapon in "
                     "this corpus — SKIPPED, not passed");
        return 0;
    }
    spdlog::info("[overcharge] {} carries OC weapon '{}'", acu, oclabel);

    const osc::f32 cx = 300.0f, cz = 300.0f;
    if (!ask(gL, script::gate_put_unit, "__osc_a", acu, 1, cx, cz).logged("overcharge").id()) {
        spdlog::error("[FAIL] overcharge: could not create {}", acu);
        return 1;
    }
    for (int i = 0; i < 10; i++) sim_state->tick();

    // What the weapon's script does, one after the other. Each value is one word, so that it
    // can be looked up by name below.
    const std::string report = ask(gL, script::gate_overcharge_chain, oclabel).logged("overcharge").text();
    spdlog::info("[overcharge] {}", report);

    // Nothing at all means that a function was missing.
    if (report.empty()) {
        spdlog::error("[FAIL] overcharge {}: the probe chunk produced NOTHING — "
                      "it raised part-way through, which means a binding the "
                      "shipped chain calls is missing. Run again with the "
                      "chunk split to find which.", acu);
        return 1;
    }
    // By " key=". Nothing for a field that is not there, which is not the same as "nil".
    const std::string padded = " " + report;
    auto field = [&padded](const char* key) -> std::optional<std::string> {
        const std::string k = std::string(" ") + key + "=";
        const std::size_t p = padded.find(k);
        if (p == std::string::npos) return std::nullopt;
        const std::size_t v = p + k.size();
        const std::size_t e = padded.find(' ', v);
        return padded.substr(v, e == std::string::npos ? e : e - v);
    };

    static const char* const kFields[] = {
        "ownClass",  "declared",  "reachable", "missing",   "corpusOC",
        "ocClass",   "pausedT",   "pausedF",   "aimManip",  "onEnable",
        "enabledOn", "onDisable", "enabledOff", "energyRequired", "canOC"};
    for (const char* need : kFields) {
        if (!field(need)) {
            spdlog::error("[FAIL] overcharge {}: report is missing '{}=' — the "
                          "chain stopped before that step", acu, need);
            return 1;
        }
    }
    auto require = [&](const char* key, const char* want, const char* why) {
        const std::string got = *field(key);
        if (got != want) {
            spdlog::error("[FAIL] overcharge {}: {}={} (expected {}) — {}", acu,
                          key, got, want, why);
            failures++;
        }
    };

    // -- In every game --
    require("ownClass", "true",
            "the attached class is not the unit script's own Weapons[label] "
            "entry — GetWeaponClass fell back to the base Weapon and the whole "
            "Weapons={} block is dead code");
    // How many functions the script class has, and how many of them the weapon answers to.
    // First: there are any.
    const std::string declared = *field("declared");
    if (declared == "0") {
        spdlog::error("[FAIL] overcharge {}: declared=0 — the script class for "
                      "weapon '{}' carries NO members, so 'reachable' would be "
                      "vacuous. Either GetWeaponClass answered an empty table "
                      "or the class never got built",
                      acu, oclabel);
        failures++;
    } else if (*field("reachable") != declared) {
        spdlog::error("[FAIL] overcharge {}: only {} of {} members of weapon "
                      "'{}'s script class resolve on the live weapon "
                      "(missing: {}) — the shipped class body is not on the "
                      "object",
                      acu, *field("reachable"), declared, oclabel,
                      *field("missing"));
        failures++;
    }
    require("pausedT", "true", "SetOverchargePaused(true) did not stick");
    require("pausedF", "false", "SetOverchargePaused(false) did not stick");
    require("aimManip", "true",
            "GetWeaponManipulatorByLabel gave nothing — Weapon:OnCreate's "
            "SetupTurret never ran");
    require("onEnable", "true", "OnEnableWeapon raised");
    require("onDisable", "true", "OnDisableWeapon raised");

    // -- Do the module and the weapon agree? --
    const std::string corpus_oc = *field("corpusOC");
    const std::string inst_oc = *field("ocClass");
    if (corpus_oc != inst_oc) {
        spdlog::error("[FAIL] overcharge {}: corpusOC={} but ocClass={} — the "
                      "loaded corpus and the live weapon disagree about whether "
                      "OverchargeWeapon exists. corpusOC=true/ocClass=false: "
                      "the class is in the shipped Lua and "
                      "never reached the weapon",
                      acu, corpus_oc, inst_oc);
        failures++;
    } else if (corpus_oc == "true") {
        // -- Only with an OverchargeWeapon --
        if (*field("energyRequired") == "nil") {
            spdlog::error("[FAIL] overcharge {}: this corpus ships "
                          "OverchargeWeapon but EnergyRequired is nil — "
                          "OnCreate never read it off the blueprint", acu);
            failures++;
        }
        const std::string can = *field("canOC");
        if (can != "true" && can != "false") {
            spdlog::error("[FAIL] overcharge {}: CanOvercharge answered '{}' "
                          "rather than a boolean — a binding it chains through "
                          "is missing", acu, can);
            failures++;
        }
        require("enabledOn", "true",
                "OverchargeWeapon:OnEnableWeapon did not set self.enabled");
        require("enabledOff", "false",
                "OverchargeWeapon:OnDisableWeapon did not clear self.enabled");
    } else {
        // Only this part is left out, because the game has no such class.
        spdlog::info("[overcharge] this corpus ships NO OverchargeWeapon class "
                     "(/lua/sim/defaultweapons.lua exports none, and the live "
                     "weapon has no CanOvercharge) — vanilla derives '{}' from "
                     "DefaultProjectileWeapon and keeps overcharge behaviour in "
                     "the unit script. EnergyRequired/CanOvercharge/enabled are "
                     "correctly absent and are NOT asserted here; everything "
                     "above them was", oclabel);
    }

    // -- Which weapon does the order fire? --
    // For every commander of the game:
    // A. the weapon with OverChargeWeapon has fired. It fires by an order only.
    // B. no weapon without damage has made a projectile: url0001 has a dummy as its first
    // weapon. The log says how many such weapons there are.
    // C. the target has lost health. The damage is put on the projectile by the script, so a
    // shot that C++ made by itself would do none.
    if (oc_units.empty()) {
        spdlog::error("[FAIL] overcharge: the order probe found NO COMMAND unit "
                      "with an OverChargeWeapon, yet the chain above ran on "
                      "'{}' — the two searches disagree, so this measured "
                      "nothing", acu);
        failures++;
    }

    int order_units = 0, order_fired = 0, order_hurt = 0;
    int zero_damage_weapons = 0, zero_damage_fired = 0;
    osc::f32 next_site_z = 60.0f;
    for (std::size_t i = 0; i < oc_units.size(); ++i) {
        const std::string& id = oc_units[i];
        const auto* terrain = sim_state->terrain();
        osc::f32 ux = 0, uz = 0;
        for (osc::f32 z = next_site_z; ux == 0 && terrain &&
                                       z < static_cast<osc::f32>(terrain->map_height()) - 60.0f; z += 20.0f)
            for (osc::f32 x = 60; ux == 0 && x < static_cast<osc::f32>(terrain->map_width()) - 60.0f; x += 10.0f) {
                bool good = true;
                for (int k = -3; good && k <= 6; ++k) {
                    const osc::f32 h = terrain->get_terrain_height(x + 3.0f * static_cast<osc::f32>(k), z);
                    good = h > terrain->water_elevation() + 1.0f &&
                           std::fabs(h - terrain->get_terrain_height(x, z)) < 2.0f;
                }
                if (good) { ux = x; uz = z; }
            }
        if (ux == 0) {
            spdlog::error("[FAIL] overcharge {}: no dry site", id);
            failures++;
            continue;
        }
        next_site_z = uz + 70.0f;
        // With energy in store, which FAF's CanOvercharge needs.
        const auto shooter =
            ask(gL, script::gate_put_unit, "__osc_ocu", id, 1, ux, uz, 1e6).logged("overcharge").id();
        if (!shooter ||
            !ask(gL, script::gate_put_unit, "__osc_oct", "uel0201", 2, ux + 12.0f, uz).logged("overcharge").id()) {
            spdlog::error("[FAIL] overcharge {}: could not stage the order "
                          "probe", id);
            failures++;
            continue;
        }
        for (int t = 0; t < 20; ++t) sim_state->tick();
        // All other weapons are off, or the main gun would do the damage.
        if (!sim_lua_state->do_string(R"(
            local bp = __osc_ocu:GetBlueprint()
            for _, w in bp.Weapon do
                if w.Label and not w.OverChargeWeapon then
                    __osc_ocu:SetWeaponEnabledByLabel(w.Label, false)
                end
            end
            return true
        )")) {
            spdlog::error("[FAIL] overcharge {}: could not silence the other "
                          "weapons — the damage figure would not be "
                          "attributable", id);
            failures++;
            lua_settop(gL, 0);
            continue;
        }
        lua_settop(gL, 0);
        for (int t = 0; t < 10; ++t) sim_state->tick();
        if (!sim_lua_state->do_string(
                "IssueOverCharge({__osc_ocu}, __osc_oct) return true")) {
            spdlog::error("[FAIL] overcharge {}: IssueOverCharge raised", id);
            failures++;
            lua_settop(gL, 0);
            continue;
        }
        lua_settop(gL, 0);
        for (int t = 0; t < 120; ++t) sim_state->tick();
        // The projectile has to carry the weapon's damage.
        const std::string hurt = str(
            "if __osc_oct:BeenDestroyed() then return 'killed' end\n"
            "return tostring(math.floor(__osc_oct:GetMaxHealth() - "
            "__osc_oct:GetHealth()))");

        // From the weapons themselves, and of the unit with the order: another one of its kind
        // still stands there from the steps above.
        int oc_shots = 0, zd_weapons = 0, zd_shots = 0;
        std::string zd_names;
        const auto* unit = sim_state->entity_registry().find(shooter);
        const bool found = unit && unit->is_unit() && !unit->destroyed();
        if (found) {
            for (const auto& w : static_cast<const osc::sim::Unit*>(unit)->weapons()) {
                if (w->overcharge_weapon)
                    oc_shots += static_cast<int>(w->shots_fired);
                if (w->damage <= 0) {
                    ++zd_weapons;
                    zd_shots += static_cast<int>(w->shots_fired);
                    if (w->shots_fired > 0) {
                        zd_names += w->label;
                        zd_names += "(";
                        zd_names += std::to_string(w->shots_fired);
                        zd_names += ") ";
                    }
                }
            }
        }
        if (!found) {
            spdlog::error("[FAIL] overcharge {}: the order probe's unit was not "
                          "in the registry after the order — it measured "
                          "nothing", id);
            failures++;
            continue;
        }
        ++order_units;
        zero_damage_weapons += zd_weapons;
        spdlog::info("[overcharge] order {}: ocWeaponShots={} "
                     "zeroDamageWeapons={} zeroDamageShots={} targetHpLost={}",
                     id, oc_shots, zd_weapons, zd_shots, hurt);
        const bool hurt_ok = hurt == "killed" ||
                             (!hurt.empty() && hurt != "0" &&
                              hurt.find_first_not_of("0123456789") ==
                                  std::string::npos);
        if (hurt_ok) ++order_hurt;
        else {
            spdlog::error("[FAIL] overcharge {}: the overcharge shot took '{}' "
                          "health off its target with every other weapon "
                          "silenced. A projectile spawned from C++ carries no "
                          "DamageData and deals nothing", id, hurt);
            failures++;
        }
        if (oc_shots > 0) ++order_fired;
        else {
            spdlog::error("[FAIL] overcharge {}: IssueOverCharge fired the "
                          "OverChargeWeapon 0 times. The order is reaching some "
                          "other weapon (or none)", id);
            failures++;
        }
        if (zd_shots > 0) {
            zero_damage_fired += zd_shots;
            spdlog::error("[FAIL] overcharge {}: a Damage<=0 weapon fired {} "
                          "projectile(s) [{}]. Weapon::update refuses "
                          "Damage<=0, so this can only be C++ calling "
                          "spawn_projectile behind that gate",
                          id, zd_shots, zd_names);
            failures++;
        }
    }
    spdlog::info("[overcharge] ORDER: {} of {} COMMAND units fired their "
                 "OverChargeWeapon, {} of {} hurt the target; {} shots from {} "
                 "Damage<=0 weapons",
                 order_fired, order_units, order_hurt, order_units,
                 zero_damage_fired, zero_damage_weapons);

    if (failures == 0) {
        spdlog::info("[PASS] overcharge {}: the shipped weapon script class is "
                     "attached and the overcharge chain runs end to end on our "
                     "bindings (corpus OverchargeWeapon: {}); the order fires "
                     "the OverChargeWeapon on {} of {} COMMAND units, hurts the "
                     "target on {} of {}, and no Damage<=0 weapon fired ({} "
                     "such weapons)",
                     acu, corpus_oc, order_fired, order_units, order_hurt,
                     order_units, zero_damage_weapons);
    }
    return failures;
}

} // namespace osc::diagnostics
