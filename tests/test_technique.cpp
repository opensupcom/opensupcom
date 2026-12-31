#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include "blueprints/technique_table.hpp"
#include "core/game_profile.hpp"
#include "lua/lua_state.hpp"
#include "vfs/zip_mount.hpp"

#include <cstdlib>
#include <filesystem>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

using osc::blueprints::MeshBucket;
using osc::blueprints::MeshMaterial;
using osc::blueprints::ParamRouting;
using osc::blueprints::PassBlend;
using osc::blueprints::RenderStage;
using osc::blueprints::bucket_for_stage_mask;
using osc::blueprints::find_technique;
using osc::blueprints::material_family_is_implemented;
using osc::blueprints::material_family_name;
using osc::blueprints::read_lod_lookup_name;
using osc::blueprints::read_mesh_sort_order;
using osc::blueprints::resolve_lod_technique;
using Catch::Approx;

namespace {

/// Bit N: pass N writes the alpha by which things glow.
int glow_passes(const osc::blueprints::TechniqueRecord* technique) {
    int mask = 0;
    for (int i = 0; i < technique->pass_count; ++i)
        if (technique->passes[static_cast<size_t>(i)].color_write &
            osc::blueprints::WRITE_A)
            mask |= 1 << i;
    return mask;
}

} // namespace

TEST_CASE("technique table: stage masks and buckets", "[technique]") {
    const auto* unit = find_technique("Unit");
    REQUIRE(unit != nullptr);
    REQUIRE(unit->render_stage == (RenderStage::STAGE_DEPTH |
                                   RenderStage::STAGE_REFLECTION |
                                   RenderStage::STAGE_PRE_WATER |
                                    RenderStage::STAGE_PRE_EFFECT));
    REQUIRE(glow_passes(unit) == 1);
    REQUIRE(unit->bucket() == MeshBucket::Opaque);

    const auto* shield = find_technique("ShieldUEF");
    REQUIRE(shield != nullptr);
    REQUIRE(shield->render_stage ==
            (RenderStage::STAGE_POST_WATER | RenderStage::STAGE_POST_EFFECT));
    REQUIRE(shield->bucket() == MeshBucket::Shields);

    const auto* uw = find_technique("UnderwaterClutter");
    REQUIRE(uw != nullptr);
    REQUIRE(uw->render_stage ==
            (RenderStage::STAGE_PRE_WATER | RenderStage::STAGE_POST_EFFECT));
    REQUIRE(uw->bucket() == MeshBucket::Underwater);

    // In any case, and by the old name.
    REQUIRE(find_technique("unit") == unit);
    REQUIRE(find_technique("TMeshAlpha") == find_technique("NormalMappedAlpha"));
    REQUIRE(find_technique("NoSuchShader") == nullptr);

    // To be seen through is not to glow.
    REQUIRE(glow_passes(find_technique("NormalMappedAlpha")) == 0);
    REQUIRE(glow_passes(find_technique("NormalMappedGlow")) == 1);
    REQUIRE(glow_passes(find_technique("CybranBuild")) == 2);
    REQUIRE(glow_passes(find_technique("OuterCloud")) == 0);
    REQUIRE(glow_passes(find_technique("NukeEMP")) == 1);

    const auto* border = find_technique("MapImager");
    REQUIRE(border != nullptr);
    CHECK(border->render_stage ==
          (RenderStage::STAGE_PRE_WATER | RenderStage::STAGE_PRE_EFFECT));
    CHECK(border->bucket() == MeshBucket::Opaque);
    CHECK(border->material == MeshMaterial::MapImager);
    // Pass 0 writes a zero there, and pass 1 nothing else.
    CHECK(border->passes[1].color_write == osc::blueprints::WRITE_A);
    CHECK(material_family_is_implemented(border->material));
}

