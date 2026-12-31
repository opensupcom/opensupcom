#include "lua/sim_loader.hpp"
#include "scripts/embedded_script.hpp"
#include "scripts/game.hpp"
#include "lua/loader_trace.hpp"
#include "lua/deprecated_bindings.hpp"
#include "lua/lua_state.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/sim_state.hpp"
#include "vfs/virtual_file_system.hpp"

#include <array>
#include <cstring>
#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::lua {

Result<void> SimLoader::boot_sim(LuaState& state,
                                  const vfs::VirtualFileSystem& vfs,
                                  sim::SimState& sim) {
    spdlog::info("Booting simulation environment...");

    register_moho_bindings(state, sim);

    register_sim_bindings(state, sim);

    // After all bindings have been registered: logs calls of those that the scripts define
    // themselves.
    if (const int n = install_deprecation_wrappers(state.raw(), "sim"))
        spdlog::info("Instrumented {} deprecated sim bindings", n);

    // Files that retail loads from the engine as well; the scripts of units and of the AI
    // expect their tables of buffs, platoons and builders. InitialRegistration keeps them from
    // warning of names that are there twice.
    {
        state.do_string("rawset(_G, 'InitialRegistration', false)");
        const char* system_files[] = {
            "/lua/system/BuffBlueprints.lua",
            "/lua/system/GlobalPlatoonTemplate.lua",
            "/lua/system/GlobalBuilderTemplate.lua",
            "/lua/system/GlobalBuilderGroup.lua",
            "/lua/system/GlobalBaseTemplate.lua",
        };
        for (const char* file : system_files) {
            auto file_data = vfs.read_file(file);
            if (!file_data) continue;
            auto r = state.do_buffer(file_data->data(), file_data->size(),
                                     (std::string("@") + file).c_str());
            if (!r) {
                spdlog::warn("{} error: {}", file, r.error().message);
            } else {
                spdlog::info("  Loaded: {}", file);
            }
        }
    }

    // The scripts of the simulation. It loads globalInit.lua itself, which makes the classes.
    set_next_load_role(LoadRole::Root, "/lua/SimInit.lua");
    auto data = vfs.read_file("/lua/simInit.lua");
    if (!data) {
        return Error("simInit.lua not found in VFS");
    }

    auto result =
        state.do_buffer(data->data(), data->size(), "@/lua/simInit.lua");
    if (!result) {
        spdlog::error("simInit.lua failed: {}", result.error().message);
        return Error("simInit.lua failed: " + result.error().message);
    }
    // Its hook file, which doscript would have run.
    set_next_parent_span(last_finalized_span());
    run_schook_hooks(state.raw(), "/lua/simInit.lua", 0);
    spdlog::info("  Loaded: /lua/simInit.lua");

    // The engine loads this one, after globalInit.lua has made the classes: GetPersonality
    // reads it.
    {
        constexpr const char* path = "/lua/aipersonality.lua";
        auto personality_data = vfs.read_file(path);
        if (!personality_data)
            return Error("aipersonality.lua not found in VFS");
        auto personality_result = state.do_buffer(
            personality_data->data(), personality_data->size(),
            "@/lua/aipersonality.lua");
        if (!personality_result)
            return Error("aipersonality.lua failed: " +
                         personality_result.error().message);
        spdlog::info("  Loaded: {}", path);
    }

    {
        auto armor_data = vfs.read_file("/lua/armordefinition.lua");
        if (armor_data) {
            state.do_buffer(armor_data->data(), armor_data->size(),
                            "@/lua/armordefinition.lua");
            lua_pushstring(state.raw(), "armordefinition");
            lua_rawget(state.raw(), LUA_GLOBALSINDEX);
            if (lua_istable(state.raw(), -1)) {
                sim.armor_definition().load_from_lua(state.raw());
                spdlog::info("  Loaded armor definitions ({} types)",
                              sim.armor_definition().size());
            }
            lua_pop(state.raw(), 1);
        }
    }

    // The types of ground. Before Projectile.lua, which asks for one as soon as it is loaded.
    // Which of them nobody can enter goes to the path tables.
    std::array<bool, 256> terrain_blocking{};
    load_terrain_types(state, vfs, &terrain_blocking);
    sim.set_terrain_blocking(terrain_blocking);

    // The AI's own files: templates of platoons, builders and bases, in FAF's order. A broken
    // one does not stop the others.
    {
        const char* ai_dirs[] = {
            "/lua/AI/PlatoonTemplates",
            "/lua/AI/AIBuilders",
            "/lua/AI/AIBaseTemplates",
        };
        for (const char* dir : ai_dirs) {
            auto files = vfs.find_files(dir, "*.lua");
            size_t loaded = 0;
            for (const auto& file : files)
                if (!scripts::call(state.raw(), scripts::game::preload, 0, file)) loaded++;
            spdlog::info("  AI preload: {} ({} of {} files)", dir, loaded,
                         files.size());
        }
    }

    sim.read_site_rules(); // here, where it is the same with and without a screen

    spdlog::info("Sim environment ready.");
    return {};
}

namespace {

/// Leaves a class of the game's scripts on the stack, or nothing and says so.
bool push_class(lua_State* L, const char* module, const char* name) {
    const char* file = std::strrchr(module, '/') + 1;
    if (auto error = scripts::call(L, scripts::game::load_class, 1, module, name)) {
        spdlog::warn("{} import failed: {}", file, *error);
        return false;
    }
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        spdlog::warn("{} import: {} class NOT found", file, name);
        return false;
    }
    spdlog::info("{} import: {} class available", file, name);
    return true;
}

} // namespace

void SimLoader::load_classes(LuaState& state) {
    lua_State* L = state.raw();
    // Units and props that have no class of their own get these. Without them they would only
    // have the engine's methods, and nothing on the map could be reclaimed.
    if (push_class(L, "/lua/sim/Unit.lua", "Unit")) lua_setglobal(L, "__unit_class");
    if (push_class(L, "/lua/sim/Prop.lua", "Prop")) lua_setglobal(L, "__prop_class");
    // These are kept where no script sees them.
    for (const auto& [module, name, key] : {std::array{"/lua/platoon.lua", "Platoon", "__platoon_class"},
                                            std::array{"/lua/sim/weapon.lua", "Weapon", "__weapon_class"},
                                            std::array{"/lua/sim/Blip.lua", "Blip", "__blip_class"}}) {
        if (!push_class(L, module, name)) continue;
        lua_pushstring(L, key);
        lua_insert(L, -2);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
}

void SimLoader::run_ticks(sim::SimState& sim, u32 count) {
    for (u32 i = 0; i < count; i++) {
        sim.tick();
    }
}

} // namespace osc::lua
