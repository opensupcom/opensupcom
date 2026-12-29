/// The files and the sizes of all meshes: `--meshpath-test`, `--meshscale-test`.

#include "diagnostics/integration_tests.hpp"

#include "blueprints/blueprint_store.hpp"
#include "core/types.hpp"
#include "renderer/mesh_cache.hpp"
#include "sim/entity.hpp"
#include "sim/sim_state.hpp"
#include "vfs/virtual_file_system.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace osc::test {

// The file of every mesh is found. Blueprints.lua makes the meshes of wrecks and of units being
// built by copying another one under a new name, so the path has to come from the blueprint's
// Source. All meshes of the game are asked, and their number is checked.
int test_meshpath(TestContext& ctx) {
    spdlog::info("=== MESHPATH TEST: mesh blueprint -> .scm resolution ===");

    lua_State* L = ctx.L;
    int pass = 0, fail = 0;

    // As MeshCache::load_lod_set looks for it. "" if there is none.
    auto resolve = [&](const std::string& mesh_bp_id,
                       const std::string& source) -> std::string {
        // 1. LODs[i].MeshName, if stated.
        for (int lod = 1; lod <= 4; ++lod) {
            lua_pushstring(L, "__blueprints");
            lua_rawget(L, LUA_GLOBALSINDEX);
            if (!lua_istable(L, -1)) { lua_pop(L, 1); break; }
            lua_pushstring(L, mesh_bp_id.c_str());
            lua_rawget(L, -2);
            if (!lua_istable(L, -1)) { lua_pop(L, 2); break; }
            lua_pushstring(L, "LODs");
            lua_rawget(L, -2);
            if (!lua_istable(L, -1)) { lua_pop(L, 3); break; }
            lua_rawgeti(L, -1, lod);
            std::string name;
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "MeshName");
                lua_rawget(L, -2);
                if (lua_type(L, -1) == LUA_TSTRING) name = lua_tostring(L, -1);
                lua_pop(L, 1);
            }
            lua_pop(L, 4);
            if (name.empty()) continue;
            if (name[0] != '/') {
                auto slash = mesh_bp_id.rfind('/');
                if (slash != std::string::npos)
                    name = mesh_bp_id.substr(0, slash + 1) + name;
            }
            if (ctx.vfs.read_file(name)) return name;
        }
        // 2. "%s_lod%d.scm" beside the Source.
        std::string base =
            osc::renderer::MeshCache::derive_base_path(mesh_bp_id, source);
        if (base.empty()) return {};
        std::string candidate = base + "_lod0.scm";
        if (ctx.vfs.read_file(candidate)) return candidate;
        return {};
    };

    // What has LODs is a mesh.
    struct MeshBp { std::string id, source; };
    std::vector<MeshBp> mesh_bps;
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        int bps = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, bps) != 0) {
            if (lua_type(L, -2) == LUA_TSTRING && lua_istable(L, -1)) {
                int bp = lua_gettop(L);
                lua_pushstring(L, "LODs");
                lua_rawget(L, bp);
                const bool is_mesh = lua_istable(L, -1);
                lua_pop(L, 1);
                if (is_mesh) {
                    MeshBp m;
                    m.id = lua_tostring(L, -2);
                    lua_pushstring(L, "Source");
                    lua_rawget(L, bp);
                    if (lua_type(L, -1) == LUA_TSTRING)
                        m.source = lua_tostring(L, -1);
                    lua_pop(L, 1);
                    mesh_bps.push_back(std::move(m));
                }
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    auto ends_with = [](const std::string& s, const char* suf) {
        const size_t n = std::strlen(suf);
        return s.size() > n && s.compare(s.size() - n, n, suf) == 0;
    };

    // By name, for the comparison below.
    std::map<std::string, bool> resolved;
    std::map<std::string, std::string> source_of;
    osc::u32 total = 0, with_source = 0, unresolved = 0;
    for (const auto& m : mesh_bps) {
        total++;
        if (!m.source.empty()) with_source++;
        const bool ok = !resolve(m.id, m.source).empty();
        resolved[m.id] = ok;
        source_of[m.id] = m.source;
        if (!ok) unresolved++;
    }

    // The copies: a name that is another mesh's name and something behind it. Only those whose
    // original is found, because some units of FAF have no mesh at all.
    osc::u32 derived_total = 0, derived_orphaned = 0;
    osc::u32 derived_parent_missing = 0;
    osc::u32 wreck_total = 0, wreck_orphaned = 0;
    osc::u32 build_total = 0, build_orphaned = 0;
    std::vector<std::string> orphan_examples;
    for (const auto& m : mesh_bps) {
        auto us = m.id.rfind('_');
        if (us == std::string::npos) continue;
        const std::string parent = m.id.substr(0, us);
        auto pit = resolved.find(parent);
        if (pit == resolved.end()) continue;   // not a deepcopy of anything
        derived_total++;
        const bool is_wreck = ends_with(m.id, "_wreck");
        const bool is_build = ends_with(m.id, "_build");
        if (is_wreck) wreck_total++;
        if (is_build) build_total++;
        if (resolved[m.id]) continue;
        if (!pit->second) { derived_parent_missing++; continue; }
        derived_orphaned++;
        if (is_wreck) wreck_orphaned++;
        if (is_build) build_orphaned++;
        if (orphan_examples.size() < 10) orphan_examples.push_back(m.id);
    }

    spdlog::info("[MESHPATH] {} mesh blueprints, {} with Source, {} unresolved",
                 total, with_source, unresolved);
    spdlog::info("[MESHPATH] {} deepcopy-derived ({} wreck, {} build): "
                 "{} ORPHANED (parent resolves, copy does not), "
                 "{} excused (parent has no .scm in this corpus either)",
                 derived_total, wreck_total, build_total,
                 derived_orphaned, derived_parent_missing);
    for (const auto& e : orphan_examples)
        spdlog::info("[MESHPATH] orphaned example: '{}' (Source '{}')",
                     e, source_of[e]);

    // 1. There are enough of them.
    if (total >= 500) {
        pass++;
        spdlog::info("[PASS] Test 1: {} mesh blueprints in __blueprints", total);
    } else {
        fail++;
        spdlog::error("[FAIL] Test 1: only {} mesh blueprints — the corpus did "
                      "not load, so every count below is vacuous", total);
    }

    // 2. Each has a Source.
    if (total > 0 && with_source == total) {
        pass++;
        spdlog::info("[PASS] Test 2: all {} mesh blueprints carry Source", total);
    } else {
        fail++;
        spdlog::error("[FAIL] Test 2: only {} of {} mesh blueprints carry "
                      "Source — the retail derivation has no input",
                      with_source, total);
    }

    // 3. Every copy is found where its original is.
    if (derived_orphaned == 0) {
        pass++;
        spdlog::info("[PASS] Test 3: all {} resolvable deepcopy meshes reach "
                     "their parent's .scm ({} wreck, {} build)",
                     derived_total - derived_parent_missing,
                     wreck_total, build_total);
    } else {
        fail++;
        spdlog::error("[FAIL] Test 3: {} deepcopy meshes render as cubes while "
                      "their parent mesh resolves ({} wreck, {} build) — the "
                      "base is being derived from BlueprintId, not Source",
                      derived_orphaned, wreck_orphaned, build_orphaned);
    }

    // 4. There are enough copies.
    if (wreck_total >= 100 && build_total >= 100) {
        pass++;
        spdlog::info("[PASS] Test 4: {} wreck + {} build deepcopies present",
                     wreck_total, build_total);
    } else {
        fail++;
        spdlog::error("[FAIL] Test 4: only {} wreck / {} build deepcopies — "
                      "Extract*Blueprint did not run, so Test 3 is vacuous",
                      wreck_total, build_total);
    }

    // 5. The rule by itself.
    {
        using osc::renderer::MeshCache;
        struct Case { const char* id; const char* source; const char* want; };
        const Case cases[] = {
            // A plain mesh.
            {"/units/uab0101/uab0101_mesh",
             "/units/UAB0101/UAB0101_unit.bp", "/units/UAB0101/UAB0101"},
            // A wreck.
            {"/units/uab0101/uab0101_mesh_wreck",
             "/units/UAB0101/UAB0101_unit.bp", "/units/UAB0101/UAB0101"},
            // A unit being built.
            {"/units/uab0101/uab0101_mesh_build",
             "/units/UAB0101/UAB0101_unit.bp", "/units/UAB0101/UAB0101"},
            // A prop.
            {"/env/tropical/props/trees/ficus01_s1_mesh_wreck",
             "/env/Tropical/Props/Trees/Ficus01_s1_prop.bp",
             "/env/Tropical/Props/Trees/Ficus01_s1"},
            // Without a Source it goes by the name, for those that scripts only name.
            {"/projectiles/adfdisruptor01/adfdisruptor01_mesh", "",
             "/projectiles/adfdisruptor01/adfdisruptor01"},
            // With neither there is nothing.
            {"/props/defaultwreckage/defaultwreckage_prop.bp", "", ""},
        };
        bool all_ok = true;
        for (const auto& c : cases) {
            std::string got = MeshCache::derive_base_path(c.id, c.source);
            if (got != c.want) {
                all_ok = false;
                spdlog::error("[MESHPATH] derive_base_path('{}', '{}') = '{}', "
                              "expected '{}'", c.id, c.source, got, c.want);
            }
        }
        if (all_ok) {
            pass++;
            spdlog::info("[PASS] Test 5: derive_base_path follows Source on all "
                         "{} shapes", sizeof(cases) / sizeof(cases[0]));
        } else {
            fail++;
            spdlog::error("[FAIL] Test 5: derive_base_path is not using Source");
        }
    }

    spdlog::info("=== MESHPATH TEST: {} passed, {} failed ===", pass, fail);
    return fail;
}

// A unit or prop keeps its own scale when a script gives it another mesh (SetMesh). The scale
// belongs to the entity's blueprint, not to the mesh; only the wrecks of units are scaled by a
// script. For every blueprint and every mesh that Blueprints.lua makes for it,
// MeshCache::render_uniform_scale has to give the blueprint's Display.UniformScale.
int test_meshscale(TestContext& ctx) {
    spdlog::info("=== MESHSCALE TEST: an entity keeps its scale under SetMesh ===");

    lua_State* L = ctx.L;
    int pass = 0, fail = 0;

    // The renderer's own object. It needs no device for this.
    osc::renderer::MeshCache mc;
    mc.init(VK_NULL_HANDLE, nullptr, VK_NULL_HANDLE, VK_NULL_HANDLE,
            &ctx.vfs, &ctx.store);

    // Display.<field>, as a number or a text; "" if it is not there.
    auto read_display_string = [&](const std::string& bp_id,
                                   const char* field) -> std::string {
        const auto* entry = ctx.store.find(bp_id);
        if (!entry) return {};
        ctx.store.push_lua_table(*entry, L);
        std::string out;
        if (lua_istable(L, -1)) {
            int bp = lua_gettop(L);
            lua_pushstring(L, "Display");
            lua_rawget(L, bp);
            if (lua_istable(L, -1)) {
                int disp = lua_gettop(L);
                lua_pushstring(L, field);
                lua_rawget(L, disp);
                if (lua_type(L, -1) == LUA_TSTRING) out = lua_tostring(L, -1);
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
        return out;
    };
    auto read_display_scale = [&](const std::string& bp_id) -> f32 {
        const auto* entry = ctx.store.find(bp_id);
        if (!entry) return 1.0f;
        ctx.store.push_lua_table(*entry, L);
        f32 out = 1.0f;
        if (lua_istable(L, -1)) {
            int bp = lua_gettop(L);
            lua_pushstring(L, "Display");
            lua_rawget(L, bp);
            if (lua_istable(L, -1)) {
                int disp = lua_gettop(L);
                lua_pushstring(L, "UniformScale");
                lua_rawget(L, disp);
                if (lua_isnumber(L, -1)) out = static_cast<f32>(lua_tonumber(L, -1));
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
        return out;
    };

    // Every unit and prop with each of the meshes that Blueprints.lua makes for it.
    struct Pair { std::string entity_bp, override_id; const char* family; };
    std::vector<Pair> pairs;
    osc::u32 entities = 0, entities_with_scale = 0;
    osc::u32 n_wreck = 0, n_build = 0, n_cloak = 0;

    std::vector<const blueprints::BlueprintEntry*> entity_bps;
    for (auto* e : ctx.store.get_all(blueprints::BlueprintType::Unit))
        entity_bps.push_back(e);
    for (auto* e : ctx.store.get_all(blueprints::BlueprintType::Prop))
        entity_bps.push_back(e);

    for (const auto* e : entity_bps) {
        entities++;
        if (read_display_scale(e->id) != 1.0f) entities_with_scale++;
        struct F { const char* field; const char* name; osc::u32* count; };
        const F fields[] = {
            {"MeshBlueprintWrecked", "wreck", &n_wreck},
            {"BuildMeshBlueprint",   "build", &n_build},
            {"CloakMeshBlueprint",   "cloak", &n_cloak},
        };
        for (const auto& f : fields) {
            std::string ov = read_display_string(e->id, f.field);
            if (ov.empty()) continue;
            (*f.count)++;
            pairs.push_back({e->id, ov, f.name});
        }
    }

    // What the renderer takes, and what the blueprint says.
    osc::u32 mismatched = 0;
    osc::u32 mesh_would_be_wrong = 0;  // how many would be wrong by the mesh's own scale
    std::vector<std::string> examples, regression_examples;
    for (const auto& p : pairs) {
        const f32 want = read_display_scale(p.entity_bp);
        const f32 mesh_scale = mc.resolve_uniform_scale(p.override_id, L);
        const f32 applied =
            mc.render_uniform_scale(p.entity_bp, p.override_id, mesh_scale, L);
        if (applied != want) {
            mismatched++;
            if (examples.size() < 10)
                examples.push_back(fmt::format(
                    "{} + {} ({}): applies {:.4f}, blueprint says {:.4f}",
                    p.entity_bp, p.override_id, p.family, applied, want));
        }
        if (mesh_scale != want) {
            mesh_would_be_wrong++;
            if (regression_examples.size() < 6)
                regression_examples.push_back(fmt::format(
                    "{} ({}): mesh carries {:.4f}, entity is {:.4f} — {:.1f}x",
                    p.override_id, p.family, mesh_scale, want,
                    want > 0.0f ? mesh_scale / want : 0.0f));
        }
    }

    spdlog::info("[MESHSCALE] {} entity blueprints ({} with a UniformScale), "
                 "{} override pairs ({} wreck, {} build, {} cloak)",
                 entities, entities_with_scale, pairs.size(),
                 n_wreck, n_build, n_cloak);
    spdlog::info("[MESHSCALE] {} pairs would draw at the OVERRIDE MESH's scale "
                 "instead of the entity's; "
                 "{} still do",
                 mesh_would_be_wrong, mismatched);
    for (const auto& e : regression_examples)
        spdlog::info("[MESHSCALE] regression example: {}", e);
    for (const auto& e : examples)
        spdlog::info("[MESHSCALE] mismatch example: {}", e);

    // 1. There are enough of them.
    if (pairs.size() >= 200) {
        pass++;
        spdlog::info("[PASS] Test 1: {} (entity, override mesh) pairs",
                     pairs.size());
    } else {
        fail++;
        spdlog::error("[FAIL] Test 1: only {} override pairs — the shipped "
                      "Extract*Blueprint pipeline did not run, so every count "
                      "below is vacuous", pairs.size());
    }

    // 2. With its own mesh both are the same, on which render_uniform_scale relies.
    {
        osc::u32 checked = 0, disagree = 0;
        std::string first;
        for (const auto* e : entity_bps) {
            const std::string own = read_display_string(e->id, "MeshBlueprint");
            if (own.empty()) continue;
            checked++;
            const f32 no_override =
                mc.render_uniform_scale(e->id, "",
                                        mc.resolve_uniform_scale(e->id, L), L);
            const f32 from_entity = mc.entity_uniform_scale(e->id, L);
            if (no_override != from_entity) {
                disagree++;
                if (first.empty())
                    first = fmt::format("{}: mesh path {:.4f}, entity {:.4f}",
                                        e->id, no_override, from_entity);
            }
        }
        if (checked > 0 && disagree == 0) {
            pass++;
            spdlog::info("[PASS] Test 2: the no-override fast path equals the "
                         "entity lookup on all {} entity blueprints with a "
                         "mesh", checked);
        } else {
            fail++;
            spdlog::error("[FAIL] Test 2: {} of {} entity blueprints disagree "
                          "between the mesh's cached scale and their own "
                          "blueprint ({}) — the fast path is not the same rule",
                          disagree, checked, first);
        }
    }

    // 3. With another mesh it is the entity's.
    if (mismatched == 0) {
        pass++;
        spdlog::info("[PASS] Test 3: all {} override pairs keep the entity's "
                     "own scale ({} of them would be wrong if taken from the "
                     "mesh)", pairs.size(), mesh_would_be_wrong);
    } else {
        fail++;
        spdlog::error("[FAIL] Test 3: {} of {} override pairs draw at the "
                      "MESH's scale, not the entity's — a felled tree or a "
                      "building/cloaked unit renders at model scale",
                      mismatched, pairs.size());
    }

    // 4. The two differ often enough, or 3 would say nothing.
    if (mesh_would_be_wrong >= 100) {
        pass++;
        spdlog::info("[PASS] Test 4: {} pairs where mesh scale != entity scale "
                     "— Test 3 discriminates", mesh_would_be_wrong);
    } else {
        fail++;
        spdlog::error("[FAIL] Test 4: only {} pairs where the two rules give "
                      "different answers — Test 3 cannot tell them apart and "
                      "is vacuous", mesh_would_be_wrong);
    }

    // 5. The same for the props of the map, by the names that they really have.
    {
        osc::u32 live = 0, live_bad = 0;
        std::string first;
        for (u32 eid : ctx.sim.entity_registry().ordered_ids()) {
            const sim::Entity* ent = ctx.sim.entity_registry().find(eid);
            if (!ent || !ent->is_prop()) continue;
            const std::string& ebp = ent->blueprint_id();
            if (ebp.empty()) continue;
            const std::string wrecked =
                read_display_string(ebp, "MeshBlueprintWrecked");
            if (wrecked.empty()) continue;   // no felled form to swap to
            live++;
            const f32 want = read_display_scale(ebp);
            const f32 applied = mc.render_uniform_scale(
                ebp, wrecked, mc.resolve_uniform_scale(wrecked, L), L);
            if (applied != want) {
                live_bad++;
                if (first.empty())
                    first = fmt::format("{}: applies {:.4f}, want {:.4f}",
                                        ebp, applied, want);
            }
        }
        if (live > 0 && live_bad == 0) {
            pass++;
            spdlog::info("[PASS] Test 5: all {} live props with a wrecked mesh "
                         "keep their own scale when felled", live);
        } else if (live == 0) {
            fail++;
            spdlog::error("[FAIL] Test 5: the loaded map has no prop with a "
                          "MeshBlueprintWrecked — the live check is vacuous, "
                          "so the store's ids were never confirmed to be the "
                          "ids entities carry");
        } else {
            fail++;
            spdlog::error("[FAIL] Test 5: {} of {} live props would draw their "
                          "felled mesh at the wrong scale ({})",
                          live_bad, live, first);
        }
    }

    // 6. What a blueprint writes is what is drawn, 0 included. The props that blow sand and
    // snow have a mesh that nobody is to see.
    {
        osc::u32 written = 0, nought = 0, wrong = 0;
        std::string first;
        for (const auto* e : entity_bps) {
            const f32 want = read_display_scale(e->id);
            if (want == 1.0f) continue; // written, or not written at all
            ++written;
            nought += want == 0.0f;
            const f32 mesh = mc.resolve_uniform_scale(e->id, L);
            const f32 entity = mc.entity_uniform_scale(e->id, L);
            if (mesh == want && entity == want) continue;
            if (++wrong == 1)
                first = fmt::format("{}: writes {:.4f}, drawn at {:.4f} and {:.4f}",
                                    e->id, want, mesh, entity);
        }
        if (written > 0 && nought > 0 && wrong == 0) {
            pass++;
            spdlog::info("[PASS] Test 6: all {} sizes that a blueprint writes are "
                         "drawn as written, {} of them nought", written, nought);
        } else {
            fail++;
            spdlog::error("[FAIL] Test 6: {} of {} sizes written ({} of them nought) "
                          "are drawn at another ({})", wrong, written, nought, first);
        }
    }

    spdlog::info("=== MESHSCALE TEST: {} passed, {} failed ===", pass, fail);
    return fail;
}

} // namespace osc::test
