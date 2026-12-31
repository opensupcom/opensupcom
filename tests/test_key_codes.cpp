// What `event.KeyCode` carries for a key, against every number and constant the game's scripts
// compare it with.

#include <catch2/catch_test_macros.hpp>

#include <GLFW/glfw3.h>

#include <map>
#include <string_view>
#include <vector>

#include "ui/keymap.hpp"

namespace {
int code(int glfw) {
    return osc::ui::vk_to_key_code(osc::ui::glfw_key_to_vk(glfw));
}
} // namespace

TEST_CASE("event.KeyCode is what the shipped scripts compare with",
          "[ui][keymap]") {
    // VK_ESCAPE and the others of uiutil.lua.
    CHECK(code(GLFW_KEY_ESCAPE) == 27);
    CHECK(code(GLFW_KEY_ENTER) == 13);
    CHECK(code(GLFW_KEY_KP_ENTER) == 13);
    CHECK(code(GLFW_KEY_SPACE) == 32);
    CHECK(code(GLFW_KEY_TAB) == 9);
    CHECK(code(GLFW_KEY_BACKSPACE) == 8);
    CHECK(code(GLFW_KEY_PAUSE) == 310);
    CHECK(code(GLFW_KEY_DELETE) == 127); // saveload.lua
    CHECK(code(GLFW_KEY_F1) == 342);     // keybindings, objectivedetail,
                                         // FAF's notify customiser
    CHECK(code(GLFW_KEY_F3) == 344);     // transmissionlog.lua
    CHECK(code(GLFW_KEY_F4) == 345);     // shareresources.lua
    CHECK(code(GLFW_KEY_F11) == 352);    // connectivity.lua
    // splash.lua and campaignmovies.lua leave on either button.
    CHECK(osc::ui::glfw_button_to_key_code(GLFW_MOUSE_BUTTON_LEFT) == 1);
    CHECK(osc::ui::glfw_button_to_key_code(GLFW_MOUSE_BUTTON_RIGHT) == 3);
    // buildmode.lua and construction.lua compare with string.byte.
    for (int k = GLFW_KEY_A; k <= GLFW_KEY_Z; ++k) CHECK(code(k) == k);
    for (int k = GLFW_KEY_0; k <= GLFW_KEY_9; ++k) CHECK(code(k) == k);
}

TEST_CASE("no two virtual keys share a key code", "[ui][keymap]") {
    std::map<int, int> seen;
    for (int vk = 1; vk < 0xDF; ++vk) {
        const int c = osc::ui::vk_to_key_code(vk);
        if (c == vk && !(vk >= '0' && vk <= '9') && !(vk >= 'A' && vk <= 'Z'))
            continue; // not in the toolkit's table: never given another's code
        INFO("vk " << vk);
        CHECK(seen.emplace(c, vk).second);
    }
}

TEST_CASE("IsKeyDown finds the keys that a script means, by name and by number", "[ui][keymap]") {
    using Keys = std::vector<int>;
    const Keys shift{GLFW_KEY_LEFT_SHIFT, GLFW_KEY_RIGHT_SHIFT};
    const Keys control{GLFW_KEY_LEFT_CONTROL, GLFW_KEY_RIGHT_CONTROL};
    const Keys alt{GLFW_KEY_LEFT_ALT, GLFW_KEY_RIGHT_ALT};
    const auto named = [](std::string_view name) {
        const auto code = osc::ui::key_code_by_name(name);
        return code ? osc::ui::glfw_keys_of(*code) : Keys{-1};
    };
    CHECK(named("Shift") == shift);
    CHECK(named("Control") == control);
    CHECK(named("MENU") == alt); // hotbuild.lua
    CHECK(named("ESCAPE") == Keys{GLFW_KEY_ESCAPE});
    CHECK(named("Alt").empty()); // it has a name, and no key
    CHECK(named("F12") == Keys{GLFW_KEY_F12});
    CHECK(named("nothing") == Keys{-1});

    // worldview.lua has Windows' own numbers for these three.
    CHECK(osc::ui::glfw_keys_of(16) == shift);
    CHECK(osc::ui::glfw_keys_of(17) == control);
    CHECK(osc::ui::glfw_keys_of(18) == alt);
    // Any other key by what event.KeyCode says of it.
    for (int key : {GLFW_KEY_A, GLFW_KEY_7, GLFW_KEY_DELETE, GLFW_KEY_F3, GLFW_KEY_UP, GLFW_KEY_KP_5})
        CHECK(osc::ui::glfw_keys_of(code(key)) == Keys{key});
}
