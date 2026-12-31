/// The basics of the interface, by the panels that the scripts of both games build.
///   M1   an upgrade tab shows no left-over unit icons
///   M2   text is drawn as wide as layout measured it, in every font the skins name
///   M3   WorldView:Project projects the point it is given, and GetMouseWorldPos and GetMouseScreenPos follow the mouse
///   M4   callbacks a class defines are called
///   M5   the chat takes typing, editing and Enter
///   M11  with nothing selected the build and order panels stay away
///   M15  the keys of the performance overlay and of the frame rate
/// (M6 to M10 are the mouse, in mouse_gate.cpp; M12 and M13 the minimap, in minimap_gate.cpp.)
/// Each part first shows that it has something to look at, and what it expects comes from the
/// engine or the scripts.
#include "diagnostics/maui_gate.hpp"

#include "diagnostics/hud_fixture.hpp"
#include "diagnostics/minimap_gate.hpp"
#include "diagnostics/mouse_gate.hpp"

#include "core/frame_meter.hpp"
#include "core/game_profile.hpp"
#include "lua/engine_stats.hpp"
#include "renderer/font_cache.hpp"

#include <chrono>

namespace osc {
namespace {

class MauiGate : public HudFixture {
public:
    using HudFixture::HudFixture;

    void run() {
        if (!stand_up()) return;
        upgrade_icons();
        text_width();
        class_callbacks();
        world_cursor();
        chat();
        nothing_selected();
        text_by_character();
        colour_names();
        dialog_keys();
        overlay_keys();
        run_mouse_checks(*this);
        run_minimap_checks(*this);
        destroy_world_view(); // last: it takes the HUD's world view away
        registry_pointer("__osc_input_handler", nullptr);
        registry_pointer("__osc_factory_queue", nullptr);
    }

private:

