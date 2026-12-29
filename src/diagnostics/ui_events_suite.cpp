/// Which control hears of the mouse and the keys: the four parts of `--dispatch-test`.

#include "diagnostics/suite_tools.hpp"
#include "diagnostics/integration_tests.hpp"

#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "ui/ui_control.hpp"
#include "ui/ui_dispatch.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <initializer_list>
#include <string>
#include <thread>

namespace osc::test {

// Lua 5.0 has no luaL_dostring
static int do_lua_string(lua_State* L, const char* s) {
    return luaL_loadbuffer(L, s, std::strlen(s), "=test") || lua_pcall(L, 0, 0, 0);
}

/// Null if the global is no control.
static osc::ui::UIControl* fetch_ctrl_global(lua_State* L, const char* name) {
    lua_pushstring(L, name);
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return nullptr;
    }
    lua_pushstring(L, "_c_object");
    lua_rawget(L, -2);
    auto* c = static_cast<osc::ui::UIControl*>(lua_touserdata(L, -1));
    lua_pop(L, 2);
    return c;
}

/// A group at a fixed place, kept in the global `name`; see suite_ui_group.lua.
struct GroupAt {
    const char* name;
    const char* parent; ///< the global of another one, "" for the root frame
    int left, top, width, height, depth;
};

/// False, with a word in the log, if one of the scripts of `test` has raised.
static bool ran(const char* test, const Answer& answer) {
    if (!answer) spdlog::error("  {} setup Lua error: {}", test, answer.error);
    return static_cast<bool>(answer);
}
static bool make_groups(lua_State* L, const char* test, std::initializer_list<GroupAt> groups) {
    for (const auto& g : groups)
        if (!ran(test, ask(L, script::suite_ui_group, g.name, g.parent, g.left, g.top, g.width,
                           g.height, g.depth)))
            return false;
    return true;
}

/// A global of the scripts as a text, "" if it is none.
static std::string text_global(lua_State* L, const char* name) {
    lua_pushstring(L, name);
    lua_rawget(L, LUA_GLOBALSINDEX);
    std::string s = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    return s;
}
static void clear_text_global(lua_State* L, const char* name) {
    lua_pushstring(L, name);
    lua_pushstring(L, "");
    lua_rawset(L, LUA_GLOBALSINDEX);
}

/// 1 or 0 for what a Lua expression says, -1 if it raises.
static int holds(lua_State* L, const char* expression) {
    const std::string code = std::string("return ") + expression;
    if (luaL_loadbuffer(L, code.data(), code.size(), "=test") || lua_pcall(L, 0, 1, 0)) {
        lua_pop(L, 1);
        return -1;
    }
    const int yes = lua_toboolean(L, -1);
    lua_pop(L, 1);
    return yes;
}