TEST_CASE("dominant retail ShaderNames select distinct material programs",
          "[technique][material]") {
    struct Expected {
        const char* shader;
        MeshMaterial material;
    };
    const Expected implemented[] = {
        {"Unit", MeshMaterial::Unit},
        {"VertexNormal", MeshMaterial::VertexNormal},
        {"NormalMappedAlpha", MeshMaterial::NormalMappedAlpha},
        {"UndulatingNormalMappedAlpha",
         MeshMaterial::UndulatingNormalMappedAlpha},
        {"NormalMappedTerrain", MeshMaterial::NormalMappedTerrain},
        {"Aeon", MeshMaterial::Aeon},
        {"Insect", MeshMaterial::Insect},
        {"Seraphim", MeshMaterial::Seraphim},
    };

    for (const auto& expected : implemented) {
        INFO(expected.shader);
        const auto* technique = find_technique(expected.shader);
        REQUIRE(technique != nullptr);
        REQUIRE(technique->material == expected.material);
        REQUIRE(material_family_is_implemented(technique->material));
        REQUIRE(std::string(material_family_name(technique->material)) ==
                expected.shader);
    }

    // The old name is the same row.
    REQUIRE(find_technique("TMeshAlpha")->material ==
            MeshMaterial::NormalMappedAlpha);

    // One whose program we do not have says so.
    const auto* pending = find_technique("UnitPlace");
    REQUIRE(pending != nullptr);
    REQUIRE(pending->material == MeshMaterial::Generic);
    REQUIRE_FALSE(material_family_is_implemented(pending->material));

    // VertexNormal is mixed by its alpha.
    const auto* vertex_normal = find_technique("VertexNormal");
    REQUIRE(vertex_normal->passes[0].blend == PassBlend::Over);
    REQUIRE(std::string(vertex_normal->depth_technique) == "DepthClip");
    REQUIRE(vertex_normal->parameter == ParamRouting::FractionComplete);

    const auto* aeon = find_technique("Aeon");
    REQUIRE(std::string(aeon->environment) == "<aeon>");
    REQUIRE(aeon->parameter == ParamRouting::FractionComplete);

    // Seraphim's parameter goes to the shader.
    const auto* seraphim = find_technique("Seraphim");
    REQUIRE(std::string(seraphim->environment) == "<seraphim>");
    REQUIRE(seraphim->parameter == ParamRouting::FractionComplete);
}

TEST_CASE("the marks of an order fade, grow or shrink as their techniques say", "[technique][material]") {
    const auto kept = osc::game_profile();
    for (const auto profile : {osc::GameProfile::VanillaExe, osc::GameProfile::FafExe}) {
        osc::set_game_profile(profile);
        const auto look = [](const char* name, float away, float age) {
            const auto* row = find_technique(name);
            REQUIRE(row != nullptr);
            CHECK(row->material == MeshMaterial::CommandFeedback);
            return osc::blueprints::command_mark_look(row->passes[0], row->parameter, away, age, 7);
        };
        for (const std::string name : {"CommandFeedback", "CommandFeedback2", "RallyPoint"}) {
            const auto at = [&](float away, float age) { return look(name.c_str(), away, age); };
            const auto born = at(10.5f, 0), gone = at(10.5f, 7), old = at(10.5f, 70);
            // FAF's file leaves out of the second that it lives by its lifetime.
            const bool lives = profile == osc::GameProfile::VanillaExe || name != "CommandFeedback2";
            CHECK((born.size == 1 && born.opacity == 1) == lives);
            CHECK((gone.size == old.size && gone.opacity == old.opacity));
            CHECK(at(510.5f, 0).size == Catch::Approx(8 * born.size)); // to be seen from far up
            CHECK(gone.size == Catch::Approx(name == "CommandFeedback2" ? 1.1f : 0.7f));
            CHECK(gone.opacity == (name == "RallyPoint" ? 1 : 0));
            CHECK(at(10.5f, 3.5f).opacity == Catch::Approx((born.opacity + gone.opacity) / 2));
        }
    }
    osc::set_game_profile(kept);
}

TEST_CASE("a mote is as large as the fraction of its scale and fades in with the rest", "[technique][material]") {
    using osc::blueprints::mote_look;
    for (const float size : {0.084f, 0.21f, 0.5f}) {
        for (int tenths = 0; tenths <= 10; ++tenths) {
            const auto look = mote_look(static_cast<float>(tenths) + size);
            CHECK(look.size == Catch::Approx(size).margin(1e-5));
            CHECK(look.opacity == Catch::Approx(1.0f - 0.1f * static_cast<float>(tenths)).margin(1e-6));
        }
    }
    const auto kept = osc::game_profile();
    osc::set_game_profile(osc::GameProfile::FafExe);
    const auto* row = find_technique("SonanceFade");
    REQUIRE(row != nullptr);
    CHECK(row->bucket() == MeshBucket::Shields);
    CHECK_FALSE(row->casts_shadow());
    osc::set_game_profile(osc::GameProfile::VanillaExe);
    CHECK(find_technique("SonanceFade") == nullptr);
    osc::set_game_profile(kept);
}

