#include <catch2/catch_test_macros.hpp>

#include "blueprints/blueprint_store.hpp"
#include "lua/lua_state.hpp"
#include "renderer/mesh_cache.hpp"
#include "renderer/strategic_icon_renderer.hpp"

#include <algorithm>

extern "C" {
#include <lua.h>
}

using namespace osc;
using namespace osc::renderer;

// Only with a number of indices.
static LODEntry make_entry(u32 index_count, f32 cutoff) {
    LODEntry e;
    e.mesh.index_count = index_count;
    e.cutoff = cutoff;
    return e;
}

TEST_CASE("LOD: single LOD always returned", "[lod]") {
    LODSet set;
    set.lods.push_back(make_entry(1000, 0.0f));

    auto select_lod = [&](f32 distance) -> const GPUMesh* {
        for (const auto& entry : set.lods) {
            if (entry.cutoff == 0.0f || entry.cutoff >= distance)
                return &entry.mesh;
        }
        return &set.lods.back().mesh;
    };

    CHECK(set.lods.size() == 1);
    CHECK(select_lod(0.0f)->index_count == 1000);
    CHECK(select_lod(50.0f)->index_count == 1000);
    CHECK(select_lod(9999.0f)->index_count == 1000);
}

TEST_CASE("LOD: multiple LODs sorted by cutoff", "[lod]") {
    LODSet set;
    // Out of order.
    set.lods.push_back(make_entry(100, 600.0f));  // low detail
    set.lods.push_back(make_entry(1000, 100.0f)); // high detail
    set.lods.push_back(make_entry(500, 300.0f));   // medium detail

    // The finest first. A limit of 0 means none, and comes last.
    std::sort(set.lods.begin(), set.lods.end(), [](const LODEntry& a, const LODEntry& b) {
        if (a.cutoff == 0.0f) return false;
        if (b.cutoff == 0.0f) return true;
        return a.cutoff < b.cutoff;
    });

    REQUIRE(set.lods.size() == 3);
    CHECK(set.lods[0].cutoff == 100.0f);
    CHECK(set.lods[0].mesh.index_count == 1000);
    CHECK(set.lods[1].cutoff == 300.0f);
    CHECK(set.lods[1].mesh.index_count == 500);
    CHECK(set.lods[2].cutoff == 600.0f);
    CHECK(set.lods[2].mesh.index_count == 100);
}

TEST_CASE("LOD: distance-based selection", "[lod]") {
    LODSet set;
    set.lods.push_back(make_entry(1000, 100.0f)); // high detail, cutoff 100
    set.lods.push_back(make_entry(500, 300.0f));   // medium detail, cutoff 300
    set.lods.push_back(make_entry(100, 600.0f));   // low detail, cutoff 600

    auto select_lod = [&](f32 distance) -> const GPUMesh* {
        for (const auto& entry : set.lods) {
            if (entry.cutoff == 0.0f || entry.cutoff >= distance)
                return &entry.mesh;
        }
        return &set.lods.back().mesh;
    };

    SECTION("close range selects high detail") {
        CHECK(select_lod(0.0f)->index_count == 1000);
        CHECK(select_lod(50.0f)->index_count == 1000);
    }

    SECTION("exactly at cutoff boundary selects that LOD") {
        CHECK(select_lod(100.0f)->index_count == 1000);
        CHECK(select_lod(300.0f)->index_count == 500);
        CHECK(select_lod(600.0f)->index_count == 100);
    }

    SECTION("just beyond cutoff selects next LOD") {
        CHECK(select_lod(100.1f)->index_count == 500);
        CHECK(select_lod(300.1f)->index_count == 100);
    }

    SECTION("beyond all cutoffs returns lowest detail") {
        CHECK(select_lod(601.0f)->index_count == 100);
        CHECK(select_lod(9999.0f)->index_count == 100);
    }

    SECTION("mid-range distances") {
        CHECK(select_lod(200.0f)->index_count == 500);
        CHECK(select_lod(450.0f)->index_count == 100);
    }
}

