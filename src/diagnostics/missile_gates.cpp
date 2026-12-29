/// Missiles from silos, and the defence against them: `--silo-fire-test`, `--tmd-test`.

#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"
#include "diagnostics/tmd_observation.hpp"

#include "boot_context.hpp"
#include "core/math_types.hpp"
#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "map/terrain.hpp"
#include "sim/projectile.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"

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
#include <utility>
#include <vector>

namespace osc::diagnostics {

/// Orders for nuclear and tactical missiles, for every blueprint with RULEUCC_Nuke or
/// RULEUCC_Tactical:
/// A. the weapon for that order fires; it is not always the first;
/// B. no other weapon of the launcher does;
/// C. the magazine goes down by exactly one. The script takes it, so the engine must not;
/// D. the missile carries the weapon's DamageData, which only the script's
/// CreateProjectileForWeapon gives it, and a nuke its rings;
/// E. at least one shot does damage. Of all of them together: whether a missile arrives is
/// another matter;
/// F. it leaves its launcher;
/// G. at long range every nuke arrives and does its full damage.
int run_silo_fire_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] silo-fire: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    auto* terrain = sim_state->terrain();
    int failures = 0;

    auto str = [&](const char* q) {
        auto r = sim_lua_state->do_string(q);
        if (!r) spdlog::error("[silo-fire] probe raised: {}", r.error().message);
        std::string v = (r && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "";
        lua_settop(gL, 0);
        return v;
    };
    auto num = [&](const char* q) {
        auto r = sim_lua_state->do_string(q);
        if (!r) spdlog::error("[silo-fire] probe raised: {}", r.error().message);
        const double v = (r && lua_isnumber(gL, -1)) ? lua_tonumber(gL, -1) : -1.0;
        lua_settop(gL, 0);
        return v;
    };

    // -- Which units --
    // By General.CommandCaps, which the interface asks as well.
    const Answer silos = ask(gL, script::gate_silo_census).logged("silo-fire");

    struct Rec {
        std::string id, order, label;
        int widx = -1;
        double damage = 0;
        int nweapons = 0;
        bool afloat = false; // a ship or a submarine
        double min_range = 0;
    };
    std::vector<Rec> recs;
    for (const std::string& row : pieces(silos.text(), ';')) {
        std::vector<std::string> f;
        for (std::size_t q = 0; q <= row.size();) {
            const std::size_t bar = row.find('|', q);
            if (bar == std::string::npos) { f.push_back(row.substr(q)); break; }
            f.push_back(row.substr(q, bar - q));
            q = bar + 1;
        }
        if (f.size() < 6) continue;
        Rec r;
        r.id = f[0];
        r.order = f[1];
        r.widx = std::atoi(f[2].c_str());
        r.label = f[3];
        r.damage = std::atof(f[4].c_str());
        r.nweapons = std::atoi(f[5].c_str());
        const auto motion = str(("return __blueprints['" + r.id + "'].Physics.MotionType or ''").c_str());
        r.afloat = motion == "RULEUMT_Water" || motion == "RULEUMT_SurfacingSub";
        r.min_range = std::max(0.0, num(("return __blueprints['" + r.id + "'].Weapon[" +
                                         std::to_string(r.widx + 1) + "].MinRadius or 0").c_str()));
        recs.push_back(r);
    }
    if (recs.empty()) {
        spdlog::error("[FAIL] silo-fire: NO blueprint in this corpus declares "
                      "RULEUCC_Nuke or RULEUCC_Tactical — the census measured "
                      "nothing, so every assertion below would be vacuous");
        return 1;
    }

    int census_offset = 0, census_missing = 0;
    for (const auto& r : recs) {
        if (r.widx < 0) ++census_missing;
        else if (r.widx != 0) ++census_offset;
        spdlog::info("[silo-fire] census {} order={} countedWeaponIndex={} "
                     "label={} damage={:.0f} weapons={}",
                     r.id, r.order, r.widx, r.label, r.damage, r.nweapons);
    }
    spdlog::info("[silo-fire] CENSUS: {} order-capable blueprints; {} carry "
                 "their counted weapon at an index OTHER than 0 (where "
                 "weapons_[0] is the wrong weapon by construction); {} declare "
                 "the order with no CountedProjectile weapon of that flavour "
                 "at all",
                 recs.size(), census_offset, census_missing);

    // In ogrids. OSC_SILO_RANGE sets another one, for the test at long range.
    osc::f32 target_range = 30.0f;
    if (const char* rg = std::getenv("OSC_SILO_RANGE")) {
        const double v = std::atof(rg);
        if (v > 5.0) {
            target_range = static_cast<osc::f32>(v);
            spdlog::warn("[silo-fire] OSC_SILO_RANGE={} — terminal geometry, "
                         "not the gate's own 30 ogrids", target_range);
        }
    }
    const bool terminal_geometry = target_range >= 100.0f;
    // Only nukes at long range. OSC_SILO_TACTICAL=1 takes the tactical ones as well.
    const bool stage_tactical_at_terminal =
        std::getenv("OSC_SILO_TACTICAL") != nullptr;

    // -- A place for each --
    // Further apart than a nuke reaches. The targets need a place too, because nothing is
    // cleared away: a launcher must not stand where an earlier target does.
    constexpr osc::f32 kSepLauncher = 150.0f;
    constexpr osc::f32 kSepTarget = 50.0f;
    // At long range another launcher may stand near a target, so the widest ring of all counts.
    const osc::f32 sep_blast = terminal_geometry ? 120.0f : kSepTarget;
    std::vector<std::pair<osc::f32, osc::f32>> claimed_launchers;
    std::vector<std::pair<osc::f32, osc::f32>> claimed_targets;
    // A ship launches from the sea: on land it would lie on the slope, and a missile leaves
    // along its launcher's own upright. If the target is too near it backs off first and needs
    // the water for it.
    auto launch_spot = [&](bool afloat, osc::f32 min_range, osc::f32& ox, osc::f32& oz, osc::f32& reach) {
        const osc::f32 back_off = std::max(0.0f, min_range * 1.1f - target_range);
        constexpr osc::f32 kSpan = 35.0f;
        auto clear_of = [&](const std::vector<std::pair<osc::f32, osc::f32>>& pts,
                            osc::f32 x, osc::f32 z, osc::f32 sep) {
            for (const auto& s : pts) {
                const osc::f32 dx = s.first - x, dz = s.second - z;
                if (std::sqrt(dx * dx + dz * dz) < sep) return false;
            }
            return true;
        };
        auto dry = [&](osc::f32 x, osc::f32 z) {
            if (x < 60 || z < 60 ||
                x > static_cast<osc::f32>(terrain->map_width()) - 60 ||
                z > static_cast<osc::f32>(terrain->map_height()) - 60)
                return false;
            for (osc::f32 d = -kSpan; d <= kSpan; d += kSpan)
                if (terrain->get_terrain_height(x + d, z) <=
                        terrain->water_elevation() + 0.5f ||
                    terrain->get_terrain_height(x, z + d) <=
                        terrain->water_elevation() + 0.5f) return false;
            return true;
        };
        auto deep = [&](osc::f32 x, osc::f32 z) {
            constexpr osc::f32 kHull = 12.0f, kDepth = 5.0f;
            for (osc::f32 dz = -kHull; dz <= kHull; dz += kHull)
                for (osc::f32 dx = -kHull; dx <= kHull; dx += kHull)
                    if (terrain->get_terrain_height(x + dx, z + dz) >
                        terrain->water_elevation() - kDepth) return false;
            return true;
        };
        auto spot_ok = [&](osc::f32 x, osc::f32 z, bool is_launcher) {
            // Land for the launcher, or deep water if it swims. The target only has to be on
            // the map and clear of others; if there is no room on the one side it stands on the
            // other.
            if (is_launcher && !(afloat ? deep(x, z) : dry(x, z))) return false;
            if (x < 8 || x > static_cast<osc::f32>(terrain->map_width()) - 8) return false;
            if (!clear_of(claimed_launchers, x, z,
                          is_launcher ? kSepLauncher : sep_blast)) return false;
            if (!clear_of(claimed_targets, x, z,
                          is_launcher ? sep_blast : kSepTarget)) return false;
            return true;
        };
        for (osc::f32 z = 60; z < static_cast<osc::f32>(terrain->map_height()) - 60; z += 10)
            for (osc::f32 x = 60; x < static_cast<osc::f32>(terrain->map_width()) - 60; x += 10) {
                if (!spot_ok(x, z, true)) continue;
                const auto room = [&](osc::f32 away) {
                    for (osc::f32 d = 0; afloat && d <= back_off; d += 10)
                        if (x + away * d < 20 || !deep(x + away * d, z)) return false;
                    return true;
                };
                if (room(-1) && spot_ok(x + target_range, z, false)) reach = target_range;
                else if (room(1) && spot_ok(x - target_range, z, false)) reach = -target_range;
                else continue;
                ox = x; oz = z;
                claimed_launchers.emplace_back(x, z);
                claimed_targets.emplace_back(x + reach, z);
                return true;
            }
        return false;
    };

    // At 30 ogrids a nuke circles above its target, so at 100 and more (OSC_SILO_RANGE) this
    // tests nukes only, each by itself (G): it has come down, and the target has lost at least
    // the damage of the inner ring.

    int staged = 0, fired_right = 0, ammo_ok = 0;
    int dmg_population = 0, dmg_ok = 0;
    int nuke_population = 0, nuke_ok = 0;
    int launch_population = 0, launch_ok = 0, launch_inflight = 0;
    int dd_population = 0, dd_ok = 0;
    int ring_population = 0, ring_ok = 0;
    int terminal_population = 0, terminal_ok = 0;
    int eligible = 0;
    for (const auto& r : recs) {
        const bool nuke = (r.order == "nuke");
        if (terminal_geometry && !nuke && !stage_tactical_at_terminal)
            continue; // terminal lanes: nukes only
        ++eligible;
        if (r.widx < 0) {
            spdlog::error("[FAIL] silo-fire {}: declares {} but has no "
                          "CountedProjectile weapon of that flavour — the order "
                          "can never do anything", r.id, r.order);
            failures++;
            continue;
        }
        osc::f32 cx = 0, cz = 0, reach = target_range;
        if (!launch_spot(r.afloat, static_cast<osc::f32>(r.min_range), cx, cz, reach)) {
            spdlog::error("[FAIL] silo-fire {}: no {} site left", r.id, r.afloat ? "deep" : "dry");
            failures++;
            continue;
        }
        if (std::getenv("OSC_SILO_PROFILE")) {
            std::string prof;
            for (osc::f32 d = 0; d <= 32.0f; d += 2.0f) {
                char pb[32];
                std::snprintf(pb, sizeof pb, "%.0f:%.2f ", static_cast<double>(d),
                              static_cast<double>(
                                  terrain->get_surface_height(cx + d, cz)));
                prof += pb;
            }
            spdlog::info("[silo-fire] terrain profile {} from ({:.0f},{:.0f}): {}",
                         r.id, cx, cz, prof);
        }
        const Answer silo = ask(gL, script::gate_put_silo, r.id, nuke, r.label, cx, cz, reach).logged("silo-fire");
        if (!silo.id()) {
            spdlog::error("[FAIL] silo-fire {}: could not stage ({})", r.id,
                          silo ? silo.text() : "probe raised");
            failures++;
            continue;
        }
        const osc::u32 uid = silo.id();

        // And kept off at every tick, because a weapon that has begun goes on by itself. Not by
        // holding fire: FAF's script waits for that also with missiles.
        auto hush = [&]() {
            auto* e = sim_state->entity_registry().find(uid);
            if (!e || !e->is_unit()) return;
            auto& u = static_cast<osc::sim::Unit&>(*e);
            for (osc::i32 i = 0; i < u.weapon_count(); ++i)
                if (i != r.widx && u.get_weapon(i))
                    u.get_weapon(i)->enabled = false;
        };
        for (int t = 0; t < 30; ++t) { hush(); sim_state->tick(); }

        // What was before the order does not count.
        auto* pre_ent = sim_state->entity_registry().find(uid);
        std::vector<osc::u32> shots_before;
        if (pre_ent && pre_ent->is_unit()) {
            auto& pu = static_cast<osc::sim::Unit&>(*pre_ent);
            for (osc::i32 i = 0; i < pu.weapon_count(); ++i)
                shots_before.push_back(pu.get_weapon(i)
                                           ? pu.get_weapon(i)->shots_fired : 0);
        }
        sim_lua_state->do_string(
            "if __osc_t:BeenDestroyed() then return false end\n"
            "__osc_t:SetMaxHealth(400000) __osc_t:SetHealth(__osc_t, 400000)\n"
            "__osc_u:SetHealth(__osc_u, __osc_u:GetMaxHealth())\n"
            "return true");
        lua_settop(gL, 0);

        const double ammo_before = num(nuke
            ? "return __osc_u:GetNukeSiloAmmoCount()"
            : "return __osc_u:GetTacticalSiloAmmoCount()");

        if (!sim_lua_state->do_string(
                nuke ? "IssueNuke({__osc_u}, {__osc_tx, "
                       "GetSurfaceHeight(__osc_tx, __osc_tz), __osc_tz}) "
                       "return true"
                     : "IssueTactical({__osc_u}, __osc_t) return true")) {
            spdlog::error("[FAIL] silo-fire {}: Issue{} raised", r.id,
                          nuke ? "Nuke" : "Tactical");
            failures++;
            lua_settop(gL, 0);
            continue;
        }
        lua_settop(gL, 0);
        ++staged;

        // A nuke takes its time to unpack and climb. It ends as soon as it is over, and the log
        // says how long it took.
        const int max_ticks = nuke ? 1800 : 600;
        int used = 0;
        double hp_lost = 0;
        bool killed = false;
        // What the missile carries. The damage is put on it by the script (PassDamageData), so
        // this shows for every launcher whether the script made it, whether or not it arrives.
        // A nuke has the damage of its rings instead.
        bool proj_seen = false;
        bool proj_has_dd = false;
        double proj_dmg = -1, proj_ring = -1;
        const char* proj_ring_shape = "-";
        // Where it ended. One that is fired flat hits the ground beside its launcher.
        osc::u32 proj_eid = 0;
        std::string proj_impact = "in-flight";
        osc::f32 proj_end_dist = -1;      // from the launcher, XZ
        osc::f32 proj_end_to_target = -1; // from the target, XZ
        osc::f32 proj_max_dist = -1;      // furthest it ever got, 3D
        auto capture_projectile = [&]() {
            if (proj_seen) return;
            sim_state->entity_registry().for_each([&](osc::sim::Entity& e) {
                if (proj_seen || !e.is_projectile() || e.destroyed()) return;
                auto& p = static_cast<osc::sim::Projectile&>(e);
                if (p.launcher_id != uid || p.lua_table_ref() < 0) return;
                proj_seen = true;
                proj_eid = p.entity_id();
                lua_rawgeti(gL, LUA_REGISTRYINDEX, p.lua_table_ref());
                if (lua_istable(gL, -1)) {
                    lua_pushstring(gL, "DamageData");
                    lua_gettable(gL, -2);
                    if (lua_istable(gL, -1)) {
                        proj_has_dd = true;
                        lua_pushstring(gL, "DamageAmount");
                        lua_gettable(gL, -2);
                        if (lua_isnumber(gL, -1)) proj_dmg = lua_tonumber(gL, -1);
                        lua_pop(gL, 1);
                    }
                    lua_pop(gL, 1);
                    // Vanilla has it in `Data`, FAF in `InnerRing`.
                    lua_pushstring(gL, "Data");
                    lua_gettable(gL, -2);
                    if (lua_istable(gL, -1)) {
                        lua_pushstring(gL, "NukeInnerRingDamage");
                        lua_gettable(gL, -2);
                        if (lua_isnumber(gL, -1)) {
                            proj_ring = lua_tonumber(gL, -1);
                            proj_ring_shape = "Data.NukeInnerRingDamage";
                        }
                        lua_pop(gL, 1);
                    }
                    lua_pop(gL, 1);
                    if (proj_ring < 0) {
                        lua_pushstring(gL, "InnerRing");
                        lua_gettable(gL, -2);
                        if (lua_istable(gL, -1)) {
                            lua_pushstring(gL, "Damage");
                            lua_gettable(gL, -2);
                            if (lua_isnumber(gL, -1)) {
                                proj_ring = lua_tonumber(gL, -1);
                                proj_ring_shape = "InnerRing.Damage";
                            }
                            lua_pop(gL, 1);
                        }
                        lua_pop(gL, 1);
                    }
                }
                lua_settop(gL, 0);
            });
        };
        // A missile that has hit is there for one tick more, and only then can it be asked.
        auto watch_projectile = [&]() {
            if (proj_eid == 0) return;
            auto* e = sim_state->entity_registry().find(proj_eid);
            if (!e || !e->is_projectile()) { proj_eid = 0; return; }
            auto& p = static_cast<osc::sim::Projectile&>(*e);
            // How far it has been from its launcher, upwards too.
            {
                const osc::f32 dx = p.position().x - cx;
                const osc::f32 dy = p.position().y -
                                    terrain->get_surface_height(cx, cz);
                const osc::f32 dz = p.position().z - cz;
                const osc::f32 d = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (d > proj_max_dist) proj_max_dist = d;
            }
            if (!p.impact_pending) return;
            proj_impact = osc::sim::impact_type_name(p.pending_type);
            if (std::getenv("OSC_SILO_IMPACT_DEBUG")) {
                auto* te = sim_state->entity_registry().find(p.pending_target_id);
                spdlog::info("[silo-fire] IMPACT-DEBUG {} missile#{} hit "
                             "target#{} bp='{}' launcher#{} at=({:.2f},{:.2f},{:.2f})",
                             r.id, p.entity_id(), p.pending_target_id,
                             te ? te->blueprint_id() : std::string("<gone>"),
                             p.launcher_id, p.pending_position.x,
                             p.pending_position.y, p.pending_position.z);
            }
            const osc::f32 dx = p.pending_position.x - cx;
            const osc::f32 dz = p.pending_position.z - cz;
            proj_end_dist = std::sqrt(dx * dx + dz * dz);
            const osc::f32 tx = p.pending_position.x - (cx + reach);
            const osc::f32 tz = p.pending_position.z - cz;
            proj_end_to_target = std::sqrt(tx * tx + tz * tz);
            proj_eid = 0; // first impact wins, as in retail
        };
        while (used < max_ticks) {
            for (int t = 0; t < 10; ++t) {
                hush();
                sim_state->tick();
                // At every tick, because a short flight may be over within ten.
                capture_projectile();
                watch_projectile();
            }
            used += 10;
            const double h = num("if __osc_t:BeenDestroyed() then return -1 end\n"
                                 "return __osc_t:GetHealth()");
            if (h < 0) { killed = true; hp_lost = 400000; break; }
            if (terminal_geometry) {
                // A ring takes several ticks, so it is the most that counts.
                if (400000 - h > hp_lost) hp_lost = 400000 - h;
                if (proj_ring > 0 && hp_lost >= proj_ring) break;
            } else if (nuke) {
                // The most, here as well.
                if (400000 - h > hp_lost) hp_lost = 400000 - h;
                if (killed || (proj_ring > 0 && hp_lost >= proj_ring)) break;
            } else if (h < 400000 - 0.5) { hp_lost = 400000 - h; break; }
        }

        // From the weapons themselves.
        int wanted_shots = 0, other_shots = 0;
        std::string other_names;
        bool found = false;
        auto* ent = sim_state->entity_registry().find(uid);
        if (ent && ent->is_unit()) {
            auto& u = static_cast<osc::sim::Unit&>(*ent);
            found = true;
            for (osc::i32 i = 0; i < u.weapon_count(); ++i) {
                const auto* w = u.get_weapon(i);
                if (!w) continue;
                const osc::u32 base =
                    (static_cast<std::size_t>(i) < shots_before.size())
                        ? shots_before[static_cast<std::size_t>(i)] : 0u;
                const int fired = static_cast<int>(w->shots_fired) -
                                  static_cast<int>(base);
                if (i == r.widx) {
                    wanted_shots += fired;
                } else if (fired > 0) {
                    other_shots += fired;
                    other_names += w->label;
                    other_names += "(";
                    other_names += std::to_string(fired);
                    other_names += ") ";
                }
            }
        }
        if (!found) {
            spdlog::error("[FAIL] silo-fire {}: the launcher was not in the "
                          "registry after the order — it measured nothing "
                          "(impact={}@{:.1f}ogrids-from-tube/{:.1f}-from-target "
                          "flewMax={:.1f} targetHpLost={} ticks={})",
                          r.id, proj_impact, proj_end_dist, proj_end_to_target,
                          proj_max_dist, hp_lost, used);
            failures++;
            continue;
        }
        const double ammo_after = num(nuke
            ? "return __osc_u:GetNukeSiloAmmoCount()"
            : "return __osc_u:GetTacticalSiloAmmoCount()");

        spdlog::info("[silo-fire] {} order={} weapon='{}'[{}] shots={} "
                     "otherShots={} [{}] ammo {:.0f}->{:.0f} projDamageData={} "
                     "projDamageAmount={:.0f} projNukeInnerRing={:.0f}({}) "
                     "impact={}@{:.1f}ogrids-from-tube/{:.1f}-from-target "
                     "flewMax={:.1f} targetHpLost={}{} ticks={}",
                     r.id, r.order, r.label, r.widx, wanted_shots, other_shots,
                     other_names.empty() ? "-" : other_names, ammo_before,
                     ammo_after, proj_seen ? (proj_has_dd ? "yes" : "MISSING")
                                           : "no-projectile",
                     proj_dmg, proj_ring, proj_ring_shape, proj_impact,
                     proj_end_dist, proj_end_to_target, proj_max_dist, hp_lost,
                     killed ? " (KILLED)" : "", used);

        if (wanted_shots > 0) ++fired_right;
        else {
            spdlog::error("[FAIL] silo-fire {}: Issue{} fired weapon '{}' "
                          "(index {}) 0 times. The order reached some other "
                          "weapon, or none",
                          r.id, nuke ? "Nuke" : "Tactical", r.label, r.widx);
            failures++;
        }
        // B. Nothing else has fired.
        if (other_shots > 0) {
            spdlog::error("[FAIL] silo-fire {}: {} shot(s) came out of a weapon "
                          "the order was NOT for [{}]. weapons_[0] is a "
                          "positional guess and this blueprint is one of the "
                          "ones it gets wrong",
                          r.id, other_shots, other_names);
            failures++;
        }
        // C. One missile less.
        const double debited = ammo_before - ammo_after;
        if (debited == 1.0) ++ammo_ok;
        else {
            spdlog::error("[FAIL] silo-fire {}: the magazine went {:.0f} -> "
                          "{:.0f} ({:.0f} debited, expected 1). 0 means nothing "
                          "fired; 2 means C++ debited it as well as the shipped "
                          "RackSalvoFiringState",
                          r.id, ammo_before, ammo_after, debited);
            failures++;
        }
        // D. For every launcher.
        if (!proj_seen) {
            spdlog::error("[FAIL] silo-fire {}: the order produced no "
                          "projectile at all in {} ticks, yet the weapon's shot "
                          "counter moved by {} — the two disagree, so this "
                          "measured nothing", r.id, used, wanted_shots);
            failures++;
        } else {
            ++dd_population;
            if (!proj_has_dd) {
                spdlog::error("[FAIL] silo-fire {}: the missile has no "
                              "DamageData TABLE at all — not even the empty one "
                              "Projectile:OnCreate always builds, so the "
                              "projectile's own script never ran", r.id);
                failures++;
            } else if (proj_dmg < 0) {
                // By DamageAmount: every projectile has an empty DamageData.
                spdlog::error("[FAIL] silo-fire {}: the missile's DamageData is "
                              "the EMPTY table Projectile:OnCreate installs — "
                              "no DamageAmount at all, against a weapon '{}' "
                              "that states Damage={:.0f}. Only "
                              "CreateProjectileForWeapon's PassDamageData ever "
                              "writes that field, and a projectile spawned from "
                              "C++ never goes through it, so the shot deals "
                              "nothing wherever it lands",
                              r.id, r.label, r.damage);
                failures++;
            } else if (std::abs(proj_dmg - r.damage) > 0.5) {
                spdlog::error("[FAIL] silo-fire {}: the missile's "
                              "DamageData.DamageAmount is {:.0f} but weapon "
                              "'{}' states Damage={:.0f} — the table came from "
                              "somewhere other than this weapon's "
                              "GetDamageTable",
                              r.id, proj_dmg, r.label, r.damage);
                failures++;
            } else {
                ++dd_ok;
            }
            // A nuke by its ring.
            if (nuke) {
                ++ring_population;
                if (proj_ring > 0) ++ring_ok;
                else {
                    spdlog::error("[FAIL] silo-fire {}: the nuke carries its "
                                  "ring payload in NEITHER shipped shape — no "
                                  "`Data.NukeInnerRingDamage` (vanilla) and no "
                                  "`InnerRing.Damage` (FAF). A nuke's yield is "
                                  "that payload, not the weapon's Damage (which "
                                  "is 0), so without it the warhead is inert", r.id);
                    failures++;
                }
            }
        }
        // E. Of all that carry damage; a nuke's is in its rings.
        if (r.damage > 0 || nuke) {
            ++dmg_population;
            if (hp_lost > 0) ++dmg_ok;
        }
        // Each nuke has to do the damage of its inner ring. Not so the tactical missiles, which
        // may hit rising ground.
        if (nuke) {
            ++nuke_population;
            const bool yield_landed =
                proj_ring > 0 && (killed || hp_lost >= proj_ring);
            if (yield_landed) {
                ++nuke_ok;
            } else {
                spdlog::error("[FAIL] silo-fire {}: the nuke's target lost "
                              "{:.0f} — far below the {:.0f} inner-ring yield "
                              "the warhead carried (proj ring {}). The ring "
                              "is the nuke's whole payload — its authored "
                              "Damage is 0 — so a fizzled ring reads exactly "
                              "like this",
                              r.id, hp_lost, proj_ring,
                              proj_ring_shape);
                failures++;
            }
        }

        // F. It has been more than eight ogrids from its launcher, which is the size of the
        // building. By the furthest it has been: one that is fired flat ends at once, and one
        // that does not move stays at 0.
        ++launch_population;
        if (proj_max_dist < 8.0f) {
            spdlog::error("[FAIL] silo-fire {}: the missile never got further "
                          "than {:.2f} ogrids from its own launcher (it ended "
                          "{} at {:.2f}) — either it was fired FLAT at the "
                          "target instead of UP out of the tube and clipped the "
                          "ground, or it never left the tube at all. Retail "
                          "takes the launch direction from the muzzle bone's "
                          "world orientation and accelerates along it",
                          r.id, proj_max_dist, proj_impact, proj_end_dist);
            failures++;
        } else {
            ++launch_ok;
        }
        if (proj_end_dist < 0) ++launch_inflight;

        // G. It has come down and done its full damage.
        if (terminal_geometry) {
            ++terminal_population;
            bool g_ok = true;
            if (proj_impact == "in-flight") {
                spdlog::error("[FAIL] silo-fire {}: at {} ogrids the warhead "
                              "was STILL IN FLIGHT after {} ticks (flewMax "
                              "{:.1f}) — it never impacted anything. Its bp "
                              "declares CollideEntity/CollideSurface = false "
                              "and the shipped MovementThread's "
                              "SetCollision(true) is the only thing that turns "
                              "them on; a SetCollision that does not overwrite "
                              "the two collide gates looks like this",
                              r.id, target_range, used, proj_max_dist);
                g_ok = false;
            }
            if (!killed && hp_lost < proj_ring) {
                spdlog::error("[FAIL] silo-fire {}: the target lost {:.0f} — "
                              "BELOW the {:.0f} inner-ring payload the warhead "
                              "carries. The yield, not first blood: a ring "
                              "that dies mid-sequence (the vanilla xsb2401 "
                              "effect controller suiciding on its own "
                              "first-tick DamageArea because area damage "
                              "reached a projectile with no collision "
                              "volume) reads exactly like this",
                              r.id, hp_lost, proj_ring);
                g_ok = false;
            }
            if (g_ok) ++terminal_ok;
            else ++failures;
        }
    }

    spdlog::info("[silo-fire] ORDER: {} of {} launchers staged; {} fired the "
                 "right weapon; {} debited exactly one missile; {} of {} "
                 "missiles carry the weapon's DamageData; {} of {} nukes carry "
                 "the ring payload; {} of {} missiles flew clear of their own "
                 "launcher ({} still in flight at the end of the window); {} of "
                 "{} damage-carrying shots reached their target; {} of {} "
                 "nukes landed their inner-ring yield{}",
                 staged, eligible, fired_right, ammo_ok, dd_ok, dd_population,
                 ring_ok, ring_population, launch_ok, launch_population,
                 launch_inflight, dmg_ok, dmg_population, nuke_ok,
                 nuke_population,
                 terminal_geometry
                     ? fmt::format("; {} of {} nukes IMPACTED and landed their "
                                   "full inner-ring yield",
                                   terminal_ok, terminal_population)
                     : std::string{});
    if (staged == 0) {
        spdlog::error("[FAIL] silo-fire: no launcher was staged at all — the "
                      "run measured nothing");
        failures++;
    }
    if (dd_population == 0) {
        spdlog::error("[FAIL] silo-fire: NOT ONE order produced a projectile, "
                      "so the DamageData assertion measured nothing");
        failures++;
    }
    if (ring_population == 0) {
        spdlog::error("[FAIL] silo-fire: no NUKE order was exercised, so the "
                      "ring-payload assertion measured nothing. Both shipped "
                      "corpora declare nine RULEUCC_Nuke blueprints; a zero "
                      "here means the census read the wrong field");
        failures++;
    }
    // At least one has done damage, and every launcher that was tested has a weapon with
    // damage.
    if (dmg_population == 0) {
        spdlog::error("[FAIL] silo-fire: NOT ONE staged launcher carried a "
                      "damage payload ({} staged), so the end-to-end damage "
                      "assertion measured nothing",
                      staged);
        failures++;
    }
    if (dmg_population != staged) {
        spdlog::error("[FAIL] silo-fire: the damage population ({}) is not "
                      "the whole staged population ({}) — a launcher was "
                      "silently excluded from the end-to-end assertion. "
                      "Every staged launcher "
                      "carries either a weapon Damage or a nuke ring "
                      "payload, so this count must match",
                      dmg_population, staged);
        failures++;
    }
    if (dmg_population > 0 && dmg_ok == 0) {
        spdlog::error("[FAIL] silo-fire: NONE of the {} damage-carrying "
                      "shots took health off its target. Whatever the shells "
                      "carry, nothing is reaching DoDamage",
                      dmg_population);
        failures++;
    }
    if (nuke_population == 0) {
        spdlog::error("[FAIL] silo-fire: NO nuke order was exercised in the "
                      "default lanes, so the per-nuke yield assertion "
                      "measured nothing");
        failures++;
    }
    if (nuke_ok < nuke_population) {
        spdlog::error("[FAIL] silo-fire: only {} of {} nukes landed their "
                      "inner-ring yield on the target. A nuke's authored "
                      "Damage is 0 — the ring is the payload — so only "
                      "the lost health shows whether it works",
                      nuke_ok, nuke_population);
        failures++;
    }
    if (launch_population == 0) {
        spdlog::error("[FAIL] silo-fire: not one missile was watched in flight, "
                      "so the launch-direction assertion measured "
                      "nothing");
        failures++;
    }
    if (terminal_geometry && terminal_population == 0) {
        spdlog::error("[FAIL] silo-fire: terminal geometry staged NO nuke at "
                      "all, so the terminal assertion measured nothing");
        failures++;
    }

    if (failures == 0) {
        spdlog::info("[PASS] silo-fire: {} of {} order-capable blueprints carry "
                     "their counted weapon away from index 0; all {} launchers "
                     "fired the weapon the blueprint names and nothing else, "
                     "each debited exactly one missile, all {} missiles carry "
                     "their weapon's DamageData and all {} nukes the ring "
                     "payload; all {} missiles flew clear of their own "
                     "launcher; "
                     "{} of {} damage-carrying shots completed the "
                     "flight and hurt the target; all {} nukes landed their "
                     "inner-ring yield in full",
                     census_offset, recs.size(), staged, dd_population,
                     ring_population, launch_population, dmg_ok,
                     dmg_population, nuke_ok);
    }
    return failures;
}

