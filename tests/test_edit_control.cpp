// A text field without the game's scripts: the order and the arguments of its callbacks, what
// they answer, selecting by mouse and keyboard, scrolling, and the keys that are no text. The
// game's chat is typed into by the hudui test.
#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "sim/sim_state.hpp"
#include "ui/ui_control.hpp"
#include "ui/ui_dispatch.hpp"

#include <GLFW/glfw3.h>

#include <set>

extern "C" {
#include <lua.h>
}

namespace {

struct EditFixture {
    osc::lua::LuaState lua;
    osc::ui::UIControlRegistry registry;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::ui::UIDispatch dispatch;
    osc::ui::UIControl* edit = nullptr;

    EditFixture() {
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_ui_bindings(lua, registry);
        // Without a font every letter is 6 wide: a place is 100 + 6 * index, and ten letters
        // fill the field.
        run(R"(
            log = ''
            local function note(name, a, b)
                log = log .. name .. '(' .. tostring(a) ..
                      (b ~= nil and ',' .. tostring(b) or '') .. ') '
            end
            edit = {
                OnTextChanged = function(self, new, old)
                    note('changed', new, old)
                    if fix then em.SetText(self, fix) end
                end,
                OnCharPressed = function(self, code)
                    note('char', code)
                    return swallow
                end,
                OnEnterPressed = function(self, text)
                    note('enter', text)
                    return keep
                end,
                OnEscPressed = function(self, text)
                    note('esc', text)
                    return keep
                end,
                OnNonTextKeyPressed = function(self, code, event)
                    note('key', code, event.Modifiers.Shift and 'Shift' or '-')
                end,
                OnLoseKeyboardFocus = function(self) note('lose') end,
                HandleEvent = function(self, event)
                    note('HandleEvent', event.Type)
                    return true
                end,
            }
            em = moho.edit_methods
            InternalCreateEdit(edit, GetFrame(0))
            em.SetNewFont(edit, 'none', 10)
            for name, value in {Left = 100, Top = 100, Width = 60, Height = 20,
                                Right = 160, Bottom = 120, Depth = 5} do
                edit[name][1] = value
            end
            local root = GetFrame(0)
            for name, value in {Left = 0, Top = 0, Width = 800, Height = 600,
                                Right = 800, Bottom = 600, Depth = 0} do
                root[name][1] = value
            end
            em.AcquireFocus(edit)
        )");
        lua_getglobal(lua.raw(), "edit");
        lua_pushstring(lua.raw(), "_c_object");
        lua_rawget(lua.raw(), -2);
        edit = static_cast<osc::ui::UIControl*>(lua_touserdata(lua.raw(), -1));
        lua_pop(lua.raw(), 2);
        REQUIRE(edit != nullptr);
        REQUIRE(registry.keyboard_focus() == edit);
    }

    void run(const std::string& src) {
        auto r = lua.do_string(src);
        INFO(src);
        if (!r) FAIL(r.error().message);
    }
    std::string log() {
        lua_getglobal(lua.raw(), "log");
        std::string s = lua_tostring(lua.raw(), -1);
        lua_pop(lua.raw(), 1);
        run("log = ''");
        return s;
    }
    void pump() { dispatch.dispatch_events(lua.raw(), registry); }
    void type(const char* ascii) {
        for (; *ascii; ++ascii) dispatch.on_char(static_cast<osc::u32>(*ascii));
        pump();
    }
    void key(int code, int mods = 0) {
        dispatch.on_key(code, GLFW_PRESS, mods);
        pump();
    }
    void mouse(double x, int action) {
        dispatch.on_cursor_pos(x, 110);
        if (action >= 0) dispatch.on_mouse_button(0, action, 0);
        pump();
    }
    const std::string& text() const { return edit->text_content(); }
};

} // namespace

TEST_CASE("edit: every typed character asks, then tells", "[ui][edit]") {
    EditFixture f;
    f.type("ab");
    CHECK(f.log() == "char(97) changed(a,) char(98) changed(ab,a) ");
    // The script's own HandleEvent is never asked: it would have consumed.

    f.run("swallow = true");
    f.type("c");
    CHECK(f.text() == "ab");
    CHECK(f.log() == "char(99) ");
    f.run("swallow = false");

    // SetText from inside OnTextChanged is not reported again.
    f.run("fix = 'fixed'");
    f.type("c");
    CHECK(f.text() == "fixed");
    CHECK(f.log() == "char(99) changed(abc,ab) ");
    f.run("fix = nil");

    f.key(GLFW_KEY_BACKSPACE);
    CHECK(f.log() == "changed(fixe,fixed) ");
    f.key(GLFW_KEY_HOME);
    f.key(GLFW_KEY_DELETE);
    CHECK(f.text() == "ixe");
    CHECK(f.edit->caret_position() == 0);
}