TEST_CASE("a mesh is drawn a little beyond its last cutoff, and an icon does not end it", "[lod]") {
    // Four fifths of the way on which the original lets it fade.
    const f32 beyond = MESH_DISSOLVE * (1.0f - MESH_DISSOLVE_CUTOFF);
    for (const f32 cutoff : {100.0f, 215.0f, 600.0f, 1000.0f}) {
        CAPTURE(cutoff);
        CHECK(mesh_in_reach(cutoff, 0.0f));
        CHECK(mesh_in_reach(cutoff, cutoff));
        CHECK(mesh_in_reach(cutoff, cutoff + beyond - 0.1f));
        CHECK_FALSE(mesh_in_reach(cutoff, cutoff + beyond + 0.1f));
        CHECK_FALSE(mesh_in_reach(cutoff, cutoff + 10 * MESH_DISSOLVE));
        CHECK(mesh_dissolve(cutoff, cutoff) == 1.0f);
        CHECK(mesh_dissolve(cutoff, cutoff + MESH_DISSOLVE / 2) == 0.5f);
        CHECK(mesh_dissolve(cutoff, cutoff + 2 * MESH_DISSOLVE) == 0.0f);

        // One that stays longer than its icon takes to come has both.
        const f32 icon_from = cutoff / 2, max_zoom = 4 * cutoff;
        const f32 between = (icon_from + cutoff) / 2;
        CHECK(StrategicIconRenderer::fade_threshold_reached(between, icon_from, max_zoom));
        CHECK(mesh_in_reach(cutoff, between));
    }
    // Without a limit in the blueprint, and still not for ever (exe 0x007e57c2).
    CHECK(mesh_in_reach(-1.0f, MESH_DISSOLVE - 1.1f));
    CHECK_FALSE(mesh_in_reach(-1.0f, MESH_DISSOLVE - 0.9f));
}

TEST_CASE("the last cutoff is that of a unit's mesh, or of the mesh a script gives it", "[lod]") {
    osc::lua::LuaState lua;
    lua_State* L = lua.raw();
    blueprints::BlueprintStore store(L);
    REQUIRE(lua.do_string(R"(__blueprints = {
        ship = {BlueprintId = 'ship', Display = {MeshBlueprint = '/units/ship/Ship_mesh'}},
        dummy = {BlueprintId = 'dummy', Display = {MeshBlueprint = '/units/dummy/dummy_mesh'}},
        ['/units/ship/ship_mesh'] = {LODs = {{LODCutoff = 200}, {LODCutoff = 600}}},
        ['/units/ship/ship_wreck'] = {LODs = {{LODCutoff = 200}, {}}},
        ['/env/tree_prop.bp'] = {Mesh = {LODs = {{LODCutoff = 40}, {LODCutoff = 165}}}}}
    )"));
    for (const char* id : {"ship", "dummy"}) {
        lua_getglobal(L, "__blueprints");
        lua_pushstring(L, id);
        lua_rawget(L, -2);
        store.register_blueprint(L, blueprints::BlueprintType::Unit, lua_gettop(L));
        lua_pop(L, 2);
    }
    MeshCache meshes;
    meshes.init(VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, nullptr, &store);
    const int top = lua_gettop(L);
    CHECK(meshes.last_cutoff("ship", L) == 600.0f);
    CHECK(meshes.last_cutoff("ship", L) == 600.0f); // kept
    CHECK(meshes.last_cutoff("/units/ship/Ship_mesh", L) == 600.0f);
    CHECK(meshes.last_cutoff("/units/ship/ship_wreck", L) == 1000.0f); // what it has unstated
    CHECK(meshes.last_cutoff("/env/tree_prop.bp", L) == 165.0f);
    CHECK_FALSE(meshes.last_cutoff("dummy", L)); // its mesh is in no file
    CHECK_FALSE(meshes.last_cutoff("no such unit", L));
    CHECK(lua_gettop(L) == top);
}