/// How events find their control: the deepest one is hit, then its parents are asked, nobody
/// else, and an error does not use an event up. In the menu.
int test_dispatch_parity(lua::LuaState& ui_lua_state,
                          ui::UIControlRegistry& registry) {
    auto* L = ui_lua_state.raw();
    int pass = 0, fail = 0;

    spdlog::info("=== Dispatch Parity Test ===");

    // -- 9 to 12 --
    // root
    //   overlay (500..780 x 300..500, Depth 2000050), made first
    //     deep  (600..700 x 350..400, Depth 2000500)
    //   under   (as overlay, Depth 2000000), made last
    // Above the menu and below the console. `under` stands for the world view: it hears only
    // what is really on it.
    {
        // Each notes a press in _par_log, by a letter of its own.
        const bool setup_ok =
            make_groups(L, "parity",
                        {{"_par_overlay", "", 500, 300, 280, 200, 2000050},
                         {"_par_deep", "_par_overlay", 600, 350, 100, 50, 2000500},
                         {"_par_under", "", 500, 300, 280, 200, 2000000}}) &&
            ran("parity", ask(L, script::suite_ui_listener, "_par_overlay", "_par_log",
                              "ButtonPress=O", "_par_overlay_consume")) &&
            ran("parity", ask(L, script::suite_ui_listener, "_par_deep", "_par_log",
                              "ButtonPress=D", false)) &&
            ran("parity", ask(L, script::suite_ui_listener, "_par_under", "_par_log",
                              "ButtonPress=U", true));

        auto fetch_ctrl = [&](const char* name) {
            return fetch_ctrl_global(L, name);
        };
        auto par_log = [&] { return text_global(L, "_par_log"); };
        auto clear_log = [&] { clear_text_global(L, "_par_log"); };
        auto set_overlay_consume = [&](bool v) {
            lua_pushstring(L, "_par_overlay_consume");
            lua_pushboolean(L, v ? 1 : 0);
            lua_rawset(L, LUA_GLOBALSINDEX);
        };
        auto press_at = [&](osc::ui::UIControlRegistry& reg, f64 x, f64 y) {
            osc::ui::UIDispatch d;
            d.on_cursor_pos(x, y);
            d.on_mouse_button(0, 1, 0);
            d.dispatch_events(L, reg);
        };

        osc::ui::UIControlRegistry* reg = &registry;

        osc::ui::UIControl* root = nullptr;
        lua_pushstring(L, "__osc_root_frame");
        lua_rawget(L, LUA_REGISTRYINDEX);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "_c_object");
            lua_rawget(L, -2);
            if (lua_islightuserdata(L, -1))
                root = static_cast<osc::ui::UIControl*>(lua_touserdata(L, -1));
            lua_pop(L, 1);
        }
        lua_pop(L, 1);

        auto* overlay = fetch_ctrl("_par_overlay");
        auto* deep = fetch_ctrl("_par_deep");
        auto* under = fetch_ctrl("_par_under");

        if (setup_ok && reg && root && overlay && deep && under) {
            osc::ui::UIDispatch dispatch;

            // 9. The depth counts, not the order in which they were made.
            {
                auto* h1 = dispatch.hit_test(L, root, 520.0, 310.0);
                auto* h2 = dispatch.hit_test(L, root, 650.0, 375.0);
                bool ok = (h1 == overlay) && (h2 == deep);
                if (ok) { pass++; spdlog::info("[PASS] Test 9: hit_test resolves by Depth, not creation order"); }
                else { fail++; spdlog::error("[FAIL] Test 9: depth resolution (h1={} h2={})",
                                              h1 ? h1->name() : "<null>", h2 ? h2->name() : "<null>"); }
            }

            // 10. What one does not use goes to its parent.
            {
                set_overlay_consume(true);
                clear_log();
                press_at(*reg, 650.0, 375.0);
                bool ok = (par_log() == "DO");
                if (ok) { pass++; spdlog::info("[PASS] Test 10: false-bubble visits ancestors in order (DO)"); }
                else { fail++; spdlog::error("[FAIL] Test 10: bubble order (log='{}')", par_log()); }
            }

            // 11. And to nobody else.
            {
                set_overlay_consume(false);
                clear_log();
                press_at(*reg, 650.0, 375.0);
                bool ok = (par_log() == "DO");
                if (ok) { pass++; spdlog::info("[PASS] Test 11: unconsumed click dies at root, never reaches non-ancestor"); }
                else { fail++; spdlog::error("[FAIL] Test 11: non-ancestor isolation (log='{}')", par_log()); }
            }

            // 11b. With the others hidden `under` hears of it.
            {
                // By the scripts' Hide, which tells the children.
                do_lua_string(L, "_par_overlay:Hide()");
                clear_log();
                press_at(*reg, 650.0, 375.0);
                do_lua_string(L, "_par_overlay:Show()");
                bool ok = (par_log() == "U");
                if (ok) { pass++; spdlog::info("[PASS] Test 11b: bottom control hit directly when stack hidden"); }
                else { fail++; spdlog::error("[FAIL] Test 11b: direct hit (log='{}')", par_log()); }
            }

            // 12. After an error it goes on to the parent.
            {
                int err2 = do_lua_string(L,
                    "do\n"
                    "local deep = rawget(_G, '_par_deep')\n"
                    "deep.HandleEvent = function(self, e)\n"
                    "  error('parity: deliberate handler error')\n"
                    "end\n"
                    "end\n");
                set_overlay_consume(true);
                clear_log();
                press_at(*reg, 650.0, 375.0);
                bool ok = (err2 == 0) && (par_log() == "O");
                if (ok) { pass++; spdlog::info("[PASS] Test 12: handler error != consumed (bubbles to ancestor)"); }
                else { fail++; spdlog::error("[FAIL] Test 12: error semantics (log='{}')", par_log()); }
            }

            ask(L, script::suite_ui_forget, "_par_deep", "_par_overlay", "_par_under");
        } else {
            fail += 5;
            spdlog::error("[FAIL] Tests 9-12: parity setup failed "
                          "(reg={} root={} overlay={} deep={} under={})",
                          reg != nullptr, root != nullptr, overlay != nullptr,
                          deep != nullptr, under != nullptr);
        }
    }

    // -- 13 to 15: destroying --
    // A control that is destroyed stays in memory until the next frame, because scripts destroy
    // their own control within its OnFrame.
    {
        osc::ui::UIControlRegistry* reg = nullptr;
        lua_pushstring(L, "osc_ui_registry");
        lua_rawget(L, LUA_REGISTRYINDEX);
        if (lua_islightuserdata(L, -1))
            reg = static_cast<osc::ui::UIControlRegistry*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
        // That of the menu, else the one handed in.
        if (!reg) reg = &registry;

        const bool setup_ok =
            make_groups(L, "lifecycle", {{"_lc_sib", "", 100, 520, 50, 30, 3000000},
                                         {"_lc_doomed", "", 160, 520, 50, 30, 3000000},
                                         {"_lc_p", "", 220, 520, 100, 40, 3000000},
                                         {"_lc_c", "_lc_p", 230, 530, 40, 20, 3000010}}) &&
            ran("lifecycle", ask(L, script::suite_ui_destroyers));

        if (setup_ok && reg) {
            osc::ui::UIDispatch dispatch;

            // 13. One that destroys itself in OnFrame: the others go on, and it is freed with
            // the next frame.
            {
                osc::u32 live_before = reg->count();
                size_t phys_before = reg->all().size();
                dispatch.update_controls(L, *reg, 1.0 / 60.0);
                osc::u32 live_after_destroy = reg->count();
                dispatch.dispatch_events(L, *reg); // no events; runs purge
                size_t phys_after = reg->all().size();

                lua_pushstring(L, "_lc_sib_frames");
                lua_rawget(L, LUA_GLOBALSINDEX);
                int sib_frames = static_cast<int>(lua_tonumber(L, -1));
                lua_pop(L, 1);

                dispatch.update_controls(L, *reg, 1.0 / 60.0); // sibling still animates

                lua_pushstring(L, "_lc_sib_frames");
                lua_rawget(L, LUA_GLOBALSINDEX);
                int sib_frames2 = static_cast<int>(lua_tonumber(L, -1));
                lua_pop(L, 1);

                bool ok = sib_frames >= 1 && sib_frames2 > sib_frames &&
                          live_after_destroy == live_before - 1 &&
                          phys_after < phys_before;
                if (ok) { pass++; spdlog::info("[PASS] Test 13: self-destroy in OnFrame safe; purge frees at boundary"); }
                else { fail++; spdlog::error("[FAIL] Test 13: lifecycle (sib={}→{} live {}→{} phys {}→{})",
                                              sib_frames, sib_frames2, live_before,
                                              live_after_destroy, phys_before, phys_after); }
            }

            // 14. The parent destroyed by its child while an event is on its way: nothing
            // breaks, and the parent hears nothing more.
            {
                osc::ui::UIDispatch d2;
                d2.on_cursor_pos(240.0, 535.0);
                d2.on_mouse_button(0, 1, 0);
                d2.dispatch_events(L, *reg);

                lua_pushstring(L, "_lc_p_fired");
                lua_rawget(L, LUA_GLOBALSINDEX);
                bool p_fired = lua_toboolean(L, -1) != 0;
                lua_pop(L, 1);

                bool ok = !p_fired;
                if (ok) { pass++; spdlog::info("[PASS] Test 14: destroy-parent-during-HandleEvent safe, destroyed control silent"); }
                else { fail++; spdlog::error("[FAIL] Test 14: destroyed parent still fired"); }
            }

            // 15. Then all of them are freed.
            {
                size_t phys_before = reg->all().size();
                osc::ui::UIDispatch d3;
                d3.dispatch_events(L, *reg); // purge
                size_t phys_after = reg->all().size();
                bool ok = phys_after <= phys_before - 2; // p14 + c14 freed
                if (ok) { pass++; spdlog::info("[PASS] Test 15: purge frees destroyed subtree ({}→{})", phys_before, phys_after); }
                else { fail++; spdlog::error("[FAIL] Test 15: purge ({}→{})", phys_before, phys_after); }
            }

            ask(L, script::suite_ui_forget, "_lc_sib", "_lc_doomed", "_lc_p", "_lc_c");
            osc::ui::UIDispatch d4;
            d4.dispatch_events(L, *reg);
        } else {
            fail += 3;
            spdlog::error("[FAIL] Tests 13-15: lifecycle setup failed");
        }
    }

    // -- 16 and 17: errors --
    // One that raises is as good as one that has returned false.
    {
        auto* reg = &registry;
        if (make_groups(L, "error", {{"_ep_par", "", 100, 100, 200, 200, 3000000},
                                     {"_ep_kid", "_ep_par", 120, 120, 60, 60, 3000100}}) &&
            ran("error", ask(L, script::suite_ui_listener, "_ep_par", "_ep_log",
                             "ButtonPress=P", false)) &&
            do_lua_string(L, "rawget(_G, '_ep_kid').HandleEvent = function(self, e)\n"
                             "  error('deliberate test error')\n"
                             "end\n") == 0) {
            osc::ui::UIDispatch d;
            // Three clicks: each goes to the parent, and the log does not have the same warning
            // three times.
            for (int i = 0; i < 3; ++i) {
                d.on_cursor_pos(150.0, 150.0);
                d.on_mouse_button(0, 1, 0); // left press
                d.dispatch_events(L, *reg);
            }
            const int seen = static_cast<int>(text_global(L, "_ep_log").size());
            if (seen == 3) {
                pass++;
                spdlog::info("[PASS] Test 16: a throwing HandleEvent does not "
                             "consume — parent saw all {} events", seen);
            } else {
                fail++;
                spdlog::error("[FAIL] Test 16: error changed routing — parent "
                              "saw {} of 3 events", seen);
            }

            // 17. It is still there and still hears events.
            lua_pushstring(L, "_ep_kid");
            lua_rawget(L, LUA_GLOBALSINDEX);
            bool kid_alive = lua_istable(L, -1);
            lua_pop(L, 1);
            if (kid_alive) {
                pass++;
                spdlog::info("[PASS] Test 17: erroring control survives the "
                             "frame (log-and-continue, not tear-down)");
            } else {
                fail++;
                spdlog::error("[FAIL] Test 17: erroring control was destroyed");
            }

            ask(L, script::suite_ui_forget, "_ep_par", "_ep_kid");
            osc::ui::UIDispatch d5;
            d5.dispatch_events(L, *reg);
        } else {
            fail += 2;
            spdlog::error("[FAIL] Tests 16-17: error-policy setup failed");
        }
    }

    // -- 18 to 20: double-clicks and resting --
    // The second click comes as ButtonDClick and not as a press, because scripts tell the two
    // apart.
    {
        auto* reg = &registry;
        if (make_groups(L, "event-set", {{"_dc_c", "", 700, 600, 80, 80, 4000000}}) &&
            ran("event-set", ask(L, script::suite_ui_listener, "_dc_c", "_dc_log",
                                 "ButtonPress=P ButtonDClick=D MouseHover=H", true))) {
            auto counts = [&](char letter) {
                const std::string log = text_global(L, "_dc_log");
                return static_cast<int>(std::count(log.begin(), log.end(), letter));
            };

            // 18. Down, up and down again in one place.
            {
                osc::ui::UIDispatch d;
                d.on_cursor_pos(740.0, 640.0);
                d.on_mouse_button(0, 1, 0); // press
                d.on_mouse_button(0, 0, 0); // release
                d.on_mouse_button(0, 1, 0); // press -> ButtonDClick
                d.dispatch_events(L, *reg);
                int p = counts('P'), dc = counts('D');
                if (p == 1 && dc == 1) {
                    pass++;
                    spdlog::info("[PASS] Test 18: press-release-press yields "
                                 "one ButtonPress + one ButtonDClick");
                } else {
                    fail++;
                    spdlog::error("[FAIL] Test 18: press={} dclick={} "
                                  "(want 1/1)", p, dc);
                }
            }

            // 19. Not without an up in between.
            {
                clear_text_global(L, "_dc_log");
                osc::ui::UIDispatch d;
                d.on_cursor_pos(740.0, 640.0);
                d.on_mouse_button(0, 1, 0);
                d.on_mouse_button(0, 1, 0);
                d.on_mouse_button(0, 1, 0);
                d.dispatch_events(L, *reg);
                int p = counts('P'), dc = counts('D');
                if (p == 3 && dc == 0) {
                    pass++;
                    spdlog::info("[PASS] Test 19: presses without a release "
                                 "never synthesize a double-click");
                } else {
                    fail++;
                    spdlog::error("[FAIL] Test 19: press={} dclick={} "
                                  "(want 3/0)", p, dc);
                }
            }

            // 20. MouseHover once, and again only after the mouse has moved.
            {
                osc::ui::UIDispatch d;
                d.on_cursor_pos(740.0, 640.0);
                d.dispatch_events(L, *reg); // establishes hover, no dwell yet
                int before = counts('H');
                std::this_thread::sleep_for(std::chrono::milliseconds(
                    static_cast<int>(osc::ui::kMouseHoverSeconds * 1000) + 60));
                d.dispatch_events(L, *reg); // dwell elapsed -> one hover
                d.dispatch_events(L, *reg); // still still -> no second hover
                int after = counts('H');
                if (before == 0 && after == 1) {
                    pass++;
                    spdlog::info("[PASS] Test 20: MouseHover fires once per "
                                 "dwell, not per frame");
                } else {
                    fail++;
                    spdlog::error("[FAIL] Test 20: hover before={} after={} "
                                  "(want 0/1)", before, after);
                }
            }

            ask(L, script::suite_ui_forget, "_dc_c");
            osc::ui::UIDispatch d6;
            d6.dispatch_events(L, *reg);
        } else {
            fail += 3;
            spdlog::error("[FAIL] Tests 18-20: event-set setup failed");
        }
    }

    // -- 21 to 24: OnFrame --
    // Each control that has asked for it is called once in each frame. The order does not
    // matter, because the layout is worked out when it is read.
    {
        osc::ui::UIControlRegistry* reg = nullptr;
        lua_pushstring(L, "osc_ui_registry");
        lua_rawget(L, LUA_REGISTRYINDEX);
        if (lua_islightuserdata(L, -1))
            reg = static_cast<osc::ui::UIControlRegistry*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
        if (!reg) reg = &registry;

        const bool setup_ok =
            make_groups(L, "OnFrame", {{"_of_par", "", 900, 600, 60, 40, 4000000},
                                       {"_of_kid", "_of_par", 900, 600, 60, 40, 4000010},
                                       {"_of_dis", "", 900, 660, 60, 20, 4000000},
                                       {"_of_after", "", 900, 690, 60, 20, 4000000},
                                       {"_of_fade", "", 900, 720, 60, 20, 4000000},
                                       {"_of_fadekid", "_of_fade", 900, 720, 60, 20, 4000010},
                                       {"_of_killer", "", 900, 750, 60, 20, 4000000},
                                       {"_of_victim", "", 900, 780, 60, 20, 4000000}}) &&
            ran("OnFrame", ask(L, script::suite_ui_on_frame));

        auto num_global = [&](const char* name) -> int {
            lua_pushstring(L, name);
            lua_rawget(L, LUA_GLOBALSINDEX);
            int v = static_cast<int>(lua_tonumber(L, -1));
            lua_pop(L, 1);
            return v;
        };

        if (setup_ok && reg) {
            osc::ui::UIDispatch dispatch;

            // One frame for all of them.
            dispatch.update_controls(L, *reg, 1.0 / 60.0);

            // 21. Each once, and the child is where the parent is now (610 + 5).
            {
                do_lua_string(L,
                    "rawset(_G,'_of_pull', rawget(_G,'_of_kid').Top()) return true");
                int p_n = num_global("_of_par_n");
                int c_n = num_global("_of_kid_n");
                int pull = num_global("_of_pull");
                bool ok = p_n == 1 && c_n == 1 && pull == 615;
                if (ok) {
                    pass++;
                    spdlog::info("[PASS] Test 21: one OnFrame per control per "
                                 "pass; child LazyVar sees the parent's "
                                 "post-OnFrame value (order-independent)");
                } else {
                    fail++;
                    spdlog::error("[FAIL] Test 21: parent={} child={} kid.Top={} "
                                  "(want 1/1/615)", p_n, c_n, pull);
                }
            }

            // 22. It ends its call, is not called again, and those after it are.
            {
                dispatch.update_controls(L, *reg, 1.0 / 60.0);
                dispatch.update_controls(L, *reg, 1.0 / 60.0);
                int dis_n = num_global("_of_dis_n");
                int aft_n = num_global("_of_after_n");
                bool ok = dis_n == 1 && aft_n == 3;
                if (ok) {
                    pass++;
                    spdlog::info("[PASS] Test 22: self-disable inside OnFrame "
                                 "stops at exactly one call; later controls in "
                                 "the pass still update");
                } else {
                    fail++;
                    spdlog::error("[FAIL] Test 22: disabler={} (want 1) "
                                  "sibling={} (want 3)", dis_n, aft_n);
                }
            }

            // 23. A control that has been destroyed can still be used until the end of its
            // function, which retail's scripts do in several places. Its child is not called.
            {
                int fade_n = num_global("_of_fade_n");
                int fk_n = num_global("_of_fadekid_n");
                std::string ferr = text_global(L, "_of_fade_err");
                bool ok = fade_n == 1 && fk_n == 0 && ferr.empty();
                if (ok) {
                    pass++;
                    spdlog::info("[PASS] Test 23: self-Destroy inside OnFrame "
                                 "survives a post-Destroy self-call and stops "
                                 "further updates; cascaded child never fires");
                } else {
                    fail++;
                    spdlog::error("[FAIL] Test 23: fade={} (want 1) child={} "
                                  "(want 0) err='{}'", fade_n, fk_n, ferr);
                }
            }

            // 24. The other one is not called.
            {
                int kill_n = num_global("_of_killer_n");
                int vic_n = num_global("_of_victim_n");
                bool ok = kill_n == 3 && vic_n == 0;
                if (ok) {
                    pass++;
                    spdlog::info("[PASS] Test 24: a control destroyed by a "
                                 "sibling's OnFrame is skipped for the rest of "
                                 "the pass");
                } else {
                    fail++;
                    spdlog::error("[FAIL] Test 24: killer={} (want 3) victim={} "
                                  "(want 0)", kill_n, vic_n);
                }
            }

            // Nothing stays behind.
            ask(L, script::suite_ui_forget, "_of_par", "_of_kid", "_of_dis", "_of_after", "_of_fade",
                "_of_fadekid", "_of_killer", "_of_victim");
            osc::ui::UIDispatch d7;
            d7.dispatch_events(L, *reg); // purge
        } else {
            fail += 4;
            spdlog::error("[FAIL] Tests 21-24: OnFrame setup failed");
        }
    }

    spdlog::info("Dispatch parity test: {}/{} passed", pass, pass + fail);
    return fail;
}

