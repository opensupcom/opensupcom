// What a control does by itself between two events: play a texture list, follow a drag, count
// frames, stay inside its parent. Through the bindings of the game's maui/*.lua, without the
// game's files.

#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "renderer/font_cache.hpp"
#include "renderer/texture_cache.hpp"
#include "renderer/ui_renderer.hpp"
#include "sim/sim_state.hpp"
#include "ui/ui_control.hpp"
#include "ui/ui_dispatch.hpp"

#include <string>

extern "C" {
#include <lua.h>
}

using osc::renderer::ClipRect;

namespace {

struct Screen {
    osc::lua::LuaState lua;
    osc::ui::UIControlRegistry registry;
    osc::sim::SimState sim{lua.raw(), nullptr};

    Screen() {
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_ui_bindings(lua, registry);
        run("root = GetFrame(0)");
    }
    void run(const char* source) {
        const auto result = lua.do_string(source);
        INFO(source);
        INFO((result ? std::string() : result.error().message));
        REQUIRE(result.ok());
    }
    osc::ui::UIControl* control(const char* name) {
        lua_State* L = lua.raw();
        lua_getglobal(L, name);
        lua_pushstring(L, "_c_object");
        lua_rawget(L, -2);
        auto* found = static_cast<osc::ui::UIControl*>(lua_touserdata(L, -1));
        lua_pop(L, 2);
        REQUIRE(found);
        return found;
    }
    std::string text(const char* name) {
        lua_State* L = lua.raw();
        lua_getglobal(L, name);
        const std::string value = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
        return value;
    }
};

} // namespace

TEST_CASE("A bitmap plays its textures", "[ui][controls]") {
    Screen s;
    s.run(R"(
        picture = {}
        InternalCreateBitmap(picture, root)
        bitmap = moho.bitmap_methods
        bitmap.SetNewTexture(picture, { '/0.dds', '/1.dds', '/2.dds', '/3.dds' })
    )");
    auto* picture = s.control("picture");
    CHECK(picture->num_frames() == 4);
    CHECK(picture->texture_path() == "/0.dds");
    s.run("bitmap.SetPingPongPattern(picture)");
    CHECK(picture->frame_pattern() == std::vector<osc::i32>{0, 1, 2, 3, 2, 1, 0});
    s.run("bitmap.SetForwardPattern(picture)");
    CHECK(picture->frame_pattern() == std::vector<osc::i32>{0, 1, 2, 3});

    osc::renderer::UIRenderer renderer;
    const auto after = [&](float seconds) {
        renderer.advance_animations(s.lua.raw(), s.registry, seconds);
        return picture->current_frame();
    };
    s.run("bitmap.SetFrameRate(picture, 10)");
    CHECK(after(0.15f) == 0); // nobody has said Play
    s.run("bitmap.Loop(picture, false) bitmap.Play(picture)");
    CHECK(after(0.11f) == 1);
    CHECK(after(0.10f) == 2);
    CHECK(after(0.10f) == 3);
    CHECK(picture->anim_playing());
    CHECK(after(0.10f) == 3); // the last one stays
    CHECK_FALSE(picture->anim_playing());

    s.run("bitmap.SetFrame(picture, 3) bitmap.Loop(picture, true) bitmap.Play(picture)");
    CHECK(after(0.11f) == 0); // round again
    CHECK(picture->anim_playing());
    s.run("bitmap.Stop(picture)");
    CHECK(after(1.0f) == 0);
}

// The shares behind the lines of FAF's graph of the scores (hotstats.lua) have their
// bottom above their top, and the original draws them (exe 0x00787de0, 0x00454e20).
TEST_CASE("A picture whose edges have changed places is drawn turned over", "[ui][controls]") {
    Screen s;
    s.run(R"(
        for name, value in { Left = 0, Top = 0, Right = 800, Bottom = 600, Width = 800, Height = 600, Depth = 0 } do
            root[name] = { value }
        end
        local function piece(left, top, right, bottom)
            local one = {}
            InternalCreateBitmap(one, root)
            for name, value in { Left = left, Top = top, Right = right, Bottom = bottom, Width = right - left,
                Height = bottom - top, Depth = 1 } do one[name] = { value } end
            moho.bitmap_methods.InternalSetSolidColor(one, 'ff112233')
            return one
        end
        upright = piece(10, 20, 40, 60)
        upset = piece(10, 60, 40, 20)
        turned = piece(40, 60, 10, 20)
        nothing = piece(10, 20, 10, 60)
    )");
    osc::renderer::UIRenderer renderer;
    osc::renderer::TextureCache textures;
    osc::renderer::FontCache fonts;
    renderer.update(s.lua.raw(), s.registry, textures, fonts, 800, 600);
    int drawn = 0;
    for (const auto& quad : renderer.quads()) {
        const auto& r = quad.inst.rect;
        CHECK((r[0] == 10 && r[1] == 20 && r[2] == 30 && r[3] == 40));
        ++drawn;
    }
    CHECK(drawn == 3);
}

