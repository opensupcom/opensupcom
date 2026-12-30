#include "lua/scenario_loader.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "map/heightmap.hpp"
#include "map/scmap_parser.hpp"
#include "map/terrain.hpp"
#include "sim/prop.hpp"
#include "sim/sim_state.hpp"
#include "vfs/virtual_file_system.hpp"

#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::lua {

namespace {

/// Empty if it is no text.
std::string read_string_field(lua_State* L, int table_idx, const char* key) {
    lua_pushstring(L, key);
    lua_gettable(L, table_idx);
    std::string result;
    if (lua_isstring(L, -1)) {
        result = lua_tostring(L, -1);
    }
    lua_pop(L, 1);
    return result;
}

std::vector<std::string> extract_armies(lua_State* L, int scenario_idx) {
    std::vector<std::string> armies;

    lua_pushstring(L, "Configurations");
    lua_gettable(L, scenario_idx);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return armies; }
    int configs_idx = lua_gettop(L);

    lua_pushstring(L, "standard");
    lua_gettable(L, configs_idx);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return armies; }
    int standard_idx = lua_gettop(L);

    lua_pushstring(L, "teams");
    lua_gettable(L, standard_idx);
    if (!lua_istable(L, -1)) { lua_pop(L, 3); return armies; }
    int teams_idx = lua_gettop(L);

    lua_pushnumber(L, 1);
    lua_gettable(L, teams_idx);
    if (!lua_istable(L, -1)) { lua_pop(L, 4); return armies; }
    int team1_idx = lua_gettop(L);

    lua_pushstring(L, "armies");
    lua_gettable(L, team1_idx);
    if (!lua_istable(L, -1)) { lua_pop(L, 5); return armies; }
    int armies_idx = lua_gettop(L);

    for (int i = 1; ; i++) {
        lua_pushnumber(L, i);
        lua_gettable(L, armies_idx);
        if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            break;
        }
        if (lua_isstring(L, -1)) {
            armies.emplace_back(lua_tostring(L, -1));
        }
        lua_pop(L, 1);
    }

    lua_pop(L, 5); // configs, standard, teams, team1, armies
    return armies;
}

/// The armies of civilians, Configurations.standard.customprops.ExtraArmies: one text with
/// spaces between the names (exe 0x007c5177). What the map says; the options of the match
/// decide whether they are there.
std::vector<std::string> extract_extra_armies(lua_State* L, int scenario_idx) {
    std::vector<std::string> extras;

    lua_pushstring(L, "Configurations");
    lua_gettable(L, scenario_idx);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return extras; }
    int configs_idx = lua_gettop(L);

    lua_pushstring(L, "standard");
    lua_gettable(L, configs_idx);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return extras; }
    int standard_idx = lua_gettop(L);

    lua_pushstring(L, "customprops");
    lua_gettable(L, standard_idx);
    if (!lua_istable(L, -1)) { lua_pop(L, 3); return extras; }
    int props_idx = lua_gettop(L);

    lua_pushstring(L, "ExtraArmies");
    lua_gettable(L, props_idx);
    if (lua_isstring(L, -1)) {
        const std::string decl = lua_tostring(L, -1);
        size_t i = 0;
        while (i < decl.size()) {
            while (i < decl.size() && decl[i] == ' ') ++i;
            size_t j = i;
            while (j < decl.size() && decl[j] != ' ') ++j;
            if (j > i) extras.emplace_back(decl.substr(i, j - i));
            i = j;
        }
    }

    lua_pop(L, 4); // ExtraArmies, customprops, standard, configs
    return extras;
}

} // namespace

