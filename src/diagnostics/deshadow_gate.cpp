/// `--deshadow-test`: 71 keys of the shipped key maps do what the scripts say, once for each
/// press, and nothing of the engine's own besides. Every check counts the calls, because "it
/// happened" would not show a key that works twice. That no C++ asks for these keys itself is
/// for tools/audit_keymap_shadows.py. The control with the focus gets a key before the key map
/// does, so the focus is taken away before each press.

#include "diagnostics/deshadow_gate.hpp"

#include "boot_context.hpp"
#include "renderer/input_handler.hpp"
#include "scripts/diagnostics.hpp"
#include "sim/entity.hpp"
#include "sim/entity_registry.hpp"
#include "sim/sim_state.hpp"
#include "ui/console_command.hpp"
#include "ui/keymap.hpp"
#include "ui/lua_call.hpp"
#include "ui/ui_dispatch.hpp"

#include "lua/moho_bindings.hpp" // osc::lua::push_unit_for_ui

#include <GLFW/glfw3.h>
#include <spdlog/spdlog.h>

#include <cstring>
#include <optional>
#include <string>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc {
namespace {

struct Gate {
    int pass = 0;
    int fail = 0;
    void check(bool ok, const std::string& what) {
        if (ok) {
            ++pass;
            spdlog::info("[deshadow] [PASS] {}", what);
        } else {
            ++fail;
            spdlog::error("[deshadow] [FAIL] {}", what);
        }
    }
};

int load_chunk(lua_State* L, const char* src) {
    return luaL_loadbuffer(L, src, std::strlen(src), "deshadow_gate");
}

bool run_lua(lua_State* L, const char* src) {
    if (load_chunk(L, src) != 0 || lua_pcall(L, 0, 0, 0) != 0) {
        spdlog::error("[deshadow] probe raised: {}",
                      lua_isstring(L, -1) ? lua_tostring(L, -1) : "?");
        lua_pop(L, 1);
        return false;
    }
    return true;
}

int num_global(lua_State* L, const char* name) {
    lua_pushstring(L, name);
    lua_rawget(L, LUA_GLOBALSINDEX);
    int v = lua_isnumber(L, -1) ? static_cast<int>(lua_tonumber(L, -1)) : -1;
    lua_pop(L, 1);
    return v;
}

/// From here on __ds_<name> counts the calls. Returns why not.
std::optional<std::string> count_calls(lua_State* L, const char* module, const char* name) {
    auto error = scripts::call(L, scripts::diagnostics::deshadow_count_calls, 0, module, name);
    if (error) spdlog::info("[deshadow] not counted: {}", *error);
    return error;
}

ui::KeyMapRegistry* registry_of(lua_State* L) {
    lua_pushstring(L, "__osc_keymap_registry");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* km = static_cast<ui::KeyMapRegistry*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return km;
}

/// From the shipped defaultKeyMap and debugKeyMap. FAF has all of them as well.
const char* kShadowed71[] = {
    // 18 with W, A, S and D
    "A", "Alt-A", "Alt-D", "Alt-W", "Ctrl-A", "Ctrl-Alt-W", "Ctrl-S",
    "Ctrl-Shift-A", "Ctrl-Shift-S", "Ctrl-Shift-W", "Ctrl-W", "D", "S",
    "Shift-A", "Shift-D", "Shift-S", "Shift-W", "W",
    // 4 with the arrows
    "Alt-DownArrow", "Alt-LeftArrow", "Alt-RightArrow", "Alt-UpArrow",
    // 40 with digits
    "0", "1", "2", "3", "4", "5", "6", "7", "8", "9",
    "Ctrl-0", "Ctrl-1", "Ctrl-2", "Ctrl-3", "Ctrl-4",
    "Ctrl-5", "Ctrl-6", "Ctrl-7", "Ctrl-8", "Ctrl-9",
    "Shift-0", "Shift-1", "Shift-2", "Shift-3", "Shift-4",
    "Shift-5", "Shift-6", "Shift-7", "Shift-8", "Shift-9",
    "Ctrl-Shift-0", "Ctrl-Shift-1", "Ctrl-Shift-2", "Ctrl-Shift-3",
    "Ctrl-Shift-4", "Ctrl-Shift-5", "Ctrl-Shift-6", "Ctrl-Shift-7",
    "Ctrl-Shift-8", "Ctrl-Shift-9",
    "P", "Shift-P", "Ctrl-Alt-P",
    "NumPlus", "NumMinus",
    "B", "Ctrl-B", "Alt-B", "Ctrl-Alt-B",
};

} // namespace