    void upgrade_icons() {
        const struct { const char* id; const char* name; } commanders[] = {
            {"uel0001", "UEF"}, {"ual0001", "Aeon"},
            {"url0001", "Cybran"}, {"xsl0001", "Seraphim"}};
        int n = 0;
        for (const auto& acu : commanders) {
            const std::string what = std::string("M1 ") + acu.name + " ACU: ";
            const u32 id = create_unit(acu.id, 300 + 20 * n++, 300);
            if (id == 0) continue;
            select({id});

            // A build tab first, so that the grid's cells hold unit icons.
            if (!lua(what, scripts::diagnostics::maui_build_icons)) continue;
            frames(2);
            int with_icon = 0;
            for (auto* c : controls("__m1_build"))
                if (c && !c->texture_path().empty()) ++with_icon;

            // Then every upgrade tab. A cell's button carries the upgrade's
            // picture; the Icon one depth above it must carry nothing.
            if (!lua(R"(
                local c = import('/lua/ui/game/construction.lua').controls
                c.enhancementTab:SetCheck(true)
                rawset(_G, '__m1_tabs', table.getn(c.tabs))
            )", what)) continue;
            const int tabs = static_cast<int>(number("rawget(_G, '__m1_tabs')"));
            int upgrades = 0, covered = 0;
            std::string by;
            for (int tab = 1; tab <= tabs; ++tab) {
                if (!lua(what, scripts::diagnostics::maui_upgrade_icons, tab)) break;
                const auto icons = controls("__m1_icons");
                const auto buttons = controls("__m1_buttons");
                for (size_t i = 0; i < icons.size(); ++i) {
                    if (buttons[i] && !buttons[i]->texture_path().empty())
                        ++upgrades;
                    if (icons[i] && !icons[i]->texture_path().empty()) {
                        ++covered;
                        by = icons[i]->texture_path();
                    }
                }
            }
            check_(with_icon > 0 && upgrades > 0 && covered == 0,
                   what + std::to_string(covered) + " of " +
                       std::to_string(upgrades) +
                       " upgrade buttons are covered by a unit icon" +
                       (by.empty() ? "" : " (" + by + ")") + "; " +
                       std::to_string(with_icon) +
                       " cells held one on the build tab, " +
                       std::to_string(tabs) + " upgrade tabs");
        }
        select({});
    }

    void text_width() {
        if (!lua("M2", scripts::diagnostics::maui_font_text)) return;
        auto* ctrl = control("rawget(_G, '__m2_text')");
        const int fonts =
            static_cast<int>(number("table.getn(rawget(_G, '__m2_fonts'))"));
        renderer::FontCache drawing; // no device: atlases stay on the CPU
        drawing.set_vfs(&ctx_.vfs);
        int compared = 0, wrong = 0;
        std::string worst;
        double worst_by = 0;
        for (int f = 1; f <= fonts && ctrl; ++f) {
            for (int size : {10, 14, 20}) {
                for (const char* s : {"Tech 1 Mass Extractor",
                                      "a b c d", "12 / 20"}) {
                    const std::string set =
                        "local t = rawget(_G, '__m2_text') "
                        "t:SetFont(rawget(_G, '__m2_fonts')[" +
                        std::to_string(f) + "], " + std::to_string(size) +
                        ") t:SetText('" + s + "')";
                    if (!lua(set.c_str(), "M2")) return;
                    const double measured =
                        number("rawget(_G, '__m2_text').TextAdvance()");
                    const auto* atlas = drawing.get(ctrl->font_family(),
                                                    ctrl->font_pointsize());
                    const double drawn =
                        atlas ? atlas->advance(std::string_view(s)) : -1.0;
                    ++compared;
                    const double off = std::abs(drawn - measured);
                    if (off > 0.05 || !(measured > 0)) {
                        ++wrong;
                        if (off >= worst_by) {
                            worst_by = off;
                            worst = ctrl->font_family() + " '" + s +
                                    "' drawn " + num(drawn) + ", measured " +
                                    num(measured);
                        }
                    }
                }
            }
        }
        lua("rawget(_G, '__m2_text'):Destroy()", "M2");
        check_(fonts > 0 && compared > 0 && wrong == 0,
               "M2 drawn width == measured width for " +
                   std::to_string(compared - wrong) + " of " +
                   std::to_string(compared) + " strings in " +
                   std::to_string(fonts) + " skin fonts" +
                   (worst.empty() ? "" : "; worst: " + worst));
    }

    void class_callbacks() {
        if (!lua("M4", scripts::diagnostics::maui_class_callbacks)) return;
        frames(3);
        check_(number("rawget(_G, '__m4').ticks") == 3,
               "M4 an OnFrame defined on a class ran " +
                   num(number("rawget(_G, '__m4').ticks")) + " times in 3 frames");

        dispatch_.on_cursor_pos(40, 40);
        dispatch_.on_cursor_pos(50, 50);
        dispatch_.on_mouse_button(0, GLFW_RELEASE, 0);
        frame();
        lua(R"(
            PostDragger(GetFrame(0), 1, rawget(_G, '__m4').Drag())
            PostDragger(GetFrame(0), 1, nil)
        )", "M4");
        check_(number("rawget(_G, '__m4').moves") == 2 &&
                   number("rawget(_G, '__m4').release") == 1 &&
                   number("rawget(_G, '__m4').cancel") == 1,
               "M4 a Dragger subclass got OnMove x" +
                   num(number("rawget(_G, '__m4').moves")) + ", OnRelease x" +
                   num(number("rawget(_G, '__m4').release")) + ", OnCancel x" +
                   num(number("rawget(_G, '__m4').cancel")) + " (want 2, 1, 1)");
        check_(number("rawget(_G, '__m4').stop") == 1,
               "M4 a Bitmap subclass heard OnAnimationStopped");
        lua(R"(
            rawget(_G, '__m4').ticker:Destroy()
            rawget(_G, '__m4').film:Destroy()
        )", "M4");
        frame();
        class_onframe_cost();
    }

    /// Only logged: how long the handlers of classes take.
    void class_onframe_cost() {
        int own = 0, inherited = 0;
        for (const auto& c : ctx_.ui_registry.all()) {
            if (!c || c->destroyed() || !c->needs_frame_update() ||
                c->lua_table_ref() < 0)
                continue;
            lua_rawgeti(L_, LUA_REGISTRYINDEX, c->lua_table_ref());
            lua_pushstring(L_, "OnFrame");
            lua_rawget(L_, -2);
            const bool is_own = lua_isfunction(L_, -1) != 0;
            lua_pop(L_, 1);
            lua_pushstring(L_, "OnFrame");
            lua_gettable(L_, -2);
            if (is_own) ++own;
            else if (lua_isfunction(L_, -1)) ++inherited;
            lua_pop(L_, 2);
        }
        constexpr int kFrames = 2000;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < kFrames; ++i)
            dispatch_.update_controls(L_, ctx_.ui_registry, 0.0);
        const double us =
            std::chrono::duration<double, std::micro>(
                std::chrono::steady_clock::now() - t0).count() / kFrames;
        spdlog::info("[hudui] M4 cost: {} controls want frames ({} with their "
                     "own OnFrame, {} with only the class's); all of them take "
                     "{:.1f} us per frame",
                     own + inherited, own, inherited, us);
    }