TEST_CASE("A border keeps the textures it is not given anew", "[ui][controls]") {
    Screen s;
    s.run(R"(
        border = {}
        InternalCreateBorder(border, root)
        moho.border_methods.SetNewTextures(border, '/v', '/h', '/ul', '/ur', '/ll', '/lr')
        moho.border_methods.SetNewTextures(border, '/new', nil, nil, nil, nil, nil)
    )");
    const auto* border = s.control("border");
    CHECK(border->border_tex_vert() == "/new");
    CHECK(border->border_tex_horiz() == "/h");
    CHECK(border->border_tex_ul() == "/ul");
    CHECK(border->border_tex_lr() == "/lr");
}

TEST_CASE("The cursor goes back to its default", "[ui][controls]") {
    Screen s;
    s.run(R"(
        cursor = {}
        _c_CreateCursor(cursor)
        methods = moho.cursor_methods
        methods.SetDefaultTexture(cursor, '/arrow.dds', 1, 2)
        methods.SetNewTexture(cursor, '/attack.dds', 15, 16)
    )");
    const auto* cursor = s.control("cursor");
    CHECK(cursor->cursor_texture() == "/attack.dds");
    CHECK(cursor->cursor_hotspot_x() == 15);
    CHECK(cursor->cursor_hotspot_y() == 16);
    s.run("methods.ResetToDefault(cursor)");
    CHECK(cursor->cursor_texture() == "/arrow.dds");
    CHECK(cursor->cursor_hotspot_x() == 1);
    CHECK(cursor->cursor_hotspot_y() == 2);
    CHECK(cursor->cursor_visible());
    s.run("methods.Hide(cursor)");
    CHECK_FALSE(cursor->cursor_visible());
    s.run("methods.Show(cursor)");
    CHECK(cursor->cursor_visible());
}

TEST_CASE("A dragger hears where the mouse goes until it is let go", "[ui][controls]") {
    Screen s;
    s.run(R"(
        heard = ''
        dragger = {
            OnMove = function(self, x, y) heard = heard .. 'move ' .. x .. ' ' .. y .. ';' end,
            OnRelease = function(self, x, y) heard = heard .. 'release ' .. x .. ' ' .. y .. ';' end,
            OnCancel = function(self) heard = heard .. 'cancel;' end,
        }
        InternalCreateDragger(dragger)
        PostDragger(root, 1, dragger)
    )");
    osc::ui::UIDispatch dispatch;
    const auto deal = [&] { dispatch.dispatch_events(s.lua.raw(), s.registry); };
    dispatch.on_cursor_pos(300, 200);
    deal();
    dispatch.on_cursor_pos(400, 250);
    dispatch.on_mouse_button(0, 0, 0); // the left button goes up
    deal();
    dispatch.on_cursor_pos(500, 300);
    deal();
    CHECK(s.text("heard") == "move 300 200;move 400 250;release 400 250;");

    s.run("heard = '' PostDragger(root, 1, dragger)");
    dispatch.on_key(256, 1, 0); // Esc goes down
    deal();
    dispatch.on_cursor_pos(600, 300);
    deal();
    CHECK(s.text("heard") == "cancel;");
}