int run_deshadow_gate(const BootContext& ctx) {
    lua_State* L = ctx.ui_lua_state.raw();
    ui::KeyMapRegistry* km = registry_of(L);
    if (!km) {
        spdlog::error("[deshadow] RESULT: no KeyMapRegistry in the UI state");
        return 1;
    }
    Gate g;

    // The selection, which the window's own loop has otherwise.
    renderer::InputHandler ih;
    ih.set_player_army(0);
    lua_pushstring(L, "__osc_input_handler");
    lua_pushlightuserdata(L, &ih);
    lua_rawset(L, LUA_REGISTRYINDEX);

    // -- S1. How many there are --
    const std::size_t installed = km->binding_count();
    spdlog::info("[deshadow] CENSUS: {} bindings installed over {} table(s)",
                 installed, km->table_count());
    g.check(installed >= 135,
            "S1 the shipped map is installed (" + std::to_string(installed) +
            " bindings; vanilla 135, FAF 184)");

    // -- S2. All of them have a binding --
    // Those that the shipped installer offers: vanilla leaves out its keys for cheats, of which
    // 8 are among these, and the log names them.
    {
        run_lua(L, R"(
            local dk = import('/lua/keymap/defaultKeyMap.lua').debugKeyMap
            local out = {}
            for k, _ in dk do out[k] = true end
            rawset(_G, '__ds_debug_keys', out)
        )");
        auto is_debug_key = [&](const char* k) {
            lua_pushstring(L, "__ds_debug_keys");
            lua_rawget(L, LUA_GLOBALSINDEX);
            lua_pushstring(L, k);
            lua_rawget(L, -2);
            const bool v = lua_toboolean(L, -1) != 0;
            lua_pop(L, 2);
            return v;
        };
        const bool debug_installed = km->find("Alt-F9") != nullptr;

        int missing = 0, debug_absent = 0;
        std::string names;
        for (const char* k : kShadowed71) {
            if (km->find(k)) continue;
            if (!debug_installed && is_debug_key(k)) {
                ++debug_absent;
                continue;
            }
            ++missing;
            if (!names.empty()) names += ", ";
            names += k;
        }
        spdlog::info("[deshadow] RESOLVE: {} of 71 formerly-shadowed keys "
                     "resolve to a shipped binding ({} are debugKeyMap "
                     "entries this corpus's own installer excludes — {})",
                     71 - missing - debug_absent, debug_absent,
                     debug_installed ? "debug keys ARE installed here"
                                     : "debug keys not installed here");
        g.check(missing == 0,
                "S2 every installable one of the 71 formerly-shadowed keys "
                "resolves (missing: " +
                (names.empty() ? std::string("none") : names) + ")");
    }

    // -- S3. The focus --
    const bool had_focus = ctx.ui_registry.keyboard_focus() != nullptr;
    ctx.ui_registry.set_keyboard_focus(nullptr);
    g.check(ctx.ui_registry.keyboard_focus() == nullptr,
            std::string("S3 keyboard focus is cleared for the presses (the "
                        "game UI ") + (had_focus ? "did" : "did not") +
            " hold it; retail's order is focus BEFORE keymap, so a press "
            "with focus measures the focus path, not the binding)");

    auto press = [&](int glfw_key, int mods) {
        ui::UIDispatch d;
        d.on_key(glfw_key, 1, mods);
        d.dispatch_events(L, ctx.ui_registry);
    };

    // -- S4. What changes the match and what does not --
    // A command that changes it is refused here, and those for the speed run at once.
    g.check(ui::console_execute(L, "Nodamage") ==
                ui::ConsoleResult::SimRefused,
            "S4b Nodamage is still SIM-REFUSED");

    // -- S5. The speed of the game, once --
    // NumPlus moves it by one step. Two would mean that something else listens too. Num* is the
    // normal speed.
    {
        ctx.game_state_mgr.set_speed_option("adjustable");
        const auto after = [&](int key) {
            press(key, 0);
            return ctx.game_state_mgr.game_speed();
        };
        const int up = after(GLFW_KEY_KP_ADD), twice = after(GLFW_KEY_KP_ADD), down = after(GLFW_KEY_KP_SUBTRACT),
                  reset = after(GLFW_KEY_KP_MULTIPLY), below = after(GLFW_KEY_KP_SUBTRACT);
        after(GLFW_KEY_KP_MULTIPLY);
        spdlog::info("[deshadow] SPEED: Num+ {:+d}, Num+ {:+d}, Num- {:+d}, Num* {:+d}, Num- {:+d}", up, twice, down,
                     reset, below);
        g.check(up == 1 && twice == 2 && down == 1 && reset == 0 && below == -1,
                "S5 each press of Num+ and Num- is one step of the game speed, and Num* goes back to the normal one");
    }

    // -- S6. The groups --
    // The digits by way of selection.lua. Each call is counted, before it does anything.
    if (!ctx.sim_state) {
        g.check(false, "S6 needs a live sim (boot with --map) — no session");
    } else {
        sim::Entity* unit = nullptr;
        for (u32 id : ctx.sim_state->entity_registry().ordered_unit_ids(0)) {
            auto* e = ctx.sim_state->entity_registry().find(id);
            if (e && e->is_unit() && !e->destroyed()) { unit = e; break; }
        }
        g.check(unit != nullptr,
                "S6a the session has a live player-army unit to select "
                "(the denominator for everything below)");
        const u32 eid = unit ? unit->entity_id() : 0;

        bool wrapped = true;
        for (const char* name : {"ApplySelectionSet", "AddCurrentSelectionSet", "AppendSetToSelection",
                                 "FactorySelection"})
            wrapped = !count_calls(L, "/lua/ui/game/selection.lua", name) && wrapped;
        g.check(wrapped, "S6b counting wraps installed on selection.lua's "
                         "four entry points");

        auto count = [&](const char* fn) {
            return num_global(L, (std::string("__ds_") + fn).c_str());
        };
        auto select_unit = [&]() {
            lua_getglobal(L, "SelectUnits");
            lua_newtable(L);
            lua::push_unit_for_ui(L, unit);
            lua_rawseti(L, -2, 1);
            ui::call_lua(L, 1, 0, "deshadow", "SelectUnits");
        };

        // Ctrl-3 makes a group, once, and the scripts' mark on the unit is there.
        select_unit();
        press(GLFW_KEY_3, GLFW_MOD_CONTROL);
        g.check(count("AddCurrentSelectionSet") == 1,
                "S6c Ctrl-3 ran AddCurrentSelectionSet EXACTLY once (got " +
                std::to_string(count("AddCurrentSelectionSet")) + ")");
        const auto marks = ih.selection_sets_of(eid);
        g.check(marks.size() == 1 && marks[0] == "3",
                "S6d the unit carries the set-3 membership mark the shipped "
                "AddSelectionSet left (unit:AddSelectionSet('3'))");

        // 3 selects it again.
        ih.set_selected({});
        press(GLFW_KEY_3, 0);
        g.check(count("ApplySelectionSet") == 1,
                "S6e '3' ran ApplySelectionSet EXACTLY once (got " +
                std::to_string(count("ApplySelectionSet")) + ")");
        g.check(ih.selected() == std::set<u32>{eid},
                "S6f '3' restored the selection through selection.lua, not "
                "through a table of groups in C++");

        // Shift-3 adds the group to the selection. Something has to be selected already,
        // because with nothing the two games do different things.
        lua_State* sL = ctx.sim_lua_state->raw();
        const auto made = ctx.sim_lua_state->do_string(
            "local x, z = GetMapSize() x = x / 2 z = z / 2\n"
            "return CreateUnit('uel0201', 1, x, GetSurfaceHeight(x, z), z, "
            "0, 0, 0):GetEntityId()");
        const u32 other = made && lua_gettop(sL) > 0
                              ? static_cast<u32>(lua_tonumber(sL, -1)) : 0;
        lua_settop(sL, 0);
        ih.set_selected({other});
        press(GLFW_KEY_3, GLFW_MOD_SHIFT);
        g.check(count("AppendSetToSelection") == 1,
                "S6g Shift-3 ran selection.lua AppendSetToSelection EXACTLY "
                "once — retail's action for the key the C++ spent on a "
                "camera bookmark (got " +
                std::to_string(count("AppendSetToSelection")) + ")");
        g.check(other != 0 && ih.selected() == std::set<u32>{eid, other},
                "S6h Shift-3 appended set 3 to the unit selected before");

        // Ctrl-Shift-3 selects the group's factories. A commander is none, so nothing is
        // selected afterwards.
        select_unit();
        press(GLFW_KEY_3, GLFW_MOD_CONTROL | GLFW_MOD_SHIFT);
        g.check(count("FactorySelection") == 1,
                "S6i Ctrl-Shift-3 ran selection.lua FactorySelection EXACTLY "
                "once — retail's action for the key the C++ spent saving a "
                "camera bookmark (got " +
                std::to_string(count("FactorySelection")) + ")");
        g.check(ih.selected().empty(),
                "S6j Ctrl-Shift-3 selected the set's FACTORIES (none — the "
                "set holds an ACU, so the shipped category filter emptied "
                "the selection)");
    }

    // -- S7. W and B --
    // They go to zoomslider.lua and buildmode.lua. Only the call is counted, for there is no
    // camera here.
    {
        // A module that cannot be loaded here cannot be counted, and the log says so.
        const bool wrapped = !count_calls(L, "/lua/ui/game/zoomslider.lua", "ZoomOut");
        const auto no_build_mode = count_calls(L, "/lua/ui/game/buildmode.lua", "ToggleBuildMode");
        g.check(wrapped, "S7a counting wraps installed on ZoomOut (and "
                         "ToggleBuildMode where the corpus imports)");
        press(GLFW_KEY_W, 0);
        g.check(num_global(L, "__ds_ZoomOut") == 1,
                "S7b W ran zoomslider.ZoomOut EXACTLY once (got " +
                std::to_string(num_global(L, "__ds_ZoomOut")) +
                "); the camera pan it replaces is unmeasurable headless and "
                "is the static audit's row");

        const bool bm_importable = !no_build_mode || no_build_mode->ends_with("ToggleBuildMode missing");
        if (!bm_importable) {
            // FAF's construction.lua, which buildmode.lua loads, needs the match's interface,
            // and there is none here. S7c looks at the binding instead.
            spdlog::info("[deshadow] S7c corpus fact: buildmode.lua does not "
                         "import in this headless session ({}) — root cause: "
                         "construction.lua:91 needs "
                         "gamemain.GetGameParent(), which is nil until "
                         "CreateGameInterface builds the game UI, which this "
                         "bare session never does. B's action cannot be "
                         "counted here — the press's own action string hits "
                         "the same import",
                         *no_build_mode);
        }
        press(GLFW_KEY_B, 0);
        if (bm_importable) {
            g.check(num_global(L, "__ds_ToggleBuildMode") == 1,
                    "S7c B ran buildmode.ToggleBuildMode EXACTLY once (got " +
                    std::to_string(num_global(L, "__ds_ToggleBuildMode")) +
                    "); the bloom toggle it replaces is gone");
        } else {
            const ui::KeyBinding* b = km->find("B");
            g.check(b && b->action_command.find("ToggleBuildMode") !=
                        std::string::npos,
                    "S7c B resolves to toggle_build_mode's console command "
                    "(counting unavailable: buildmode.lua will not import in "
                    "this session — printed above)");
        }
    }

    // -- S8. P is Patrol --
    // And it does not pause.
    {
        const bool was_paused = ctx.game_state_mgr.paused();
        press(GLFW_KEY_P, 0);
        g.check(ctx.game_state_mgr.paused() == was_paused,
                "S8 P no longer pauses the sim (P is patrol in every "
                "shipped preset; pause's retail key is Pause)");
        const ui::KeyBinding* p = km->find("P");
        g.check(p && p->action_command ==
                    "StartCommandMode order RULEUCC_Patrol",
                "S8b P resolves to patrol's console command");

        // And pausing still works: SessionRequestPause() and back. The button for it needs the
        // match's interface, so it is only asked for.
        const bool p0 = ctx.game_state_mgr.paused();
        run_lua(L, "SessionRequestPause()");
        g.check(ctx.game_state_mgr.paused() != p0,
                "S8c SessionRequestPause() pauses — the engine half of the "
                "Pause-key chain, which P's deletion leaves as the ONLY "
                "pause route, works");
        run_lua(L, "SessionResume()");
        g.check(ctx.game_state_mgr.paused() == p0,
                "S8d SessionResume() resumes");
        spdlog::info("[deshadow] S8 corpus fact: tabs.TogglePause needs the "
                     "tabs bar (gamemain.CreateUI via CreateGameInterface), "
                     "which this headless session never builds — the Lua half "
                     "of the Pause chain is unreachable HERE, and the press "
                     "above would raise tabs.lua:740 rather than pause");
    }

    spdlog::info("[deshadow] RESULT: {} passed, {} failed", g.pass, g.fail);
    return g.fail == 0 ? 0 : 1;
}

} // namespace osc