    void world_cursor() {
        view_ = dynamic_cast<ui::WorldView*>(control(kView));
        double x = 0, y = 0, px = 0, py = 0;
        if (!view_ || !find_point(view_, true, x, y) ||
            !find_point(view_, false, px, py)) {
            check_(false, "M3 the shipped WorldView, a point over it and a "
                          "point over a panel (precondition)");
            return;
        }
        check_(registry_pointer("__osc_world_view") == view_,
               "M3 building the view through worldview.lua registered it as "
               "the main world view");

        const auto world = [&](int i) {
            return number("GetMouseWorldPos()[" + std::to_string(i) + "]");
        };
        const auto at = [&](double mx, double my) {
            f32 wx = 0, wy = 0, wz = 0;
            view_->get_mouse_world_pos(static_cast<f32>(mx),
                                       static_cast<f32>(my), wx, wy, wz);
            return std::array<double, 3>{wx, wy, wz};
        };
        const auto same = [&](const std::array<double, 3>& p) {
            return std::abs(world(1) - p[0]) < 0.05 &&
                   std::abs(world(2) - p[1]) < 0.05 &&
                   std::abs(world(3) - p[2]) < 0.05;
        };
        const auto shown = [&] {
            return "(" + num(world(1)) + ", " + num(world(2)) + ", " +
                   num(world(3)) + ")";
        };

        mouse_to(x, y);
        const auto first = at(x, y);
        check_(same(first) && std::abs(first[0]) > 1,
               "M3 GetMouseWorldPos() is the ground under the mouse: " +
                   shown() + " for (" + num(x) + ", " + num(y) + ")");
        check_(number("GetMouseScreenPos()[1]") == x &&
                   number("GetMouseScreenPos()[2]") == y,
               "M3 GetMouseScreenPos() is the mouse: (" +
                   num(number("GetMouseScreenPos()[1]")) + ", " +
                   num(number("GetMouseScreenPos()[2]")) + ")");

        // There and back, all of it through the scripts' own calls.
        const std::string round =
            std::string(kView) + ":Project(GetMouseWorldPos())";
        const double bx = number(round + ".x"), by = number(round + ".y");
        check_(std::abs(bx - x) < 1.0 && std::abs(by - y) < 1.0,
               "M3 Project(GetMouseWorldPos()) comes back to the mouse: (" +
                   num(bx) + ", " + num(by) + ")");
        const std::string off = std::string(kView) + ":Project(Vector(" +
                                num(first[0] + 10) + ", " + num(first[1]) +
                                ", " + num(first[2]) + ")).x";
        check_(number(off) > bx + 1.0,
               "M3 a point 10 further east projects further right (" +
                   num(number(off)) + ")");

        // The camera moves under a still mouse.
        camera_.set_target(camera_.target_x() + 15.0f, camera_.target_z());
        const auto moved = at(x, y);
        check_(same(moved) && std::abs(moved[0] - first[0]) > 1,
               "M3 after a camera move the still mouse is over " + shown());
        // Leaving for a panel is the last thing the view hears about: from
        // then on neither the mouse nor the camera changes the answer.
        mouse_to(px, py);
        const std::array<double, 3> left{world(1), world(2), world(3)};
        mouse_to(px + 1, py);
        camera_.set_target(camera_.target_x() + 15.0f, camera_.target_z());
        frame();
        check_(same(left) && !same(at(px, py)) &&
                   number("GetMouseScreenPos()[1]") == px,
               "M3 over a panel the answer stays where the mouse left the "
               "world: " + shown());
    }