TEST_CASE("Seraphim LookupName is per LOD with LOD1 inheritance",
          "[technique][material][seraphim]") {
    osc::lua::LuaState lua;
    auto result = lua.do_string(
        "__blueprints = { ['/units/x/x_mesh'] = { LODs = {"
        "  [1] = { LookupName = '/textures/environment/Falloff_seraphim_lookup.dds' },"
        "  [2] = { LookupName = '/textures/environment/custom_seraphim.dds' },"
        "  [3] = { MeshName = '/units/x/x_lod2.scm' },"
        "} } }");
    REQUIRE(result);

    lua_State* L = lua.raw();
    const int top = lua_gettop(L);
    REQUIRE(read_lod_lookup_name("/units/x/x_mesh", 2, L) ==
            "/textures/environment/custom_seraphim.dds");
    REQUIRE(read_lod_lookup_name("/units/x/x_mesh", 3, L) ==
            "/textures/environment/Falloff_seraphim_lookup.dds");
    REQUIRE(read_lod_lookup_name("/units/nope/nope_mesh", 1, L).empty());
    REQUIRE(lua_gettop(L) == top);
}

TEST_CASE("mesh SortOrder is top-level and defaults to zero",
          "[technique][material][shield]") {
    osc::lua::LuaState lua;
    auto result = lua.do_string(
        "__blueprints = {"
        "  ['/effects/shield_fill_mesh'] = { SortOrder = 999, LODs = {} },"
        "  ['/effects/shield_surface_mesh'] = { SortOrder = 1000, LODs = {} },"
        "  ['/effects/no_sort_mesh'] = { SortOrder = 'late', LODs = {} },"
        "  ['/effects/nan_sort_mesh'] = { SortOrder = 0/0, LODs = {} }"
        "}");
    REQUIRE(result);

    lua_State* L = lua.raw();
    const int top = lua_gettop(L);
    CHECK(read_mesh_sort_order("/effects/shield_fill_mesh", L) ==
          Approx(999.0f));
    CHECK(read_mesh_sort_order("/effects/shield_surface_mesh", L) ==
          Approx(1000.0f));
    CHECK(read_mesh_sort_order("/effects/no_sort_mesh", L) == Approx(0.0f));
    CHECK(read_mesh_sort_order("/effects/nan_sort_mesh", L) == Approx(0.0f));
    CHECK(read_mesh_sort_order("/effects/missing_mesh", L) == Approx(0.0f));
    CHECK(lua_gettop(L) == top);
}

TEST_CASE("playtest mesh-material set has recovered programs and routing",
          "[technique][material]") {
    struct Expected {
        const char* requested;
        MeshMaterial material;
        PassBlend blend;
        ParamRouting parameter;
    };
    const Expected expected[] = {
        {"NukeEMP", MeshMaterial::NukeEMP, PassBlend::Over, ParamRouting::Default},
        {"NukeUEF", MeshMaterial::NukeUEF, PassBlend::Over, ParamRouting::Default},
        {"TMeshOuterCloud", MeshMaterial::OuterCloud, PassBlend::Over, ParamRouting::Default},
        {"TMeshGlow", MeshMaterial::NormalMappedGlow, PassBlend::Off, ParamRouting::FractionComplete},
        {"AlphaFade", MeshMaterial::AlphaFade, PassBlend::Over, ParamRouting::FractionComplete},
        {"TMeshNoLighting", MeshMaterial::Flat, PassBlend::Off, ParamRouting::FractionComplete},
        {"TMeshNoNormals", MeshMaterial::VertexNormal, PassBlend::Over,
         ParamRouting::FractionComplete},
        {"BlackenedNormalMappedAlpha",
         MeshMaterial::BlackenedNormalMappedAlpha, PassBlend::Off, ParamRouting::FractionComplete},
        {"Wreckage", MeshMaterial::Wreckage, PassBlend::Off, ParamRouting::Default},
        {"UEFBuild", MeshMaterial::UEFBuild, PassBlend::Over, ParamRouting::FractionComplete},
        {"UEFBuildCube", MeshMaterial::UEFBuildCube, PassBlend::Over, ParamRouting::FractionComplete},
        {"CybranBuild", MeshMaterial::CybranBuild, PassBlend::Over, ParamRouting::FractionComplete},
        {"ShieldCybran", MeshMaterial::ShieldCybran, PassBlend::Over, ParamRouting::Health},
    };
    for (const auto& row : expected) {
        INFO(row.requested);
        const auto* technique = find_technique(row.requested);
        REQUIRE(technique != nullptr);
        REQUIRE(technique->material == row.material);
        REQUIRE(technique->passes[0].blend == row.blend);
        REQUIRE(technique->parameter == row.parameter);
        REQUIRE(material_family_is_implemented(technique->material));
    }
}

