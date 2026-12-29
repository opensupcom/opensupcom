/// Damage and dying: `--deathweapon-test`, `--weaponclass-test`.

#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"

#include "boot_context.hpp"
#include "core/game_profile.hpp"
#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "map/terrain.hpp"
#include "sim/entity.hpp"
#include "sim/projectile.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/spdlog.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace osc::diagnostics {

/// A grid of 3 x 3 generators side by side, one of which is shot: its explosion damages the
/// others, and the next one destroys them all. T3, whose first explosion leaves the others
/// alive; T1 generators do too little damage. The damage comes from a unit that is dead by
/// then, so its table has to last. All numbers come from the blueprints.
int run_death_weapon_chain_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] deathweapon: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    const auto* terrain = sim_state->terrain();

    // Land with room for the grid.
    osc::f32 cx = -1, cz = -1;
    for (osc::f32 z = 40; z < static_cast<osc::f32>(terrain->map_height()) - 40 && cx < 0; z += 8)
        for (osc::f32 x = 40; x < static_cast<osc::f32>(terrain->map_width()) - 40; x += 8) {
            bool ok = true;
            for (int dz = -1; dz <= 1 && ok; dz++)
                for (int dx = -1; dx <= 1 && ok; dx++) {
                    osc::f32 px = x + static_cast<osc::f32>(dx) * 6.0f;
                    osc::f32 pz = z + static_cast<osc::f32>(dz) * 6.0f;
                    if (terrain->get_terrain_height(px, pz) <=
                        terrain->water_elevation() + 0.5f) ok = false;
                }
            if (ok) { cx = x; cz = z; break; }
        }
    if (cx < 0) {
        spdlog::error("[FAIL] deathweapon: no dry 3x3 site found");
        return 1;
    }

    if (!ask(gL, script::gate_put_generators, cx, cz).yes()) {
        spdlog::error("[FAIL] deathweapon: could not create the 3x3 ueb1301 grid");
        return 1;
    }
    for (int i = 0; i < 5; i++) sim_state->tick();

    // By health: a unit may be dead and still registered.
    auto dump = [&](const char* when) {
        auto rr = sim_lua_state->do_string(
            "local s = ''\n"
            "for i = 1, 9 do\n"
            "  local u = __osc_dw[i]\n"
            "  if not u then s = s .. 'nil '\n"
            "  elseif u:BeenDestroyed() then s = s .. 'X '\n"
            "  else s = s .. tostring(math.floor(u:GetHealth())) .. ' ' end\n"
            "end\n"
            "return s\n");
        if (rr && lua_isstring(gL, -1))
            spdlog::info("[deathweapon] {}: {}", when, lua_tostring(gL, -1));
        lua_pop(gL, 1);
    };
    auto alive_count = [&]() {
        auto rr = sim_lua_state->do_string(
            "local n = 0\n"
            "for i = 1, 9 do\n"
            "  local u = __osc_dw[i]\n"
            "  if u and not u:BeenDestroyed() and u:GetHealth() > 0 then n = n + 1 end\n"
            "end\n"
            "return n\n");
        int n = rr ? static_cast<int>(lua_tonumber(gL, -1)) : -1;
        lua_pop(gL, 1);
        return n;
    };
    auto neighbour_hp = [&]() {
        return static_cast<osc::f32>(ask(gL, script::gate_generators_lowest_health).number());
    };

    dump("initial");
    const int start_alive = alive_count();
    const osc::f32 start_hp = neighbour_hp();
    spdlog::info("[deathweapon] grid up: {} alive, neighbour HP {:.0f}",
                 start_alive, start_hp);
    if (start_alive != 9) {
        spdlog::error("[FAIL] deathweapon: expected 9 generators, got {}",
                      start_alive);
        return 1;
    }

    // 1: the one in the middle, by Damage(), so that all of the scripts run.
    sim_lua_state->do_string(
        "local u = __osc_dw[5]\n"
        "Damage(nil, u:GetPosition(), u, 999999, 'Normal')\n"
        "return true\n");
    lua_pop(gL, 1);
    for (int i = 0; i < 20; i++) sim_state->tick();

    dump("after centre");
    const int after1 = alive_count();
    const osc::f32 hp1 = neighbour_hp();
    spdlog::info("[deathweapon] after centre dies: {} alive, lowest neighbour "
                 "HP {:.0f} (was {:.0f})", after1, hp1, start_hp);

    if (hp1 >= start_hp) {
        spdlog::error("[FAIL] deathweapon: neighbours took NO damage when the "
                      "centre generator died — the death weapon did not fire. "
                      "Path: Unit:OnKilled -> DoDeathWeapon -> "
                      "DeathWeaponDamageThread -> DamageArea.");
        return 1;
    }

    // 2: the next one takes the rest with it.
    sim_lua_state->do_string(
        "for i = 1, 9 do\n"
        "  local u = __osc_dw[i]\n"
        "  if u and not u:BeenDestroyed() then\n"
        "    Damage(nil, u:GetPosition(), u, 999999, 'Normal')\n"
        "    break\n"
        "  end\n"
        "end\n"
        "return true\n");
    lua_pop(gL, 1);
    for (int i = 0; i < 30; i++) sim_state->tick();

    dump("after second");
    const int after2 = alive_count();
    spdlog::info("[deathweapon] after the second death: {} alive", after2);

    if (after2 > 0) {
        spdlog::error("[FAIL] deathweapon: chain reaction stopped — {} "
                      "generator(s) survived a blast that deals 8000 into "
                      "{:.0f} HP", after2, hp1);
        return 1;
    }

    spdlog::info("[PASS] deathweapon: 9 -> {} -> 0. One death dropped every "
                 "neighbour from {:.0f} to {:.0f} HP, the next took the "
                 "cluster.", after1, start_hp, hp1);
    return 0;
}