    void destroy_world_view() {
        if (!view_) return;
        double x = 0, y = 0;
        if (find_point(view_, true, x, y)) mouse_to(x, y);
        const bool was_over = ctx_.ui_registry.world_cursor().view == view_;
        lua((std::string(kView) + ":Destroy()").c_str(), "M3");
        const bool forgotten =
            registry_pointer("__osc_world_view") == nullptr &&
            ctx_.ui_registry.world_cursor().view == nullptr;
        frame(); // frees it
        check_(was_over && forgotten && std::isfinite(number(
                                            "GetMouseWorldPos()[1]")),
               "M3 destroying the view drops every pointer to it");
    }

    void chat() {
        if (!lua("M5", scripts::diagnostics::maui_chat)) return;
        const auto hot = [&] { return number("rawget(_G, '__m5').hot"); };
        key(GLFW_KEY_B);
        check_(hot() == 1, "M5 the test hotkey works with nothing focused");

        // Enter opens the chat and puts the caret in it.
        key(GLFW_KEY_ENTER);
        auto* field = ctx_.ui_registry.keyboard_focus();
        const bool is_edit =
            field && field->control_type() == ui::UIControl::ControlType::Edit;
        check_(is_edit, "M5 Enter opened the chat with its edit focused");
        if (!is_edit) return;
        const auto line = [&] { return field->text_content(); };
        const auto shows = [&](const std::string& want, const char* after) {
            check_(line() == want, std::string("M5 after ") + after +
                                       " the field reads '" + line() +
                                       "' (want '" + want + "')");
        };

        type("bob buld a base");
        shows("bob buld a base", "typing");
        check_(hot() == 1, "M5 typing 'b' fired no hotkey");
        key(GLFW_KEY_HOME);
        for (int i = 0; i < 6; ++i) key(GLFW_KEY_RIGHT);
        type("i");
        shows("bob build a base", "Home, Right x6 and 'i'");
        key(GLFW_KEY_BACKSPACE);
        type("i");
        key(GLFW_KEY_END);
        type("sX");
        key(GLFW_KEY_BACKSPACE);
        shows("bob build a bases", "Backspace, End and more text");
        key(GLFW_KEY_LEFT, GLFW_MOD_SHIFT | GLFW_MOD_CONTROL);
        key(GLFW_KEY_X, GLFW_MOD_CONTROL);
        shows("bob build a ", "selecting the last word and cutting it");
        key(GLFW_KEY_V, GLFW_MOD_CONTROL);
        type(" p\xC3\xA5 \xC3\xB6n"); // 'på ön'
        shows("bob build a bases p\xC3\xA5 \xC3\xB6n",
              "pasting it back and typing Swedish");
        key(GLFW_KEY_BACKSPACE);
        key(GLFW_KEY_BACKSPACE);
        shows("bob build a bases p\xC3\xA5 ", "Backspace over 'ö'");

        const std::string message = line();
        key(GLFW_KEY_ENTER);
        check_(text("rawget(_G, '__m5').sent[1]") == message &&
                   number("table.getn(rawget(_G, '__m5').sent)") == 1,
               "M5 Enter sent '" + text("rawget(_G, '__m5').sent[1]") + "'");
        shows("", "sending");

        // It comes back as everybody hears it, and stands in the window with the player's name.
        frames(3);
        const std::string window = text("rawget(_G, '__m5').window()");
        check_(window.find(message.substr(0, 11)) != std::string::npos &&
                   window.find(text("GetSessionClients()[1].name")) != std::string::npos,
               "M5 the chat window shows '" + window + "'");
        const auto on_screen = [&](const std::string& words) {
            return std::ranges::any_of(ctx_.ui_registry.all(), [&](const auto& c) {
                return c && !c->destroyed() && !c->hidden() && c->text_content().find(words) != std::string::npos;
            });
        };
        check_(on_screen(message.substr(0, 11)), "M5 and it can be read there");
        if (!lua("SessionSendChatMessage({Taunt = true, data = 3})", "M5")) return;
        frames(3);
        check_(text("rawget(_G, '__m5').window()").size() > window.size(),
               "M5 a taunt stands there too, the first one as well, when none is to be stopped");

        // Up recalls it: a non-text key, answered by chat.lua itself.
        key(GLFW_KEY_UP);
        shows(message, "Up");

        // FAF's chat knows commands since 3837: a list comes with the first letter, and nobody else hears them.
        if (truth("DiskGetFileInfo('/lua/ui/game/chat/commands/ChatCommandRegistry.lua')")) {
            for (int i = utf8::length(line()); i > 0; --i) key(GLFW_KEY_BACKSPACE);
            type("/he");
            frame();
            check_(on_screen("/help"), "M5 a / brings a list of the commands that begin like that");
            type("lp");
            key(GLFW_KEY_ENTER);
            frames(3);
            check_(on_screen("/whisper") && text("rawget(_G, '__m5').window()").find("/pause") != std::string::npos,
                   "M5 /help tells what there is");
            const bool paused = truth("SessionIsPaused()");
            type("/pause");
            key(GLFW_KEY_ENTER);
            frames(3);
            check_(!paused && truth("SessionIsPaused()"), "M5 /pause holds the match");
            type("/resume");
            key(GLFW_KEY_ENTER);
            frames(3);
            check_(!truth("SessionIsPaused()"), "M5 /resume lets it go on");
            check_(number("rawget(_G, '__m5').commands()") == 0, "M5 and no command was sent as a message");
            type(message);
        }

        // MaxChars, whatever the script set it to.
        const i32 limit = field->max_chars();
        type(std::string(static_cast<size_t>(limit) + 5, 'x'));
        check_(limit > 0 && utf8::length(line()) == limit,
               "M5 the field stops at its " + std::to_string(limit) +
                   " characters (" + std::to_string(utf8::length(line())) + ")");

        // Esc empties, then leaves; then hotkeys are back.
        key(GLFW_KEY_ESCAPE);
        shows("", "Esc");
        check_(ctx_.ui_registry.keyboard_focus() == field,
               "M5 the first Esc keeps the focus");
        key(GLFW_KEY_ESCAPE);
        key(GLFW_KEY_B);
        check_(ctx_.ui_registry.keyboard_focus() == nullptr && hot() == 2,
               "M5 the second Esc gives the keyboard back to the hotkeys");

        // A click in the field takes the focus again, one elsewhere drops it.
        const auto click_world = [&] {
            double x = 0, y = 0;
            if (!view_ || !find_point(view_, true, x, y)) return;
            press(x, y, 1);
            release(x, y, 1);
        };
        if (field->hidden()) { // FAF's new chat has closed with the second Esc
            key(GLFW_KEY_ENTER);
            click_world();
        }
        const double fx = number("0 + " + layout(field, "Left")) + 3;
        const double fy = number("0 + " + layout(field, "Top")) + 3;
        const bool without = ctx_.ui_registry.keyboard_focus() != field;
        press(fx, fy);
        release(fx, fy);
        const bool took = without && ctx_.ui_registry.keyboard_focus() == field &&
                          field->caret_visible();
        click_world();
        check_(took && ctx_.ui_registry.keyboard_focus() == nullptr &&
                   !field->caret_visible(),
               "M5 a click in the field focuses it and a click on the world "
               "takes that away");
    }