TEST_CASE("Every click on a button counts that a script makes anew under a still mouse", "[ui][controls]") {
    // The construction panel does this after each click and whenever its unit asks for a
    // refresh; a button clicks when the mouse button comes up while the mouse is over it.
    Screen s;
    s.run(R"(
        heard, clicks = '', 0
        function anew()
            if button then moho.control_methods.Destroy(button) end
            local self = {}
            button = self
            self.HandleEvent = function(self, event)
                heard = heard .. event.Type .. ';'
                if event.Type == 'MouseEnter' then self.over = true
                elseif event.Type == 'MouseExit' then self.over = false
                elseif event.Type == 'ButtonPress' or event.Type == 'ButtonDClick' then
                    local dragger = {}
                    dragger.OnRelease = function()
                        if self.over then
                            clicks = clicks + 1
                            anew()
                        end
                    end
                    InternalCreateDragger(dragger)
                    PostDragger(root, event.KeyCode, dragger)
                end
                return true
            end
            InternalCreateGroup(self, root)
            self.Left, self.Top, self.Right, self.Bottom, self.Depth = 100, 100, 200, 200, 5
        end
        anew()
    )");
    osc::ui::UIDispatch dispatch;
    const auto deal = [&] { dispatch.dispatch_events(s.lua.raw(), s.registry); };
    const auto clicked = [&] {
        s.run("said = tostring(clicks)");
        return std::stoi(s.text("said"));
    };
    dispatch.on_cursor_pos(150, 150);
    deal();
    CHECK(s.text("heard") == "MouseEnter;MouseMotion;");
    constexpr int kTimes = 10;
    for (int i = 1; i <= kTimes; ++i) {
        dispatch.on_mouse_button(0, 1, 0);
        deal();
        dispatch.on_mouse_button(0, 0, 0);
        deal();
        CHECK(clicked() == i);
    }

    // Between the press and the release: the old one is clicked, which is what was pressed,
    // and the new one knows where the mouse is.
    dispatch.on_mouse_button(0, 1, 0);
    deal();
    s.run("heard = '' anew()");
    dispatch.on_mouse_button(0, 0, 0);
    deal();
    CHECK(clicked() == kTimes + 1);
    CHECK(s.text("heard") == "MouseEnter;");

    // The wheel tells it too, before it turns.
    s.run("heard = ''");
    dispatch.on_scroll(1.0);
    deal();
    CHECK(s.text("heard") == "MouseEnter;WheelRotation;");
}

TEST_CASE("OnFrame is for who asked for it", "[ui][controls]") {
    Screen s;
    s.run(R"(
        heard = ''
        clock = { OnFrame = function(self, seconds) heard = heard .. seconds .. ';' end }
        InternalCreateGroup(clock, root)
    )");
    osc::ui::UIDispatch dispatch;
    const auto frame = [&](double seconds) {
        dispatch.update_controls(s.lua.raw(), s.registry, seconds);
        return s.text("heard");
    };
    CHECK(frame(0.5).empty());
    s.run("moho.control_methods.SetNeedsFrameUpdate(clock, true)");
    CHECK(frame(0.5) == "0.5;");
    CHECK(frame(0.25) == "0.5;0.25;");
    s.run("moho.control_methods.SetNeedsFrameUpdate(clock, false)");
    CHECK(frame(0.5) == "0.5;0.25;");
    s.run("moho.control_methods.SetNeedsFrameUpdate(clock, true) moho.control_methods.Destroy(clock)");
    CHECK(frame(0.5) == "0.5;0.25;");
}

TEST_CASE("What is drawn stays inside every parent", "[ui][controls]") {
    const auto cut = ClipRect::intersect;
    CHECK((cut({10, 20, 100, 80}, {50, 40, 200, 100}) == ClipRect{50, 40, 60, 60}));
    CHECK((cut({0, 0, 200, 200}, {50, 50, 80, 60}) == ClipRect{50, 50, 80, 60}));
    CHECK((cut({-50, -50, 100, 100}, {0, 0, 200, 200}) == ClipRect{0, 0, 50, 50}));
    const auto grandchild = cut(cut({100, 100, 400, 300}, {200, 150, 500, 500}), {0, 0, 1600, 900});
    CHECK((grandchild == ClipRect{200, 150, 300, 250}));
    for (const ClipRect& outside : {ClipRect{50, 0, 50, 50}, ClipRect{400, 400, 50, 50}}) {
        const auto none = cut({0, 0, 50, 50}, outside);
        CHECK((none.w == 0 && none.h == 0));
    }
}

TEST_CASE("A scrollbar lets go of what it scrolled", "[ui][controls]") {
    Screen s;
    s.run(R"(
        seen = setmetatable({}, { __mode = 'v' })
        for i = 1, 20 do
            local list, bar = {}, {}
            InternalCreateItemList(list, root)
            InternalCreateScrollbar(bar, root, 'Vert')
            moho.scrollbar_methods.SetScrollable(bar, list)
            seen[i] = list
            moho.control_methods.Destroy(bar)
            moho.control_methods.Destroy(list)
        end
    )");
    s.registry.purge_deleted();
    s.run(R"(
        collectgarbage()
        local held = 0
        for _, list in seen do held = held + 1 end
        assert(held <= 1, held .. ' lists are still there') -- the last may be on the stack
    )");
}
