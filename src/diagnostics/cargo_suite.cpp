/// What is carried: `--cargovet-test` for transports, `--carrierstorage-test` for carriers.

#include "diagnostics/suite_tools.hpp"
#include "diagnostics/integration_tests.hpp"

#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include <string>

namespace osc::test {

// == What a transport carries can be asked for its worth ==
// When FAF's transport is shot, its script asks each unit in it for GetVeterancyValue, a
// function of FAF's scripts. So what GetCargo returns has to have the class of its script.
// Counted: how many it returns, how many of them have the function, and how many OnDamage
// raise.
int test_cargo_vet(TestContext& ctx) {
    spdlog::info("=== CARGO-VET TEST: GetCargo, GetVeterancyValue, "
                 "OnTransportAttach/Detach ===");
    lua_State* L = ctx.L;
    int pass = 0, fail = 0;
    auto report = [&](bool ok, const std::string& what) {
        if (ok) { pass++; spdlog::info("[PASS] {}", what); }
        else    { fail++; spdlog::error("[FAIL] {}", what); }
    };
    auto read_str = [&](const char* g) {
        lua_pushstring(L, g);
        lua_rawget(L, LUA_GLOBALSINDEX);
        std::string s = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
        return s;
    };
    auto read_num = [&](const char* g) {
        lua_pushstring(L, g);
        lua_rawget(L, LUA_GLOBALSINDEX);
        double v = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : -1;
        lua_pop(L, 1);
        return v;
    };

    for (osc::u32 i = 0; i < 10; i++) ctx.sim.tick();

    // Which game it is, by the class itself: vanilla has no such function.
    bool faf_vet_rule = false;
    {
        ctx.lua_state.do_string(
            "local ok, m = pcall(import, '/lua/sim/unit.lua')\n"
            "local U = ok and m and m.Unit\n"
            "rawset(_G, '__osc_cv_rule',\n"
            "       (U and type(U.GetVeterancyValue) == 'function') and 1 or 0)\n");
        faf_vet_rule = read_num("__osc_cv_rule") > 0;
    }
    spdlog::info("[cargovet] the mounted corpus's /lua/sim/unit.lua Unit class "
                 "{} GetVeterancyValue — applying the {} rule",
                 faf_vet_rule ? "RESOLVES" : "does NOT resolve",
                 faf_vet_rule ? "FAF" : "vanilla");

    // 0. Every unit's class: which of them do not have the function? A class that does not go
    // back to Unit.lua would lack it.
    {
        const auto dry = ask(L, script::suite_dry_ground);
        const auto sweep = ask(L, script::suite_unit_method, "GetVeterancyValue",
                               dry.number(0), dry.number(1));
        if (!sweep) {
            spdlog::warn("[cargovet] corpus sweep failed: {}",
                         sweep.error);
        }
        const int swept = sweep.whole(0);
        const int with_vet_bp = sweep.whole(1);
        const int dummies = sweep.whole(2);
        const std::string offenders = sweep.text(3);
        spdlog::info("[cargovet] corpus sweep: {} unit blueprints instantiated, "
                     "{} resolve GetVeterancyValue, {} are DUMMYUNIT (retail's "
                     "own exemption); unexplained: {}",
                     swept, with_vet_bp, dummies,
                     offenders.empty() ? "(none)" : offenders);
        if (swept < 100) {
            report(false, fmt::format("Test 0: only {} unit blueprints "
                                      "could be instantiated — the sweep has no "
                                      "denominator", swept));
        } else if (faf_vet_rule) {
            // One of FAF's units is a DummyUnit without having the category. That is the game's
            // own, so it is named here; any other fails.
            report(with_vet_bp + dummies == swept ||
                       offenders == "ura0004",
                   fmt::format("Test 0: {} of {} unit blueprints resolve "
                               "GetVeterancyValue, {} are DUMMYUNIT, and the "
                               "unexplained remainder is exactly the sealed "
                               "FAF-content set — got '{}'",
                               with_vet_bp, swept, dummies,
                               offenders.empty() ? "(none)" : offenders));
        } else {
            // In vanilla none may have it.
            report(with_vet_bp == 0,
                   fmt::format("Test 0: {} of {} unit blueprints answer "
                               "GetVeterancyValue on a corpus that defines it "
                               "nowhere — anything but zero is an engine-side "
                               "shim", with_vet_bp, swept));
        }
        for (osc::u32 i = 0; i < 5; i++) ctx.sim.tick();
    }

    // Found by their categories, in both games.
    const auto setup = ask(L, script::suite_cargo_load);
    if (!setup) {
        spdlog::error("[FAIL] Test 1: fixture failed: {}",
                      setup.error);
        spdlog::info("Cargo-vet test: 0/1 passed");
        return 1;
    }
    for (osc::u32 i = 0; i < 150; i++) ctx.sim.tick();

    // 1. There is cargo.
    const auto cargo = ask(L, script::suite_cargo_methods);
    const int made = setup.whole(1);
    const int aboard = cargo.whole(0);
    const int with_vet = cargo.whole(1);
    spdlog::info("[cargovet] fixture: {}", setup.text(0));
    spdlog::info("[cargovet] {} created, {} aboard; {} resolve "
                 "GetVeterancyValue | {}", made, aboard, with_vet,
                 cargo.text(2));
    if (aboard < 1) {
        report(false, fmt::format("Test 1: GetCargo returned {} objects "
                                  "from {} loaded — every later assertion here "
                                  "would be vacuous", aboard, made));
        spdlog::info("Cargo-vet test: {}/{} passed", pass, pass + fail);
        return 1;
    }
    report(true, fmt::format("Test 1: {} of {} passengers are aboard, so "
                             "the cargo census has a denominator", aboard, made));

    // 2. All of it has the function.
    report(with_vet == (faf_vet_rule ? aboard : 0),
           fmt::format("Test 2: {} of {} cargo objects resolve "
                       "GetVeterancyValue through their unit class chain "
                       "({} rule expects {})", with_vet, aboard,
                       faf_vet_rule ? "FAF" : "vanilla",
                       faf_vet_rule ? aboard : 0));

    // 3. The script adds it up to a number. FAF has had two functions for that, SaveCargoMass
    // and KillCargo, and the log says which one it was. The second kills what it counts, so it
    // gets a transport of its own.
    const auto worth = ask(L, script::suite_cargo_mass);
    const bool scm_have = worth.yes(0);
    const bool kc_have = worth.yes(1);
    const std::string shape = worth.text(2);
    const bool scm_ok = worth.yes(3);
    const double cargo_mass = worth.number(4);
    const int summed_over = worth.whole(5);
    spdlog::info("[cargovet] cargo-mass summation: shape={} SaveCargoMass={} "
                 "KillCargo={} ok={} mass={} over {} passengers err={}",
                 shape, scm_have, kc_have, scm_ok, cargo_mass, summed_over,
                 worth.text(6));
    if (faf_vet_rule) {
        report((scm_have || kc_have) && scm_ok && cargo_mass > 0 &&
                   summed_over > 0,
               fmt::format("Test 3: the corpus's own cargo-mass "
                           "summation ({}) ran to completion and totalled {} "
                           "over {} passengers", shape, cargo_mass,
                           summed_over));
    } else {
        // Vanilla has neither.
        report(!scm_have && !kc_have,
               fmt::format("Test 3: the vanilla corpus has no cargo-mass "
                           "summation on a transport, so the raising call site "
                           "does not exist (SaveCargoMass={} KillCargo={})",
                           scm_have, kc_have));
    }

    // 4. Three units on board, three calls, and no errors.
    const int attaches = static_cast<int>(read_num("__osc_cv_attach"));
    const int tattaches = static_cast<int>(read_num("__osc_cv_tattach"));
    const std::string aerr = read_str("__osc_cv_attach_err");
    const std::string terr = read_str("__osc_cv_tattach_err");
    spdlog::info("[cargovet] carrier OnTransportAttach x{} err={}; cargo "
                 "OnAttachedToTransport x{} err={}", tattaches, terr,
                 attaches, aerr);
    const int has_oa = static_cast<int>(read_num("__osc_cv_hasoa"));
    const int expect_cargo_side = faf_vet_rule ? aboard : 0;
    spdlog::info("[cargovet] cargo class chain DEFINES "
                 "OnAttachedToTransport on {} of {} passengers", has_oa, aboard);
    report(tattaches >= aboard && terr == "none" &&
               attaches == expect_cargo_side && aerr == "none" &&
               has_oa == expect_cargo_side,
           fmt::format("Test 4: {} carrier OnTransportAttach dispatches "
                       "for {} passengers (err='{}'), forwarding to {} cargo "
                       "OnAttachedToTransport as the {} corpus does (err='{}'); "
                       "{} of the {} cargo class chains define that method at "
                       "all",
                       tattaches, aboard, terr, attaches,
                       faf_vet_rule ? "FAF" : "vanilla", aerr, has_oa, aboard));

    // 4b. The engine never calls the cargo's OnAttachedToTransport: the name is in none of the
    // programs. FAF's scripts pass it on, and vanilla's do the same work in OnTransportAttach.
    // In both the weapons of the cargo have `onTransport` set afterwards, and that is what is
    // checked.
    const auto armed = ask(L, script::suite_cargo_weapons);
    const int weps = armed.whole(0);
    const int weps_on = armed.whole(1);
    spdlog::info("[cargovet] cargo weapons marked on-transport: {} of {} "
                 "(both corpora must reach this through their own call shape)",
                 weps_on, weps);
    // It has weapons.
    report(weps > 0 && weps_on == weps,
           fmt::format("Test 4b: {} of {} cargo weapons are marked "
                       "onTransport — the {} corpus reaches SetOnTransport "
                       "{}, so the {} cargo-side OnAttachedToTransport "
                       "dispatch(es) are a call-shape difference with no "
                       "behavioural one and the engine owes no extra callback "
                       "(the name has 0 occurrences in all three retail "
                       "binaries)",
                       weps_on, weps, faf_vet_rule ? "FAF" : "vanilla",
                       faf_vet_rule ? "through the cargo's own "
                                      "OnAttachedToTransport"
                                    : "inline from the carrier's "
                                      "OnTransportAttach",
                       attaches));

    // 5. The transport is killed with its cargo: no OnDamage raises.
    ask(L, script::suite_cargo_watch_damage);
    // Damage(instigator, location, target, amount, type). By somebody else, because nobody is
    // damaged by himself.
    ctx.lua_state.do_string(
        "local tr = rawget(_G, '__osc_cv_tr')\n"
        "local shooter = rawget(_G, '__osc_cv_cargo')[1]\n"
        "for i = 1, 60 do\n"
        "  if tr and not tr:BeenDestroyed() and tr:GetHealth() > 0 then\n"
        "    Damage(shooter, tr:GetPosition(), tr, 500, 'Normal')\n"
        "  end\n"
        "end\n");
    for (osc::u32 i = 0; i < 200; i++) ctx.sim.tick();
    const int dispatches = static_cast<int>(read_num("__osc_cv_ondmg"));
    const int raises = static_cast<int>(read_num("__osc_cv_ondmg_err"));
    spdlog::info("[cargovet] carrier OnDamage: {} dispatches, {} raised; "
                 "first='{}'", dispatches, raises, read_str("__osc_cv_first"));
    if (dispatches < 1) {
        report(false, "Test 5: the loaded carrier took no OnDamage "
                      "dispatch at all — this phase measured nothing");
    } else {
        report(raises == 0,
               fmt::format("Test 5: {} of {} OnDamage dispatches on a "
                           "LOADED carrier raised", raises, dispatches));
    }

    // 6. FAF's scripts leave DUMMYUNIT out when they look for units, so that none gets into a
    // transport. That has to work here.
    {
        const auto dry = ask(L, script::suite_dry_ground);
        const auto probe = ask(L, script::suite_cargo_dummy, dry.number(0), dry.number(1));
        const std::string verdict = probe ? probe.text() : "(probe failed)";
        spdlog::info("[cargovet] DUMMYUNIT exclusion: {}", verdict);
        const bool excluded = verdict.find("|around=0|list=0") != std::string::npos;
        const bool categorised = verdict.find("isDummy=true") != std::string::npos;
        if (verdict == "nodummy") {
            // Vanilla has none.
            report(!faf_vet_rule,
                   "Test 6: this corpus declares no DUMMYUNIT blueprint, "
                   "so the class of unit that cannot answer GetVeterancyValue "
                   "does not exist on it");
        } else {
            report(excluded && categorised,
                   fmt::format("Test 6: a DUMMYUNIT is categorised and is "
                               "excluded from both AIBrain unit queries — {}",
                               verdict));
        }
    }

    ctx.lua_state.do_string(
        "rawset(_G, '__osc_cv_tr', nil)\n"
        "rawset(_G, '__osc_cv_cargo', nil)\n");
    spdlog::info("Cargo-vet test: {}/{} passed", pass, pass + fail);
    return fail;
}

// == Carriers ==
// AddUnitToStorage: a carrier takes as many units as its StorageSlots say (Moho 0x101d46c0),
// however many bones it has, and then it raises an error (exe 0x006d4450). ues0401 has 8 bones
// and 150 places, urs0303 one bone and 50.
int test_carrier_storage(TestContext& ctx) {
    spdlog::info("=== CARRIER-STORAGE TEST: AddUnitToStorage, "
                 "TransportHasAvailableStorage, storage flag ===");
    lua_State* L = ctx.L;
    int pass = 0, fail = 0;
    auto report = [&](bool ok, const std::string& what) {
        if (ok) { pass++; spdlog::info("[PASS] {}", what); }
        else    { fail++; spdlog::error("[FAIL] {}", what); }
    };

    for (osc::u32 i = 0; i < 10; i++) ctx.sim.tick();

    // The two carriers and an air transport, which has no StorageSlots.
    const auto setup = ask(L, script::suite_carriers);
    if (!setup) {
        spdlog::error("[FAIL] Test 0: fixture raised: {}",
                      setup.error);
        spdlog::info("Carrier-storage test: 0/1 passed");
        return 1;
    }
    for (osc::u32 i = 0; i < 5; i++) ctx.sim.tick();

    auto fetch = [&](size_t i) -> sim::Unit* {
        sim::Entity* e = ctx.sim.entity_registry().find(setup.id(i));
        return (e && e->is_unit()) ? static_cast<sim::Unit*>(e) : nullptr;
    };
    sim::Unit* ues = fetch(0);
    sim::Unit* urs = fetch(2);
    sim::Unit* uea = fetch(4);
    if (!ues || !urs || !uea) {
        report(false, "Test 0: a carrier did not reach the entity "
                      "registry — every later phase would be vacuous");
        spdlog::info("Carrier-storage test: {}/{} passed", pass, pass + fail);
        return 1;
    }
    const int bones_ues = ues->attach_point_bone_count();
    const int bones_urs = urs->attach_point_bone_count();
    const int bones_uea = uea->attach_point_bone_count();
    const int slots_ues = setup.whole(1);
    const int slots_urs = setup.whole(3);
    const int slots_uea = setup.whole(5);
    spdlog::info("[carrierstorage] ues0401: corpus StorageSlots={} engine={} "
                 "attachBones={} | urs0303: corpus StorageSlots={} engine={} "
                 "attachBones={} | uea0107: corpus StorageSlots={} engine={} "
                 "attachBones={}",
                 slots_ues, ues->storage_slots(), bones_ues,
                 slots_urs, urs->storage_slots(), bones_urs,
                 slots_uea, uea->storage_slots(), bones_uea);

    // 0. The numbers of the blueprints and of the skeletons.
    report(slots_ues == 150 && ues->storage_slots() == 150 &&
           slots_urs == 50 && urs->storage_slots() == 50 &&
           slots_uea == 0 && uea->storage_slots() == 0 &&
           bones_ues == 8 && bones_urs == 1 && bones_uea > bones_urs,
           fmt::format("Test 0 (what each can hold): ues0401 StorageSlots "
                       "{}/150 with {} attach bones, urs0303 {}/50 with {}, "
                       "uea0107 {}/0 with {} — the storage capacity and the "
                       "bone count are different numbers on both carriers",
                       slots_ues, bones_ues, slots_urs, bones_urs,
                       slots_uea, bones_uea));

    // Each time a number of small aircraft, made at the given x.
    struct Stored {
        int room_before, stored, refused, aboard, room;
        std::string error;
        bool says_full;
    };
    const auto store = [&](const sim::Unit* carrier, int count, int x) {
        const auto a = ask(L, script::suite_carrier_store, carrier->entity_id(), count, x);
        const std::string error = a.text(5);
        return Stored{a.yes(0), a.whole(1), a.whole(2), a.whole(3), a.yes(4), error,
                      error.find("the carrier is full") != std::string::npos};
    };

    // 1. ues0401 takes 10.
    const auto t1 = store(ues, 10, 100);
    report(t1.room_before && t1.stored == 10 && t1.refused == 0 && t1.aboard == 10 && t1.room,
           fmt::format("Test 1 (ues0401): 10 of 10 stores accepted past "
                       "the 8-bone count — prior availability {}, stored {}, "
                       "refused {}, aboard {}, still available {} (10 < 150)",
                       t1.room_before, t1.stored, t1.refused, t1.aboard, t1.room));

    // 2. urs0303 takes 3.
    const auto t2 = store(urs, 3, 390);
    report(t2.stored == 3 && t2.refused == 0 && t2.aboard == 3,
           fmt::format("Test 2 (urs0303): 3 of 3 stores accepted past "
                       "the ONE-bone count — stored {}, refused {}, aboard {}",
                       t2.stored, t2.refused, t2.aboard));

    // 3. urs0303 takes 50, and the next one is an error and changes nothing.
    const auto full = store(urs, 47, 400);
    const auto t3 = store(urs, 1, 498);
    report(full.aboard == 50 && !full.room && t3.refused == 1 && t3.says_full &&
               t3.aboard == 50,
           fmt::format("Test 3 (full): urs0303 filled to "
                       "{}/50, availability {}, 51st store refused with "
                       "the message ({}) and the hold unmoved at {}",
                       full.aboard, full.room,
                       t3.says_full ? "it is full" : "WRONG: " + t3.error, t3.aboard));

    // 4. uea0107 takes none that way.
    const auto t4 = store(uea, 1, 678);
    report(!t4.room_before && t4.refused == 1 && t4.says_full && t4.aboard == 0,
           fmt::format("Test 4 (no storage): uea0107 has no "
                       "StorageSlots — availability {}, store refused "
                       "with the message ({}), hold at {}",
                       t4.room_before,
                       t4.says_full ? "it is full" : "WRONG: " + t4.error, t4.aboard));

    // 5. Those inside know that they are stored and not hanging from a bone.
    {
        int engaged = 0;
        for (const u32 id : ues->cargo_ids()) {
            sim::Entity* e = ctx.sim.entity_registry().find(id);
            if (e && e->is_unit() &&
                static_cast<sim::Unit*>(e)->storage_engaged())
                ++engaged;
        }
        report(engaged == 10,
               fmt::format("Test 5 (storage flag): {} of 10 units "
                           "aboard ues0401 carry storage_engaged", engaged));
    }

    for (osc::u32 i = 0; i < 5; i++) ctx.sim.tick();
    spdlog::info("Carrier-storage test: {}/{} passed", pass, pass + fail);
    return fail;
}

} // namespace osc::test