Result<ScenarioMetadata> ScenarioLoader::load_scenario(
    LuaState& state,
    const vfs::VirtualFileSystem& vfs,
    const std::string& scenario_path,
    sim::SimState& sim) {

    spdlog::info("Loading scenario: {}", scenario_path);

    lua_State* L = state.raw();

    // The functions that scenario files are written with, GROUP, VECTOR3 and so on, come from
    // the game's own /lua/dataInit.lua.
    {
        auto di = vfs.read_file("/lua/dataInit.lua");
        if (!di) {
            return Error("/lua/dataInit.lua not found in VFS — the scenario "
                         "format constructors (STRING/VECTOR3/GROUP/...) come "
                         "from it and the save file cannot be read without "
                         "them");
        }
        auto r = state.do_buffer(di->data(), di->size(), "@/lua/dataInit.lua");
        if (!r) {
            return Error("dataInit.lua failed: " + r.error().message);
        }
    }

    auto scenario_data = vfs.read_file(scenario_path);
    if (!scenario_data) {
        return Error("Scenario file not found in VFS: " + scenario_path);
    }

    auto exec_result = state.do_buffer(
        scenario_data->data(), scenario_data->size(),
        ("@" + scenario_path).c_str());
    if (!exec_result) {
        return Error("Failed to execute scenario: " + exec_result.error().message);
    }

    lua_getglobal(L, "ScenarioInfo");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return Error("ScenarioInfo global not set by scenario file");
    }
    int si_idx = lua_gettop(L);

    ScenarioMetadata meta;
    meta.name = read_string_field(L, si_idx, "name");
    meta.type = read_string_field(L, si_idx, "type");
    meta.scmap_path = read_string_field(L, si_idx, "map");
    meta.save_path = read_string_field(L, si_idx, "save");
    meta.script_path = read_string_field(L, si_idx, "script");

    lua_pushstring(L, "size");
    lua_gettable(L, si_idx);
    if (lua_istable(L, -1)) {
        int size_idx = lua_gettop(L);
        lua_pushnumber(L, 1);
        lua_gettable(L, size_idx);
        meta.map_width = static_cast<u32>(lua_tonumber(L, -1));
        lua_pop(L, 1);

        lua_pushnumber(L, 2);
        lua_gettable(L, size_idx);
        meta.map_height = static_cast<u32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
    }
    lua_pop(L, 1); // size table

    meta.armies = extract_armies(L, si_idx);
    meta.extra_armies = extract_extra_armies(L, si_idx);

    lua_pop(L, 1); // ScenarioInfo

    spdlog::info("  Map: {} ({}x{}), type: {}", meta.name,
                 meta.map_width, meta.map_height, meta.type);
    if (!meta.armies.empty()) {
        spdlog::info("  Armies: {} ({} extra/civilian declared)",
                     meta.armies.size(), meta.extra_armies.size());
    }

    if (meta.scmap_path.empty()) {
        return Error("ScenarioInfo.map is empty");
    }

    auto scmap_data = vfs.read_file(meta.scmap_path);
    if (!scmap_data) {
        return Error("SCMAP file not found in VFS: " + meta.scmap_path);
    }

    std::vector<u8> scmap_bytes(scmap_data->begin(), scmap_data->end());
    auto parse_result = map::parse_scmap(scmap_bytes);
    if (!parse_result) {
        return Error("Failed to parse SCMAP: " + parse_result.error().message);
    }

    auto& scmap = parse_result.value();
    spdlog::info("  Heightmap: {}x{}, scale: {}, water: {}",
                 scmap.map_width + 1, scmap.map_height + 1,
                 scmap.height_scale,
                 scmap.has_water ? scmap.water_elevation : 0.0f);

    map::Heightmap heightmap(scmap.map_width, scmap.map_height,
                              scmap.height_scale,
                              std::move(scmap.heightmap));

    f32 water_elev = scmap.has_water ? scmap.water_elevation : 0.0f;
    auto terrain = std::make_unique<map::Terrain>(
        std::move(heightmap), water_elev, scmap.has_water);

    if (!scmap.strata.empty()) {
        std::vector<map::StratumInfo> strata_info;
        strata_info.reserve(scmap.strata.size());
        for (auto& s : scmap.strata)
            strata_info.push_back({s.albedo_path, s.albedo_scale, s.normal_path, s.normal_scale});
        terrain->set_strata(std::move(strata_info),
                            std::move(scmap.blend_dds_0),
                            std::move(scmap.blend_dds_1));
        spdlog::info("  Terrain strata: {} layers, blend0={} bytes, blend1={} bytes",
                     terrain->strata().size(),
                     terrain->blend_dds_0().size(),
                     terrain->blend_dds_1().size());
    }

    if (!scmap.decals.empty()) {
        std::vector<map::DecalInfo> albedo_decals;
        std::vector<map::NormalDecalInfo> normal_decals;

        map::split_scmap_decals(scmap.decals, albedo_decals, normal_decals);

        terrain->set_decals(std::move(albedo_decals));
        terrain->set_normal_decals(std::move(normal_decals));
        spdlog::info("  Terrain decals: {} albedo, {} normal",
                     terrain->decals().size(), terrain->normal_decals().size());
    }

    // The type of ground of each ogrid, which is a TypeCode of /lua/TerrainTypes.lua.
    if (!scmap.terrain_types.empty()) {
        terrain->set_terrain_types(std::move(scmap.terrain_types));
        spdlog::info("  Terrain types: {} cells", terrain->terrain_types().size());
    }

    // Sun, shadow, ambient light and fog.
    terrain->set_lighting(scmap.lighting);
    terrain->set_contour_map(scmap.contour, scmap.water_deep_elevation);
    terrain->set_sky(std::move(scmap.sky));

    // See map/water_props.hpp.
    terrain->set_water_props(scmap.water_props);
    terrain->set_water_masks(std::move(scmap.water_foam),
                             std::move(scmap.water_flatness),
                             std::move(scmap.water_depth_bias));

    terrain->set_env_cubemaps(scmap.env_cubemaps);
    terrain->set_terrain_shader(scmap.terrain_shader);

    // The props become entities in SimLoader::boot_sim: what one is worth its script works out,
    // and there are no scripts yet.
    terrain->set_map_props(std::move(scmap.props));

    sim.set_terrain(std::move(terrain));
    sim.build_pathfinding_grid();
    sim.build_visibility_grid();
    sim.build_spatial_grid();

    // The part of the map that is played on is set before any script runs (exe 0x0074c4de): the
    // scenario's PlayableArea, else the whole map.
    {
        f32 px0 = 0.0f, pz0 = 0.0f;
        f32 px1 = static_cast<f32>(sim.terrain()->map_width());
        f32 pz1 = static_cast<f32>(sim.terrain()->map_height());
        lua_getglobal(L, "ScenarioInfo");
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "PlayableArea");
            lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                f32 v[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                bool all_numbers = true;
                for (int i = 0; i < 4; ++i) {
                    lua_rawgeti(L, -1, i + 1);
                    if (!lua_isnumber(L, -1)) all_numbers = false;
                    else v[i] = static_cast<f32>(lua_tonumber(L, -1));
                    lua_pop(L, 1);
                }
                if (all_numbers) {
                    px0 = v[0]; pz0 = v[1]; px1 = v[2]; pz1 = v[3];
                }
            }
            lua_pop(L, 1); // PlayableArea
        }
        lua_pop(L, 1); // ScenarioInfo
        if (sim.set_playable_rect(px0, pz0, px1, pz1)) {
            spdlog::info("  Playable rect: ({:.0f},{:.0f}) - ({:.0f},{:.0f})",
                         px0, pz0, px1, pz1);
        } else {
            spdlog::warn("  Scenario PlayableArea invalid; using full map");
            sim.set_playable_rect(
                0.0f, 0.0f, static_cast<f32>(sim.terrain()->map_width()),
                static_cast<f32>(sim.terrain()->map_height()));
        }
    }

    return meta;
}