TEST_CASE("rows: SeraphimBuild and PhaseShield are recovered programs",
          "[technique][material]") {
    // SeraphimBuild: one pass, mixed, by FractionComplete, with a depth technique of its own.
    const auto* sb = find_technique("SeraphimBuild");
    REQUIRE(sb != nullptr);
    REQUIRE(sb->material == MeshMaterial::SeraphimBuild);
    REQUIRE(sb->bucket() == MeshBucket::Opaque);
    REQUIRE(sb->passes[0].blend == PassBlend::Over);
    REQUIRE(sb->parameter == ParamRouting::FractionComplete);
    REQUIRE(std::string(sb->depth_technique) == "SeraphimBuildDepth");
    REQUIRE(material_family_is_implemented(sb->material));
    REQUIRE(std::string(material_family_name(sb->material)) ==
            "SeraphimBuild");

    // PhaseShield: two passes, the unit's and the shield's, without a parameter.
    const auto* ps = find_technique("PhaseShield");
    REQUIRE(ps != nullptr);
    REQUIRE(ps->material == MeshMaterial::PhaseShield);
    REQUIRE(ps->bucket() == MeshBucket::Opaque);
    REQUIRE(ps->pass_count == 2);
    REQUIRE(ps->passes[0].blend == PassBlend::Off);
    REQUIRE(ps->passes[1].blend == PassBlend::Over);
    REQUIRE(ps->parameter == ParamRouting::Default);
    REQUIRE(std::string(ps->depth_technique) == "Depth");
    REQUIRE(material_family_is_implemented(ps->material));
    REQUIRE(std::string(material_family_name(ps->material)) == "PhaseShield");
}

TEST_CASE("UEF shield rows preserve their recovered render contracts",
          "[technique][material][shield]") {
    const auto* dome = find_technique("ShieldUEF");
    REQUIRE(dome != nullptr);
    CHECK(dome->material == MeshMaterial::ShieldUEF);
    CHECK(dome->bucket() == MeshBucket::Shields);
    CHECK(dome->passes[0].blend == PassBlend::Over);
    CHECK(dome->parameter == ParamRouting::Health);
    CHECK(material_family_is_implemented(dome->material));
    CHECK(dome->passes[0].color_write != 0);

    const auto* fill = find_technique("ShieldFill");
    REQUIRE(fill != nullptr);
    CHECK(fill->material == MeshMaterial::ShieldFill);
    CHECK(fill->bucket() == MeshBucket::Shields);
    CHECK(fill->passes[0].blend == PassBlend::Off);
    CHECK(fill->parameter == ParamRouting::Health);
    CHECK(material_family_is_implemented(fill->material));
    CHECK(fill->passes[0].color_write == 0); // depth only

    const auto* impact = find_technique("ShieldImpact");
    REQUIRE(impact != nullptr);
    CHECK(impact->material == MeshMaterial::ShieldImpact);
    CHECK(impact->bucket() == MeshBucket::Shields);
    CHECK(impact->passes[0].blend == PassBlend::Add);
    CHECK(material_family_is_implemented(impact->material));
    CHECK(impact->passes[0].color_write != 0);
}

TEST_CASE("bucket_for_stage_mask maps pairs of passes", "[technique]") {
    REQUIRE(bucket_for_stage_mask(RenderStage::STAGE_PRE_WATER |
                                  RenderStage::STAGE_PRE_EFFECT) ==
            MeshBucket::Opaque);
    REQUIRE(bucket_for_stage_mask(RenderStage::STAGE_PRE_WATER |
                                  RenderStage::STAGE_POST_EFFECT) ==
            MeshBucket::Underwater);
    REQUIRE(bucket_for_stage_mask(RenderStage::STAGE_POST_WATER |
                                  RenderStage::STAGE_PRE_EFFECT) ==
            MeshBucket::Transparent);
    REQUIRE(bucket_for_stage_mask(RenderStage::STAGE_POST_WATER |
                                  RenderStage::STAGE_POST_EFFECT) ==
            MeshBucket::Shields);
    REQUIRE(bucket_for_stage_mask(RenderStage::STAGE_DEPTH) ==
            MeshBucket::None);
}