    void nothing_selected() {
        // What the end of the loading screen does, and of every scripted
        // sequence: the HUD is taken away and brought back.
        const auto comes_back = [&] {
            lua("local g = import('/lua/ui/game/gamemain.lua') "
                "g.HideGameUI('on') g.HideGameUI('off')", "M11");
            frame();
            return std::make_pair(
                !truth("import('/lua/ui/game/construction.lua').controls"
                       ".constructionGroup:IsHidden()"),
                !truth("import('/lua/ui/game/orders.lua').controls.bg:IsHidden()"));
        };
        const u32 id = create_unit("uel0105", 300, 330);
        if (id == 0) return;
        select({id});
        const auto with = comes_back();
        select({});
        const auto without = comes_back();
        check_(with.first && with.second && !without.first && !without.second &&
                   truth("GetSelectedUnits() == nil"),
               std::string("M11 the build and order panels come back with an "
                           "engineer selected, and with nothing selected they ") +
                   (without.first || without.second ? "come back too"
                                                    : "do not"));
    }

    // -- M12 --

    /// The shipped code that cuts strings by character, on text where a
    /// character is not a byte, and the game's font with that text.
    void text_by_character() {
        const std::string said = "\xC3\x85ngstr\xC3\xB6m \xE2\x82\xAC 42 "
                                 "\xD0\x9C\xD0\xB8\xD1\x80";
        renderer::FontCache drawing; // no device: glyphs stay on the CPU
        drawing.set_vfs(&ctx_.vfs);
        int pictures = 0, letters = 0;
        // Zeroes Three has no Cyrillic and gets it from Arial.
        for (const char* family : {"Arial", "Zeroes Three"}) {
            auto* atlas = drawing.get(family, 14);
            if (!atlas) continue;
            const float missing = atlas->glyph(0).u0, below = atlas->glyph(0).v0;
            for (size_t pos = 0; pos < said.size();) {
                const u32 cp = utf8::next(said, pos);
                if (cp == ' ') continue;
                const auto& glyph = atlas->glyph(cp);
                ++letters;
                pictures += glyph.width > 0 &&
                            (glyph.u0 != missing || glyph.v0 != below);
            }
        }
        check_(letters > 0 && pictures == letters,
               "M12 Arial and Zeroes Three draw " + std::to_string(pictures) +
                   " of " + std::to_string(letters) + " letters of '" + said +
                   "'");
        const std::string quoted = "'" + said + "'";
        // Six pixels a character, 36 a line, so that the last line is longer
        // than the single character FitText itself forgets.
        const std::string lines =
            text("table.concat(import('/lua/maui/text.lua').FitText(" + quoted +
                 ", 36, function(s) return 6 * STR_Utf8Len(s) end), '|')");
        std::string joined = lines;
        std::erase(joined, '|');
        check_(joined == said && lines != said,
               "M12 text.lua's FitText breaks a line without losing any of it: " +
                   lines);

        if (!lua("M12", scripts::diagnostics::maui_stream_text, said, 60)) return;
        frame();
        frame();
        const std::string early = text("rawget(_G, '__m12'):GetText()");
        frames(60);
        const std::string late = text("rawget(_G, '__m12'):GetText()");
        check_(!early.empty() && early.size() < said.size() &&
                   said.compare(0, early.size(), early) == 0 && late == said,
               "M12 a Text's StreamText types it out from the first character "
               "on: '" + early + "', then '" + late + "'");
        lua("rawget(_G, '__m12'):Destroy()", "M12");

        if (truth("DiskGetFileInfo('/lua/UTF.lua')")) {
            check_(text("import('/lua/UTF.lua').UnescapeString(import("
                        "'/lua/UTF.lua').EscapeString(" + quoted + "))") == said,
                   "M12 UTF.lua gives back the string it escaped");
        }
    }

