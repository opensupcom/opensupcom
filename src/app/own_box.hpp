#pragma once
///
/// What OpenSupcom's own boxes in the game's screens have in common. Such a box looks like the setup screen,
/// so that nobody takes it for a part of the game, whose scripts stay as they are.
///
#include "scripts/app.hpp"
#include "scripts/embedded_script.hpp"
#include "ui/ui_control.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>

namespace osc {

inline constexpr const char* kOwnBox = "OpenSupcom"; ///< our_look.lua gives each of them this name

/// The child of that name, or null, also when there is no parent.
inline const ui::UIControl* child(const ui::UIControl* of, std::string_view name) {
    if (!of) return nullptr;
    const auto& all = of->children();
    const auto it = std::find_if(all.begin(), all.end(),
                                 [&](const auto* c) { return c && !c->destroyed() && c->name() == name; });
    return it == all.end() ? nullptr : *it;
}

/// Calls the function of `script` with the table of our_look.lua and then with `args`. Returns the error.
template <typename... Args>
std::optional<std::string> put_own_box(lua_State* L, const scripts::EmbeddedScript& script, const Args&... args) {
    if (auto error = scripts::run(L, scripts::app::our_look, 1)) return error;
    const int look = lua_gettop(L);
    auto error = scripts::call(L, script, 0, scripts::OnStack{look}, args...);
    lua_settop(L, look - 1);
    return error;
}

} // namespace osc