namespace {

// Runs a .bp of the game and puts its table into __blueprints[key].
bool load_bp(osc::lua::LuaState& state, const osc::vfs::ZipMount& zm,
             const char* archive_path, const char* key) {
    lua_State* L = state.raw();
    auto data = zm.read_file(archive_path);
    if (!data) return false;

    auto setup = state.do_string(
        "for _, n in {'MeshBlueprint','UnitBlueprint','ProjectileBlueprint'} do\n"
        "  rawset(_G, n, function(t) rawset(_G, '__captured_bp', t) return t end)\n"
        "end\n"
        "rawset(_G, 'Sound', function(t) return t end)\n"
        "if rawget(_G, '__blueprints') == nil then rawset(_G, '__blueprints', {}) end");
    if (!setup) {
        setup.error();
        return false;
    }

    std::string chunk(data->begin(), data->end());
    int lerr = luaL_loadbuffer(L, chunk.data(), chunk.size(), archive_path);
    if (lerr != 0) {
        printf("load_bp %s syntax error: %s\n", archive_path,
               lua_tostring(L, -1));
        lua_pop(L, 1);
        return false;
    }
    if (lua_pcall(L, 0, 0, 0) != 0) {
        printf("load_bp %s run error: %s\n", archive_path,
               lua_tostring(L, -1));
        lua_pop(L, 1);
        return false;
    }

    lua_getglobal(L, "__captured_bp");
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return false; }
    lua_getglobal(L, "__blueprints");
    lua_pushstring(L, key);
    lua_pushvalue(L, -3);
    lua_rawset(L, -3);
    lua_pop(L, 2);

    lua_pushnil(L);
    lua_setglobal(L, "__captured_bp");
    return true;
}

} // namespace

TEST_CASE("ShaderName parsed from real retail blueprints", "[technique]") {
    namespace fs = std::filesystem;
    // With the game only (FA_PATH).
    const char* fa = std::getenv("FA_PATH");
    if (!fa || !*fa) {
        WARN("FA_PATH not set; skipping");
        return;
    }
    const fs::path fa_gamedata = fs::path(fa) / "gamedata";
    if (!fs::exists(fa_gamedata / "units.scd")) {
        WARN("retail FA gamedata not present; skipping");
        return;
    }

    osc::vfs::ZipMount units(fa_gamedata / "units.scd");
    osc::vfs::ZipMount effects(fa_gamedata / "effects.scd");
    osc::lua::LuaState lua;
    lua_State* L = lua.raw();
    (void)L;

    // The mesh is within the unit's blueprint, at Display.Mesh.
    REQUIRE(load_bp(lua, units, "/units/UEL0001/UEL0001_unit.bp",
                    "/units/uel0001/uel0001_unit.bp"));
    {
        lua_getglobal(L, "__blueprints");
        lua_pushstring(L, "/units/uel0001/uel0001_unit.bp");
        lua_gettable(L, -2);
        lua_pushstring(L, "Display");
        lua_rawget(L, -2);
        REQUIRE(lua_istable(L, -1));
        lua_pushstring(L, "Mesh");
        lua_rawget(L, -2);
        REQUIRE(lua_istable(L, -1));
        lua_getglobal(L, "__blueprints");
        lua_pushstring(L, "/units/uel0001/uel0001_mesh");
        lua_pushvalue(L, -3);
        lua_rawset(L, -3);
        lua_pop(L, 3);
    }

    REQUIRE(load_bp(lua, units, "/units/UEL0001/UEL0001_PhaseShield_mesh.bp",
                    "/units/uel0001/uel0001_phaseshield_mesh"));
    REQUIRE(load_bp(
        lua, effects, "/effects/Entities/AeonShield01/AeonShield01_mesh.bp",
        "/effects/entities/aeonshield01/aeonshield01_mesh"));

    // a unit
    const auto* rec = resolve_lod_technique("/units/uel0001/uel0001_mesh", 1, L);
    REQUIRE(rec != nullptr);
    REQUIRE(std::string(rec->name) == "Unit");
    REQUIRE(rec->bucket() == MeshBucket::Opaque);

    // its own shield
    rec = resolve_lod_technique("/units/uel0001/uel0001_phaseshield_mesh", 1, L);
    REQUIRE(rec != nullptr);
    REQUIRE(std::string(rec->name) == "PhaseShield");
    REQUIRE(rec->bucket() == MeshBucket::Opaque);

    // a dome
    rec = resolve_lod_technique(
        "/effects/entities/aeonshield01/aeonshield01_mesh", 1, L);
    REQUIRE(rec != nullptr);
    REQUIRE(std::string(rec->name) == "ShieldAeon");
    REQUIRE(rec->bucket() == MeshBucket::Shields);
    REQUIRE(rec->render_stage ==
            (RenderStage::STAGE_REFLECTION | RenderStage::STAGE_POST_WATER |
             RenderStage::STAGE_POST_EFFECT));

    // An unknown one is nullptr.
    REQUIRE(resolve_lod_technique("/units/nope/nope_mesh", 1, L) == nullptr);
}