TEST_CASE("edit: Enter and Esc obey the script's answer", "[ui][edit]") {
    EditFixture f;
    f.type("hi");
    f.log();
    f.run("keep = true");
    f.key(GLFW_KEY_ENTER);
    f.key(GLFW_KEY_ESCAPE);
    CHECK(f.log() == "enter(hi) esc(hi) ");
    CHECK(f.text() == "hi");

    f.run("keep = false");
    f.key(GLFW_KEY_ENTER);
    CHECK(f.log() == "enter(hi) changed(,hi) ");
    CHECK(f.registry.keyboard_focus() == f.edit);

    // Esc empties a field that has text and leaves one that has none.
    f.type("x");
    f.key(GLFW_KEY_ESCAPE);
    CHECK(f.text().empty());
    CHECK(f.registry.keyboard_focus() == f.edit);
    f.key(GLFW_KEY_ESCAPE);
    CHECK(f.registry.keyboard_focus() == nullptr);
    CHECK_FALSE(f.edit->caret_visible());
}

TEST_CASE("edit: keys that are not text go to OnNonTextKeyPressed",
          "[ui][edit]") {
    EditFixture f;
    f.key(GLFW_KEY_UP);
    f.key(GLFW_KEY_PAGE_DOWN, GLFW_MOD_SHIFT);
    f.key(GLFW_KEY_LEFT_SHIFT, GLFW_MOD_SHIFT);
    f.key(GLFW_KEY_A); // the character event carries it, not the key
    CHECK(f.log() == "key(38,-) key(34,Shift) "); // Windows VK codes
    // Above 300 a character counts as one of them; FAF inserts it from Lua.
    f.dispatch.on_char(0x416);
    f.dispatch.on_char(0xE5);
    f.pump();
    CHECK(f.log() == "key(1046,-) char(229) changed(\xC3\xA5,) ");
}

TEST_CASE("edit: MaxChars counts characters and cuts what is pasted",
          "[ui][edit]") {
    EditFixture f;
    f.run("em.SetMaxChars(edit, 4)  em.SetText(edit, '\xC3\xA5\xC3\xA4\xC3\xB6xyz')");
    CHECK(f.text() == "\xC3\xA5\xC3\xA4\xC3\xB6x");
    f.log();
    f.type("q");
    CHECK(f.text() == "\xC3\xA5\xC3\xA4\xC3\xB6x");
    CHECK(f.log() == "char(113) "); // asked, but nothing changed

    // Cut everything, make room for less, paste.
    f.key(GLFW_KEY_HOME, GLFW_MOD_SHIFT);
    f.key(GLFW_KEY_X, GLFW_MOD_CONTROL);
    CHECK(f.text().empty());
    f.type("ab");
    f.key(GLFW_KEY_V, GLFW_MOD_CONTROL);
    CHECK(f.text() == "ab\xC3\xA5\xC3\xA4");
}

TEST_CASE("edit: text that is not UTF-8 is edited like any other",
          "[ui][edit]") {
    EditFixture f;
    f.run("em.SetText(edit, 'a\xA9z')"); // Latin-1: the sign goes with the 'a'
    f.key(GLFW_KEY_BACKSPACE);
    CHECK(f.text() == "a\xA9");
    f.type("q");
    CHECK(f.text() == "a\xA9q");
    f.key(GLFW_KEY_BACKSPACE);
    f.key(GLFW_KEY_BACKSPACE);
    CHECK(f.text().empty());
}

TEST_CASE("edit: selecting with the keyboard", "[ui][edit]") {
    EditFixture f;
    f.type("one two  three");
    const int shift = GLFW_MOD_SHIFT, ctrl = GLFW_MOD_CONTROL;
    const auto selection = [&] {
        return std::pair{f.edit->edit_sel_begin(), f.edit->edit_sel_end()};
    };
    f.key(GLFW_KEY_LEFT, ctrl);
    CHECK(f.edit->caret_position() == 9);
    f.key(GLFW_KEY_LEFT, ctrl | shift);
    CHECK(selection() == std::pair{4, 9});
    f.key(GLFW_KEY_RIGHT, shift);
    CHECK(selection() == std::pair{5, 9});
    f.key(GLFW_KEY_END, shift); // over the anchor and out the other side
    CHECK(f.edit->caret_position() == 14);
    f.key(GLFW_KEY_LEFT); // a plain move drops the selection
    CHECK(selection() == std::pair{0, 0});
    f.key(GLFW_KEY_HOME);
    f.key(GLFW_KEY_RIGHT, ctrl | shift);
    CHECK(selection() == std::pair{0, 4});
    f.type("4 ");
    CHECK(f.text() == "4 two  three"); // typing replaces it
    f.key(GLFW_KEY_BACKSPACE, ctrl);
    CHECK(f.text() == "two  three");
}