/// Defence against missiles. Picking a missile out of the air and shooting at it is the
/// engine's. Stopping it is the scripts': Flare of defaultantiprojectile.lua turns the missile
/// on the interceptor, and the two collide.
int run_tmd_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] tmd: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    int failures = 0;

    const Answer found = ask(gL, script::gate_tmd_census).logged("tmd");
    const std::string tmd_id = found.text(0), tmd2 = found.text(1), mis_id = found.text(2);
    spdlog::info("[tmd-denom] {}", found ? found.text(3) : "?");
    const Answer kinds = ask(gL, script::gate_weapon_target_types);
    spdlog::info("[tmd-denom] {}", kinds ? kinds.text() : "?");
    if (tmd_id.empty() || mis_id.empty()) {
        spdlog::warn("[tmd] corpus has no anti-projectile weapon ({}) or no "
                     "TACTICAL+MISSILE projectile ({}) — SKIPPED, not passed",
                     tmd_id.empty() ? "none" : tmd_id,
                     mis_id.empty() ? "none" : mis_id);
        return 0;
    }

    if (!ask(gL, script::gate_define_send_missile).logged("tmd")) {
        spdlog::error("[FAIL] tmd: cannot install causal observer");
        return 1;
    }

    // Each defender at a place of its own.
    struct Outcome {
        bool acquired = false;
        osc::u32 acquired_id = 0;
        int interceptors = 0;
        int missile_died_tick = -1;
        osc::f32 missile_last_x = 0;
        osc::f32 site_x = 0;
        bool setup_ok = false;
        osc::u64 projectiles_created = 0;
        const char* refusal = "(weapon never ran)";
        bool fired = false;
        std::string lua_state;
        std::string last_state;
        std::vector<int> fire_ticks;
        TmdObservation causal;
        std::string events;
        osc::Vector3 terminal_position{};
        osc::u32 watched_id = 0;
    };

    // `salvo` sends a second missile. A weapon that has to unpack misses its first one, and the
    // scripts do not make up for it. At 8 ogrids a second, a cruise missile's speed. urb4201
    // has a beam and needs two shots; the missile flies straight at it here, and `beam_lead`
    // has one that passes. uab4201 sends an interceptor that the missile has to catch.
    auto run_one = [&](const std::string& defender, osc::f32 cx,
                       osc::f32 cz, int salvo = 1,
                       osc::f32 missile_speed = 8.0f,
                       bool hold_fire = false) -> Outcome {
        Outcome o;
        o.site_x = cx;
        if (!ask(gL, script::gate_put_tmd_pair, defender, cx, cz).logged("tmd") ||
            !ask(gL, script::gate_tmd_send_missile, mis_id, missile_speed).logged("tmd"))
            return o;
        o.setup_ok = true;
        if (hold_fire) {
            o.setup_ok = static_cast<bool>(sim_lua_state->do_string(
                "__osc_d:SetFireState(1)"));
            lua_settop(gL, 0);
            if (!o.setup_ok) return o;
        }
        // How many projectiles were made meanwhile, those of the test included. Only
        // `interceptors` counts the defender's own.
        const auto census_before = osc::lua::projectile_script_census();

        auto& reg = sim_state->entity_registry();
        osc::u32 missile_id = 0;
        for (const osc::u32 eid : reg.ordered_ids()) {
            auto* e = reg.find(eid);
            // The newest of army 2 near this place.
            if (e && e->is_projectile() && e->army() == 1 &&
                std::abs(e->position().x - (cx - 40.0f)) < 8.0f)
                missile_id = eid;
        }

        // At every tick. 300 are enough for both to arrive; that they do is shown with a
        // defender that holds its fire.
        for (int i = 0; i < 300; i++) {
            sim_state->tick();
            // The second, when the weapon has unpacked and reloaded.
            if (salvo > 1 && i == 60) {
                ask(gL, script::gate_tmd_send_missile, mis_id, missile_speed).logged("tmd");
                auto& r2 = sim_state->entity_registry();
                for (const osc::u32 eid : r2.ordered_ids()) {
                    auto* e = r2.find(eid);
                    if (e && e->is_projectile() && e->army() == 1 &&
                        std::abs(e->position().x - (cx - 40.0f)) < 8.0f) {
                        missile_id = eid;          // now watch THIS one
                        o.missile_died_tick = -1;  // and re-arm the verdict
                        o.missile_last_x = 0;
                        o.causal = {};
                    }
                }
            }
            // The state of the weapon's script at every tick; only changes are logged.
            {
                const std::string now = ask(gL, script::gate_weapon_state).text();
                if (now != o.last_state) {
                    o.lua_state += "t" + std::to_string(i) + ":" + now + " ";
                    o.last_state = now;
                }
            }
            if (missile_id && o.missile_died_tick < 0) {
                auto* m = reg.find(missile_id);
                if (!m || m->destroyed()) o.missile_died_tick = i;
                else {
                    o.missile_last_x = m->position().x;
                    o.terminal_position = m->position();
                    auto* p = static_cast<osc::sim::Projectile*>(m);
                    if (p->impact_pending && sim_state->tick_count() >= p->last_tick &&
                        (p->pending_type == osc::sim::ImpactType::Air ||
                         p->pending_type == osc::sim::ImpactType::Underwater))
                        o.causal.terminal = TmdTerminal::Expiry;
                }
            }
            for (const osc::u32 eid : reg.ordered_ids()) {
                auto* e = reg.find(eid);
                if (!e || !e->is_unit() || e->army() != 0) continue;
                if (std::abs(e->position().x - cx) > 8.0f) continue;  // this site
                auto* u = static_cast<osc::sim::Unit*>(e);
                for (const auto& w : u->weapons()) {
                    if (!w || w->target_kind !=
                                  osc::sim::Weapon::TargetKind::Projectile)
                        continue;
                    // Why it did not shoot: the last reason.
                    o.refusal = osc::sim::Weapon::refusal_name(w->last_refusal);
                    if (w->last_refusal == osc::sim::Weapon::FireRefusal::Fired) {
                        o.fired = true;
                        if (o.fire_ticks.size() < 6)
                            o.fire_ticks.push_back(i);
                    }
                    if (w->target_entity_id == 0) continue;
                    auto* t = reg.find(w->target_entity_id);
                    if (t && t->is_projectile()) {
                        o.acquired = true;
                        o.acquired_id = w->target_entity_id;
                    }
                }
            }
            int n = 0;
            for (const osc::u32 eid : reg.ordered_ids()) {
                auto* e = reg.find(eid);
                if (e && e->is_projectile() && e->army() == 0 &&
                    std::abs(e->position().x - cx) < 45.0f)
                    n++;
            }
            if (n > o.interceptors) o.interceptors = n;
        }
        const auto census_after = osc::lua::projectile_script_census();
        o.projectiles_created = census_after.attached - census_before.attached;
        o.watched_id = missile_id;
        o.causal.destroyed = o.missile_died_tick >= 0;
        if (!sim_lua_state->do_string("return __osc_tmd_obs")) {
            o.setup_ok = false;
        } else {
            const int obs = lua_gettop(gL);
            auto number = [&](const char* k) {
                lua_pushstring(gL, k);
                lua_gettable(gL, obs);
                const double n = lua_tonumber(gL, -1);
                lua_pop(gL, 1);
                return n;
            };
            auto boolean = [&](const char* k) {
                lua_pushstring(gL, k);
                lua_gettable(gL, obs);
                const bool b = lua_toboolean(gL, -1);
                lua_pop(gL, 1);
                return b;
            };
            auto string = [&](const char* k) {
                lua_pushstring(gL, k);
                lua_gettable(gL, obs);
                const std::string s = lua_isstring(gL, -1) ? lua_tostring(gL, -1) : "";
                lua_pop(gL, 1);
                return s;
            };
            o.events = string("events");
            o.causal.defender_damage = number("damage");
            o.causal.redirected_by_defender = boolean("friendlyRedirect");
            o.causal.lifetime_shortened_after_redirect = boolean("shortened");
            const auto impact = string("impact");
            if (boolean("defenderImpact"))
                o.causal.terminal = TmdTerminal::DefenderImpact;
            else if (number("killer") > 0 && number("killerArmy") == 1)
                o.causal.terminal = TmdTerminal::Interception;
            else if ((impact == "Projectile" || impact == "ProjectileUnderwater") &&
                     number("impactArmy") == 1)
                o.causal.terminal = TmdTerminal::Interception;
            else if (impact == "Terrain")
                o.causal.terminal = TmdTerminal::Terrain;
            if (boolean("done"))
                o.terminal_position = {static_cast<osc::f32>(number("x")),
                                       static_cast<osc::f32>(number("y")),
                                       static_cast<osc::f32>(number("z"))};
        }
        lua_settop(gL, 0);
        // How often the flare has run.
        {
            auto r = sim_lua_state->do_string(
                "return 'flareDispatches=' .. "
                "tostring(rawget(_G, '__osc_flare_fired') or 0)");
            spdlog::info("[tmd-flare] {}: {}",
                         defender,
                         (r && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "?");
            lua_settop(gL, 0);
        }
        // Gone without an explosion, because the next one stands in the same place.
        if (!sim_lua_state->do_string("__osc_d:Destroy(); __osc_s:Destroy()"))
            o.setup_ok = false;
        lua_settop(gL, 0);
        return o;
    };

    auto report = [&](const std::string& defender, const Outcome& o,
                      const char* which) {
        if (!o.setup_ok) {
            spdlog::error("[FAIL] tmd {} ({}): setup failed", defender, which);
            failures++;
            return;
        }
        spdlog::info("[tmd] {} defender={} — ENGINE HALF: acquired={} "
                     "(target #{}) ; OUTCOME: died at tick {} at x={:.1f} "
                     "(defender x={:.0f}) ; interceptors={} projectilesCreatedDuringRun={} "
                     "; FIRE CHECK: lastRefusal={} everFired={} engineOnFire@ticks={} "
                     "; LUA STATES: {}",
                     which, defender, o.acquired ? "yes" : "NO", o.acquired_id,
                     o.missile_died_tick < 0 ? std::string("NEVER")
                                             : std::to_string(o.missile_died_tick),
                     o.missile_last_x, o.site_x, o.interceptors,
                     o.projectiles_created, o.refusal,
                     o.fired ? "yes" : "NO",
                     [&]{ std::string t; for (int ft : o.fire_ticks)
                              t += std::to_string(ft) + ","; 
                          return t.empty() ? std::string("none") : t; }(),
                     o.lua_state.empty() ? "(unsampled)" : o.lua_state);
        spdlog::info("[tmd-causal] {} watched={} terminal={} pos=({:.3f},{:.3f},{:.3f}) "
                     "defenderDamage={} friendlyRedirect={} shortenedAfterRedirect={} events={}",
                     defender, o.watched_id, tmd_terminal_name(o.causal.terminal),
                     o.terminal_position.x, o.terminal_position.y, o.terminal_position.z,
                     o.causal.defender_damage, o.causal.redirected_by_defender,
                     o.causal.lifetime_shortened_after_redirect, o.events);
        if (!o.acquired) {
            spdlog::error("[FAIL] tmd {}: acquisition not observed; inspect the "
                          "causal trace and hold-fire threat control before attributing the cause", defender);
            failures++;
            return;
        }
        spdlog::info("[PASS] tmd {}: acquisition works", defender);
        if (o.causal.neutralized()) {
            spdlog::info("[PASS] tmd {}: INTERCEPTED — terminal={}, defenderDamage=0",
                         defender, tmd_terminal_name(o.causal.terminal));
        } else {
            spdlog::error("[FAIL] tmd {}: neutralization not established — terminal={}, "
                          "destroyed={}, defenderDamage={}", defender,
                          tmd_terminal_name(o.causal.terminal), o.causal.destroyed,
                          o.causal.defender_damage);
            ++failures;
        }
    };

    auto control = [&](const std::string& defender, const Outcome& o) {
        spdlog::info("[tmd-control] {} terminal={} pos=({:.3f},{:.3f},{:.3f}) "
                     "defenderDamage={} events={}", defender,
                     tmd_terminal_name(o.causal.terminal), o.terminal_position.x,
                     o.terminal_position.y, o.terminal_position.z,
                     o.causal.defender_damage, o.events);
        if (!o.setup_ok || !o.causal.destroyed ||
            o.causal.terminal != TmdTerminal::DefenderImpact ||
            o.causal.defender_damage <= 0 || o.acquired || o.fired) {
            spdlog::error("[FAIL] tmd {}: hold-fire control did not establish a damaging threat", defender);
            ++failures;
        } else {
            spdlog::info("[PASS] tmd {}: hold-fire control damages defender", defender);
        }
    };

    // The first is urb4201, which has a beam and makes no projectile.
    control(tmd_id, run_one(tmd_id, 256.0f, 256.0f, 1, 8.0f, true));
    report(tmd_id, run_one(tmd_id, 256.0f, 256.0f), "beam-intercept");

    // The one with interceptors, at a place of its own.
    if (!tmd2.empty() && tmd2 != tmd_id) {
        spdlog::info("[tmd] second defender {} carries a Flare block — the "
                     "redirect path (defaultantiprojectile.lua) rather than "
                     "direct collision", tmd2);
        control(tmd2, run_one(tmd2, 512.0f, 256.0f, 2, 8.0f, true));
        report(tmd2, run_one(tmd2, 512.0f, 256.0f, /*salvo=*/2,
                             /*missile_speed=*/8.0f),
               "flare-redirect (2nd missile, post-unpack)");
    } else {
        spdlog::warn("[tmd] no distinct Flare-carrying defender found ({}), so "
                     "the redirect path is UNMEASURED — not passed", tmd2);
    }
    return failures;
}

} // namespace osc::diagnostics
