/// `--keymap-test`: from a key to what it does. If no binding fits, nothing happens and nothing
/// is logged, so every step is checked by itself.

#include "diagnostics/keymap_gate.hpp"

#include "boot_context.hpp"
#include "scripts/diagnostics.hpp"
#include "ui/console_command.hpp"
#include "ui/console_var.hpp"
#include "ui/keymap.hpp"
#include "ui/ui_dispatch.hpp"

#include <GLFW/glfw3.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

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
            spdlog::info("[keymap] [PASS] {}", what);
        } else {
            ++fail;
            spdlog::error("[keymap] [FAIL] {}", what);
        }
    }

    void eq(const std::string& got, const std::string& want,
            const std::string& what) {
        check(got == want,
              what + " -> got '" + got + "', want '" + want + "'");
    }
};

/// Lua 5.0 has no luaL_loadstring.
int load_chunk(lua_State* L, const char* src) {
    return luaL_loadbuffer(L, src, std::strlen(src), "keymap_gate");
}

ui::KeyMapRegistry* registry_of(lua_State* L) {
    lua_pushstring(L, "__osc_keymap_registry");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* km = static_cast<ui::KeyMapRegistry*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return km;
}

} // namespace

int run_keymap_gate(const BootContext& ctx) {
    lua_State* L = ctx.ui_lua_state.raw();
    ui::KeyMapRegistry* km = registry_of(L);
    if (!km) {
        spdlog::error("[keymap] RESULT: no KeyMapRegistry in the UI state");
        return 1;
    }

    Gate g;

    // -- A. There are names of keys --
    // Everything below looks something up there.
    const std::size_t names = km->key_name_count();
    spdlog::info("[keymap] CENSUS: {} key names loaded from "
                 "/lua/keymap/keyNames.lua", names);
    g.check(names >= 100,
            "A1 keyNames.lua loaded (" + std::to_string(names) +
            " names, the shipped file has 165)");
    if (names == 0) {
        spdlog::error("[keymap] RESULT: 0 names — nothing else can be measured");
        return 1;
    }

    // -- B. Eleven names --
    // As the game spells them.
    g.eq(km->key_name(GLFW_KEY_ESCAPE, 0), "Esc", "B1 Esc");            // was Escape
    g.eq(km->key_name(GLFW_KEY_S, GLFW_MOD_SUPER), "", "B1 Cmd-S is no key of the game's");
    g.eq(km->key_name(GLFW_KEY_UP, 0), "UpArrow", "B2 UpArrow");        // was Up
    g.eq(km->key_name(GLFW_KEY_DOWN, 0), "DownArrow", "B3 DownArrow");  // was Down
    g.eq(km->key_name(GLFW_KEY_LEFT, 0), "LeftArrow", "B4 LeftArrow");  // was Left
    g.eq(km->key_name(GLFW_KEY_RIGHT, 0), "RightArrow", "B5 RightArrow");
    g.eq(km->key_name(GLFW_KEY_LEFT_BRACKET, 0), "LeftBracket",
         "B6 LeftBracket");                                            // was LBracket
    g.eq(km->key_name(GLFW_KEY_KP_ADD, 0), "NumPlus", "B7 NumPlus");   // was NumpadPlus
    g.eq(km->key_name(GLFW_KEY_KP_SUBTRACT, 0), "NumMinus", "B8 NumMinus");
    g.eq(km->key_name(GLFW_KEY_KP_MULTIPLY, 0), "NumStar", "B9 NumStar");
    g.eq(km->key_name(GLFW_KEY_KP_DIVIDE, 0), "NumSlash", "B10 NumSlash");
    g.eq(km->key_name(GLFW_KEY_GRAVE_ACCENT, 0), "Tilde", "B11 Tilde"); // was Grave

    // -- C. With Ctrl, Shift and Alt --
    g.eq(km->key_name(GLFW_KEY_1, GLFW_MOD_CONTROL | GLFW_MOD_SHIFT),
         "Ctrl-Shift-1", "C1 Ctrl-Shift-1");
    g.eq(km->key_name(GLFW_KEY_PERIOD, GLFW_MOD_ALT), "Alt-Period",
         "C2 Alt-Period");
    g.eq(km->key_name(GLFW_KEY_C, GLFW_MOD_CONTROL | GLFW_MOD_SHIFT | GLFW_MOD_ALT),
         "Ctrl-Shift-Alt-C", "C3 Ctrl-Shift-Alt-C");
    g.check(km->key_name(GLFW_KEY_LEFT_SHIFT, GLFW_MOD_SHIFT).empty(),
            "C4 a bare modifier press has no key name");

    // -- D. The extra key beside the left Shift --
    // GLFW calls it WORLD_1 (161) and Windows 0xE2. FAF has the name Chevron for it and vanilla
    // none. It must never be RightShift.
    const std::string world1 = km->key_name(161, 0);
    g.check(world1 != "RightShift",
            "D1 WORLD_1 is not RightShift (got '" + world1 + "')");
    const bool corpus_names_e2 = !world1.empty();
    if (corpus_names_e2) {
        g.eq(world1, "Chevron", "D2 WORLD_1 -> Chevron (this corpus names 0xE2)");
    } else {
        spdlog::info("[keymap] D2 skipped by CORPUS, not by choice: this "
                     "install's keyNames.lua has no entry for 0xE2 "
                     "(VK_OEM_102). Vanilla ships 165 names and none of them is "
                     "Chevron; FAF ships 166 and the extra one is.");
    }

    // -- E. RawKeyCode is Windows' number --
    // keybindings.lua looks the name up by it. Sent by a real event.
    {
        const auto error = scripts::run(L, scripts::diagnostics::keymap_catch_key);
        if (error) spdlog::error("[keymap] E setup Lua error: {}", *error);
        ui::UIDispatch d;
        d.on_key(GLFW_KEY_ESCAPE, 1, 0);
        d.dispatch_events(L, ctx.ui_registry);

        auto num = [&](const char* name) {
            lua_pushstring(L, name);
            lua_rawget(L, LUA_GLOBALSINDEX);
            int v = static_cast<int>(lua_tonumber(L, -1));
            lua_pop(L, 1);
            return v;
        };
        const int raw = num("__kg_raw");
        const int code = num("__kg_code");
        g.check(!error, "E0 the capture control was created");
        g.check(raw == 0x1B,
                "E1 event.RawKeyCode is the VK (got " + std::to_string(raw) +
                ", want 27 = 0x1B; the GLFW code is 256)");
        g.check(code == 0x1B,
                "E2 event.KeyCode is 27 too (got " + std::to_string(code) + ")");

        // Delete is where the two part: saveload.lua compares KeyCode with the toolkit's 127.
        d.on_key(GLFW_KEY_DELETE, 1, 0);
        d.dispatch_events(L, ctx.ui_registry);
        g.check(num("__kg_raw") == 0x2E && num("__kg_code") == 127,
                "E3 Delete is RawKeyCode " + std::to_string(num("__kg_raw")) +
                    " (want 46) and KeyCode " +
                    std::to_string(num("__kg_code")) + " (want 127)");

        load_chunk(L,
            "local c = rawget(_G, '__kg_ctl')\n"
            "if c then c:AbandonFocus() c:Destroy() end\n"
            "rawset(_G, '__kg_ctl', nil)\n");
        lua_pcall(L, 0, 0, 0);
    }

    // -- F. The game's own map is installed --
    // And how many bindings that are.
    const std::size_t installed = km->binding_count();
    spdlog::info("[keymap] INSTALL: {} bindings in {} table(s) after session "
                 "start", installed, km->table_count());
    g.check(installed > 0,
            "F1 the engine-side install put a NON-ZERO number of shipped "
            "bindings in the registry (" + std::to_string(installed) + ")");

    // As many as the scripts have handed over.
    {
        const int err = load_chunk(L,
            "local n = 0\n"
            "for k, v in import('/lua/keymap/keymapper.lua').GetKeyMappings() "
            "do n = n + 1 end\n"
            "rawset(_G, '__kg_expect', n)\n");
        bool ran = (err == 0) && (lua_pcall(L, 0, 0, 0) == 0);
        if (!ran) lua_pop(L, 1);
        lua_pushstring(L, "__kg_expect");
        lua_rawget(L, LUA_GLOBALSINDEX);
        const std::size_t expect = static_cast<std::size_t>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        g.check(ran && expect > 0,
                "F2 keymapper.GetKeyMappings() returns a non-empty table (" +
                std::to_string(expect) + " entries) — the denominator");
        g.check(installed == expect,
                "F8 the install DROPPED NOTHING: " + std::to_string(installed) +
                " bindings for " + std::to_string(expect) + " shipped entries");
    }

    // F9. Only logged: vanilla leaves out its keys for cheats, and FAF does not.
    spdlog::info("[keymap] INSTALL: debug keys {} in the engine-side install "
                 "(Alt-F9 = debug_open_lua_debugger) — vanilla's keymapper "
                 "gates them behind DebugFacilitiesEnabled(), FAF's merges "
                 "them unconditionally",
                 km->find("Alt-F9") ? "PRESENT" : "absent");

    // Ctrl-Shift and a digit selects a group's factories.
    {
        const ui::KeyBinding* b = km->find("Ctrl-Shift-1");
        g.check(b != nullptr, "F3 'Ctrl-Shift-1' resolves to a binding");
        if (b) {
            g.check(b->action_command.find("FactorySelection(1)") !=
                        std::string::npos,
                    "F4 'Ctrl-Shift-1' carries fac_group1's console command "
                    "(got '" + b->action_command + "')");
        }
        const ui::KeyBinding* m = km->find("M");
        g.check(m && m->action_command == "StartCommandMode order RULEUCC_Move",
                std::string("F5 'M' carries move's console command (got '") +
                (m ? m->action_command : "<no binding>") + "')");
    }

    // Keys that repeat while they are held. Which of them do is up to the game: vanilla and
    // older FAF have two, current FAF none.
    //   F6, F6b   the ones that the game has, if any
    //   F6c, F6d  one of our own that repeats, and one that does not
    //   F7        attack does not
    {
        // First how many there are.
        std::size_t repeating = 0, total = 0;
        std::string repeat_key;
        for (const auto& t : km->tables())
            for (const auto& b : t.bindings) {
                ++total;
                if (b.key_repeat) {
                    ++repeating;
                    if (repeat_key.empty()) repeat_key = b.key_name;
                }
            }
        spdlog::info("[keymap] CENSUS: {} of {} installed bindings carry "
                     "keyRepeat = true{}", repeating, total,
                     repeating ? (" (first: '" + repeat_key + "')")
                               : " — this corpus asks for no auto-repeat at "
                                 "all, so F6/F6b have no subject and only the "
                                 "engine arm below is asserted");
        g.check(total > 0,
                "F6 denominator: the install is not empty (" +
                    std::to_string(total) + " bindings)");

        if (repeating > 0) {
            const ui::KeyBinding* r = km->find(repeat_key);
            g.check(r && r->key_repeat,
                    "F6 '" + repeat_key + "' round-trips keyRepeat = true out "
                    "of the shipped table into the binding record");
            g.check(km->dispatch(L, repeat_key, /*is_repeat=*/true),
                    "F6b a held '" + repeat_key + "' (keyRepeat) FIRES on the "
                    "auto-repeat");
        }

        // Our own, by the scripts' own function.
        const int err = load_chunk(L,
            "IN_AddKeyMapTable({\n"
            "  ['Ctrl-Alt-F12'] = {action = "
            "'UI_Lua LOG(\"osc keymap repeat probe\")', keyRepeat = true},\n"
            "  ['Ctrl-Alt-F11'] = {action = "
            "'UI_Lua LOG(\"osc keymap plain probe\")'},\n"
            "})\n");
        const bool installed = (err == 0) && (lua_pcall(L, 0, 0, 0) == 0);
        if (!installed) {
            spdlog::error("[keymap] F6c probe install raised: {}",
                          lua_isstring(L, -1) ? lua_tostring(L, -1) : "?");
            lua_pop(L, 1);
        }
        g.check(installed, "F6c the probe table installed through the shipped "
                           "IN_AddKeyMapTable global");
        const ui::KeyBinding* rp = km->find("Ctrl-Alt-F12");
        const ui::KeyBinding* np = km->find("Ctrl-Alt-F11");
        g.check(rp && rp->key_repeat && np && !np->key_repeat,
                "F6c the engine READ keyRepeat off a retail-shaped value "
                "(repeat binding " +
                    std::string(rp ? (rp->key_repeat ? "true" : "false")
                                   : "<absent>") +
                    ", plain binding " +
                    std::string(np ? (np->key_repeat ? "true" : "false")
                                   : "<absent>") + ")");
        g.check(km->dispatch(L, "Ctrl-Alt-F12", /*is_repeat=*/true),
                "F6d and the flag CHANGES THE DISPATCH: the keyRepeat binding "
                "fires on an auto-repeat");
        g.check(!km->dispatch(L, "Ctrl-Alt-F11", /*is_repeat=*/true),
                "F6e while its sibling without the flag does not");

        const ui::KeyBinding* a = km->find("A");   // attack, no keyRepeat
        g.check(a && !a->key_repeat,
                "F7 'A' (attack) does not repeat");
        g.check(!km->dispatch(L, "A", /*is_repeat=*/true),
                "F7b a held 'A' (no keyRepeat) does NOT fire on the repeat");
        g.check(km->dispatch(L, "A", /*is_repeat=*/false),
                "F7c but 'A' does fire on the first press");
    }

    // -- G. IN_ClearKeyMap, IN_AddKeyMapTable, IN_RemoveKeyMapTable --
    // As the lobby calls them.
    {
        const int err = load_chunk(L,
            "rawset(_G, '__kg_ok', false)\n"
            "local km = import('/lua/keymap/keymapper.lua')\n"
            "IN_ClearKeyMap()\n"
            "IN_AddKeyMapTable(km.GetKeyMappings(true))\n"   // cheats on
            "rawset(_G, '__kg_ok', true)\n");
        const bool ran = (err == 0) && (lua_pcall(L, 0, 0, 0) == 0);
        if (!ran) {
            spdlog::error("[keymap] G lobby-shaped install raised: {}",
                          lua_isstring(L, -1) ? lua_tostring(L, -1) : "?");
            lua_pop(L, 1);
        }
        g.check(ran, "G1 the lobby's exact sequence runs without raising "
                     "(IN_ClearKeyMap then IN_AddKeyMapTable)");
        const std::size_t with_debug = km->binding_count();
        spdlog::info("[keymap] INSTALL: {} bindings after the lobby-shaped "
                     "reinstall with cheats enabled", with_debug);
        g.check(km->table_count() == 1,
                "G2 IN_ClearKeyMap dropped the previous tables (" +
                std::to_string(km->table_count()) + " table(s) now)");
        // With `true` the keys for cheats are there in both games.
        g.check(km->find("Alt-F9") != nullptr,
                "G3 a debug binding is present once cheats are on (" +
                std::to_string(with_debug) + " bindings)");
        g.check(with_debug >= installed,
                "G4 the cheat-enabled map is a superset (" +
                std::to_string(with_debug) + " >= " +
                std::to_string(installed) + ")");

        // With another table than the one that was added, as uimain.lua does it.
        const int err2 = load_chunk(L,
            "local keyMap = import('/lua/keymap/defaultKeyMap.lua')\n"
            "IN_RemoveKeyMapTable(keyMap.debugKeyMap)\n");
        const bool ran2 = (err2 == 0) && (lua_pcall(L, 0, 0, 0) == 0);
        if (!ran2) lua_pop(L, 1);
        const std::size_t after = km->binding_count();
        g.check(ran2, "G5 uimain.lua's IN_RemoveKeyMapTable(debugKeyMap) runs");
        g.check(after < with_debug,
                "G6 it removed bindings BY KEY (" + std::to_string(with_debug) +
                " -> " + std::to_string(after) + "); a pointer-identity match "
                "would have removed 0");
        g.check(km->find("Alt-F9") == nullptr,
                "G7 the debug binding is gone");
        g.check(km->find("M") != nullptr,
                "G8 and the non-debug bindings survived");
    }

    // -- H. Console commands --
    {
        auto num = [&](const char* name) {
            lua_pushstring(L, name);
            lua_rawget(L, LUA_GLOBALSINDEX);
            int v = static_cast<int>(lua_tonumber(L, -1));
            lua_pop(L, 1);
            return v;
        };
        auto run = [&](const char* chunk) {
            const int e = load_chunk(L, chunk);
            if (e != 0 || lua_pcall(L, 0, 0, 0) != 0) {
                spdlog::error("[keymap] H probe raised: {}",
                              lua_isstring(L, -1) ? lua_tostring(L, -1) : "?");
                lua_pop(L, 1);
                return false;
            }
            return true;
        };

        run("rawset(_G, '__kg_t3', 0)\n"
            "ConExecute('UI_Lua rawset(_G, \"__kg_t3\", 1)')\n");
        g.check(num("__kg_t3") == 1, "H1 ConExecute runs a UI_Lua chunk");

        // In any case, for the games' files spell the names in several ways.
        run("rawset(_G, '__kg_t3', 0)\n"
            "ConExecute('ui_lua rawset(_G, \"__kg_t3\", 2)')\n");
        g.check(num("__kg_t3") == 2,
                "H2 lowercase `ui_lua` works (debug_campaign_instawin's "
                "spelling)");
        run("rawset(_G, '__kg_t3', 0)\n"
            "ConExecute('UI_LUA rawset(_G, \"__kg_t3\", 3)')\n");
        g.check(num("__kg_t3") == 3, "H3 uppercase `UI_LUA` works (FAF's)");

        // The one that console.lua calls.
        run("rawset(_G, '__kg_t3', 0)\n"
            "ConExecuteSave('UI_Lua rawset(_G, \"__kg_t3\", 4)')\n");
        g.check(num("__kg_t3") == 4,
                "H4 ConExecuteSave routes through the same dispatcher");

        g.check(run("ConExecute('NoSuchVerbAtAll 1 2 3')"),
                "H5 an unknown verb returns without raising");
        g.check(run("ConExecute('')") && run("ConExecute('   ')"),
                "H6 an empty command returns without raising");

        // An error in the text is reported and not passed on to the script.
        g.check(run("ConExecute('UI_Lua this is not lua')"),
                "H7 a broken UI_Lua chunk does not raise into the caller");

        // What changes the match is refused.
        g.check(ui::console_execute(L, "Nodamage") ==
                    ui::ConsoleResult::SimRefused,
                "H8 a sim-mutating verb is REFUSED, not run inline");
        g.check(ui::console_execute(L, "UI_DumpControls") ==
                    ui::ConsoleResult::NotImplemented,
                "H9 an unbuilt UI verb reports NotImplemented, distinct from "
                "Unknown");
        g.check(ui::console_execute(L, "NoSuchVerbAtAll") ==
                    ui::ConsoleResult::Unknown,
                "H10 a non-retail verb reports Unknown");
        // A variable is stored.
        g.check(ui::console_execute(L, "UI_RenderUnitBars false") ==
                    ui::ConsoleResult::Ran &&
                    !ui::console_var_bool("UI_RenderUnitBars", true),
                "H9b a retail console VARIABLE is parsed and stored, not "
                "logged and dropped");
        g.check(ui::console_execute(L, "ui_selecttolerance 11") ==
                    ui::ConsoleResult::Ran &&
                    ui::console_var_float("ui_SelectTolerance", 0.0f) == 11.0f,
                "H9c ...case-insensitively, and reaches a live consumer");

        // -- From the key to the script --
        // All steps, one after the other.
        const bool e2e_setup = run(
            "rawset(_G, '__kg_e2e', 0)\n"
            "IN_AddKeyMapTable({['Ctrl-Alt-F12'] = "
            "{action = 'UI_Lua rawset(_G, \"__kg_e2e\", 9)', "
            "category = 'ui', order = 1}})\n");
        const std::string e2e_name =
            km->key_name(GLFW_KEY_F12, GLFW_MOD_CONTROL | GLFW_MOD_ALT);
        g.check(e2e_setup && km->find("Ctrl-Alt-F12") != nullptr,
                "H11a the test binding installed");
        g.eq(e2e_name, "Ctrl-Alt-F12",
             "H11b Ctrl+Alt+F12 names the key the table binds");
        // Without a control that has the focus, which would get the key first.
        const bool had_focus = ctx.ui_registry.keyboard_focus() != nullptr;
        ctx.ui_registry.set_keyboard_focus(nullptr);
        {
            ui::UIDispatch d;
            d.on_key(GLFW_KEY_F12, 1, GLFW_MOD_CONTROL | GLFW_MOD_ALT);
            d.dispatch_events(L, ctx.ui_registry);
        }
        g.check(num("__kg_e2e") == 9,
                std::string("H11 END TO END: pressing Ctrl-Alt-F12 ran the "
                            "shipped-shaped binding's console command in the UI "
                            "Lua state (the game UI ") +
                (had_focus ? "did" : "did not") + " hold focus beforehand)");
    }

    // -- I. How many of the shipped actions work --
    // With the match's interface, which several of them need. Built only now, because it
    // captures the input at first.
    ctx.wld_provider.create_game_interface(L, false);
    // Every action of the full map is run, those for cheats too.
    //   REACHED  the command was found, and a script has run
    //   CLEAN    without an error. Some need a selection or an open panel, so not all of the others are faults
    {
        const int err = load_chunk(L,
            "IN_ClearKeyMap()\n"
            "IN_AddKeyMapTable(import('/lua/keymap/keymapper.lua')"
            ".GetKeyMappings(true))\n");
        if (err != 0 || lua_pcall(L, 0, 0, 0) != 0) {
            spdlog::error("[keymap] census install raised: {}",
                          lua_isstring(L, -1) ? lua_tostring(L, -1) : "?");
            lua_pop(L, 1);
        }

        std::vector<std::pair<std::string, std::string>> actions;
        for (const auto& t : km->tables())
            for (const auto& b : t.bindings)
                if (!b.action_command.empty())
                    actions.emplace_back(b.key_name, b.action_command);
        std::sort(actions.begin(), actions.end());

        int reached = 0, clean = 0, lua_error = 0, todo = 0, sim = 0, unknown = 0;
        std::map<std::string, int> unbuilt_by_verb;
        for (const auto& [key, cmd] : actions) {
            switch (ui::console_execute(L, cmd)) {
            case ui::ConsoleResult::Ran:   ++reached; ++clean; break;
            case ui::ConsoleResult::LuaError:
                ++reached;
                ++lua_error;
                spdlog::info("[keymap] ACTIONS:   raised: {} = {}", key, cmd);
                break;
            case ui::ConsoleResult::NotImplemented: {
                ++todo;
                std::size_t sp = cmd.find_first_of(" \t");
                ++unbuilt_by_verb[cmd.substr(0, sp)];
                break;
            }
            case ui::ConsoleResult::SimRefused: ++sim; break;
            case ui::ConsoleResult::Unknown: ++unknown; break;
            case ui::ConsoleResult::Empty: ++unknown; break;
            }
        }

        spdlog::info("[keymap] ACTIONS: {} shipped bindings carry a console "
                     "command", actions.size());
        spdlog::info("[keymap] ACTIONS: REACHED {} (ran shipped Lua), of which "
                     "CLEAN {} and {} raised inside the script",
                     reached, clean, lua_error);
        spdlog::info("[keymap] ACTIONS: NOT-IMPLEMENTED {}, SIM-REFUSED {}, "
                     "UNKNOWN-VERB {}", todo, sim, unknown);
        for (const auto& [verb, n] : unbuilt_by_verb)
            spdlog::info("[keymap] ACTIONS:   unbuilt verb {:<28} {}", verb, n);

        // First: there are enough of them.
        g.check(actions.size() >= 170,
                "I1 the census ran over the full shipped map (" +
                std::to_string(actions.size()) + " actions)");
        g.check(unknown == 0,
                "I2 every shipped action names a verb the table knows (" +
                std::to_string(unknown) + " unknown)");
        g.check(reached >= 60,
                "I3 the dispatcher REACHES shipped Lua for " +
                std::to_string(reached) + " of " +
                std::to_string(actions.size()) + " actions");
    }

    // -- J. Three by name --
    // `mode`, `create_build_template` and `quick_save`. Each is in the map and runs without an
    // error, and the same with a function that does not exist is an error.
    {
        struct NamedAction {
            const char* needle;   // substring of the shipped action command
            const char* command;  // the exact command to re-run
            const char* label;
        };
        const NamedAction actions[] = {
            {"orders.lua\").CycleRetaliateStateUp()",
             "UI_Lua import(\"/lua/ui/game/orders.lua\")"
             ".CycleRetaliateStateUp()",
             "J1 `mode` (CycleRetaliateStateUp — ToggleFireState global)"},
            {"build_templates.lua\").CreateBuildTemplate()",
             "UI_Lua import(\"/lua/ui/game/build_templates.lua\")"
             ".CreateBuildTemplate()",
             "J2 `create_build_template` (GenerateBuildTemplateFromSelection)"},
            {"gamemain.lua\").QuickSave(",
             "UI_Lua import(\"/lua/ui/game/gamemain.lua\")"
             ".QuickSave(LOC(\"<LOC QuickSave>QuickSave\"))",
             "J3 `quick_save` (WorldIsPlaying)"},
        };
        // QuickSave names its folder after the current profile, which the menu would have made.
        const bool profiled = ctx.ui_lua_state.do_string(
            "assert(import('/lua/user/prefs.lua').CreateProfile('Player'))").ok();
        g.check(profiled, "J0 the shipped CreateProfile makes a profile");
        for (const auto& a : actions) {
            // The map really has it.
            bool bound = false;
            for (const auto& t : km->tables())
                for (const auto& b : t.bindings)
                    if (b.action_command.find(a.needle) != std::string::npos)
                        bound = true;
            g.check(bound, std::string(a.label) + " — the shipped map binds "
                          "this action (denominator)");
            g.check(ui::console_execute(L, a.command) ==
                        ui::ConsoleResult::Ran,
                    std::string(a.label) + " — runs CLEAN");
        }

        // The same module with a function that does not exist.
        const char* broken[] = {
            "UI_Lua import(\"/lua/ui/game/orders.lua\").NoSuchFnOsc352()",
            ("UI_Lua import(\"/lua/ui/game/build_templates.lua\")"
             ".NoSuchFnOsc352()"),
            "UI_Lua import(\"/lua/ui/game/gamemain.lua\").NoSuchFnOsc352()",
        };
        for (const char* cmd : broken) {
            g.check(ui::console_execute(L, cmd) == ui::ConsoleResult::LuaError,
                    std::string("J4 broken sibling still fails: ") + cmd);
        }
    }

    spdlog::info("[keymap] RESULT: {} passed, {} failed", g.pass, g.fail);
    return g.fail == 0 ? 0 : 1;
}

} // namespace osc
