#include "app/menu_corner.hpp"

#include "app/next_start.hpp"
#include "boot_context.hpp"
#include "config/command_line.hpp"
#include "core/game_profile.hpp"
#include "core/log.hpp"
#include "scripts/app.hpp"
#include "scripts/embedded_script.hpp"
#include "vfs/directory_mount.hpp"

#include <algorithm>
#include <initializer_list>
#include <memory>
#include <spdlog/spdlog.h>
#include <string_view>

namespace osc {
namespace {

constexpr const char* kBox = "OpenSupcom"; // menu_corner.lua gives it this name
constexpr const char* kAsked = "__osc_setup_requested";

/// What a click on Change... calls. The frame loop does the rest, because the button is still at work.
int l_change(lua_State* L) {
    lua_pushstring(L, kAsked);
    lua_pushboolean(L, 1);
    lua_rawset(L, LUA_REGISTRYINDEX);
    return 0;
}

const ui::UIControl* child(const ui::UIControl* of, std::string_view name) {
    if (!of) return nullptr;
    const auto& all = of->children();
    const auto it = std::find_if(all.begin(), all.end(),
                                 [&](const auto* c) { return c && !c->destroyed() && c->name() == name; });
    return it == all.end() ? nullptr : *it;
}

/// The group that has the menu's buttons, by the names that main.lua gives it in both games. It is hidden
/// while the lobby, the options or a list are open. Null without a menu, or in a mod that builds its own.
const ui::UIControl* main_menu(const BootContext& ctx) {
    const auto& all = ctx.ui_registry.all();
    const auto root = std::find_if(all.begin(), all.end(), [](const auto& c) { return c && c->is_frame(); });
    const ui::UIControl* at = root == all.end() ? nullptr : root->get();
    for (const char* name : {"Main Menu ScreenGroup", "border", "topLevelGroup", "mainMenuGroup"}) at = child(at, name);
    return at;
}

} // namespace

void mount_own_pictures(vfs::VirtualFileSystem& vfs, const fs::path& resource_dir) {
    // As trustworthy as the game's own folder, or its font would not be read (ui/typeface.hpp).
    vfs.mount("/opensupcom", std::make_unique<vfs::DirectoryMount>(resource_dir / "bootstrap" / "assets"),
              /*game_folder=*/true);
}

bool serve_menu_corner(const BootContext& ctx) {
    lua_State* L = ctx.ui_lua_state.raw();
    lua_pushstring(L, kAsked);
    lua_rawget(L, LUA_REGISTRYINDEX);
    const bool asked = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    if (asked) {
        lua_pushstring(L, kAsked);
        lua_pushnil(L);
        lua_rawset(L, LUA_REGISTRYINDEX);
        return true;
    }

    static bool failed = false; // once: what does not work is not tried in every frame
    if (failed || ctx.game_state_mgr.current() != GameState::FRONT_END) return false;
    const auto* menu = main_menu(ctx);
    if (!menu || menu->hidden() || menu->lua_table_ref() < 0 || child(menu, kBox)) return false;
    const std::string playing = game_profile() == GameProfile::FafExe ? "Playing with " + ctx.game
                                                                      : "Playing Forged Alliance only";
    if (auto error = scripts::call(L, scripts::app::menu_corner, 0, scripts::InRegistry{menu->lua_table_ref()},
                                   std::string(kBox) + " " + log::version(), playing, &l_change)) {
        spdlog::warn("The main menu goes without OpenSupcom's box: {}", *error);
        failed = true;
    }
    return false;
}

void ask_for_setup(const BootContext& ctx, const cli::CommandLine& args) {
    // The scripts write them when an option changes, but not everything that they have set.
    if (auto saved = ctx.ui_lua_state.do_string("SavePreferences()"); !saved)
        spdlog::warn("The preferences were not saved: {}", saved.error().message);
    auto options = args.lasting();
    options.insert(options.begin(), "--setup");
    std::string line;
    for (const auto& option : options) line += " " + option;
    spdlog::info("OpenSupcom is to start again with the setup screen:{}", line);
    if (ctx.next_start) ctx.next_start->options = std::move(options);
}

} // namespace osc
