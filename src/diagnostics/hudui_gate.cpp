/// `--hudui-test`: a match started with --map and without a window builds its interface by the
/// engine's own call, and the actions of its bar work. Such a start has no menu, which would
/// load uimain.lua and choose the skin. Pausing is read from the engine and not from the
/// scripts.

#include "diagnostics/hudui_gate.hpp"

#include "boot_context.hpp"
#include "diagnostics/maui_gate.hpp"
#include "scripts/diagnostics.hpp"

#include <spdlog/spdlog.h>

#include <cstring>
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
            spdlog::info("[hudui] [PASS] {}", what);
        } else {
            ++fail;
            spdlog::error("[hudui] [FAIL] {}", what);
        }
    }
};

/// "" if there was none.
std::string lua_err_of(lua_State* L, const char* src) {
    if (luaL_loadbuffer(L, src, std::strlen(src), "hudui_gate") != 0 ||
        lua_pcall(L, 0, 0, 0) != 0) {
        std::string err = lua_isstring(L, -1) ? lua_tostring(L, -1) : "?";
        lua_pop(L, 1);
        return err;
    }
    return "";
}

bool eval_bool(lua_State* L, const char* src) {
    if (luaL_loadbuffer(L, src, std::strlen(src), "hudui_gate") != 0 ||
        lua_pcall(L, 0, 1, 0) != 0) {
        spdlog::error("[hudui] eval raised: {}",
                      lua_isstring(L, -1) ? lua_tostring(L, -1) : "?");
        lua_pop(L, 1);
        return false;
    }
    const bool v = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return v;
}

} // namespace

int run_hudui_gate(const BootContext& ctx) {
    lua_State* L = ctx.ui_lua_state.raw();
    Gate g;

    // -- H1. The interface is built --
    // By the call that the loading screen ends with. Checked by what is there afterwards.
    ctx.wld_provider.create_game_interface(L, false);

    const bool parent_built =
        eval_bool(L, "local p = import('/lua/ui/game/gamemain.lua')"
                     ".GetGameParent()"
                     " return p ~= nil");
    g.check(parent_built,
            "H1 create_game_interface built the HUD on a with-map headless "
            "session (gamemain.GetGameParent() ~= nil)");

    // Once more to get at the message, if it failed.
    if (!parent_built) {
        const std::string err = lua_err_of(L, R"(
            local gm = import('/lua/ui/game/gamemain.lua')
            gm.CreateUI(false)
        )");
        spdlog::error("[hudui] H1 diagnostic: CreateUI raises: {}",
                      err.empty() ? "(no error — build state is inconsistent)"
                                  : err);
    } else {
        // Only logged: whether FAF's buildmode.lua can be loaded now that there is an
        // interface.
        const std::string bm_err = lua_err_of(
            L, "import('/lua/ui/game/buildmode.lua')");
        spdlog::info("[hudui] buildmode.lua import {} "
                     "in a with-map session that built the HUD{}",
                     bm_err.empty() ? "SUCCEEDS" : "STILL FAILS",
                     bm_err.empty() ? std::string()
                                    : " — " + bm_err);
    }

    // -- H2. The skin --
    // Chosen by uimain.SetupUI. Without one UIFile returns nil, and DiskGetFileInfo raises an
    // error for that.
    {
        const bool skin_ok = eval_bool(L, R"(
            local UIUtil = import('/lua/ui/uiutil.lua')
            local f = UIUtil.UIFile('/icons/units/uel0001_icon.dds')
            return type(f) == 'string'
        )");
        g.check(skin_ok,
                "H2 UIUtil.UIFile answers with a path (skin set by "
                "uimain.SetupUI; nil here is the DiskGetFileInfo(nil) shape)");
    }

    // -- H3. The actions of the bar --
    // Pause and on again, by the scripts, and the engine's own flag says so.
    {
        const bool p0 = ctx.game_state_mgr.paused();
        const std::string err1 = lua_err_of(
            L, "import('/lua/ui/game/tabs.lua').TogglePause()");
        bool flipped = !err1.empty() ? false : ctx.game_state_mgr.paused() != p0;
        g.check(err1.empty() && flipped,
                "H3 tabs.TogglePause() (the Pause key's Lua half) "
                "flips the engine pause flag" +
                    (err1.empty() ? std::string()
                                  : " — raised: " + err1));
        if (flipped) {
            const std::string err2 = lua_err_of(
                L, "import('/lua/ui/game/tabs.lua').TogglePause()");
            const bool back =
                err2.empty() && ctx.game_state_mgr.paused() == p0;
            g.check(back, "H3b TogglePause() toggles back (SessionResume "
                          "half of the OnCheck chain)");
        } else {
            g.check(false, "H3b TogglePause() toggles back (skipped: first "
                           "toggle never landed)");
        }

        // The score panel. The call is counted, because the function does nothing when there is
        // no bar.
        bool score_reached = false;
        if (auto error = scripts::run(L, scripts::diagnostics::hud_toggle_score, 1)) {
            spdlog::error("[hudui] eval raised: {}", *error);
        } else {
            score_reached = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
        }
        g.check(score_reached,
                "H3c toggle_score_screen's chain (F2 → tabs.ToggleScore → "
                "score.ToggleScoreControl) reached the shipped function "
                "EXACTLY once");
    }

    // -- H4. It is built hidden --
    // gamemain.lua shows it when the loading screen has gone.
    {
        const bool hidden = eval_bool(L, R"(
            local gm = import('/lua/ui/game/gamemain.lua')
            return rawget(gm, 'gameUIHidden') == true
        )");
        g.check(hidden,
                "H4 HUD built HIDDEN (gameUIHidden == true, retail "
                "contract; the fade owns the reveal)");
    }

    // -- M. The controls --
    // With real input. Last, because it shows the interface and destroys the world view.
    run_maui_checks(ctx, [&](bool ok, const std::string& what) {
        g.check(ok, what);
    });

    spdlog::info("[hudui] RESULT: {} passed, {} failed", g.pass, g.fail);
    return g.fail == 0 ? 0 : 1;
}

} // namespace osc