/// Two kinds of damage that the test of the generators does not reach, and what goes with them:
/// A. a commander's explosion, a projectile with rings;
/// B. beams, by urb2301;
/// C. a gun, against a tank, a building and what a transport carries;
/// D. cloak, E. an aircraft that falls, F. into water, G. stun, H. the same gun and three
/// targets.
/// By the victim's health: at 0 a unit is dead, whether or not it is still registered.
int run_weapon_class_gates(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] weaponclass: no sim/terrain");
        return 1;
    }
    lua_State* gL = sim_lua_state->raw();
    const auto* terrain = sim_state->terrain();
    int failures = 0;

    // Each part at a place of its own, 80 ogrids apart, because nothing is cleared away and
    // guns take the nearest enemy.
    std::vector<std::pair<osc::f32, osc::f32>> claimed_sites;
    auto dry_spot = [&](osc::f32 span, osc::f32& ox, osc::f32& oz) {
        constexpr osc::f32 kSiteSeparation = 80.0f;
        for (osc::f32 z = 60; z < static_cast<osc::f32>(terrain->map_height()) - 60; z += 10)
            for (osc::f32 x = 60; x < static_cast<osc::f32>(terrain->map_width()) - 60; x += 10) {
                bool ok = true;
                for (osc::f32 d = -span; d <= span && ok; d += span)
                    if (terrain->get_terrain_height(x + d, z + d) <=
                        terrain->water_elevation() + 0.5f) ok = false;
                for (const auto& s : claimed_sites) {
                    if (!ok) break;
                    const osc::f32 sdx = s.first - x, sdz = s.second - z;
                    if (std::sqrt(sdx * sdx + sdz * sdz) < kSiteSeparation)
                        ok = false;
                }
                if (ok) {
                    ox = x; oz = z;
                    claimed_sites.emplace_back(x, z);
                    return true;
                }
            }
        return false;
    };
    auto num = [&](const char* chunk) {
        auto rr = sim_lua_state->do_string(chunk);
        osc::f32 v = rr ? static_cast<osc::f32>(lua_tonumber(gL, -1)) : -1.0f;
        lua_pop(gL, 1);
        return v;
    };

    // -- A. A commander's explosion --
    // Two rings of damage of the type 'Deathnuke', which the armor of buildings takes nearly
    // all of. So units within the inner ring have to die, and buildings lose exactly (inner +
    // outer) * the factor of their armor. Both come from the game that is loaded, because the
    // two do not agree. Other damage comes in at the same time, so it is noted by type, and the
    // sum has to be what the building has lost.
    {
        osc::f32 cx = 0, cz = 0;
        if (!dry_spot(20.0f, cx, cz)) {
            spdlog::error("[FAIL] deathnuke: no dry site");
            failures++;
        } else {
            if (!ask(gL, script::gate_deathnuke_put, cx, cz).yes()) {
                spdlog::error("[FAIL] deathnuke: could not create ACU + victims");
                failures++;
            } else {
                for (int i = 0; i < 5; i++) sim_state->tick();

                const Answer expected = ask(gL, script::gate_deathnuke_expected).logged("deathnuke");
                const auto armor_mult = static_cast<osc::f32>(expected.number(0));
                const auto expect_struct = static_cast<osc::f32>(expected.number(1));
                if (const Answer about = ask(gL, script::gate_deathnuke_describe))
                    spdlog::info("[deathnuke] {}", about.text());

                ask(gL, script::gate_deathnuke_watch).logged("deathnuke");

                osc::f32 s_before = num("local t = 0\n"
                                        "for i = 1, 3 do t = t + __osc_vic[i]:GetHealth() end\n"
                                        "return t\n");
                sim_lua_state->do_string(
                    "local u = __osc_acu\n"
                    "Damage(nil, u:GetPosition(), u, 9999999, 'Normal')\n"
                    "return true\n");
                lua_pop(gL, 1);
                for (int i = 0; i < 300; i++) sim_state->tick();

                osc::f32 s_after = num("local t = 0\n"
                                       "for i = 1, 3 do\n"
                                       "  local u = __osc_vic[i]\n"
                                       "  if u and not u:BeenDestroyed() then t = t + u:GetHealth() end\n"
                                       "end\n"
                                       "return t\n");
                osc::f32 mob_alive = num("local n = 0\n"
                                         "for i = 1, 3 do\n"
                                         "  local u = __osc_mob[i]\n"
                                         // By health, since a dead unit may still be
                                         // registered.
                                         "  if u and not u:BeenDestroyed() and u:GetHealth() > 0 then\n"
                                         "    n = n + 1\n"
                                         "  end\n"
                                         "end\n"
                                         "return n\n");

                const Answer hits = ask(gL, script::gate_deathnuke_result).logged("deathnuke");
                if (hits) spdlog::info("[deathnuke] hits per structure:{}", hits.text());
                const auto nuke_min = static_cast<osc::f32>(hits.number(1));
                const auto nuke_max = static_cast<osc::f32>(hits.number(2));
                const auto delta_err = static_cast<osc::f32>(hits.number(3));

                const osc::f32 per_struct = (s_before - s_after) / 3.0f;
                spdlog::info("[deathnuke] structures {:.0f} -> {:.0f} "
                             "({:.1f} HP each, of which nuke-typed {:.1f}-{:.1f}"
                             "; expected {:.1f} = rings x armor {:.4f}); "
                             "health-vs-dispatch worst mismatch {:.2f}; "
                             "mobile alive {:.0f}/3",
                             s_before, s_after, per_struct, nuke_min, nuke_max,
                             expect_struct, armor_mult, delta_err, mob_alive);

                if (mob_alive > 0.0f) {
                    spdlog::error("[FAIL] deathnuke: {:.0f} of 3 mobile victims "
                                  "survived an ACU explosion 5-15 ogrids away. "
                                  "Their armor is 'Normal', which has no "
                                  "Deathnuke entry and so takes the full "
                                  "inner+outer ring. The nuke did not fire. "
                                  "Path: DoDeathWeapon -> FireOnDeath=true -> "
                                  "DeathNukeWeapon:Fire -> unit:CreateProjectile "
                                  "-> InnerRing/OuterRing NukeDamage:DoNukeDamage.",
                                  mob_alive);
                    failures++;
                } else if (expect_struct <= 0.0f) {
                    spdlog::error("[FAIL] deathnuke: could not build an "
                                  "expectation from the loaded corpus "
                                  "(expect={:.1f}, armorMult={:.4f}). -1 no "
                                  "DeathWeapon/ring damage on the ACU "
                                  "blueprint, -2 no `armordefinition` global, "
                                  "-3 the victim's armor type is absent from "
                                  "it, -4 that armor type has no entry for the "
                                  "DeathWeapon's damage type. The gate must "
                                  "NOT fall back to a multiplier of 1: that "
                                  "turns a missing armor table into a passing "
                                  "assertion.",
                                  expect_struct, armor_mult);
                    failures++;
                } else if (delta_err > 1.0f) {
                    spdlog::error("[FAIL] deathnuke: a structure's health moved "
                                  "by {:.1f} more than the damage its OnDamage "
                                  "was handed. Damage was dispatched and not "
                                  "applied (or applied without dispatch); the "
                                  "ring arithmetic below is meaningless until "
                                  "that agrees.", delta_err);
                    failures++;
                } else if (std::fabs(nuke_min - expect_struct) > 1.0f ||
                           std::fabs(nuke_max - expect_struct) > 1.0f) {
                    spdlog::error("[FAIL] deathnuke: each structure took "
                                  "{:.1f}-{:.1f} of DeathWeapon-typed damage "
                                  "but this corpus says {:.1f} -- "
                                  "(NukeInnerRingDamage + "
                                  "NukeOuterRingDamage) x {:.4f}, the "
                                  "multiplier THIS corpus's armordefinition.lua "
                                  "gives this victim's armor type. Both factors "
                                  "are read at runtime, so a mismatch is the "
                                  "engine: either a ring did not fire or the "
                                  "armor table was not applied as written. "
                                  "(The two corpora differ: vanilla "
                                  "Structure/Deathnuke is 0.01, FAF's is 0.032, "
                                  "so a constant here fails a correct "
                                  "engine.)",
                                  nuke_min, nuke_max, expect_struct,
                                  armor_mult);
                    failures++;
                } else {
                    spdlog::info("[PASS] deathnuke: ACU explosion killed all 3 "
                                 "mobile victims and took exactly {:.1f} HP of "
                                 "DeathWeapon-typed damage off each structure "
                                 "-- this corpus's own {:.4f} multiplier for "
                                 "this armor type is honoured",
                                 nuke_max, armor_mult);
                }
            }
        }
    }

    {
        osc::f32 bx = 0, bz = 0;
        if (!dry_spot(16.0f, bx, bz)) {
            spdlog::error("[FAIL] beam: no dry site");
            failures++;
        } else {
            if (!ask(gL, script::gate_put_two, "__osc_pd", "urb2301", "__osc_tgt",
                     "ueb1301", 2, bx, bz, 10).yes()) {
                spdlog::error("[FAIL] beam: could not create urb2301 + target");
                failures++;
            } else {
                osc::f32 before = num("return __osc_tgt:GetHealth()\n");
                for (int i = 0; i < 200; i++) sim_state->tick();
                if (const Answer gun = ask(gL, script::gate_describe_shooter, "__osc_pd", true))
                    spdlog::info("[beam] {}", gun.text());
                osc::f32 after = num(
                    "if __osc_tgt:BeenDestroyed() then return 0 end\n"
                    "return __osc_tgt:GetHealth()\n");
                spdlog::info("[beam] target HP {:.0f} -> {:.0f} after 200 ticks",
                             before, after);
                if (after >= before) {
                    spdlog::error("[FAIL] beam: a Cybran T2 point defense next "
                                  "to an enemy structure did no damage in 200 "
                                  "ticks. Path: OnGotTarget -> RackSalvoFiring "
                                  "-> CreateProjectileAtMuzzle (overridden) -> "
                                  "PlayFxBeamStart -> beam:Enable() -> "
                                  "CollisionBeam collision -> Damage().");
                    failures++;
                } else {
                    spdlog::info("[PASS] beam: point defense burned the target "
                                 "for {:.0f} HP", before - after);
                }
            }
        }
    }

    // -- C. A gun --
    // Without a beam, so that a fault with targets can be told from one with beams. ueb2101:
    // range 26, damage 50.
    {
        osc::f32 px = 0, pz = 0;
        if (!dry_spot(16.0f, px, pz)) {
            spdlog::error("[FAIL] pd: no dry site");
            failures++;
        } else {
            if (!ask(gL, script::gate_put_two, "__osc_pd2", "ueb2101", "__osc_tgt2",
                     "uel0201", 2, px, pz, 12).yes()) {
                spdlog::error("[FAIL] pd: could not create ueb2101 + target");
                failures++;
            } else {
                osc::f32 before = num("return __osc_tgt2:GetHealth()\n");
                for (int i = 0; i < 200; i++) sim_state->tick();
                const Answer gun = ask(gL, script::gate_describe_shooter, "__osc_pd2");
                const Answer target = ask(gL, script::gate_describe_target);
                if (gun && target) spdlog::info("[pd] {} {}", gun.text(), target.text());
                osc::f32 after = num(
                    "if __osc_tgt2:BeenDestroyed() then return 0 end\n"
                    "return __osc_tgt2:GetHealth()\n");
                spdlog::info("[pd] target HP {:.0f} -> {:.0f} after 200 ticks",
                             before, after);
                if (after >= before) {
                    spdlog::error("[FAIL] pd: a NON-BEAM point defense 12 ogrids "
                                  "from an enemy structure did no damage in 200 "
                                  "ticks. Defensive structures do not shoot at "
                                  "all — this is far wider than the beam class.");
                    failures++;
                } else {
                    spdlog::info("[PASS] pd: non-beam point defense hit for "
                                 "{:.0f} HP — OnGotTarget -> RackSalvoFiringState "
                                 "-> CreateProjectileForWeapon -> PassMetaDamage "
                                 "-> OnImpact -> DoDamage -> Damage runs "
                                 "end to end, all of it in Lua",
                                 before - after);
                }
            }
        }
    }

    // -- C2. The same with a building --
    // Only the victim is another one: a generator, without a shield or an explosion. The log says whether
    // the gun had it as its target.
    {
        osc::f32 sx = 0, sz = 0;
        if (!dry_spot(16.0f, sx, sz)) {
            spdlog::error("[FAIL] structdmg: no dry site");
            failures++;
        } else {
            if (!ask(gL, script::gate_put_two, "__osc_pd3", "ueb2101", "__osc_str",
                     "ueb1101", 2, sx, sz, 12).yes()) {
                spdlog::error("[FAIL] structdmg: could not create ueb2101 + "
                              "ueb1101");
                failures++;
            } else {
                ask(gL, script::gate_watch_damage).logged("structdmg");

                osc::f32 before = num("return __osc_str:GetHealth()\n");
                for (int i = 0; i < 200; i++) sim_state->tick();
                osc::f32 after = num(
                    "if __osc_str:BeenDestroyed() then return 0 end\n"
                    "return __osc_str:GetHealth()\n");

                const Answer seen = ask(gL, script::gate_watched_damage);
                spdlog::info("[structdmg] {}", seen ? seen.text() : "(probe failed)");
                spdlog::info("[structdmg] ueb1101 HP {:.0f} -> {:.0f} after 200 "
                             "ticks (same shooter/range/ticks as the mobile "
                             "case above)", before, after);

                if (after >= before) {
                    spdlog::error("[FAIL] structdmg: a STRUCTURE took no "
                                  "damage from the same point defense that "
                                  "takes 300 HP off a mobile unit at the same "
                                  "range. Read the probe line above: "
                                  "onDamageEnter=0 means it was never shot or "
                                  "never dispatched; enter>0 with returned=0 "
                                  "means shipped Lua RAISED and the hit was "
                                  "discarded; adjustHealthCalls=0 with "
                                  "returned>0 means OnDamage chose not to "
                                  "apply it.");
                    failures++;
                } else {
                    spdlog::info("[PASS] structdmg: a structure took "
                                 "{:.0f} HP from the same point defense that "
                                 "damages a mobile unit — buildings are not "
                                 "invulnerable on this path",
                                 before - after);
                }
            }
        }
    }

    // -- C3. A transport dies with what it carries --
    // In vanilla the transport's script lets its cargo go and kills it; in FAF nobody does, so
    // the engine has to. `cargoKillCalls` in the log says who has.
    {
        osc::f32 tx = 0, tz = 0;
        if (!dry_spot(16.0f, tx, tz)) {
            spdlog::error("[FAIL] cargo: no dry site");
            failures++;
        } else {
            if (!ask(gL, script::gate_put_two, "__osc_tr", "uea0107", "__osc_cg",
                     "uel0201", 1, tx, tz, 4).yes()) {
                spdlog::error("[FAIL] cargo: could not create uea0107 + uel0201");
                failures++;
            } else {
                // Loaded by IssueTransportLoad, as a player does it. AddUnitToStorage is for
                // carriers. That it is loaded is checked first.
                sim_lua_state->do_string(
                    "IssueClearCommands({__osc_cg})\n"
                    "IssueTransportLoad({__osc_cg}, __osc_tr)\n"
                    "return true\n");
                lua_settop(gL, 0);
                int cargo_loaded = 0, load_ticks = 0;
                for (; load_ticks < 200 && cargo_loaded == 0; load_ticks++) {
                    sim_state->tick();
                    auto rl = sim_lua_state->do_string(
                        "local n = 0\n"
                        "for _, u in __osc_tr:GetCargo() or {} do n = n + 1 end\n"
                        "return n\n");
                    cargo_loaded = (rl && lua_isnumber(gL, -1))
                                       ? static_cast<int>(lua_tonumber(gL, -1)) : 0;
                    lua_settop(gL, 0);
                }
                spdlog::info("[cargo] load: cargoCount={} after {} tick(s) of "
                             "IssueTransportLoad", cargo_loaded, load_ticks);
                if (cargo_loaded != 1) {
                    spdlog::error("[FAIL] cargo: the transport never "
                                  "picked the tank up (cargoCount={} after {} "
                                  "ticks), so this phase cannot say anything "
                                  "about what a transport's death does to its "
                                  "cargo. Fix the LOAD before reading the kill "
                                  "verdict below.", cargo_loaded, load_ticks);
                    failures++;
                }
                for (int i = 0; i < 5; i++) sim_state->tick();

                const Answer aboard = ask(gL, script::gate_describe_cargo);
                spdlog::info("[cargo] {}", aboard ? aboard.text() : "(probe failed)");

                ask(gL, script::gate_watch_cargo).logged("cargo");

                // Now the transport is killed.
                sim_lua_state->do_string("__osc_tr:Kill()\nreturn true");
                lua_pop(gL, 1);
                for (int i = 0; i < 400; i++) sim_state->tick();
                auto rd = sim_lua_state->do_string(
                    "return 'transportDead=' .. tostring(__osc_tr:BeenDestroyed())\n"
                    "  .. ' cargoDead=' .. tostring(__osc_cg:BeenDestroyed())\n");
                std::string verdict =
                    (rd && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "?";
                spdlog::info("[cargo] after Kill + 400 ticks: {}", verdict);
                lua_settop(gL, 0);
                const Answer chain = ask(gL, script::gate_watched_cargo);
                spdlog::info("[cargo] chain: {}", chain ? chain.text() : "(probe failed)");

                const bool tdead = verdict.find("transportDead=true") !=
                                   std::string::npos;
                const bool cdead = verdict.find("cargoDead=true") !=
                                   std::string::npos;
                if (!tdead || !cdead) {
                    spdlog::error("[FAIL] cargo: killing a loaded "
                                  "transport left transport or cargo alive "
                                  "({}). READ THE [cargo] chain LINE FIRST. If "
                                  "flagCargo/onImpact/killCrashedCargo/"
                                  "cargoOnKilled are all 1 and nothing raised, "
                                  "the shipped Lua ran to completion and the "
                                  "gap is the ENGINE's: MobileUnit.OnKilled "
                                  "(defaultunits.lua:1641) deliberately does "
                                  "NOTHING when killedInTransport is set, so "
                                  "the cargo's death is the engine's job — "
                                  "destroying a transport must destroy what it "
                                  "carries, not detach it.", verdict);
                    failures++;
                } else {
                    spdlog::info("[PASS] cargo: a killed transport dies "
                                 "and takes its cargo with it");
                }
            }
        }
    }

    // -- C4. Getting off does not kill --
    // The same transport and the same tank, unloaded.
    {
        osc::f32 ux = 0, uz = 0;
        if (!dry_spot(16.0f, ux, uz)) {
            spdlog::error("[FAIL] unload: no dry site");
            failures++;
        } else {
            // Loaded as above.
            const bool ok = ask(gL, script::gate_put_two, "__osc_utr", "uea0107", "__osc_ucg", "uel0201", 1,
                                ux, uz, 4).yes() &&
                sim_lua_state->do_string("IssueClearCommands({__osc_ucg}) IssueTransportLoad({__osc_ucg}, __osc_utr)");
            if (!ok) {
                spdlog::error("[FAIL] unload: could not create "
                              "uea0107 + uel0201");
                failures++;
            } else {
                int loaded = 0, uload_ticks = 0;
                for (; uload_ticks < 200 && loaded == 0; uload_ticks++) {
                    sim_state->tick();
                    auto rc = sim_lua_state->do_string(
                        "local n = 0\n"
                        "for _, u in __osc_utr:GetCargo() or {} do n = n + 1 end\n"
                        "return n\n");
                    loaded = (rc && lua_isnumber(gL, -1))
                                 ? static_cast<int>(lua_tonumber(gL, -1)) : 0;
                    lua_settop(gL, 0);
                }
                spdlog::info("[unload] load: cargoCount={} after {} tick(s) of "
                             "IssueTransportLoad", loaded, uload_ticks);
                for (int i = 0; i < 5; i++) sim_state->tick();
                // It has to have been loaded.
                if (loaded != 1) {
                    spdlog::error("[FAIL] unload: the transport was not "
                                  "carrying anything (cargo={}), so this phase "
                                  "measured nothing", loaded);
                    failures++;
                } else {
                    sim_lua_state->do_string(
                        "__osc_utr:TransportDetachAllUnits(false)\nreturn true");
                    lua_settop(gL, 0);
                    for (int i = 0; i < 60; i++) sim_state->tick();
                    auto rv = sim_lua_state->do_string(
                        "return 'transportAlive=' .. tostring(not __osc_utr:BeenDestroyed())\n"
                        "  .. ' cargoAlive=' .. tostring(not __osc_ucg:BeenDestroyed())\n");
                    const std::string verdict =
                        (rv && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "?";
                    lua_settop(gL, 0);
                    spdlog::info("[unload] after unload + 60 ticks: {}", verdict);
                    if (verdict.find("cargoAlive=true") == std::string::npos) {
                        spdlog::error("[FAIL] unload: unloading a "
                                      "transport KILLED the cargo ({}). The "
                                      "destroy-takes-cargo rule must key on the "
                                      "transport being destroyed after being "
                                      "KILLED, not on cargo parting company "
                                      "with a transport.", verdict);
                        failures++;
                    } else {
                        spdlog::info("[PASS] unload: a normal unload "
                                     "leaves both the transport and its cargo "
                                     "alive");
                    }
                }
            }
        }
    }

    // -- D. Cloak --
    // One that has it in its blueprint (url0101) can use it, and one that has not (uel0201) cannot.
    {
        osc::f32 kx = 0, kz = 0;
        if (!dry_spot(12.0f, kx, kz)) {
            spdlog::error("[FAIL] cloak: no dry site");
            failures++;
        } else {
            if (!ask(gL, script::gate_put_two, "__osc_ck", "url0101", "__osc_nk",
                     "uel0201", 1, kx, kz, 8).yes()) {
                spdlog::error("[FAIL] cloak: could not create url0101 + uel0201");
                failures++;
            } else {
                for (int i = 0; i < 10; i++) sim_state->tick();
                auto rr = sim_lua_state->do_string(
                    "__osc_ck:EnableIntel('Cloak')\n"
                    "__osc_nk:EnableIntel('Cloak')\n"
                    "return tostring(__osc_ck:IsIntelEnabled('Cloak')) .. ' ' ..\n"
                    "       tostring(__osc_nk:IsIntelEnabled('Cloak'))\n");
                std::string got = (rr && lua_isstring(gL, -1))
                                      ? lua_tostring(gL, -1) : "?";
                lua_pop(gL, 1);
                spdlog::info("[cloak] url0101(has cloak)={} uel0201(no cloak)={}",
                             got.substr(0, got.find(' ')),
                             got.substr(got.find(' ') + 1));
                if (got.substr(0, got.find(' ')) != "true") {
                    spdlog::error("[FAIL] cloak: a unit that DECLARES cloak "
                                  "could not enable it — the fix inverted the "
                                  "bug instead of removing it");
                    failures++;
                } else if (got.substr(got.find(' ') + 1) != "false") {
                    spdlog::error("[FAIL] cloak: a unit with NO cloak still "
                                  "enabled it — the engine is still inventing "
                                  "intel it was never given");
                    failures++;
                } else {
                    spdlog::info("[PASS] cloak: declared cloak enables, "
                                 "undeclared cloak is a no-op");
                }
            }
        }
    }

    // -- E. A falling aircraft does damage --
    // By its script (AirUnit:OnImpact) and with its blueprint's Death weapon. The victim is an
    // enemy, because the weapon may spare friends.
    {
        osc::f32 ax = 0, az = 0;
        if (!dry_spot(12.0f, ax, az)) {
            spdlog::error("[FAIL] aircrash: no dry site");
            failures++;
        } else {
            if (!ask(gL, script::gate_put_doomed_plane, ax, az).yes()) {
                spdlog::error("[FAIL] aircrash: could not create uea0102 + uel0201");
                failures++;
            } else {
                // At once, before it gains speed: the damage reaches only 1 ogrid, so it has to
                // come straight down.
                auto hp = [&](const char* g) {
                    std::string src = std::string("return ") + g +
                                      ":GetHealth()";
                    auto rr = sim_lua_state->do_string(src.c_str());
                    osc::f32 v = (rr && lua_isnumber(gL, -1))
                                     ? static_cast<osc::f32>(lua_tonumber(gL, -1))
                                     : -1.0f;
                    lua_pop(gL, 1);
                    return v;
                };
                const osc::f32 vic_before = hp("__osc_vic");

                // In the air, by its script.
                sim_lua_state->do_string("__osc_plane:Kill()\nreturn true");
                lua_pop(gL, 1);
                for (int i = 0; i < 120; i++) sim_state->tick();

                const osc::f32 vic_after = hp("__osc_vic");
                spdlog::info("[aircrash] victim HP {:.0f} -> {:.0f} "
                             "(lost {:.0f})", vic_before, vic_after,
                             vic_before - vic_after);
                if (vic_before <= 0.0f) {
                    spdlog::error("[FAIL] aircrash: could not read the "
                                  "victim's HP — the phase measured nothing");
                    failures++;
                } else if (vic_after >= vic_before) {
                    spdlog::error("[FAIL] aircrash: a plane killed 40 ogrids "
                                  "above an enemy tank did it NO damage. The "
                                  "chain that should do it — Kill -> ballistic "
                                  "-> OnImpact -> DamageArea(deathWep) — is "
                                  "not landing.");
                    failures++;
                } else {
                    spdlog::info("[PASS] aircrash: a crashing plane took "
                                 "{:.0f} HP off the enemy tank underneath it "
                                 "— Kill -> ballistic fall -> AirUnit:OnImpact "
                                 "-> DamageArea with the blueprint's own Death "
                                 "weapon, all of it in Lua",
                                 vic_before - vic_after);
                }
            }
        }
    }

    // -- F. Into water --
    // Another way through the scripts: OnImpact destroys `colliderProj` there, which OnKilled
    // has made. The engine has to say 'Water' and not 'Terrain'.
    {
        osc::f32 wx = 0, wz = 0;
        bool found_water = false;
        for (osc::f32 z = 60; z < static_cast<osc::f32>(terrain->map_height()) - 60 && !found_water; z += 8)
            for (osc::f32 x = 60; x < static_cast<osc::f32>(terrain->map_width()) - 60; x += 8) {
                bool wet = true;
                for (osc::f32 d = -6.0f; d <= 6.0f && wet; d += 6.0f)
                    if (terrain->get_terrain_height(x + d, z + d) >
                        terrain->water_elevation() - 2.0f) wet = false;
                if (wet) { wx = x; wz = z; found_water = true; break; }
            }
        if (!found_water) {
            spdlog::warn("[aircrash-water] no water on this map — phase skipped, "
                         "NOT passed");
        } else {
            if (!ask(gL, script::gate_put_plane_over_water, wx, wz).yes()) {
                spdlog::error("[FAIL] aircrash-water: could not create uea0102");
                failures++;
            } else {
                for (int i = 0; i < 5; i++) sim_state->tick();
                ask(gL, script::gate_watch_sinking).logged("aircrash-water");

                sim_lua_state->do_string("__osc_wplane:Kill()\nreturn true");
                lua_pop(gL, 1);
                // Its id once, and then only from C++.
                auto rr = sim_lua_state->do_string(
                    "return __osc_wplane._entity_id");
                osc::u32 pid = (rr && lua_isnumber(gL, -1))
                    ? static_cast<osc::u32>(lua_tonumber(gL, -1)) : 0;
                lua_pop(gL, 1);

                // It sinks slowly, so this takes a while. The log has its height and that of
                // the ground.
                osc::u32 sink_id = 0;
                int sink_samples = 0;
                bool sink_reported_gone = false;
                int destroyed_at = -1;
                for (int i = 0; i < 3000 && destroyed_at < 0; i++) {
                    sim_state->tick();
                    if (!sink_id) {
                        // By its blueprint: a projectile's table has no EntityId.
                        sim_state->entity_registry().for_each(
                            [&](const osc::sim::Entity& e) {
                                if (sink_id || !e.is_projectile()) return;
                                if (e.blueprint_id().find("Sinker") !=
                                        std::string::npos ||
                                    e.blueprint_id().find("sinker") !=
                                        std::string::npos)
                                    sink_id = e.entity_id();
                            });
                        if (sink_id)
                            spdlog::info("[sinker] id={} bp='{}' first seen at "
                                         "tick {}", sink_id,
                                         sim_state->entity_registry()
                                             .find(sink_id)->blueprint_id(), i);
                    }
                    if (sink_id && !sink_reported_gone) {
                        auto* se = sim_state->entity_registry().find(sink_id);
                        if (!se || se->destroyed()) {
                            spdlog::info("[sinker] GONE at tick {}", i);
                            sink_reported_gone = true;
                        } else if (sink_samples < 30 && (i % 20) == 0) {
                            const auto sp = se->position();
                            const osc::f32 th =
                                terrain->get_terrain_height(sp.x, sp.z);
                            auto* sproj = se->is_projectile()
                                ? static_cast<osc::sim::Projectile*>(se) : nullptr;
                            spdlog::info(
                                "[sinker] t={} y={:.3f} terrain={:.3f} "
                                "above={:.3f} vy={:.4f} acc={:.4f} "
                                "collide={} surf={} last={} inwater={} pend={}",
                                i, sp.y, th, sp.y - th,
                                sproj ? sproj->velocity.y : 0.0f,
                                sproj ? sproj->ballistic_accel : 0.0f,
                                sproj ? sproj->collision_enabled : false,
                                sproj ? sproj->collide_surface : false,
                                sproj ? sproj->last_tick : 0,
                                sproj ? sproj->in_water : false,
                                sproj ? sproj->impact_pending : false);
                            sink_samples++;
                        }
                    }
                    const auto* qe = pid ? sim_state->entity_registry().find(pid)
                                         : nullptr;
                    if (!qe || qe->destroyed()) destroyed_at = i;
                }
                spdlog::info("[aircrash-water] destroyed at tick {} of 3000 "
                             "(-1 = never)", destroyed_at);
                const Answer stages = ask(gL, script::gate_watched_sinking);
                spdlog::info("[aircrash-water] stages: {}", stages ? stages.text() : "(probe failed)");
                const auto* pe = pid ? sim_state->entity_registry().find(pid)
                                     : nullptr;
                const bool gone = (pe == nullptr) || pe->destroyed();
                spdlog::info("[aircrash-water] plane #{} destroyed={}", pid,
                             gone);
                if (!gone) {
                    spdlog::error("[FAIL] aircrash-water: a plane killed over "
                                  "water never got destroyed. AirUnit:OnImpact "
                                  "takes the `with == 'Water'` branch, whose "
                                  "first act is self.colliderProj:Destroy() — "
                                  "if the ShieldCollider projectile was never "
                                  "created in OnKilled that raises, DeathThread "
                                  "is never forked, and the corpse is permanent.");
                    failures++;
                } else {
                    spdlog::info("[PASS] aircrash-water: a plane killed over "
                                 "water reaches OnImpact('Water'), destroys its "
                                 "ShieldCollider and completes DeathThread");
                }
            }
        }
    }

    // -- G. Stun --
    // A url0103 shoots at an enemy building. Its shell has a buff that stuns TECH1 for 3 s,
    // which goes by several scripts to SetStunned.
    {
        osc::f32 sx = 0, sz = 0;
        if (!dry_spot(16.0f, sx, sz)) {
            spdlog::error("[FAIL] stun-fired: no dry site");
            failures++;
        } else {
            if (!ask(gL, script::gate_put_stun_shot, sx, sz).yes()) {
                spdlog::error("[FAIL] stun-fired: could not create "
                              "url0103 + ueb2101");
                failures++;
            } else {
                bool stun_seen = false, dmg_seen = false;
                int stun_tick = -1;
                for (int i = 0; i < 900; i++) {
                    sim_state->tick();
                    auto rp = sim_lua_state->do_string(
                        "if __osc_svic:BeenDestroyed() then return -1 end\n"
                        "return (__osc_svic:IsStunned() and 1 or 0)\n"
                        "     + (__osc_svic:GetHealth() < __osc_shp0 and 2 or 0)\n");
                    const int flags = (rp && lua_isnumber(gL, -1))
                                          ? static_cast<int>(lua_tonumber(gL, -1))
                                          : 0;
                    lua_settop(gL, 0);
                    if (flags < 0) break;               // victim died, stop
                    if ((flags & 1) && !stun_seen) { stun_seen = true; stun_tick = i; }
                    if (flags & 2) dmg_seen = true;
                    if (stun_seen && dmg_seen) break;
                }
                spdlog::info("[stun-fired] grenadeLanded={} stunned={} atTick={}",
                             dmg_seen, stun_seen, stun_tick);
                if (!dmg_seen) {
                    // It has to have hit.
                    spdlog::error("[FAIL] stun-fired: the Medusa never "
                                  "landed a grenade in 900 ticks, so this phase "
                                  "measured NOTHING about stun. Fix the shot "
                                  "before reading the stun result — check "
                                  "last_refusal on the MainGun and whether the "
                                  "CIFGrenade01 projectile reaches OnImpact.");
                    failures++;
                } else if (!stun_seen) {
                    spdlog::error("[FAIL] stun-fired: a grenade landed "
                                  "on the target and it was never stunned. The "
                                  "damage proves DoUnitImpactBuffs ran, so the "
                                  "break is at or below AddBuff -> "
                                  "SetStunned — the raise this task was filed "
                                  "for, or a buff table that never reached the "
                                  "STUN branch.");
                    failures++;
                } else {
                    spdlog::info("[PASS] stun-fired: a Medusa's EMP "
                                 "grenade stuns what it hits, through the whole "
                                 "shipped chain");
                }
            }
        }
    }

    // -- G2. What a stun does --
    // The unit does not move and does not shoot (exe 0x005d96d0, 0x006db700). Before, during
    // and after, with the same unit.
    {
        osc::f32 mx = 0, mz = 0;
        if (!dry_spot(16.0f, mx, mz)) {
            spdlog::error("[FAIL] stun-move: no dry site");
            failures++;
        } else {
            if (!ask(gL, script::gate_put_unit, "__osc_smv", "uel0201", 1, mx, mz).id() ||
                !ask(gL, script::gate_drive, "__osc_smv", mx + 60.0f, mz)) {
                spdlog::error("[FAIL] stun-move: could not create uel0201");
                failures++;
            } else {
                auto travel = [&](int ticks) {
                    auto p0 = sim_lua_state->do_string(
                        "local p = __osc_smv:GetPosition() return p[1]\n");
                    const double x0 = (p0 && lua_isnumber(gL, -1))
                                          ? lua_tonumber(gL, -1) : 0.0;
                    lua_settop(gL, 0);
                    for (int i = 0; i < ticks; i++) sim_state->tick();
                    auto p1 = sim_lua_state->do_string(
                        "local p = __osc_smv:GetPosition() return p[1]\n");
                    const double x1 = (p1 && lua_isnumber(gL, -1))
                                          ? lua_tonumber(gL, -1) : 0.0;
                    lua_settop(gL, 0);
                    return std::abs(x1 - x0);
                };
                const double before = travel(30);
                sim_lua_state->do_string("__osc_smv:SetStunned(3) return true");
                lua_settop(gL, 0);
                const double during = travel(25);   // 25 < the 30 ticks of stun
                const double after   = travel(40);  // stun long expired
                auto rs = sim_lua_state->do_string(
                    "return tostring(__osc_smv:IsStunned())\n");
                const std::string still =
                    (rs && lua_isstring(gL, -1)) ? lua_tostring(gL, -1) : "?";
                lua_settop(gL, 0);
                spdlog::info("[stun-move] travelled before={:.2f} during={:.2f} "
                             "after={:.2f}, stillStunned={}",
                             before, during, after, still);
                if (before <= 0.5) {
                    spdlog::error("[FAIL] stun-move: the unit was not "
                                  "moving BEFORE the stun, so this measured "
                                  "nothing — fix the move order first");
                    failures++;
                } else if (during > 0.05) {
                    spdlog::error("[FAIL] stun-move: a stunned unit "
                                  "travelled {:.2f} ogrids. Retail's motion "
                                  "controllers read CUnit+0x29c and never "
                                  "reach the advance.", during);
                    failures++;
                } else if (after <= 0.5 || still != "false") {
                    spdlog::error("[FAIL] stun-move: the unit never "
                                  "recovered (travelled {:.2f} after expiry, "
                                  "IsStunned={}). The countdown is not running "
                                  "or the order was dropped instead of held.",
                                  after, still);
                    failures++;
                } else {
                    spdlog::info("[PASS] stun-move: a stunned unit "
                                 "holds position, keeps its order and resumes");
                }
            }
        }
    }

    {
        osc::f32 wx2 = 0, wz2 = 0;
        if (!dry_spot(16.0f, wx2, wz2)) {
            spdlog::error("[FAIL] stun-fire: no dry site");
            failures++;
        } else {
            // A building with 9000 health, so that it lives through all three.
            const bool ok = ask(gL, script::gate_put_two, "__osc_spd", "ueb2101", "__osc_stg", "ueb1301", 2,
                                wx2, wz2, 12).yes() &&
                sim_lua_state->do_string("__osc_stg:SetCanTakeDamage(true) __osc_stg:SetFireState(1)");
            if (!ok) {
                spdlog::error("[FAIL] stun-fire: could not create "
                              "ueb2101 + uel0201");
                failures++;
            } else {
                // The health is filled up before each.
                auto window = [&](int ticks) {
                    sim_lua_state->do_string(
                        "__osc_stg:SetHealth(__osc_stg, __osc_stg:GetMaxHealth())\n"
                        "return __osc_stg:GetHealth()\n");
                    const double h0 = lua_isnumber(gL, -1) ? lua_tonumber(gL, -1) : 0.0;
                    lua_settop(gL, 0);
                    for (int i = 0; i < ticks; i++) sim_state->tick();
                    auto rh = sim_lua_state->do_string(
                        "if __osc_stg:BeenDestroyed() then return -1 end\n"
                        "return __osc_stg:GetHealth()\n");
                    const double h1 = (rh && lua_isnumber(gL, -1))
                                          ? lua_tonumber(gL, -1) : 0.0;
                    lua_settop(gL, 0);
                    // Below 0 if it is dead.
                    return h1 < 0 ? -1.0 : h0 - h1;
                };
                const double dmg_before = window(80);
                sim_lua_state->do_string("__osc_spd:SetStunned(10) return true");
                lua_settop(gL, 0);
                // Shells in the air still arrive, so this waits for them.
                for (int i = 0; i < 15; i++) sim_state->tick();
                const double dmg_during = window(60);  // 15+60 < the 100 tick stun
                for (int i = 0; i < 40; i++) sim_state->tick();
                const double dmg_after = window(80);
                spdlog::info("[stun-fire] damage before={:.0f} during={:.0f} "
                             "after={:.0f}", dmg_before, dmg_during, dmg_after);
                if (dmg_before < 0 || dmg_during < 0 || dmg_after < 0) {
                    spdlog::error("[FAIL] stun-fire: the victim died "
                                  "mid-run, so at least one window measured a "
                                  "corpse — pick a tougher target");
                    failures++;
                } else if (dmg_before <= 0) {
                    spdlog::error("[FAIL] stun-fire: the point defence "
                                  "was not shooting BEFORE the stun, so this "
                                  "measured nothing");
                    failures++;
                } else if (dmg_during > 0) {
                    spdlog::error("[FAIL] stun-fire: a stunned point "
                                  "defence still did {:.0f} damage. The stun "
                                  "check is retail's FIRST fire-check test "
                                  "(0x006db700) and also gates acquisition and "
                                  "the shot itself.", dmg_during);
                    failures++;
                } else if (dmg_after <= 0) {
                    spdlog::error("[FAIL] stun-fire: the point defence "
                                  "never fired again after the stun expired — "
                                  "the gate is permanent, not timed");
                    failures++;
                } else {
                    spdlog::info("[PASS] stun-fire: a stunned weapon "
                                 "holds fire and resumes when the stun ends");
                }
            }
        }
    }

    // -- H. One gun and three victims --
    // For each: the damage, whether the gun fired, how many projectiles there were, and how
    // near one came.
    int victims_ok = 0, victims_tried = 0;
    for (const char* victim : {"ueb1301", "ueb1101", "uel0201"}) {
        ++victims_tried;
        osc::f32 hx = 0, hz = 0;
        if (!dry_spot(16.0f, hx, hz)) {
            spdlog::error("[FAIL] victimprobe: no dry site for {}", victim);
            failures++;
            continue;
        }
        const bool ok = ask(gL, script::gate_put_two, "__osc_hpd", "ueb2101", "__osc_hvic", victim, 2,
                            hx, hz, 12).yes() &&
            sim_lua_state->do_string("__osc_hhp = __osc_hvic:GetHealth()");
        if (!ok) {
            spdlog::error("[FAIL] victimprobe: could not create {}", victim);
            failures++;
            continue;
        }
        auto id_of = [&](const char* g) {
            char q[80];
            std::snprintf(q, sizeof q, "return %s:GetEntityId()\n", g);
            auto rr = sim_lua_state->do_string(q);
            const osc::u32 v = (rr && lua_isnumber(gL, -1))
                                   ? static_cast<osc::u32>(lua_tonumber(gL, -1)) : 0;
            lua_settop(gL, 0);
            return v;
        };
        const osc::u32 pd_id = id_of("__osc_hpd");
        const osc::u32 vic_id = id_of("__osc_hvic");
        auto& reg = sim_state->entity_registry();
        // Its box, before anything happens to it.
        std::string bones = "(victim not found)";
        double boxx = 0, boxy = 0, boxz = 0;
        if (auto* ve0 = reg.find(vic_id); ve0 && ve0->is_unit()) {
            const auto* vu = static_cast<osc::sim::Unit*>(ve0);
            const auto box = osc::sim::entity_collide_box(*ve0);
            boxx = box.half.x; boxy = box.half.y; boxz = box.half.z;
            bones.clear();
            for (const auto& bn : vu->target_bones()) {
                if (!bones.empty()) bones += ",";
                bones += bn;
            }
            if (bones.empty())
                bones = "(EMPTY -> retail bone index -1 -> the BOX CENTRE)";
        }
        int fired_ticks = 0, proj_seen = 0;
        double closest = 1e9;
        std::string refusal = "(never sampled)";
        std::set<osc::u32> counted;
        for (int i = 0; i < 200; i++) {
            sim_state->tick();
            auto* pe = reg.find(pd_id);
            auto* ve = reg.find(vic_id);
            if (!pe || !ve || pe->destroyed() || ve->destroyed()) break;
            for (const auto& w : static_cast<osc::sim::Unit*>(pe)->weapons()) {
                if (!w) continue;
                if (w->last_refusal == osc::sim::Weapon::FireRefusal::Fired)
                    ++fired_ticks;
                else
                    refusal = osc::sim::Weapon::refusal_name(w->last_refusal);
            }
            const auto vp = ve->position();
            for (const osc::u32 eid : reg.ordered_ids()) {
                auto* e = reg.find(eid);
                if (!e || !e->is_projectile() || e->destroyed()) continue;
                const auto p = e->position();
                if (std::abs(p.x - hx) > 60.0f || std::abs(p.z - hz) > 60.0f)
                    continue;   // another phase's site
                if (counted.insert(eid).second) ++proj_seen;
                const double d = std::sqrt((p.x - vp.x) * (p.x - vp.x) +
                                           (p.y - vp.y) * (p.y - vp.y) +
                                           (p.z - vp.z) * (p.z - vp.z));
                if (d < closest) closest = d;
            }
        }
        auto rh = sim_lua_state->do_string(
            "return __osc_hhp - __osc_hvic:GetHealth()\n");
        const double dmg = (rh && lua_isnumber(gL, -1)) ? lua_tonumber(gL, -1) : -1;
        lua_settop(gL, 0);
        spdlog::info("[victimprobe] {}: damage={:.0f} firedTicks={} "
                     "projectiles={} closestApproach={:.2f} lastRefusal={} "
                     "boxHalf=({:.2f},{:.2f},{:.2f}) targetBones={}",
                     victim, dmg, fired_ticks, proj_seen,
                     closest > 1e8 ? -1.0 : closest, refusal,
                     boxx, boxy, boxz, bones);
        if (dmg <= 0) {
            spdlog::error("[FAIL] victimprobe: the point defence landed "
                          "{} projectiles on {} and did NO damage, closest "
                          "approach {:.2f} against a box half-extent of "
                          "{:.2f}. If the shots are arriving but missing, the "
                          "aim point is outside the body — check the vanilla "
                          "AI.TargetBones fallback, which must be the BOX "
                          "CENTRE and not the origin (a unit's origin is at "
                          "its base, so aiming there aims at the dirt). And "
                          "check what the shells actually STOPPED on: "
                          "OSC_PROJ_TRACE=1 prints the class bits and the body "
                          "of every entity a projectile hits, because "
                          "impact=Unit is also the fallback type for an entity "
                          "that is not a unit at all.",
                          proj_seen, victim,
                          closest > 1e8 ? -1.0 : closest, boxx);
            failures++;
        } else {
            ++victims_ok;
        }
    }
    if (victims_tried > 0 && victims_ok == victims_tried) {
        spdlog::info("[PASS] victimprobe: the same point defence at the "
                     "same range damaged all {} of {} victims — a T3 structure, "
                     "a T1 structure and a mobile unit — so the damage path is "
                     "not keyed on the victim's class or on its collision box "
                     "being large", victims_ok, victims_tried);
    }

    // How many aircraft did not fall, for the log.
    {
        const auto& dc = osc::sim::death_census();
        spdlog::info("[gate] air deaths (how many did not fall, {}): "
                     "{} killed — {} reached OnImpact (fall), {} destroyed "
                     "pre-impact (no-fall), {} unresolved at run end",
                     osc::game_profile_name(), dc.air_deaths,
                     dc.air_deaths_impact, dc.air_deaths_nofall,
                     dc.air_deaths - dc.air_deaths_impact -
                         dc.air_deaths_nofall);
    }

    spdlog::info(failures == 0 ? "[PASS] weapon-class gates"
                               : "[FAIL] weapon-class gates");
    return failures == 0 ? 0 : 1;
}

} // namespace osc::diagnostics