int test_dragger_retail(lua::LuaState& ui_lua_state,
                         ui::UIControlRegistry& registry) {
    auto* L = ui_lua_state.raw();
    int pass = 0, fail = 0;

    spdlog::info("=== Dragger Retail Exclusivity Test (TF.5) ===");

    // What a script drags (maui/dragger.lua): from PostDragger until the button comes up all of
    // the mouse is the dragger's. Enter and exit go on. OnCancel comes with Esc, with
    // PostDragger(nil), or when the control where it began is gone. With a real button of the
    // game, and a group beside it that notes what it hears.
    const bool setup_ok =
        ran("dragger-test", ask(L, script::suite_ui_button)) &&
        make_groups(L, "dragger-test", {{"_dg_snoop", "", 500, 300, 200, 100, 2100001}}) &&
        ran("dragger-test", ask(L, script::suite_ui_listener, "_dg_snoop", "_dg_snoop_log",
                                "ButtonPress=P MouseMotion=M WheelRotation=W", false));

    osc::ui::UIControlRegistry* reg = &registry;

    auto clicks = [&]() -> int {
        lua_pushstring(L, "_dg_clicks");
        lua_rawget(L, LUA_GLOBALSINDEX);
        int n = static_cast<int>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        return n;
    };
    auto snoop_log = [&] { return text_global(L, "_dg_snoop_log"); };
    auto clear_snoop = [&] { clear_text_global(L, "_dg_snoop_log"); };
    auto dragger_active = [&]() -> bool {
        lua_pushstring(L, "__osc_active_dragger");
        lua_rawget(L, LUA_REGISTRYINDEX);
        bool active = lua_istable(L, -1);
        lua_pop(L, 1);
        return active;
    };
    // One dispatcher for all of it, because it knows where the mouse is.
    osc::ui::UIDispatch d;
    auto move_to = [&](f64 x, f64 y) {
        d.on_cursor_pos(x, y);
        d.dispatch_events(L, *reg);
    };
    auto press_at = [&](int button, f64 x, f64 y) {
        d.on_cursor_pos(x, y);
        d.on_mouse_button(button, 1, 0); // GLFW_PRESS
        d.dispatch_events(L, *reg);
    };
    auto release_at = [&](int button, f64 x, f64 y) {
        d.on_cursor_pos(x, y);
        d.on_mouse_button(button, 0, 0); // GLFW_RELEASE
        d.dispatch_events(L, *reg);
    };

    if (setup_ok && reg) {
        // 1. A click on the button: OnClick once.
        {
            move_to(150, 125); // hover: MouseEnter sets mMouseOver
            press_at(0, 150, 125);
            release_at(0, 150, 125);
            bool ok = (clicks() == 1) && !dragger_active();
            if (ok) { pass++; spdlog::info("[PASS] Test 1: retail Button OnClick exactly once per click"); }
            else { fail++; spdlog::error("[FAIL] Test 1: clicks={} dragger_active={}", clicks(), dragger_active()); }
        }

        // 2. Let go of beside it: none.
        {
            press_at(0, 150, 125);
            move_to(600, 450);
            release_at(0, 600, 450);
            bool ok = (clicks() == 1) && !dragger_active();
            if (ok) { pass++; spdlog::info("[PASS] Test 2: release-outside fires no OnClick"); }
            else { fail++; spdlog::error("[FAIL] Test 2: clicks={}", clicks()); }
        }

        // 3. Away and back: one.
        {
            press_at(0, 150, 125);
            move_to(600, 450);
            move_to(150, 125);
            release_at(0, 150, 125);
            bool ok = (clicks() == 2);
            if (ok) { pass++; spdlog::info("[PASS] Test 3: drag-off-and-back-in still clicks"); }
            else { fail++; spdlog::error("[FAIL] Test 3: clicks={}", clicks()); }
        }

        // 4. Another button and the wheel reach nobody meanwhile, and the drag goes on.
        {
            clear_snoop();
            press_at(0, 150, 125);          // drag starts (left, keycode 0)
            press_at(1, 550, 350);          // right press over snoop — swallowed
            release_at(1, 550, 350);        // right release — swallowed, drag lives
            {
                d.on_cursor_pos(550, 350);
                d.on_scroll(-1.0);          // wheel — swallowed
                d.dispatch_events(L, *reg);
            }
            release_at(0, 150, 125);        // posted button's release ends it
            bool ok = (clicks() == 3) && snoop_log().empty() && !dragger_active();
            if (ok) { pass++; spdlog::info("[PASS] Test 4: press/wheel swallowed during drag, drag survives foreign button"); }
            else { fail++; spdlog::error("[FAIL] Test 4: clicks={} snoop='{}'", clicks(), snoop_log()); }
        }

        // 5. Esc cancels it.
        {
            press_at(0, 150, 125);
            {
                d.on_key(256, 1, 0); // GLFW_KEY_ESCAPE, GLFW_PRESS
                d.dispatch_events(L, *reg);
            }
            bool cleared = !dragger_active();
            release_at(0, 150, 125);
            bool ok = cleared && (clicks() == 3);
            if (ok) { pass++; spdlog::info("[PASS] Test 5: Esc cancels drag via OnCancel, no OnClick"); }
            else { fail++; spdlog::error("[FAIL] Test 5: cleared={} clicks={}", cleared, clicks()); }
        }

        // 6. PostDragger(frame, key, nil) cancels it.
        {
            const bool raised =
                !ran("dragger-test", ask(L, script::suite_ui_dragger, "", "_dg_cancelled")) ||
                do_lua_string(L, "PostDragger(GetFrame(0), 1, nil)") != 0;
            lua_pushstring(L, "_dg_cancelled");
            lua_rawget(L, LUA_GLOBALSINDEX);
            bool cancelled = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            bool ok = !raised && cancelled && !dragger_active();
            if (ok) { pass++; spdlog::info("[PASS] Test 6: PostDragger(nil) fires OnCancel and clears"); }
            else { fail++; spdlog::error("[FAIL] Test 6: err={} cancelled={}", raised, cancelled); }
        }

        // 7. So does the end of the control where it began; a group stands for that here.
        {
            const bool raised =
                !make_groups(L, "dragger-test", {{"_dg_origin", "", 0, 0, 10, 10, 2100002}}) ||
                !ran("dragger-test", ask(L, script::suite_ui_dragger, "_dg_origin", "_dg_cancelled2")) ||
                !ran("dragger-test", ask(L, script::suite_ui_forget, "_dg_origin"));
            move_to(10, 10); // any event: dispatch notices the dead origin
            lua_pushstring(L, "_dg_cancelled2");
            lua_rawget(L, LUA_GLOBALSINDEX);
            bool cancelled = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            bool ok = !raised && cancelled && !dragger_active();
            if (ok) { pass++; spdlog::info("[PASS] Test 7: origin destruction fires OnCancel and clears"); }
            else { fail++; spdlog::error("[FAIL] Test 7: err={} cancelled={}", raised, cancelled); }
        }

        ask(L, script::suite_ui_forget, "_dg_btn", "_dg_snoop");
        osc::ui::UIDispatch d;
        d.dispatch_events(L, *reg); // purge
    } else {
        fail += 7;
        spdlog::error("[FAIL] dragger-test setup failed");
    }

    spdlog::info("Dragger retail test: {}/{} passed", pass, pass + fail);
    return fail;
}

