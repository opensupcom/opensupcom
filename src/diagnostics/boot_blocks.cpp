/// Short parts of main(): the first run, the loading screen, `--builder-debug`, `--instrument`,
/// `--dump-deprecated`, `--ownership-report`.

#include "diagnostics/gates.hpp"

#include "lua/deprecated_bindings.hpp"
#include "lua/init_loader.hpp"
#include "lua/lua_state.hpp"
#include "lua/smoke_test.hpp"
#include "renderer/renderer.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/spdlog.h>

#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

namespace osc::diagnostics {

int run_dump_deprecated_block(void) {
    std::printf("# deprecated bindings — table<TAB>name\n");
    std::printf("# The shipped Lua defines each of these itself, so our C++ "
                "copy is believed unreachable. Instrumented, not removed.\n");
    for (const auto& d : osc::lua::deprecated_bindings())
        std::printf("%s\t%s\n", d.table ? d.table : "<global>", d.name);
    return 0;
}

int run_first_run_missing_content_block(osc::lua::InitConfig& config) {
    // Nothing set up yet, or set up and gone.
    if (config.fa_path.empty()) {
        spdlog::error("FA installation path not found. Set --fa-path or "
                      "OSC_FA_PATH, or ensure fa_path.lua exists under the "
                      "FAF data directory ({}).",
                      config.faf_data_path.empty() ? "set by --faf-data" : config.faf_data_path.string());
    } else {
        spdlog::error("The configured Forged Alliance folder is no longer "
                      "usable: {}, or FAF's is not: {}. A visible launch would "
                      "reopen setup; nobody sees this one, so set --fa-path and "
                      "--faf-data to where they are now.",
                      config.fa_path.string(), config.faf_data_path.string());
    }
    return 1;
}

void run_first_run_setup_log_block(void) {
    spdlog::info("first run: no usable content configured — opening setup");
}

void run_builder_debug_block(void) {
    spdlog::set_level(spdlog::level::debug);
    spdlog::info("Builder debug mode enabled — verbose logging active");
}

void run_boot_renderer_map_block(const char*& g_loading_message,
                                 osc::renderer::Renderer*& boot_renderer) {
    g_loading_message = "map";
    boot_renderer->present_loading_frame(g_loading_message);
}

void run_boot_renderer_interface_block(const char*& g_loading_message,
                                       osc::renderer::Renderer*& boot_renderer) {
    g_loading_message = "interface";
    boot_renderer->present_loading_frame(g_loading_message);
}

int run_ownership_report_block(osc::lua::LuaState& ui_lua_state) {
    // Which functions belong to the engine and which to the scripts, asked of the running
    // program. Reading the files does not tell, because a function of a module does not get
    // into _G.
    spdlog::info("=== OWNERSHIP REPORT [INTERIM_CURRENT_BOOT] ===");
    spdlog::info("This is not the whole surface. It observes ONE state (user) after a boot that does not run the full "
                 "SessionInit -> userInit -> globalInit chain, and its coverage check reads __modules, which is the IMPORT cache and cannot see "
                 "doscript execution at all. --dump-bindings-live has the functions of both states.");
    int c_owned = 0, lua_owned = 0, absent = 0, undecided = 0;
    auto probe = [&](lua_State* L, const char* state_name) {
        for (const auto& d : osc::lua::deprecated_bindings()) {
            lua_State* S = L;
            if (d.table) {
                lua_pushstring(S, "moho");
                lua_rawget(S, LUA_GLOBALSINDEX);
                if (!lua_istable(S, -1)) { lua_pop(S, 1); continue; }
                lua_pushstring(S, d.table);
                lua_rawget(S, -2);
                lua_remove(S, -2);
                if (!lua_istable(S, -1)) { lua_pop(S, 1); continue; }
                lua_pushstring(S, d.name);
                lua_rawget(S, -2);
                lua_remove(S, -2);
            } else {
                lua_pushstring(S, d.name);
                lua_rawget(S, LUA_GLOBALSINDEX);
            }
            const char* owner = nullptr;
            if (lua_isfunction(S, -1)) {
                owner = lua_iscfunction(S, -1) ? "C" : "Lua";
            } else if (!lua_isnil(S, -1)) {
                owner = lua_typename(S, lua_type(S, -1));
            }
            lua_pop(S, 1);
            std::string label = d.table ? std::string(d.table) + "." + d.name
                                        : std::string(d.name);
            if (!owner) { absent++; continue; }
            const bool is_c = std::strcmp(owner, "C") == 0;
            if (d.table) {
                // Cannot be told this way: the scripts put their methods on the class and not
                // into moho.<table>.
                undecided++;
                continue;
            }
            if (is_c) c_owned++; else lua_owned++;
            spdlog::info("  [INTERIM] {:<5} {:<45} owner={}{}", state_name, label,
                         owner,
                         is_c ? "   <-- ours is the live one (see coverage)"
                              : "   Lua-owned HERE — may be the shipped Lua, or our own uimain->_G hoist (main.cpp); not decidable from this report");
        }
    };
    // A name may look like the engine's because the file that defines it has not been loaded.
    // So the log says which files are.
    {
        const char* mods[] = {"/lua/ui/uimain.lua",
                              "/lua/system/Localization.lua",
                              "/lua/ui/game/gamemain.lua",
                              "/lua/ui/game/orders.lua",
                              "/lua/ui/lobby/lobby.lua"};
        lua_State* S = ui_lua_state.raw();
        lua_pushstring(S, "__modules");
        lua_rawget(S, LUA_GLOBALSINDEX);
        const bool have = lua_istable(S, -1);
        for (const char* m : mods) {
            bool loaded = false;
            if (have) {
                lua_pushstring(S, m);
                lua_rawget(S, -2);
                loaded = lua_istable(S, -1);
                lua_pop(S, 1);
            }
            spdlog::info("  module {:<34} loaded={}", m, loaded);
        }
        lua_pop(S, 1);
    }
    probe(ui_lua_state.raw(), "user");
    spdlog::info("OWNERSHIP (globals only): C-owned={} Lua-owned={} "
                 "absent={} | method rows not decidable here={}",
                 c_owned, lua_owned, absent, undecided);
    spdlog::info("A C-owned global means the shipped Lua never displaced "
                 "our binding, so `shadowed` is wrong for it and deleting "
                 "it would remove the only implementation — BUT only trust "
                 "that where the defining module shows loaded=true above.");
    return 0;
}

void run_instrument_block(std::unique_ptr<osc::lua::SmokeTestHarness>& instrument_harness,
                          osc::lua::LuaState& ui_lua_state,
                          std::unique_ptr<osc::lua::LuaState>& sim_lua_state) {
    instrument_harness = std::make_unique<osc::lua::SmokeTestHarness>();
    instrument_harness->activate();
    instrument_harness->install_panic_handler(ui_lua_state.raw());
    instrument_harness->install_global_interceptor(ui_lua_state.raw());
    instrument_harness->install_all_method_interceptors(ui_lua_state.raw());
    if (sim_lua_state) {
        instrument_harness->install_panic_handler(sim_lua_state->raw());
        instrument_harness->install_global_interceptor(sim_lua_state->raw());
        instrument_harness->install_all_method_interceptors(sim_lua_state->raw());
    }
    spdlog::info("Instrumented mode active — smoke report on exit");
}

} // namespace osc::diagnostics