Result<ScenarioMetadata> ScenarioLoader::read_scenario_metadata(
    const vfs::VirtualFileSystem& vfs, const std::string& scenario_path) {

    auto scenario_data = vfs.read_file(scenario_path);
    if (!scenario_data) {
        return Error("Scenario file not found in VFS: " + scenario_path);
    }
    // As in load_scenario.
    auto di = vfs.read_file("/lua/dataInit.lua");
    if (!di) {
        return Error("/lua/dataInit.lua not found in VFS");
    }

    LuaState scratch;
    auto r0 = scratch.do_buffer(di->data(), di->size(), "@/lua/dataInit.lua");
    if (!r0) {
        return Error("dataInit.lua failed: " + r0.error().message);
    }
    auto r1 = scratch.do_buffer(scenario_data->data(), scenario_data->size(),
                                ("@" + scenario_path).c_str());
    if (!r1) {
        return Error("Failed to execute scenario: " + r1.error().message);
    }

    lua_State* L = scratch.raw();
    lua_getglobal(L, "ScenarioInfo");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return Error("ScenarioInfo global not set by scenario file");
    }
    int si_idx = lua_gettop(L);

    ScenarioMetadata meta;
    meta.name = read_string_field(L, si_idx, "name");
    meta.type = read_string_field(L, si_idx, "type");
    meta.scmap_path = read_string_field(L, si_idx, "map");
    meta.save_path = read_string_field(L, si_idx, "save");
    meta.script_path = read_string_field(L, si_idx, "script");

    lua_pushstring(L, "size");
    lua_gettable(L, si_idx);
    if (lua_istable(L, -1)) {
        int size_idx = lua_gettop(L);
        lua_pushnumber(L, 1);
        lua_gettable(L, size_idx);
        meta.map_width = static_cast<u32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        lua_pushnumber(L, 2);
        lua_gettable(L, size_idx);
        meta.map_height = static_cast<u32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
    }
    lua_pop(L, 1); // size
    if (auto info = read_lua_value(L, si_idx)) meta.info = std::move(*info);
    lua_pop(L, 1); // ScenarioInfo

    return meta;
}

} // namespace osc::lua