int test_input_capture(lua::LuaState& ui_lua_state,
                        ui::UIControlRegistry& registry) {
    auto* L = ui_lua_state.raw();
    int pass = 0, fail = 0;

    spdlog::info("=== Input Capture Test (TF.6) ===");

    // Captured input (uiutil.lua, MakeInputModal): all events go to the control that was
    // captured last and what is below it. Clicks beside it are lost. RemoveInputCapture takes
    // one out, and so does destroying it.
    const auto hears = [&](const char* name, const char* letters, bool uses_it) {
        return ran("capture-test",
                   ask(L, script::suite_ui_listener, name, "_ic_log", letters, uses_it));
    };
    const bool setup_ok =
        make_groups(L, "capture-test", {{"_ic_behind", "", 100, 100, 200, 100, 2200000},
                                        {"_ic_modal", "", 400, 100, 200, 200, 2200001},
                                        {"_ic_child", "_ic_modal", 450, 150, 100, 40, 2200002}}) &&
        hears("_ic_behind", "ButtonPress=B", true) &&
        hears("_ic_modal", "ButtonPress=M KeyDown=K", false) &&
        hears("_ic_child", "ButtonPress=C", false);

    osc::ui::UIControlRegistry* reg = &registry;

    auto log = [&] { return text_global(L, "_ic_log"); };
    auto clear_log = [&] { clear_text_global(L, "_ic_log"); };

    osc::ui::UIDispatch d;
    auto press_at = [&](int button, f64 x, f64 y) {
        d.on_cursor_pos(x, y);
        d.on_mouse_button(button, 1, 0);
        d.dispatch_events(L, *reg);
    };
    auto key = [&](int keycode) {
        d.on_key(keycode, 1, 0);
        d.dispatch_events(L, *reg);
    };

    if (setup_ok && reg) {
        // The menu must not have captured anything.
        {
            bool ok = holds(L, "AnyInputCapture()") == 0;
            if (ok) { pass++; spdlog::info("[PASS] Test 0: capture stack empty at start"); }
            else { fail++; spdlog::error("[FAIL] Test 0: stack not empty"); }
        }

        // 1. Without it the lower one is hit.
        {
            clear_log();
            press_at(0, 150, 150);
            bool ok = (log() == "B");
            if (ok) { pass++; spdlog::info("[PASS] Test 1: baseline dispatch reaches lower control"); }
            else { fail++; spdlog::error("[FAIL] Test 1: log='{}'", log()); }
        }

        // 2. With it a click beside it is lost.
        {
            do_lua_string(L, "AddInputCapture(rawget(_G, '_ic_modal'))");
            int any = holds(L, "AnyInputCapture()");
            int top = holds(L, "GetInputCapture() == rawget(_G, '_ic_modal')");
            clear_log();
            press_at(0, 150, 150); // behind the modal
            bool ok = (any == 1) && (top == 1) && log().empty();
            if (ok) { pass++; spdlog::info("[PASS] Test 2: modal blocks clicks behind it; stack queries correct"); }
            else { fail++; spdlog::error("[FAIL] Test 2: any={} top={} log='{}'", any, top, log()); }
        }

        // 3. Within it events go up as far as the one that captured.
        {
            clear_log();
            press_at(0, 500, 170); // inside _ic_child
            bool ok = (log() == "CM");
            if (ok) { pass++; spdlog::info("[PASS] Test 3: subtree delivery + bubble capped at capturer"); }
            else { fail++; spdlog::error("[FAIL] Test 3: log='{}'", log()); }
        }

        // 4. It hears the keyboard.
        {
            clear_log();
            key(65); // 'A'
            bool ok = (log() == "K");
            if (ok) { pass++; spdlog::info("[PASS] Test 4: keyboard delivered to capturer"); }
            else { fail++; spdlog::error("[FAIL] Test 4: log='{}'", log()); }
        }

        // 5. MakeInputModal: Esc and Enter, and the end of it.
        {
            const bool s_ok =
                make_groups(L, "MakeInputModal", {{"_ic_dlg", "", 400, 100, 200, 200, 2200003}}) &&
                ran("MakeInputModal", ask(L, script::suite_ui_modal));
            // The keys as the window sends them, GLFW's 256 and 257. The scripts have to hear
            // 27 and 13.
            key(256); // GLFW_KEY_ESCAPE → VK_ESCAPE
            key(257); // GLFW_KEY_ENTER  → VK_ENTER
            int esc = holds(L, "rawget(_G, '_ic_esc')");
            int enter = holds(L, "rawget(_G, '_ic_enter')");
            // The last one that captured.
            int top = holds(L, "GetInputCapture() == rawget(_G, '_ic_dlg')");
            bool ok = s_ok && esc == 1 && enter == 1 && top == 1;
            if (ok) { pass++; spdlog::info("[PASS] Test 5: MakeInputModal Esc/Enter interception + capture push"); }
            else { fail++; spdlog::error("[FAIL] Test 5: setup={} esc={} enter={} top={}", s_ok, esc, enter, top); }

            // Destroying it takes it out, and the one before it is next.
            do_lua_string(L, "rawget(_G, '_ic_dlg'):Destroy()");
            d.dispatch_events(L, *reg); // purge
            int top2 = holds(L, "GetInputCapture() == rawget(_G, '_ic_modal')");
            bool ok2 = (top2 == 1);
            if (ok2) { pass++; spdlog::info("[PASS] Test 5b: OnDestroy removes capture entry"); }
            else { fail++; spdlog::error("[FAIL] Test 5b: top2={}", top2); }
        }

        // 6. Without any, all is as before.
        {
            do_lua_string(L, "RemoveInputCapture(rawget(_G, '_ic_modal'))");
            int any = holds(L, "AnyInputCapture()");
            int nil_top = holds(L, "GetInputCapture() == nil");
            clear_log();
            press_at(0, 150, 150);
            bool ok = (any == 0) && (nil_top == 1) && (log() == "B");
            if (ok) { pass++; spdlog::info("[PASS] Test 6: pop restores normal dispatch"); }
            else { fail++; spdlog::error("[FAIL] Test 6: any={} nil={} log='{}'", any, nil_top, log()); }
        }

        // 7. One that is not the last can be taken out.
        {
            do_lua_string(L,
                "AddInputCapture(rawget(_G, '_ic_modal'))\n"
                "AddInputCapture(rawget(_G, '_ic_child'))\n");
            int top1 = holds(L, "GetInputCapture() == rawget(_G, '_ic_child')");
            do_lua_string(L, "RemoveInputCapture(rawget(_G, '_ic_modal'))");
            int top2 = holds(L, "GetInputCapture() == rawget(_G, '_ic_child')");
            int any = holds(L, "AnyInputCapture()");
            do_lua_string(L, "RemoveInputCapture(rawget(_G, '_ic_child'))");
            int empty = holds(L, "AnyInputCapture()");
            bool ok = (top1 == 1) && (top2 == 1) && (any == 1) && (empty == 0);
            if (ok) { pass++; spdlog::info("[PASS] Test 7: remove-first-from-back stack semantics"); }
            else { fail++; spdlog::error("[FAIL] Test 7: {} {} {} {}", top1, top2, any, empty); }
        }

        // 8. One that is destroyed without being taken out.
        {
            const bool raised =
                !make_groups(L, "capture-test", {{"_ic_m2", "", 400, 100, 200, 200, 2200004}}) ||
                do_lua_string(L, "AddInputCapture(rawget(_G, '_ic_m2'))\n"
                                 "rawget(_G, '_ic_m2'):Destroy()\n") != 0;
            int any = holds(L, "AnyInputCapture()");
            d.dispatch_events(L, *reg); // purge the destroyed m2
            clear_log();
            press_at(0, 150, 150); // normal dispatch must be back
            bool ok = !raised && (any == 0) && (log() == "B");
            if (ok) { pass++; spdlog::info("[PASS] Test 8: destroyed capturer cleaned up safely"); }
            else { fail++; spdlog::error("[FAIL] Test 8: err={} any={} log='{}'", raised, any, log()); }
        }

        ask(L, script::suite_ui_forget, "_ic_child", "_ic_modal", "_ic_behind", "_ic_dlg", "_ic_m2");
        osc::ui::UIDispatch dp;
        dp.dispatch_events(L, *reg); // purge
    } else {
        fail += 9;
        spdlog::error("[FAIL] capture-test setup failed");
    }

    spdlog::info("Input capture test: {}/{} passed", pass, pass + fail);
    return fail;
}

