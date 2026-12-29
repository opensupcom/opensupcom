// What `event.KeyCode` carries for a key, against every number and constant the game's scripts
// compare it with.

#include <catch2/catch_test_macros.hpp>

#include <GLFW/glfw3.h>

#include <map>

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