    // ---- M13 -------------------------------------------------------------

    void colour_names() {
        if (!lua(R"(
            local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
            local list = {}
            for i, c in {'black', 'ff000000', '000000', 'Red', 'ffff0000',
                         'transparent', '00000000'} do
                list[i] = Bitmap(GetFrame(0))
                list[i]:SetSolidColor(c)
            end
            rawset(_G, '__m13', list)
        )", "M13")) return;
        frame();
        std::vector<u32> got;
        for (auto* c : controls("__m13")) got.push_back(c ? c->solid_color() : 1);
        check_(got.size() == 7 && got[0] == got[1] && got[2] == got[1] &&
                   got[3] == got[4] && got[5] == got[6] && got[3] != got[0] &&
                   got[5] != got[0],
               "M13 SetSolidColor takes 'black', '000000' and 'ff000000' as one "
               "colour, 'Red' as 'ffff0000' and 'transparent' as '00000000'");
        check_(truth("not pcall(function() rawget(_G, '__m13')[1]"
                     ":InternalSetSolidColor('no such colour') end)"),
               "M13 a colour that does not exist is an error");
        lua("for _, b in rawget(_G, '__m13') do b:Destroy() end", "M13");
        frame();
    }

    void dialog_keys() {
        // The dialogs that close on the key that opens them know it by the
        // toolkit's number: this one by 344, F3.
        const auto open = [&] {
            return ctx_.ui_registry.input_capture_top() != nullptr;
        };
        lua("import('/lua/ui/game/transmissionlog.lua').ToggleTransmissionLog()",
            "M14");
        frame();
        const bool opened = open();
        key(GLFW_KEY_F4);
        const bool other_key = open();
        key(GLFW_KEY_F3);
        check_(opened && other_key && !open(),
               "M14 the transmission log closes on F3, and not on F4");

        const char* kConsole = "import('/lua/ui/uimain.lua').ToggleConsole";
        if (!truth(kConsole)) {
            check_(false, "M14 uimain.lua has a ToggleConsole (precondition)");
            return;
        }
        for (const int action : {GLFW_PRESS, GLFW_RELEASE})
            dispatch_.on_key(GLFW_KEY_GRAVE_ACCENT, action, GLFW_MOD_SUPER);
        frame();
        check_(ctx_.ui_registry.keyboard_focus() == nullptr, "M14 Cmd-` opens no console");
        type("`");
        auto* field = ctx_.ui_registry.keyboard_focus();
        const bool shown =
            field && field->control_type() == ui::UIControl::ControlType::Edit;
        type("con");
        const std::string typed = field ? field->text_content() : "";
        // The scripts list what it could be the start of above the field, and
        // the arrow keys pick from that.
        const int offered =
            static_cast<int>(number("table.getn(ConTextMatches('con'))"));
        key(GLFW_KEY_UP);
        const std::string picked = field ? field->text_content() : "";
        type("`");
        check_(shown && typed == "con" &&
                   ctx_.ui_registry.keyboard_focus() == nullptr,
               "M14 ` opens the console without typing itself into it ('" +
                   typed + "'), and closes it again");
        check_(offered > 1 && picked.size() > typed.size() &&
                   truth("string.lower(string.sub('" + picked +
                         "', 1, 3)) == 'con'"),
               "M14 the console offers " + std::to_string(offered) +
                   " names for it, and Up picks '" + picked + "'");

        // A dragger is posted for a button by its number or its name.
        if (!lua(R"(
            local Dragger = import('/lua/maui/dragger.lua').Dragger
            local d = Dragger()
            d.released = 0
            d.OnRelease = function(self) self.released = self.released + 1 end
            rawset(_G, '__m14', d)
            PostDragger(GetFrame(0), 'RBUTTON', d)
        )", "M14")) return;
        const auto released = [&] {
            return number("rawget(_G, '__m14').released");
        };
        dispatch_.on_mouse_button(0, GLFW_RELEASE, 0);
        frame();
        const double after_left = released();
        dispatch_.on_mouse_button(1, GLFW_RELEASE, 0);
        frame();
        check_(after_left == 0 && released() == 1,
               "M14 a dragger posted for 'RBUTTON' ends with the right button, "
               "not the left");
    }

    // -- M15 --

    void overlay_keys() {
        // Which keys, the shipped key map says; what they do, the scripts and ShowStats.
        using Show = FrameMeter::Show;
        auto& meter = FrameMeter::instance();
        meter.show(Show::Nothing);
        const auto after = [&](int code, int mods) {
            key(code, mods);
            return meter.shown();
        };
        // Vanilla has the game's two only with its debug facilities on; FAF always.
        const struct { int code, mods; const char* name; Show opens; } keys[] = {
            {GLFW_KEY_F7, GLFW_MOD_SHIFT, "Shift-F7", Show::Figures},
            {GLFW_KEY_F11, GLFW_MOD_ALT, "Alt-F11", Show::Chart}};
        for (const auto& [code, mods, name, opens] : keys) {
            const bool mapped = truth(std::string("import('/lua/keymap/keymapper.lua')"
                                                  ".GetKeyMappings()['") + name + "'] != nil");
            const Show first = after(code, mods), second = after(code, mods);
            check_(first == (mapped ? opens : Show::Nothing) && second == Show::Nothing,
                   std::string("M15 ") + name +
                       (mapped ? " opens the performance overlay, and closes it"
                               : " is in no key map, and does nothing"));
        }
        check_(after(GLFW_KEY_P, GLFW_MOD_SUPER) == Show::Figures &&
                   after(GLFW_KEY_P, GLFW_MOD_SUPER) == Show::Chart &&
                   after(GLFW_KEY_P, GLFW_MOD_SUPER) == Show::Nothing,
               "M15 Cmd+P goes through the figures, the chart and nothing");
        check_(after(GLFW_KEY_P, 0) == Show::Nothing, "M15 P alone does none of it");

        // Num / is the scripts' own line, with the frame rate of the engine statistics.
        lua::set_engine_stats({{"Frame", [] {
            return EngineStat{"Frame", {}, {{"Time", 1000 / 73.0}, {"FPS", 73.0}}};
        }}});
        const auto lines = [&] {
            int found = 0;
            for (const auto& control : ctx_.ui_registry.all())
                found += control && !control->destroyed() && !control->hidden() &&
                         control->text_content().find("73") != std::string::npos;
            return found;
        };
        const int before = lines();
        key(GLFW_KEY_KP_DIVIDE);
        frames(90); // FAF's shows the mean of sixty
        const int shown = lines();
        key(GLFW_KEY_KP_DIVIDE);
        frame();
        check_(shown == before + 1 && lines() == before,
               "M15 Num / shows the frame rate, and takes it away");
        lua::set_engine_stats({});
    }

    std::string layout(const ui::UIControl* c, const char* var) {
        lua_rawgeti(L_, LUA_REGISTRYINDEX, c->lua_table_ref());
        lua_setglobal_raw("__m5_field");
        return std::string("rawget(_G, '__m5_field').") + var + "()";
    }
    void lua_setglobal_raw(const char* name) {
        lua_pushstring(L_, name);
        lua_insert(L_, -2);
        lua_rawset(L_, LUA_GLOBALSINDEX);
    }
};

} // namespace

void run_maui_checks(const BootContext& ctx, const HudCheck& check) {
    MauiGate(ctx, check).run();
}

} // namespace osc