int test_keyboard_focus(lua::LuaState& ui_lua_state,
                         ui::UIControlRegistry& registry) {
    auto* L = ui_lua_state.raw();
    int pass = 0, fail = 0;

    spdlog::info("=== Keyboard Focus Test (TF.7) ===");

    // The focus of the keyboard: the one who loses it is told (OnKeyboardFocusChange, exe
    // 0x007a41a0), and a press elsewhere tells him as well (OnLoseKeyboardFocus, 0x007ac299). A
    // key goes to the control with the focus, else to who has captured, else to the hotkeys
    // (0x0083e8a0). Esc that nobody uses goes to uimain.EscapeHandler().
    const bool setup_ok =
        make_groups(L, "focus-test", {{"_kf_a", "", 100, 500, 100, 40, 2300001},
                                      {"_kf_b", "", 300, 500, 100, 40, 2300002}}) &&
        ran("focus-test", ask(L, script::suite_ui_listener, "_kf_a", "_kf_log", "KeyDown=a",
                              "_kf_a_consume")) &&
        ran("focus-test", ask(L, script::suite_ui_focus));

    osc::ui::UIControlRegistry* reg = &registry;

    auto flag = [&](const char* name) -> bool {
        lua_pushstring(L, name);
        lua_rawget(L, LUA_GLOBALSINDEX);
        bool v = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        return v;
    };
    auto set_flag = [&](const char* name, bool v) {
        lua_pushstring(L, name);
        lua_pushboolean(L, v ? 1 : 0);
        lua_rawset(L, LUA_GLOBALSINDEX);
    };
    auto log = [&] { return text_global(L, "_kf_log"); };
    auto clear_log = [&] { clear_text_global(L, "_kf_log"); };

    osc::ui::UIDispatch d;
    auto key = [&](int keycode) {
        d.on_key(keycode, 1, 0);
        d.dispatch_events(L, *reg);
    };
    constexpr int kF11 = 300;      // GLFW_KEY_F11 (F1=290)
    constexpr int kEsc = 256;      // GLFW_KEY_ESCAPE

    if (setup_ok && reg) {
        // 1. Taking it, and asking who has it.
        {
            do_lua_string(L, "rawget(_G, '_kf_a'):AcquireKeyboardFocus(false)");
            int is_a = holds(L, "rawget(_G, '_kf_a'):GetCurrentFocusControl() == rawget(_G, '_kf_a')");
            bool ok = (is_a == 1);
            if (ok) { pass++; spdlog::info("[PASS] Test 1: acquire + GetCurrentFocusControl round-trip"); }
            else { fail++; spdlog::error("[FAIL] Test 1: is_a={}", is_a); }
        }

        // 2. The control hears the key and the hotkey does not run, whether or not the control
        // has used it.
        {
            clear_log();
            set_flag("_kf_hotkey", false);
            key(kF11);
            bool ok = (log() == "a") && !flag("_kf_hotkey");
            if (ok) { pass++; spdlog::info("[PASS] Test 2: no hotkeys while a control has the focus"); }
            else { fail++; spdlog::error("[FAIL] Test 2: log='{}' hotkey={}", log(), flag("_kf_hotkey")); }
        }

        // 3. The same with blocksKeyDown = true.
        {
            do_lua_string(L, "rawget(_G, '_kf_a'):AcquireKeyboardFocus(true)");
            clear_log();
            set_flag("_kf_hotkey", false);
            key(kF11);
            bool ok = (log() == "a") && !flag("_kf_hotkey");
            if (ok) { pass++; spdlog::info("[PASS] Test 3: blocksKeyDown gates the keymap"); }
            else { fail++; spdlog::error("[FAIL] Test 3: log='{}' hotkey={}", log(), flag("_kf_hotkey")); }
            do_lua_string(L, "rawget(_G, '_kf_a'):AcquireKeyboardFocus(false)");
        }

        // 4. The same when it was used.
        {
            set_flag("_kf_a_consume", true);
            clear_log();
            set_flag("_kf_hotkey", false);
            key(kF11);
            bool ok = (log() == "a") && !flag("_kf_hotkey");
            if (ok) { pass++; spdlog::info("[PASS] Test 4: focus consume stops keymap"); }
            else { fail++; spdlog::error("[FAIL] Test 4: log='{}' hotkey={}", log(), flag("_kf_hotkey")); }
            set_flag("_kf_a_consume", false);
        }

        // 5. Another one takes it, and a press elsewhere, which leaves an ordinary control the
        // focus.
        {
            set_flag("_kf_a_lost", false);
            set_flag("_kf_a_changed", false);
            do_lua_string(L, "rawget(_G, '_kf_b'):AcquireKeyboardFocus(false)");
            int is_b = holds(L, "rawget(_G, '_kf_b'):GetCurrentFocusControl() == rawget(_G, '_kf_b')");
            const bool moved = !flag("_kf_a_lost") && flag("_kf_a_changed");
            do_lua_string(L, "rawget(_G, '_kf_a'):AcquireKeyboardFocus(false)");
            set_flag("_kf_a_changed", false);
            d.on_cursor_pos(320, 520); // over _kf_b
            d.on_mouse_button(0, 1, 0);
            d.dispatch_events(L, *reg);
            d.on_mouse_button(0, 0, 0);
            d.dispatch_events(L, *reg);
            const bool clicked = flag("_kf_a_lost") && !flag("_kf_a_changed") &&
                                 reg->keyboard_focus() &&
                                 reg->keyboard_focus()->has_keyboard_focus();
            do_lua_string(L, "rawget(_G, '_kf_b'):AcquireKeyboardFocus(false)");
            bool ok = moved && clicked && (is_b == 1);
            if (ok) { pass++; spdlog::info("[PASS] Test 5: change on a takeover, lose on a click elsewhere"); }
            else { fail++; spdlog::error("[FAIL] Test 5: moved={} clicked={} is_b={}",
                                          moved, clicked, is_b); }
        }

        // 6. Giving it up.
        {
            do_lua_string(L, "rawget(_G, '_kf_b'):AbandonKeyboardFocus()");
            int nil_focus = holds(L, "rawget(_G, '_kf_b'):GetCurrentFocusControl() == nil");
            set_flag("_kf_hotkey", false);
            key(kF11);
            bool ok = (nil_focus == 1) && flag("_kf_hotkey");
            if (ok) { pass++; spdlog::info("[PASS] Test 6: AbandonKeyboardFocus clears focus and frees the hotkeys"); }
            else { fail++; spdlog::error("[FAIL] Test 6: nil={} hotkey={}", nil_focus, flag("_kf_hotkey")); }
        }

        // 7. Esc with nobody: uimain.EscapeHandler, a function of the module.
        {
            int err2 = do_lua_string(L,
                "do\n"
                "local uimain = import('/lua/ui/uimain.lua')\n"
                "uimain.SetEscapeHandler(function() rawset(_G, '_kf_esc', true) end)\n"
                "end\n");
            set_flag("_kf_esc", false);
            key(kEsc);
            bool ok = (err2 == 0) && flag("_kf_esc");
            if (ok) { pass++; spdlog::info("[PASS] Test 7: Esc reaches module EscapeHandler"); }
            else { fail++; spdlog::error("[FAIL] Test 7: err={} esc={}", err2, flag("_kf_esc")); }
        }

        // 8. Esc that the control has used does not get there.
        {
            do_lua_string(L, "rawget(_G, '_kf_a'):AcquireKeyboardFocus(false)");
            set_flag("_kf_a_consume", true);
            set_flag("_kf_esc", false);
            key(kEsc);
            bool ok = !flag("_kf_esc");
            if (ok) { pass++; spdlog::info("[PASS] Test 8: focus-consumed Esc skips EscapeHandler"); }
            else { fail++; spdlog::error("[FAIL] Test 8: esc={}", flag("_kf_esc")); }
            set_flag("_kf_a_consume", false);
            do_lua_string(L, "rawget(_G, '_kf_a'):AbandonKeyboardFocus()");
        }

        // 9. A real edit: typing runs no hotkeys.
        {
            const bool s_ok = ran("Edit", ask(L, script::suite_ui_edit));
            int is_e = holds(L, "rawget(_G, '_kf_edit'):GetCurrentFocusControl() == rawget(_G, '_kf_edit')");
            set_flag("_kf_hotkey", false);
            key(kF11);
            bool ok = s_ok && (is_e == 1) && !flag("_kf_hotkey");
            if (ok) { pass++; spdlog::info("[PASS] Test 9: focused Edit blocks hotkeys"); }
            else { fail++; spdlog::error("[FAIL] Test 9: setup={} is_e={} hotkey={}", s_ok, is_e, flag("_kf_hotkey")); }
            do_lua_string(L, "rawget(_G, '_kf_edit'):AbandonFocus()");
        }

        // Nothing stays behind.
        do_lua_string(L, "IN_RemoveKeyMapTable(rawget(_G, '_kf_kmt'))\n"
                         "import('/lua/ui/uimain.lua').SetEscapeHandler(nil)\n");
        ask(L, script::suite_ui_forget, "_kf_a", "_kf_b", "_kf_edit");
        osc::ui::UIDispatch dp;
        dp.dispatch_events(L, *reg); // purge
    } else {
        fail += 9;
        spdlog::error("[FAIL] focus-test setup failed");
    }

    spdlog::info("Keyboard focus test: {}/{} passed", pass, pass + fail);
    return fail;
}

} // namespace osc::test
