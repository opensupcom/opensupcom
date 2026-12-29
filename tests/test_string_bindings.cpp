// The string functions both Lua states share, and the one colour decoder.

#include <catch2/catch_test_macros.hpp>

#include <cctype>
#include <string>

#include "core/color.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/sim_state.hpp"
#include "ui/ui_control.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace {

struct States {
    osc::lua::LuaState sim_lua, ui_lua;
    osc::sim::SimState sim{sim_lua.raw(), nullptr};
    osc::ui::UIControlRegistry registry;
    // In the order the boot registers them, so the last copy is the one tried.
    States() {
        for (auto* l : {&sim_lua, &ui_lua}) {
            osc::lua::register_init_bindings(*l);
            osc::lua::register_blueprint_bindings(*l);
            osc::lua::register_moho_bindings(*l, sim);
        }
        osc::lua::register_sim_bindings(sim_lua, sim);
        osc::lua::register_ui_bindings(ui_lua, registry);
    }
};

/// `return <expr>` as a string; an error as "error: <message>".
std::string eval(lua_State* L, const std::string& expr) {
    const std::string src = "return " + expr;
    std::string out;
    if (luaL_loadbuffer(L, src.c_str(), src.size(), "=t") != 0 ||
        lua_pcall(L, 0, 1, 0) != 0)
        out = "error: ";
    if (const char* s = lua_tostring(L, -1)) out += s;
    lua_pop(L, 1);
    return out;
}

} // namespace

TEST_CASE("STR_Utf8SubString counts characters from 1, in both Lua states",
          "[lua][utf8]") {
    States s;
    const std::string words[] = {
        "plain", "\xC3\x85ngstr\xC3\xB6m", "\xE2\x82\xAC\xE2\x82\xAC 5",
        "\xF0\x9F\x98\x80" "a" "\xD0\x9C", "x"};
    for (lua_State* L : {s.sim_lua.raw(), s.ui_lua.raw()}) {
        for (const auto& w : words) {
            const std::string q = "'" + w + "'";
            const int n = std::stoi(eval(L, "STR_Utf8Len(" + q + ")"));
            std::string one_by_one;
            for (int k = 0; k <= n; ++k) {
                const std::string at = std::to_string(k);
                const std::string head =
                    eval(L, "STR_Utf8SubString(" + q + ", 1, " + at + ")");
                // What is left starts at the next one, and may be nothing.
                const std::string tail =
                    eval(L, "STR_Utf8SubString(" + q + ", " + at + " + 1, " +
                                std::to_string(n) + " - " + at + ")");
                CHECK(head + tail == w);
                CHECK(eval(L, "STR_Utf8Len('" + head + "')") == at);
                if (k > 0)
                    one_by_one +=
                        eval(L, "STR_Utf8SubString(" + q + ", " + at + ", 1)");
            }
            CHECK(one_by_one == w);
            CHECK(eval(L, "STR_Utf8SubString(" + q + ", 1, 1000)") == w);
        }
        // Past the end is an error in retail (exe 0x0096ece1).
        CHECK(eval(L, "STR_Utf8SubString('abc', 5, 1)").find("error:") == 0);
    }
}

TEST_CASE("one decoder reads every form of colour", "[core][color]") {
    using osc::core::decode_color;
    CHECK(decode_color("80102030") == 0x80102030u);
    CHECK(decode_color("aAbBcCdD") == 0xaabbccddu);
    CHECK(decode_color("102030") == 0xff102030u); // no alpha is opaque
    CHECK(decode_color("transparent") == 0u);
    for (const char* bad : {"", "7F", "12345", "1234567", "#102030", "10203g",
                            "nocolour"})
        CHECK_FALSE(decode_color(bad).has_value());

    REQUIRE_FALSE(osc::core::color_names().empty());
    for (const auto name : osc::core::color_names()) {
        std::string upper(name);
        for (char& c : upper)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        INFO(name);
        REQUIRE(decode_color(name).has_value());
        CHECK(decode_color(name) == decode_color(upper));
    }
    CHECK(decode_color("white") == decode_color("ffffff"));
    CHECK(decode_color("Black") == decode_color("ff000000"));
    CHECK(decode_color("fuchsia") == decode_color("Magenta"));
}

TEST_CASE("the scripts' colour bindings all use it", "[lua][color]") {
    States s;
    lua_State* L = s.ui_lua.raw();
    CHECK(eval(L, "table.getn(EnumColorNames())") ==
          std::to_string(osc::core::color_names().size()));

    const std::string make =
        "(function() local b = {} setmetatable(b, {__index = "
        "moho.bitmap_methods}) InternalCreateBitmap(b, nil) "
        "rawset(_G, 'b', b) return 'ok' end)()";
    REQUIRE(eval(L, make) == "ok");
    osc::ui::UIControl* c = nullptr;
    for (const auto& p : s.registry.all())
        if (p) c = p.get();
    REQUIRE(c);

    const auto call = [&](const std::string& method, const std::string& colour) {
        return eval(L, "(function() b:" + method + "('" + colour +
                           "') return 'ok' end)()");
    };
    REQUIRE(call("InternalSetSolidColor", "Orange") == "ok");
    CHECK(c->solid_color() == osc::core::decode_color("orange"));
    REQUIRE(call("InternalSetSolidColor", "102030") == "ok");
    CHECK(c->solid_color() == osc::core::decode_color("ff102030"));
    // FAF's mask tints and leaves the picture's alpha alone.
    REQUIRE(call("SetColorMask", "00FF0000") == "ok");
    CHECK(c->color_mask() == osc::core::decode_color("red"));

    CHECK(call("InternalSetSolidColor", "nocolour") ==
          "error: t:1: Unknown color: nocolour");
    CHECK(call("SetColorMask", "7F") == "error: t:1: Unknown color: 7F");
    CHECK(c->color_mask() == osc::core::decode_color("red"));
}
