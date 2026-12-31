#include "app/score_corner.hpp"

#include "app/own_box.hpp"
#include "boot_context.hpp"
#include "core/game_profile.hpp"
#include "lua/moho_bindings.hpp"

#include <ctime>
#include <spdlog/spdlog.h>
#include <string>

namespace osc {
namespace {

/// The profile whose folder has the replays, as for the last match.
std::string profile_of(lua_State* L) { return lua::last_replay_file(L).parent_path().filename().string(); }

/// save(name): nil, or why it was not saved.
int l_save(lua_State* L) {
    const std::string name(luaL_checkstring(L, 1), lua_strlen(L, 1));
    const std::string refused = lua::save_current_replay(L, profile_of(L), name);
    if (refused.empty()) lua_pushnil(L);
    else lua_pushstring(L, refused.c_str());
    return 1;
}

std::string today() {
    const std::time_t now = std::time(nullptr);
    std::tm day{};
#ifdef _WIN32
    localtime_s(&day, &now);
#else
    localtime_r(&now, &day);
#endif
    char text[16];
    return {text, std::strftime(text, sizeof(text), "%Y-%m-%d", &day)};
}

/// The `dialog` of score.lua is on the stack, which is false until the screen is there.
const ui::UIControl* control_on_top(lua_State* L) {
    if (!lua_istable(L, -1)) return nullptr;
    lua_pushstring(L, "_c_object");
    lua_rawget(L, -2);
    const auto* control = static_cast<const ui::UIControl*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return control && !control->destroyed() ? control : nullptr;
}

} // namespace

void serve_score_corner(const BootContext& ctx) {
    static bool failed = false; // once: what does not work is not tried in every frame
    if (failed || ctx.game_state_mgr.current() != GameState::SCORE || game_profile() != GameProfile::FafExe ||
        !ctx.sim_state || !ctx.sim_state->recorder())
        return;
    lua_State* L = ctx.ui_lua_state.raw();
    const int top = lua_gettop(L);
    if (core::push_module_value(L, "/lua/ui/dialogs/score.lua", "dialog")) {
        const auto* screen = control_on_top(L);
        if (screen && !child(screen, kOwnBox)) {
            if (auto error = put_own_box(L, scripts::app::score_corner, scripts::OnStack{lua_gettop(L)},
                                         profile_of(L), today(), &l_save)) {
                spdlog::warn("The score screen goes without OpenSupcom's box: {}", *error);
                failed = true;
            }
        }
    }
    lua_settop(L, top);
}

} // namespace osc