TEST_CASE("edit: the mouse places the caret, drags and picks words",
          "[ui][edit]") {
    EditFixture f;
    f.run("em.SetText(edit, 'alpha beta')  em.AbandonFocus(edit)");
    f.log();
    f.mouse(100 + 6 * 2 + 1, GLFW_PRESS);
    CHECK(f.registry.keyboard_focus() == f.edit);
    CHECK(f.edit->caret_visible());
    CHECK(f.edit->caret_position() == 2);
    f.mouse(100 + 6 * 7 + 1, -1);
    CHECK(f.edit->edit_sel_begin() == 2);
    CHECK(f.edit->edit_sel_end() == 7);
    f.mouse(700, -1); // the drag goes on outside the field
    CHECK(f.edit->edit_sel_end() == 10);
    f.mouse(100 + 6 * 7 + 1, GLFW_RELEASE);
    CHECK(f.edit->edit_sel_begin() == 2);
    // A second press right there is a double-click: the word.
    f.mouse(100 + 6 * 7 + 1, GLFW_PRESS);
    CHECK(f.edit->edit_sel_begin() == 6);
    CHECK(f.edit->edit_sel_end() == 10);
    f.mouse(100 + 6 * 7 + 1, GLFW_RELEASE);
    CHECK(f.log().empty()); // none of it goes to the script's HandleEvent
    // A press elsewhere takes the keyboard away.
    f.dispatch.on_cursor_pos(500, 500);
    f.dispatch.on_mouse_button(0, GLFW_PRESS, 0);
    f.pump();
    CHECK(f.registry.keyboard_focus() == nullptr);
    CHECK(f.log() == "lose(nil) ");
}

TEST_CASE("edit: a long line scrolls to keep the caret in view",
          "[ui][edit]") {
    EditFixture f;
    f.type("0123456789");
    CHECK(f.edit->edit_scroll() == 0); // exactly full
    f.type("AB");
    CHECK(f.edit->edit_scroll() == 2);
    f.key(GLFW_KEY_HOME);
    CHECK(f.edit->edit_scroll() == 0);
    f.key(GLFW_KEY_END);
    CHECK(f.edit->edit_scroll() == 2);
    // A click is counted from the first character shown.
    f.mouse(100 + 6 * 1 + 1, GLFW_PRESS);
    f.mouse(100 + 6 * 1 + 1, GLFW_RELEASE);
    CHECK(f.edit->caret_position() == 3);
    f.run("em.ClearText(edit)");
    CHECK(f.edit->edit_scroll() == 0);
}

TEST_CASE("edit: disabling gives up the keyboard for good",
          "[ui][edit]") {
    EditFixture f;
    f.run("em.DisableInput(edit)");
    CHECK(f.registry.keyboard_focus() == nullptr);
    f.run("em.AcquireFocus(edit)");
    CHECK(f.registry.keyboard_focus() == nullptr);
    f.run("em.EnableInput(edit)  em.AcquireFocus(edit)");
    CHECK(f.registry.keyboard_focus() == f.edit);
}

TEST_CASE("a control destroyed by its own focus change dies once",
          "[ui][focus]") {
    // As buildmode.lua does it: OnDestroy gives up the focus, that ends the mode, and the end
    // of the mode destroys the field.
    EditFixture f;
    f.run(R"(
        times = 0
        holder = {
            OnDestroy = function(self)
                times = times + 1
                moho.control_methods.AbandonKeyboardFocus(self)
            end,
            OnKeyboardFocusChange = function(self)
                moho.control_methods.Destroy(self)
            end,
        }
        InternalCreateGroup(holder, GetFrame(0))
        moho.control_methods.AcquireKeyboardFocus(holder, false)
        moho.control_methods.Destroy(holder)
        assert(times == 2)
        for i = 1, 3 do InternalCreateGroup({}, GetFrame(0)) end
    )");
    CHECK(f.registry.keyboard_focus() == nullptr);
    f.pump();
    // Its reference was given back once. Twice, and the next two controls would share one
    // table.
    std::set<int> refs;
    size_t live = 0;
    for (const auto& c : f.registry.all()) {
        if (!c || c->destroyed()) continue;
        ++live;
        refs.insert(c->lua_table_ref());
    }
    REQUIRE(live >= 4);
    CHECK(refs.size() == live);
}
