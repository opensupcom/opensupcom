#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "sim/sim_state.hpp"
#include "ui/ui_control.hpp"

extern "C" {
#include <lua.h>
}

TEST_CASE("untextured Bitmap is not an implicit black overlay",
          "[ui][bitmap]") {
    osc::lua::LuaState lua;
    osc::ui::UIControlRegistry registry;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, registry);

    // By the constructor that Bitmap.__init calls, without a texture.
    auto created = lua.do_string(R"(
        canvas = {}
        InternalCreateBitmap(canvas, nil)
        moho.control_methods.SetNeedsFrameUpdate(canvas, true)
    )");
    REQUIRE(created.ok());
    lua_getglobal(lua.raw(), "canvas");
    lua_pushstring(lua.raw(), "_c_object");
    lua_rawget(lua.raw(), -2);
    auto* canvas = static_cast<osc::ui::UIControl*>(lua_touserdata(lua.raw(), -1));
    lua_pop(lua.raw(), 2);
    REQUIRE(canvas != nullptr);
    CHECK(canvas->texture_path().empty());
    CHECK_FALSE(canvas->has_solid_color()); // fails with the old constructor
    CHECK_FALSE(canvas->hidden());         // do not hide the canvas to fix it
    CHECK(canvas->needs_frame_update());

    // One that was made black on purpose is drawn.
    auto colored = lua.do_string(R"(
        moho.bitmap_methods.InternalSetSolidColor(canvas, 'FF000000')
    )");
    REQUIRE(colored.ok());
    CHECK(canvas->has_solid_color());
    CHECK(canvas->solid_color() == 0xFF000000u);

    // A texture replaces the colour. Whether there is such a file does not matter here.
    auto textured = lua.do_string(R"(
        moho.bitmap_methods.SetNewTexture(canvas, '/test/bitmap.dds', 1)
    )");
    REQUIRE(textured.ok());
    CHECK_FALSE(canvas->has_solid_color());
    CHECK(canvas->texture_path() == "/test/bitmap.dds");
}

// A Bitmap shows one thing: SetTexture, SetSolidColor and ShareTextures each replace what was
// there (exe 0x007884e0, 0x00788a50, 0x00787280). By the functions that bitmap.lua calls.
TEST_CASE("a solid color replaces the texture, and the reverse",
          "[ui][bitmap]") {
    osc::lua::LuaState lua;
    osc::ui::UIControlRegistry registry;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_ui_bindings(lua, registry);

    auto run = [&](const char* src) {
        auto r = lua.do_string(src);
        INFO(src);
        REQUIRE(r.ok());
    };
    auto control = [&](const char* name) {
        lua_getglobal(lua.raw(), name);
        lua_pushstring(lua.raw(), "_c_object");
        lua_rawget(lua.raw(), -2);
        auto* c = static_cast<osc::ui::UIControl*>(
            lua_touserdata(lua.raw(), -1));
        lua_pop(lua.raw(), 2);
        REQUIRE(c != nullptr);
        return c;
    };
    auto number = [&](const std::string& expr) {
        auto r = lua.do_string("__n = " + expr);
        INFO(expr);
        REQUIRE(r.ok());
        lua_getglobal(lua.raw(), "__n");
        const double n = lua_tonumber(lua.raw(), -1);
        lua_pop(lua.raw(), 1);
        return n;
    };

    run(R"(
        icon = {}
        InternalCreateBitmap(icon, nil)
        bm = moho.bitmap_methods
        bm.SetNewTexture(icon, {'/a/0.dds', '/a/1.dds', '/a/2.dds'}, 1)
        bm.SetPingPongPattern(icon)
        bm.SetFrame(icon, 2)
    )");
    auto* icon = control("icon");
    REQUIRE(icon->textures().size() == 3);
    REQUIRE(number("bm.GetFrame(icon)") == 2);
    // As many as the pattern has: 0 1 2 1 0.
    REQUIRE(number("bm.GetNumFrames(icon)") == 5);

    // As the grid does it with a cell that is used again.
    run("bm.InternalSetSolidColor(icon, '00000000')");
    CHECK(icon->has_solid_color());
    CHECK(icon->texture_path().empty());
    CHECK(icon->textures().empty());
    CHECK(number("bm.GetFrame(icon)") == 0);
    CHECK(number("bm.GetNumFrames(icon)") == 1); // the colour is the texture
    // A colour is a texture of 2x2, and the script reads that.
    CHECK(number("icon.BitmapWidth()") == 2);
    CHECK(number("icon.BitmapHeight()") == 2);

    // Sharing a colour does not share an old texture.
    run(R"(
        other = {}
        InternalCreateBitmap(other, nil)
        bm.SetNewTexture(other, '/b.dds', 1)
        bm.ShareTextures(other, icon)
    )");
    auto* other = control("other");
    CHECK(other->texture_path().empty());
    CHECK(other->has_solid_color());

    // And a list of textures begins at its first frame.
    run(R"(
        bm.SetNewTexture(icon, {'/c/0.dds', '/c/1.dds'}, 1)
    )");
    CHECK_FALSE(icon->has_solid_color());
    CHECK(icon->texture_path() == "/c/0.dds");
    CHECK(number("bm.GetFrame(icon)") == 0);
    CHECK(number("bm.GetNumFrames(icon)") == 2);
}
