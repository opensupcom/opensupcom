/// The mouse on the shipped HUD, in both games.
///   M6   a left-drag over the world draws its rectangle, and ends where the button comes up, panel or not
///   M7   the middle button pans; SPACE and the mouse spin, and letting go of SPACE turns the camera back
///   M8   the mouse is on what is seen under it: the water, not the seabed, and the near side of a ridge
///   M9   a scrollbar answers the mouse, on an ItemList and on a Grid
///   M10  the mouse finds every control where it is drawn
///   M18  of buildings side by side a click takes the one it is on
///   M19  FAF's build bots are nobody to the mouse
///   M20  a wreck is under the mouse wherever it is seen
///   M21  the arrow keys, the sides of the screen, Insert and Delete and the wheel move the view as the options say
///   M22  what the options of the picture say reaches the renderer
///   M23  the panel for the unit under the mouse speaks of a wall that has no icon as well
/// Units are put under chosen screen points, so nothing here knows the map.
#include "diagnostics/mouse_gate.hpp"

#include "diagnostics/answer.hpp"
#include "diagnostics/hud_fixture.hpp"

#include "renderer/presentation_switches.hpp"
#include "renderer/ui_renderer.hpp"
#include "sim/bone_data.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "ui/build_in_hand.hpp"
#include "ui/command_mode.hpp"
#include "ui/console_var.hpp"
#include "ui/control_layout.hpp"
#include "ui/saved_options.hpp"

#include <algorithm>
#include <set>

namespace osc {
namespace {

struct Point {
    double x = 0, y = 0;
};

class MouseGate {
public:
    explicit MouseGate(HudFixture& hud) : h(hud), view(*hud.view_) {}

    void run() {
        if (!make_panel() || !find_corner()) {
            h.check_(false, "M6 open world with a panel down and right of it "
                            "(precondition)");
            return;
        }
        if (!look_at_land()) {
            h.check_(false, "M6 dry land under the points to drag over "
                            "(precondition)");
            return;
        }
        drag_selection();
        drag_placement();
        placement_on_deposit();
        middle_drag();
        space_spin();
        view_keys();
        labels_in_the_world();
        picture_options();
        idle_at_the_edge();
        water_clicks();
        item_list_scrolling();
        script_scrolling();
        drawn_is_clickable();
        h.lua("rawget(_G, '__m6_panel'):Destroy()", "M6");
        h.frame();
        side_by_side();
    }

private:
    /// Aim the camera at ground it can see, with the points in the drag on dry
    /// land, where a unit stands where it is put.
    bool look_at_land() {
        const auto& t = *h.ctx_.sim_state->terrain();
        const auto dry = [&](Point at) {
            f32 x = 0, y = 0, z = 0;
            return ground(at, x, y, z) &&
                   (!t.has_water() ||
                    t.get_terrain_height(x, z) > t.water_elevation() + 1);
        };
        h.camera_.set_distance(80.0f);
        for (f32 z = 128; z < static_cast<f32>(t.map_height()) - 128; z += 32)
            for (f32 x = 128; x < static_cast<f32>(t.map_width()) - 128; x += 32) {
                h.camera_.set_target(x, z);
                f32 mx = 0, my = 0, mz = 0;
                bool all = ground({h.width_ / 2, h.height_ / 2}, mx, my, mz) &&
                           near(mx, x, 0.1) && near(mz, z, 0.1);
                for (int i = 0; i <= 4 && all; ++i) all = dry(in_drag(i));
                if (!all) continue;
                h.frames(2);
                return true;
            }
        return false;
    }

    static bool near(double a, double b, double by = 0.01) {
        return std::abs(a - b) < by;
    }
    bool ground(Point at, f32& x, f32& y, f32& z) {
        return view.get_mouse_world_pos(static_cast<f32>(at.x),
                                        static_cast<f32>(at.y), x, y, z);
    }
    /// Points along the diagonal of the rectangle M6 drags out.
    Point in_drag(int i) const { return {corner.x + 25 * i, corner.y + 25 * i}; }

    bool over_world(double x, double y) { return h.under(x, y) == &view; }
    bool over_panel(double x, double y) {
        auto* c = h.under(x, y);
        return c && !dynamic_cast<ui::WorldView*>(c);
    }

    /// A panel to end a drag on. One of the gate's own: which of the shipped
    /// ones are on the screen, and where, depends on the game and on what is
    /// selected.
    bool make_panel() {
        panel = {h.width_ - 60, h.height_ - 60};
        return h.lua("M6", scripts::diagnostics::mouse_panel) && over_panel(panel.x, panel.y);
    }

    /// A corner to drag from, with open world where the units will stand.
    bool find_corner() {
        for (double fy = 0.1; fy < 0.6; fy += 0.05)
            for (double fx = 0.2; fx < 0.8; fx += 0.05) {
                corner = {std::floor(h.width_ * fx), std::floor(h.height_ * fy)};
                bool open = true;
                for (int i = 0; i <= 4; ++i)
                    open &= over_world(in_drag(i).x, in_drag(i).y);
                if (open) return true;
            }
        return false;
    }

    u32 unit_under(const char* blueprint, Point at) {
        f32 x = 0, y = 0, z = 0;
        if (!ground(at, x, y, z)) return 0;
        return h.create_unit(blueprint, x, z);
    }

    // ---- M6 --------------------------------------------------------------

    /// What the UI renderer would draw this frame, back to front.
    std::vector<renderer::UIQuad> drawn() {
        renderer::UIRenderer ui; // no device: solid quads only
        renderer::FontCache fonts;
        renderer::TextureCache textures;
        ui.update(h.L_, h.ctx_.ui_registry, textures, fonts,
                  static_cast<u32>(h.width_), static_cast<u32>(h.height_));
        return ui.quads();
    }

    void drag_selection() {
        std::set<u32> units;
        for (int i = 1; i <= 3; ++i)
            units.insert(unit_under("uel0201", in_drag(i)));
        if (units.count(0)) return;
        const auto selected = [&] { return h.input_.selected(); };
        const auto quads_before = drawn().size();
        h.select({});

        h.press(corner.x, corner.y);
        const bool none_yet = !view.selection_box();
        h.mouse_to(corner.x + 90, corner.y + 90);
        const auto box = view.selection_box();
        h.check_(none_yet && box && box->x0 == corner.x && box->y0 == corner.y &&
                     box->x1 == corner.x + 90 && box->y1 == corner.y + 90,
                 "M6 a drag from (" + num(corner.x) + ", " + num(corner.y) +
                     ") by 90 has a rectangle from the press to the mouse" +
                     (box ? ": (" + num(box->x0) + ", " + num(box->y0) + ")-(" +
                                num(box->x1) + ", " + num(box->y1) + ")"
                          : ": none"));

        // It is drawn: as large as the drag, and before (under) the panels.
        const auto quads = drawn();
        size_t veil = quads.size();
        int frame_strips = 0;
        for (size_t i = 0; i < quads.size(); ++i) {
            const auto& r = quads[i].inst.rect;
            if (r[0] == corner.x && r[1] == corner.y && r[2] == 90 && r[3] == 90)
                veil = i;
            else if ((r[2] == 2 || r[3] == 2) && r[0] >= corner.x - 1 &&
                     r[1] >= corner.y - 1 && r[0] + r[2] <= corner.x + 91 &&
                     r[1] + r[3] <= corner.y + 91)
                ++frame_strips;
        }
        h.check_(veil < quads.size() && frame_strips == 4 &&
                     quads.size() > quads_before,
                 "M6 the rectangle is drawn, with its frame (" +
                     std::to_string(frame_strips) + " strips)");
        const f32 view_depth =
            static_cast<f32>(h.number(std::string(h.kView) + ".Depth()"));
        h.check_(veil < quads.size() && quads[veil].depth == view_depth,
                 "M6 it is drawn at the world view's own depth, under the panels");

        h.check_(selected().empty() &&
                     h.dispatch_.shown_selected(h.input_.selected()) == units,
                 "M6 the " + std::to_string(units.size()) + " units in it are "
                     "shown as selected while it is dragged, and are not yet");

        // Back at the press point it is still a drag, not a click.
        h.mouse_to(corner.x + 1, corner.y);
        h.check_(view.selection_box().has_value(),
                 "M6 a drag back to where it began is still a drag");

        h.release(panel.x, panel.y);
        h.check_(selected() == units && !view.selection_box(),
                 "M6 releasing over a panel selected " +
                     std::to_string(selected().size()) + " of the " +
                     std::to_string(units.size()) + " units in the rectangle");

        h.check_(&h.dispatch_.shown_selected(h.input_.selected()) ==
                     &h.input_.selected(),
                 "M6 after it only the selection is shown");
        drag_by_mesh();

        // The other way round: a press the panel had is no selection, and the
        // press above has left nothing behind.
        h.select({});
        h.press(panel.x, panel.y);
        h.release(corner.x, corner.y);
        h.check_(selected().empty() && !view.selection_box(),
                 "M6 a press on a panel released over the world selects nothing");

        h.press(corner.x, corner.y);
        h.mouse_to(corner.x + 90, corner.y + 90);
        h.key(GLFW_KEY_ESCAPE);
        const bool gone = !view.selection_box();
        h.release(corner.x + 90, corner.y + 90);
        h.check_(gone && selected().empty(), "M6 Esc abandons the drag");

        // Four pixels is still a click (retail: more than four is a drag).
        const Point on = in_drag(1);
        h.press(on.x, on.y);
        h.release(on.x + 4, on.y);
        h.check_(selected().size() == 1 && units.count(*selected().begin()),
                 "M6 a press that moved four pixels is a click");
        h.select({});
    }

    /// A unit is in a rectangle that touches its mesh, wherever its middle is;
    /// one beside the mesh misses it. Only the player's own are.
    void drag_by_mesh() {
        const Point at = in_drag(2);
        const u32 big = unit_under("ueb0101", at);
        auto* unit = h.ctx_.sim_state->entity_registry().find(big);
        const bool meshed = unit && unit->bone_data() &&
                            unit->bone_data()->has_mesh_bounds;
        h.check_(meshed, "M6 a factory with a mesh (precondition)");
        if (!meshed) return;
        // Where it begins on the screen, from the corners of its mesh.
        const auto& mesh = *unit->bone_data();
        f32 x0 = 1e9f, mx = 0, my = 0;
        for (int c = 0; c < 8; ++c) {
            const auto p = sim::quat_rotate(
                unit->orientation(),
                {((c & 1) ? mesh.mesh_max : mesh.mesh_min).x * mesh.model_scale,
                 ((c & 2) ? mesh.mesh_max : mesh.mesh_min).y * mesh.model_scale,
                 ((c & 4) ? mesh.mesh_max : mesh.mesh_min).z * mesh.model_scale});
            f32 sx = 0, sy = 0;
            view.project(unit->position().x + p.x, unit->position().y + p.y,
                         unit->position().z + p.z, sx, sy);
            x0 = std::min(x0, sx);
        }
        view.project(unit->position().x, unit->position().y,
                     unit->position().z, mx, my);
        bool shown = false;
        const auto taken = [&](double ax, double ay, double bx, double by) {
            h.select({});
            h.press(ax, ay);
            h.mouse_to(bx, by);
            shown = h.dispatch_.shown_selected(h.input_.selected()).count(big);
            h.release(bx, by);
            return h.input_.selected().count(big) > 0;
        };
        // Left of its middle, over its left part only.
        const double part = (mx - x0) * 0.5;
        h.check_(taken(x0 - 30, my - 5, x0 + part, my + 5),
                 "M6 a rectangle over the left part of a factory, " +
                     num(mx - x0 - part) + " px short of its middle, selects it");
        h.check_(!taken(x0 - 30, my - 5, x0 - 10, my + 5),
                 "M6 one that ends 10 px before it does not");
        const i32 mine = unit->army();
        unit->set_army(mine == 0 ? 1 : 0);
        const bool others = taken(x0 - 30, my - 5, x0 + part, my + 5) || shown;
        unit->set_army(mine);
        h.check_(!others && taken(x0 - 30, my - 5, x0 + part, my + 5) && shown,
                 "M6 the same rectangle leaves another army's factory alone");
        h.destroy_unit(big);
        h.select({});
    }

    bool arrow_shown() {
        lua_pushstring(h.L_, "__osc_active_cursor");
        lua_rawget(h.L_, LUA_REGISTRYINDEX);
        bool shown = false;
        if (lua_istable(h.L_, -1)) {
            lua_pushstring(h.L_, "_c_object");
            lua_rawget(h.L_, -2);
            const auto* arrow = static_cast<ui::UIControl*>(lua_touserdata(h.L_, -1));
            shown = arrow && arrow->cursor_visible();
            lua_pop(h.L_, 1);
        }
        lua_pop(h.L_, 1);
        return shown;
    }
    /// Is the pointer free, drawn and at `at`?
    bool pointer_free(Point at) {
        return !h.dispatch_.pointer_held() && arrow_shown() &&
               h.dispatch_.mouse_x() == at.x && h.dispatch_.mouse_y() == at.y;
    }

    /// A row of buildings is the same kind of drag.
    void drag_placement() {
        const u32 id = unit_under("uel0105", in_drag(4));
        if (id == 0) return;
        const auto& unit = static_cast<const sim::Unit&>(
            *h.ctx_.sim_state->entity_registry().find(id));
        h.select({id});
        if (!h.lua("import('/lua/ui/game/commandmode.lua').StartCommandMode("
                   "'build', {name = 'ueb1101'})", "M6"))
            return;
        ui::sync_build_ghost(h.L_);
        const auto orders = [&] {
            int n = 0;
            for (const auto& c : unit.command_queue())
                n += c.type == sim::CommandType::BuildMobile;
            return n;
        };
        h.press(corner.x, corner.y);
        const bool held = ui::build_in_hand(h.L_).press.has_value() && orders() == 0;
        h.release(panel.x, panel.y);
        h.check_(held && orders() > 0 && !ui::build_in_hand(h.L_).press,
                 "M6 a row of structures released over a panel was ordered (" +
                     std::to_string(orders()) + ")");
        h.lua("local cm = import('/lua/ui/game/commandmode.lua')\n"
              "if cm.GetCommandMode()[1] then cm.EndCommandMode(true) end", "M6");
        ui::sync_build_ghost(h.L_);
        h.select({});
    }

    /// An extractor jumps to the deposit from some way off, in what the scripts hear of the
    /// mouse as in the order that the click gives.
    void placement_on_deposit() {
        const auto& sim = *h.ctx_.sim_state;
        const auto& t = *sim.terrain();
        h.camera_.set_distance(80.0f);
        sim::ResourceDeposit on; // its middle is that of an ogrid, half a one from there
        const auto over = [&](double dx) {
            f32 sx = 0, sy = 0;
            const f32 x = on.x + static_cast<f32>(dx);
            view.project(x, t.get_terrain_height(x, on.z), on.z, sx, sy);
            return Point{sx, sy};
        };
        // One that is free, no other near it and nothing of the interface over it.
        bool found = false;
        for (const auto& d : sim.resource_deposits()) {
            if (d.type != sim::ResourceDeposit::Mass ||
                !sim.can_order_build_at("ueb1103", d.x, d.z, 0))
                continue;
            bool alone = true;
            for (const auto& other : sim.resource_deposits())
                alone &= &other == &d || std::hypot(other.x - d.x, other.z - d.z) > 14;
            if (!alone) continue;
            on = d;
            h.camera_.set_target(d.x, d.z);
            found = true;
            for (const double dx : {0.0, 2.0, 7.0}) {
                f32 x = 0, y = 0, z = 0;
                found &= over_world(over(dx).x, over(dx).y) && ground(over(dx), x, y, z) &&
                         near(x, on.x + dx, 0.2) && near(z, on.z, 0.2);
            }
            if (found) break;
        }
        h.check_(found, "M6 a free mass deposit in open world (precondition)");
        if (!found) return;
        const u32 id = h.create_unit("uel0105", on.x + 14, on.z);
        if (id == 0) return;
        const auto& unit =
            static_cast<const sim::Unit&>(*h.ctx_.sim_state->entity_registry().find(id));
        h.select({id});
        const auto place = [&] {
            const bool begun =
                h.lua("import('/lua/ui/game/commandmode.lua').StartCommandMode("
                      "'build', {name = 'ueb1103'})", "M6");
            ui::sync_build_ghost(h.L_);
            return begun;
        };
        if (!place()) return;
        const auto taken = [&](double dx) {
            h.mouse_to(over(dx).x, over(dx).y);
            return near(h.number("GetMouseWorldPos()[1]"), on.x, 0.51) &&
                   near(h.number("GetMouseWorldPos()[3]"), on.z, 0.51);
        };
        const bool near_by = taken(2), far_off = taken(7);
        h.check_(near_by && !far_off,
                 std::string("M6 with an extractor to be placed the mouse is on the deposit "
                             "from 2 ogrids away") + (near_by ? "" : ": no") +
                     ", and not from 7" + (far_off ? ": it is" : ""));
        const auto click = [&] {
            h.press(over(2).x, over(2).y);
            h.release(over(2).x, over(2).y);
        };
        click();
        const auto orders = [&] { return unit.command_queue().size(); };
        const auto* first = orders() ? &unit.command_queue().front() : nullptr;
        h.check_(orders() == 1 && first->type == sim::CommandType::BuildMobile &&
                     near(first->target_pos.x, on.x, 0.51) &&
                     near(first->target_pos.z, on.z, 0.51),
                 "M6 a click 2 ogrids from it orders one on the deposit (" +
                     std::to_string(orders()) + " orders" +
                     (first ? ", at " + num(first->target_pos.x - on.x) + ", " +
                                  num(first->target_pos.z - on.z) + " from its middle"
                            : "") + ")");
        // It is spoken for: the building is still drawn there, and a click does nothing.
        if (!place()) return;
        const bool still = taken(2);
        click();
        h.check_(still && orders() == 1,
                 "M6 a second one is drawn to it too, and is not ordered (" +
                     std::to_string(orders()) + " orders)");
        h.lua("local cm = import('/lua/ui/game/commandmode.lua')\n"
              "if cm.GetCommandMode()[1] then cm.EndCommandMode(true) end", "M6");
        ui::sync_build_ghost(h.L_);
        h.select({});
        h.destroy_unit(id);
        look_at_land();
    }

    // ---- M7 --------------------------------------------------------------

    static constexpr double kPi = 3.14159265358979;

    void middle_drag() {
        auto& cam = h.camera_;
        for (const f32 yaw : {0.0f, 1.0f}) {
            cam.set_yaw(yaw);
            const double x0 = cam.target_x(), z0 = cam.target_z();
            const f32 pitch = cam.pitch();
            f32 gx = 0, gy = 0, gz = 0, sx0 = 0, sy0 = 0, sx1 = 0, sy1 = 0;
            ground({h.width_ / 2, h.height_ / 2}, gx, gy, gz);
            view.project(gx, gy, gz, sx0, sy0);
            h.press(corner.x, corner.y, 2);
            h.mouse_to(corner.x + 60, corner.y);
            view.project(gx, gy, gz, sx1, sy1);
            // Retail's rule: the zoom, for a drag as wide as the view.
            const double want = cam.distance() * 60 / h.width_;
            const double moved = std::hypot(cam.target_x() - x0, cam.target_z() - z0);
            h.check_(near(moved, want) && sx1 > sx0 + 5 && std::abs(sy1 - sy0) < 5,
                     "M7 a middle-drag of 60 px moved the view " + num(moved) +
                         " (want " + num(want) + ") and the ground with the "
                         "mouse, " + num(sx1 - sx0) + " px right, at yaw " +
                         num(yaw));
            h.check_(cam.yaw() == yaw && cam.pitch() == pitch && !cam.spinning(),
                     "M7 it turned nothing");
            h.check_(h.dispatch_.pointer_held() && !arrow_shown(),
                     "M7 the pointer is held and out of sight meanwhile");
            // The rest of the way to a panel, then the button up over it.
            h.mouse_to(panel.x, panel.y);
            const double there = std::hypot(cam.target_x() - x0, cam.target_z() - z0);
            h.release(panel.x, panel.y, 2);
            h.check_(pointer_free(corner), "M7 then it is back where it was taken");
            const double x1 = cam.target_x(), z1 = cam.target_z();
            h.mouse_to(corner.x, corner.y);
            h.check_(there > moved + 1 && cam.target_x() == x1 &&
                         cam.target_z() == z1,
                     "M7 it goes on over a panel and stops with the button");
            cam.set_target(static_cast<f32>(x0), static_cast<f32>(z0));
        }
        cam.set_yaw(0.0f);
        const auto dragged = [&] {
            const Point from{cam.target_x(), cam.target_z()};
            h.press(corner.x, corner.y, 2);
            h.mouse_to(corner.x + 60, corner.y);
            h.release(corner.x + 60, corner.y, 2);
            const double by = cam.target_x() - from.x;
            cam.set_target(static_cast<f32>(from.x), static_cast<f32>(from.y));
            return by;
        };
        if (!h.truth("import('/lua/options/optionslogic.lua')"
                     ".FindOptionItem('invert_middle_mouse_button') ~= nil"))
            return; // vanilla has no such option
        const double plain = dragged();
        option("invert_middle_mouse_button", 1);
        const double inverted = dragged();
        option("invert_middle_mouse_button", 0);
        h.check_(plain < 0 && near(inverted, -plain) && near(dragged(), plain),
                 "M7 FAF's option turns the drag round: " + num(plain) + " and " + num(inverted));
    }

    void space_spin() {
        auto& cam = h.camera_;
        const auto middle = [&] {
            f32 x = 0, y = 0, z = 0;
            ground({h.width_ / 2, h.height_ / 2}, x, y, z);
            return Point{x, z};
        };
        const auto space = [&](int action) {
            h.dispatch_.on_key(GLFW_KEY_SPACE, action, 0);
            h.frame();
        };
        const Point pivot = middle();
        const double pitch = cam.pitch();
        h.mouse_to(corner.x, corner.y);
        space(GLFW_PRESS);
        h.mouse_to(corner.x, corner.y); // retail starts from the first motion
        h.mouse_to(corner.x + 80, corner.y + 40);
        const double turn = 2 * kPi / h.width_; // once round for the whole width
        const Point after = middle();
        h.check_(near(cam.yaw(), -80 * turn) && near(cam.pitch(), pitch + 40 * turn),
                 "M7 SPACE and 80 px right, 40 down, spun the camera by (" +
                     num(cam.yaw()) + ", " + num(cam.pitch() - pitch) + ") rad");
        h.check_(near(after.x, pivot.x, 0.5) && near(after.y, pivot.y, 0.5),
                 "M7 the ground at the middle of the screen stayed: (" +
                     num(pivot.x) + ", " + num(pivot.y) + ") and (" +
                     num(after.x) + ", " + num(after.y) + ")");
        cam.set_target_distance(cam.distance() * 0.9f);
        h.check_(near(cam.pitch(), pitch + 40 * turn),
                 "M7 zooming meanwhile leaves the pitch alone");
        cam.set_target_distance(cam.distance());
        h.check_(h.dispatch_.pointer_held() && !arrow_shown(),
                 "M7 the pointer is held and out of sight for a spin too");

        space(GLFW_RELEASE);
        h.check_(pointer_free(corner), "M7 and back when SPACE is let go");
        int steps = 0;
        while (cam.spinning() && steps < 200) {
            cam.step_rotation();
            ++steps;
        }
        h.check_(cam.yaw() == 0.0f && near(cam.pitch(), cam.zoom_pitch(), 1e-5) &&
                     steps > 1,
                 "M7 letting go of SPACE turned it back in " +
                     std::to_string(steps) + " frames");
        h.mouse_to(corner.x, corner.y);
        h.check_(!cam.spinning(), "M7 without SPACE the mouse spins nothing");

        space(GLFW_PRESS);
        h.mouse_to(corner.x + 10, corner.y);
        h.mouse_to(corner.x + 40, corner.y);
        const bool spun = cam.spinning() && h.dispatch_.pointer_held();
        h.dispatch_.on_key(GLFW_KEY_LEFT_SUPER, GLFW_PRESS, GLFW_MOD_SUPER);
        h.frame();
        h.check_(spun && !h.dispatch_.pointer_held(), "M7 Cmd ends a spin as letting go of SPACE does");
        h.dispatch_.on_key(GLFW_KEY_LEFT_SUPER, GLFW_RELEASE, 0);
        space(GLFW_RELEASE);
        for (int i = 0; i < 200 && cam.spinning(); ++i) cam.step_rotation();

        const f32 zoom = cam.distance();
        cam.set_distance(130.0f);
        space(GLFW_PRESS);
        h.mouse_to(corner.x + 10, corner.y);
        h.mouse_to(corner.x + 80, corner.y + 40);
        h.check_(!cam.spinning(), "M7 nor does it from further than 125 away");
        space(GLFW_RELEASE);

        // Ctrl-V, the switch Cam_Free: from there too, and it stays turned.
        const auto change_over = [&] {
            h.ctx_.ui_registry.set_keyboard_focus(nullptr);
            for (const int action : {GLFW_PRESS, GLFW_RELEASE}) h.dispatch_.on_key(GLFW_KEY_V, action, GLFW_MOD_CONTROL);
            h.frames(2); // the key, and then the views
        };
        change_over();
        space(GLFW_PRESS);
        h.mouse_to(corner.x + 10, corner.y);
        h.mouse_to(corner.x + 80, corner.y + 40);
        space(GLFW_RELEASE);
        const f32 turned = cam.yaw();
        cam.step_rotation();
        h.check_(cam.free() && turned != 0 && cam.yaw() == turned,
                 "M7 after Ctrl-V it does, and " + num(turned) + " rad stay when SPACE is let go: " + num(cam.yaw()));
        change_over();
        cam.revert_rotation();
        for (int i = 0; i < 200 && cam.spinning(); ++i) cam.step_rotation();
        h.check_(!cam.free() && cam.yaw() == 0, "M7 a second Ctrl-V ends that");
        cam.set_distance(zoom);
    }

    // ---- M21 -------------------------------------------------------------

    void option(const std::string& key, double value) {
        h.lua("M21 " + key, scripts::diagnostics::mouse_set_option, key, value);
    }

    /// The key for an idle engineer, pressed twice, goes to it; at the corner of the map as
    /// near as the camera may stand, and it is there in that frame.
    void idle_at_the_edge() {
        auto& cam = h.camera_;
        const f32 x0 = cam.target_x(), z0 = cam.target_z(), zoom = cam.distance();
        cam.set_distance(80.0f); // it may not come within some twenty of the edge
        const auto& t = *h.ctx_.sim_state->terrain();
        const f32 far_x = static_cast<f32>(t.map_width()) - 6, far_z = static_cast<f32>(t.map_height()) - 6;
        const u32 id = h.create_unit("url0105", far_x, far_z);
        h.select({});
        h.frame();
        const char* go = "ConExecute('UI_SelectByCategory +idle +goto url0105')";
        h.lua(go, "M21");
        h.lua(go, "M21");
        const Point there{cam.target_x(), cam.target_z()};
        cam.frame(1.0f / 60);
        h.check_(id != 0 && there.x > far_x - 60 && there.y > far_z - 60 &&
                     cam.target_x() == there.x && cam.target_z() == there.y,
                 "M21 the second press goes to an idle engineer in the corner, to (" + num(there.x) + ", " +
                     num(there.y) + "), and the next frame stays at (" + num(cam.target_x()) + ", " +
                     num(cam.target_z()) + ")");
        h.destroy_unit(id);
        h.select({});
        cam.set_distance(zoom);
        cam.set_target(x0, z0);
        h.frame();
    }

    /// A script keeps a label at a place in the world with Project in its OnFrame. In a
    /// frame that moves the view, the label is where the view then has that place.
    void labels_in_the_world() {
        auto& cam = h.camera_;
        const f32 x0 = cam.target_x(), z0 = cam.target_z();
        f32 x = 0, y = 0, z = 0;
        if (!ground({h.width_ / 2, h.height_ / 2}, x, y, z) ||
            !h.lua("M21", scripts::diagnostics::mouse_world_label, hundredths(x), hundredths(y), hundredths(z))) {
            h.check_(false, "M21 a label in the world (precondition)");
            return;
        }
        const auto place = [&] {
            f32 sx = 0, sy = 0;
            view.project(x, y, z, sx, sy);
            return Point{sx - view.left(), sy - view.top()};
        };
        const auto stays_on = [&](const char* how, auto&& move) {
            const Point before = place();
            move();
            const Point now = place();
            const Point label{h.number("rawget(_G, '__m21_label').x"),
                              h.number("rawget(_G, '__m21_label').y")};
            const double went = std::hypot(now.x - before.x, now.y - before.y);
            const double off = std::hypot(now.x - label.x, now.y - label.y);
            h.check_(went > 5 && off < 1, std::string("M21 ") + how + " moves a place in the world by " +
                                              num(went) + " px, and its label stands " + num(off) + " px from it");
        };
        h.frame();
        stays_on("a held arrow key", [&] {
            h.dispatch_.on_key(GLFW_KEY_LEFT, GLFW_PRESS, 0);
            h.frame();
        });
        h.dispatch_.on_key(GLFW_KEY_LEFT, GLFW_RELEASE, 0);
        h.frame();
        stays_on("a pushed side of the screen", [&] {
            h.dispatch_.push_screen_side(1, 0);
            h.frame();
        });
        h.dispatch_.push_screen_side(0, 0);
        const Point from = in_drag(4); // away from the last press: no double-click
        h.press(from.x, from.y, 2);
        stays_on("a drag with the middle button", [&] { h.mouse_to(from.x + 60, from.y); });
        h.release(from.x + 60, from.y, 2);
        h.lua("rawget(_G, '__m21_label'):Destroy()", "M21");
        cam.set_target(x0, z0);
        h.frame();
    }

    void view_keys() {
        auto& cam = h.camera_;
        const f32 x0 = cam.target_x(), z0 = cam.target_z(), zoom = cam.distance();
        cam.set_distance(20.0f); // small steps, far from any edge of the map
        // How far the view goes in one frame with these keys held.
        const auto held = [&](std::vector<int> keys) {
            for (int key : keys) h.dispatch_.on_key(key, GLFW_PRESS, 0);
            h.frame();
            cam.set_target(x0, z0);
            h.frame();
            const Point by{cam.target_x() - x0, cam.target_z() - z0};
            for (int key : keys) h.dispatch_.on_key(key, GLFW_RELEASE, 0);
            h.frame();
            return by;
        };
        const auto pushed = [&](int x, int y) {
            h.dispatch_.push_screen_side(x, y);
            const Point by = held({});
            h.dispatch_.push_screen_side(0, 0);
            return by;
        };
        const auto is = [](Point by, double x, double z) { return near(by.x, x) && near(by.y, z); };
        const auto text = [](Point by) { return "(" + num(by.x) + ", " + num(by.y) + ")"; };

        option("screen_edge_pans_main_view", 1);
        option("arrow_keys_pan_main_view", 1);
        option("keyboard_pan_speed", 90);
        option("keyboard_pan_accelerate_multiplier", 3);
        const double step = cam.distance() * 90 / h.width_;
        const Point left = held({GLFW_KEY_LEFT}), down = held({GLFW_KEY_DOWN});
        h.check_(is(left, -step, 0) && is(down, 0, step) && is(held({GLFW_KEY_RIGHT}), step, 0) &&
                     is(held({GLFW_KEY_UP}), 0, -step),
                 "M21 the arrow keys move the view by 90 pixels of a drag a frame, " + num(step) +
                     ": left " + text(left) + ", down " + text(down));
        const Point corner_side = pushed(1, -1);
        h.check_(is(corner_side, step, -step) && is(pushed(-1, 1), -step, step),
                 "M21 so do the sides of the screen: right and top " + text(corner_side));
        const Point fast = held({GLFW_KEY_LEFT, GLFW_KEY_LEFT_CONTROL});
        h.check_(is(fast, -3 * step, 0), "M21 with Ctrl three times as fast: " + text(fast));
        option("keyboard_pan_speed", 30);
        const Point slow = held({GLFW_KEY_LEFT});
        h.check_(is(slow, -step / 3, 0), "M21 the option Pan Speed is obeyed: " + text(slow));
        h.check_(is(held({GLFW_KEY_LEFT, GLFW_KEY_LEFT_ALT}), 0, 0),
                 "M21 with Alt the arrows are for the layout, and move nothing");

        // Cmd comes down while an arrow is held, and goes up again before it.
        const auto key = [&](int code, int action, int mods) { h.dispatch_.on_key(code, action, mods); };
        const auto moves = [&] { return held({}); };
        key(GLFW_KEY_LEFT, GLFW_PRESS, 0);
        const Point before_cmd = moves();
        key(GLFW_KEY_LEFT_SUPER, GLFW_PRESS, GLFW_MOD_SUPER);
        const Point with_cmd = moves();
        key(GLFW_KEY_RIGHT, GLFW_PRESS, GLFW_MOD_SUPER);
        key(GLFW_KEY_DELETE, GLFW_PRESS, GLFW_MOD_SUPER);
        const double heading = cam.yaw();
        const Point under_cmd = moves();
        const bool turned_by_cmd = cam.yaw() != heading;
        key(GLFW_KEY_LEFT_SUPER, GLFW_RELEASE, 0);
        key(GLFW_KEY_DELETE, GLFW_REPEAT, 0);
        const Point after_cmd = moves();
        for (const int code : {GLFW_KEY_LEFT, GLFW_KEY_RIGHT, GLFW_KEY_DELETE}) key(code, GLFW_RELEASE, 0);
        h.check_(is(before_cmd, -step / 3, 0) && is(with_cmd, 0, 0), "M21 Cmd ends what an arrow key was moving");
        h.check_(is(under_cmd, 0, 0) && !turned_by_cmd && is(after_cmd, 0, 0) && cam.yaw() == heading,
                 "M21 what is pressed with Cmd moves and turns nothing, nor when Cmd is let go first: " +
                     text(under_cmd) + ", " + text(after_cmd));
        h.check_(is(held({GLFW_KEY_LEFT}), -step / 3, 0), "M21 and pressed again without it, it does");

        // A frame that took two seconds, and one of a thirtieth.
        const auto stepped = [&](double dt) {
            h.dispatch_.on_key(GLFW_KEY_LEFT, GLFW_PRESS, 0);
            h.frame();
            cam.set_target(x0, z0);
            h.frame(dt);
            const Point by{cam.target_x() - x0, cam.target_z() - z0};
            h.dispatch_.on_key(GLFW_KEY_LEFT, GLFW_RELEASE, 0);
            h.frame();
            return by;
        };
        const Point hitch = stepped(2.0);
        h.check_(is(hitch, -2 * step / 3, 0) && is(stepped(1.0 / 30), hitch.x, 0),
                 "M21 a frame that hangs for two seconds moves it by two steps and no more: " +
                     text(hitch));
        // The middle button held at the right side of the screen, the mouse still.
        h.press(corner.x, corner.y, 2);
        const Point dragging = pushed(1, 0);
        h.release(corner.x, corner.y, 2);
        h.check_(is(dragging, 0, 0) && !is(pushed(1, 0), 0, 0),
                 "M21 while a drag holds the pointer it is at no side of the screen");

        option("arrow_keys_pan_main_view", 0);
        h.check_(is(held({GLFW_KEY_LEFT}), 0, 0) && !is(pushed(-1, 0), 0, 0),
                 "M21 without Arrow Keys Pan Main View only the sides do");
        option("arrow_keys_pan_main_view", 1);
        option("screen_edge_pans_main_view", 0);
        h.check_(is(pushed(-1, 0), 0, 0) && !is(held({GLFW_KEY_LEFT}), 0, 0),
                 "M21 without Screen Edge Pans Main View only the keys do");
        option("screen_edge_pans_main_view", 1);

        h.lua("rawget(_G, '__m6_panel'):AcquireKeyboardFocus(true)", "M21");
        const Point typing = held({GLFW_KEY_LEFT});
        h.lua("rawget(_G, '__m6_panel'):AbandonKeyboardFocus()", "M21");
        h.check_(is(typing, 0, 0), "M21 nor do the keys while something is typed into");

        const char* lock = "import('/lua/ui/game/worldview.lua').LockInput()";
        const char* unlock = "import('/lua/ui/game/worldview.lua').UnlockInput()";
        h.lua(lock, "M21");
        h.lua(lock, "M21");
        h.lua(unlock, "M21");
        const Point locked = held({GLFW_KEY_LEFT}), pushing = pushed(-1, 0);
        h.lua(unlock, "M21");
        h.check_(is(locked, 0, 0) && is(pushing, 0, 0) && !is(held({GLFW_KEY_LEFT}), 0, 0),
                 "M21 a view that was locked twice moves again after the second unlock");
        int views = 0;
        for (auto* c : h.ctx_.ui_registry.world_views())
            views += static_cast<ui::WorldView*>(c)->gets_global_camera_commands();
        h.check_(views == 1 && view.gets_global_camera_commands(),
                 "M21 the main view is the only one these move, not the minimap");

        option("keyboard_rotate_speed", 20);
        cam.set_yaw(0.0f);
        h.dispatch_.on_key(GLFW_KEY_DELETE, GLFW_PRESS, 0);
        h.frame();
        const double from = cam.yaw();
        h.frame();
        const double turned = cam.yaw() - from;
        h.dispatch_.on_key(GLFW_KEY_DELETE, GLFW_RELEASE, 0);
        h.frame();
        h.check_(near(turned, 20 * 2 * kPi / h.width_, 1e-4),
                 "M21 Delete turns it by 20 pixels of a spin a frame: " + num(turned * 180 / kPi) +
                     " degrees");
        cam.revert_rotation();
        for (int i = 0; i < 200 && cam.spinning(); ++i) cam.step_rotation();

        h.mouse_to(corner.x, corner.y);
        const auto wheel = [&](double sensitivity) {
            option("wheel_sensitivity", sensitivity);
            cam.set_distance(60.0f);
            h.dispatch_.on_scroll(1);
            h.frame();
            return std::log2(60.0 / cam.target_distance());
        };
        const double weak = wheel(20), strong = wheel(80);
        h.check_(near(weak, 0.2) && near(strong, 0.8),
                 "M21 a notch of the wheel goes by Zoom Wheel Sensitivity: at 20 " + num(weak) +
                     ", at 80 " + num(strong) + " halvings");

        option("wheel_sensitivity", 40);
        option("keyboard_pan_speed", 90);
        option("keyboard_pan_accelerate_multiplier", 4);
        option("keyboard_rotate_speed", 10);
        cam.set_distance(zoom);
        cam.set_target(x0, z0);
        h.frame();
    }

    // ---- M22 -------------------------------------------------------------

    void picture_options() {
        const auto below = diagnostics::ask(h.L_, scripts::diagnostics::mouse_options_below_best);
        h.check_(below && below.text().empty(),
                 "M22 a new player begins with the most that every option of the picture offers " +
                     below.text() + below.error);
        const auto missing = diagnostics::ask(h.L_, scripts::diagnostics::gate_options_offered);
        h.check_(missing && missing.text().empty(),
                 "M22 what a preset asks for is in the list of its option " + missing.text() +
                     missing.error);

        // How far away the ground at the middle of the view counts as being.
        const auto depth = [&] {
            return renderer::lod_metric(h.camera_.lod_plane(1.0f), h.camera_.target_x(),
                                        h.camera_.target_y(), h.camera_.target_z());
        };
        const auto at = [&](double detail) {
            option("level_of_detail", detail);
            return Point{depth(), ui::console_var_float("cam_DefaultLOD", 0)};
        };
        const Point medium = at(1), low = at(0), high = at(2);
        h.check_(near(low.y, 1.2, 1e-3) && near(medium.y, 1.0, 1e-3) && near(high.y, 0.9, 1e-3),
                 "M22 Level Of Detail: for the views to come low counts everything as " +
                     num(low.y) + " times as far, medium " + num(medium.y) + ", high " + num(high.y));
        // FAF's own `set` puts the views of a running match back to 1, but for Extreme.
        const bool faf = h.truth("import('/lua/options/optionslogic.lua')"
                                 ".FindOptionItem('frametime') ~= nil");
        const double less = at(faf ? 2.1 : 2).x / medium.x, more = low.x / medium.x;
        h.check_(near(less, faf ? 0.7 : 0.9, 1e-3) && near(more, faf ? 1.0 : 1.2, 1e-3),
                 "M22 and for the view there is, between " + num(less) + " and " + num(more));
        option("level_of_detail", 1);
        const double plain = depth();
        const auto other = diagnostics::ask(h.L_, scripts::diagnostics::mouse_new_player);
        h.check_(other && other.text().empty(),
                 "M22 a profile that is made now begins with every default " + other.text() + other.error);
        // Extreme is no step of the engine: FAF's view asks the profile for it.
        if (faf) h.check_(near(depth() / plain, less, 1e-3), "M22 and with Extreme from the first match on");
        option("level_of_detail", 1);

        const auto now = [] { return renderer::PresentationSwitches::current(); };
        const auto follows = [&](const std::string& key, double off, double on, auto&& seen) {
            option(key, on);
            const bool first = seen();
            option(key, off);
            const bool then = seen();
            option(key, on);
            h.check_(first && !then && seen(), "M22 the option " + key + " reaches the switches "
                                               "the renderer asks (what it draws then is "
                                               "options_capture's)");
        };
        follows("bloom_render", 0, 1, [&] { return now().bloom; });
        follows("shadow_quality", 0, 1, [&] { return now().render_shadows; });
        h.lua("ConExecute('ren_ShadowLOD 200')", "M22"); // FAF has a slider for it
        const bool near_only = now().draws_shadows(199) && !now().draws_shadows(201);
        h.lua("ConExecute('ren_ShadowLOD 440')", "M22");
        h.check_(near_only && now().draws_shadows(439) && !now().draws_shadows(441),
                 "M22 nothing has a shadow in a view wider than Shadow Render Distance");
        h.lua("ConExecute('ren_ShadowLOD 250')", "M22");
        follows("strat_icons_always_on", 0, 1, [&] { return now().always_icons; });
        follows("lock_fullscreen_cursor_to_window", 0, 1, [&] { return now().clip_cursor; });
        follows("vsync", 0, 1, [&] { return now().vertical_sync; });
        follows("antialiasing", 0, 4 << 5, [&] { return now().samples == 4; });
        option("antialiasing", 0);
        // Low sets each of them, and Ultra too, on a device without anti-aliasing.
        h.check_(h.lua("local item = import('/lua/options/optionslogic.lua')"
                       ".FindOptionItem('fidelity_presets')\n"
                       "for preset = 0, 4 do item.update(nil, preset) end", "M22"),
                 "M22 every Fidelity Preset is worked through to its end");
        const auto only = [&](const std::string& key, const std::string& state) {
            const std::string item =
                "import('/lua/options/optionslogic.lua').FindOptionItem('" + key + "')";
            h.check_(h.number("table.getn(" + item + ".custom.states)") == 1 &&
                         h.text("tostring(" + item + ".custom.states[1].key)") == state &&
                         h.text("tostring(import('/lua/user/prefs.lua').GetOption('" + key +
                                "'))") == state,
                     "M22 " + key + " offers what there is, " + state);
        };
        // Two profiles from elsewhere, so that one of them is not in use.
        h.lua("local all = GetPreference('profile.profiles') or {}\n"
              "for i = 0, 1 do table.insert(all, {Name = 'M22', options = "
              "{primary_adapter = '1280,1024,60', antialiasing = 8, shadow_quality = i, fidelity = i, "
              "level_of_detail = i, bloom_render = 0}}) end\n"
              "SetPreference('profile.profiles', all)\n"
              // As from a version that named no default of ours.
              "SetPreference('options_overrides', {})", "M22");
        ui::apply_saved_options(h.L_);
        h.lua("local all = GetPreference('profile.profiles')\n"
              "rawset(_G, '__m22', {table.remove(all).options, table.remove(all).options})\n"
              "SetPreference('profile.profiles', all)", "M22");
        bool fit = true;
        for (const char* one : {"__m22[1]", "__m22[2]"})
            fit &= h.truth(std::string(one) + ".primary_adapter == 'windowed' and " + one +
                           ".antialiasing == 0 and " + one + ".secondary_adapter == nil");
        h.check_(fit,
                 "M22 every profile is brought in step with the device, not only the one in use");
        h.check_(h.truth("__m22[1].shadow_quality == 3 and __m22[2].shadow_quality == 0"),
                 "M22 who has never had a choice goes on with the best picture, but not with "
                 "shadows that they had switched off");
        h.check_(h.truth("__m22[1].fidelity == 2 and __m22[2].fidelity == 1"),
                 "M22 and so with Fidelity, where Low becomes the lower one of two");
        h.check_(h.truth("__m22[1].level_of_detail == 1 and __m22[2].level_of_detail == 0 and "
                         "__m22[1].bloom_render == 0"),
                 "M22 an option that has always worked stays as it was in their profile");
        h.lua("local all = GetPreference('profile.profiles') or {}\n"
              "table.insert(all, {Name = 'M22', options = {shadow_quality = 1, fidelity = 0}})\n"
              "SetPreference('profile.profiles', all)", "M22");
        ui::apply_saved_options(h.L_);
        h.lua("local all = GetPreference('profile.profiles')\n"
              "rawset(_G, '__m22_later', table.remove(all).options)\n"
              "SetPreference('profile.profiles', all)", "M22");
        h.check_(h.number("__m22_later.shadow_quality") == 1,
                 "M22 and what is chosen from then on stays");
        h.check_(h.number("__m22_later.fidelity") == 1, "M22 but for Fidelity Low");
        only("primary_adapter", "windowed");
        only("secondary_adapter", "disabled");
        h.check_(h.truth("import('/lua/user/prefs.lua').GetOption('antialiasing') == 0 and "
                         "table.getn(import('/lua/options/optionslogic.lua')"
                         ".FindOptionItem('antialiasing').custom.states) == "
                         "table.getn(GetAntiAliasingOptions())"),
                 "M22 antialiasing offers what the graphics chip can do");
        option("bloom_render", 0);
        option("strat_icons_always_on", 0);
        option("lock_fullscreen_cursor_to_window", 0);
    }

    // ---- M8 --------------------------------------------------------------

    void water_clicks() {
        const auto& t = *h.ctx_.sim_state->terrain();
        auto& cam = h.camera_;
        // A view of deep water, so that the seabed is somewhere else entirely.
        const Point at = in_drag(0);
        f32 x = 0, y = 0, z = 0, depth = 0;
        for (f32 cz = 128; cz < static_cast<f32>(t.map_height()) - 128 && depth < 5;
             cz += 32)
            for (f32 cx = 128; cx < static_cast<f32>(t.map_width()) - 128 && depth < 5;
                 cx += 32) {
                cam.set_target(cx, cz);
                if (ground(at, x, y, z))
                    depth = t.water_elevation() - t.get_terrain_height(x, z);
            }
        const u32 id = depth < 5 ? 0 : h.create_unit("ues0103", cam.target_x(),
                                                     cam.target_z());
        if (id == 0) {
            h.check_(false, "M8 a ship on water at least five deep (precondition)");
            return;
        }
        h.select({id});
        h.press(at.x, at.y, 1);
        h.release(at.x, at.y, 1);
        const auto& queue = static_cast<const sim::Unit&>(
            *h.ctx_.sim_state->entity_registry().find(id)).command_queue();
        f32 sx = 0, sy = 0;
        const bool ordered = !queue.empty();
        const auto goal = ordered ? queue.back().target_pos : sim::Vector3{};
        view.project(goal.x, goal.y, goal.z, sx, sy);
        h.check_(ordered && near(sx, at.x, 1) && near(sy, at.y, 1) &&
                     near(goal.y, t.water_elevation()),
                 "M8 a ship sent to a click over water " + num(depth) +
                     " deep goes to the surface under the mouse: (" + num(sx) +
                     ", " + num(sy) + ") at height " + num(goal.y) + ", clicked (" +
                     num(at.x) + ", " + num(at.y) + ")");
        h.select({});

        // Everywhere on the screen, seen from above and from low down: the
        // point is under the mouse and nothing stands between it and the eye.
        int rays = 0, off = 0, hidden = 0;
        for (const f32 pitch : {cam.zoom_pitch(), 0.3f}) {
            cam.set_pitch(pitch);
            f32 ex = 0, ey = 0, ez = 0;
            cam.eye_position(ex, ey, ez);
            for (double py = 10; py < h.height_; py += 40)
                for (double px = 10; px < h.width_; px += 40) {
                    if (!ground({px, py}, x, y, z)) continue;
                    ++rays;
                    view.project(x, y, z, sx, sy);
                    off += !near(sx, px, 1) || !near(sy, py, 1);
                    for (int i = 1; i < 400; ++i) {
                        const f32 f = static_cast<f32>(i) / 400;
                        const f32 qx = ex + (x - ex) * f, qz = ez + (z - ez) * f;
                        if (qx < 0 || qz < 0 || qx > static_cast<f32>(t.map_width()) ||
                            qz > static_cast<f32>(t.map_height()))
                            continue;
                        if (t.get_surface_height(qx, qz) > ey + (y - ey) * f + 0.05f) {
                            ++hidden;
                            break;
                        }
                    }
                }
        }
        cam.clear_pitch_pin();
        h.check_(rays > 500 && off == 0 && hidden == 0,
                 "M8 of " + std::to_string(rays) + " points on the screen " +
                     std::to_string(off) + " came back elsewhere and " +
                     std::to_string(hidden) + " were behind something");
    }

    // ---- M9 --------------------------------------------------------------

    double m9(const std::string& what) {
        return h.number("rawget(_G, '__m9')." + what);
    }
    Point bar_at(double part) {
        return {(m9("bar.Left()") + m9("bar.Right()")) / 2,
                m9("bar.Top()") + part * (m9("bar.Bottom()") - m9("bar.Top()"))};
    }
    void click(Point at) {
        h.press(at.x, at.y);
        h.release(at.x, at.y);
    }

    void item_list_scrolling() {
        // Twenty rows' worth of box and forty things to put in it.
        if (!h.lua("M9", scripts::diagnostics::mouse_item_list))
            return;
        h.frame();
        auto* list = h.control("rawget(_G, '__m9').list");
        const auto top = [&] { return list->scroll_top(); };
        const double row = m9("list:GetRowHeight()");
        const double left = m9("list.Left()") + 20, first = m9("list.Top()");
        h.check_(!h.truth("rawget(_G, '__m9').empty") &&
                     h.truth("rawget(_G, '__m9').list:NeedsScrollBar()"),
                 "M9 a list of 40 in a box for 20 needs a scrollbar, an empty one "
                 "does not");

        // What the mouse is on is what is drawn there.
        h.mouse_to(left, first + 3.4 * row);
        click({left, first + 5.4 * row});
        const auto quads = drawn();
        const auto bar_over = [&](double y, f32 blue) {
            return std::any_of(quads.begin(), quads.end(), [&](const auto& q) {
                const auto& r = q.inst.rect;
                return r[0] == 300 && r[2] == 200 && r[3] <= row && r[1] <= y &&
                       y < r[1] + r[3] && q.inst.color[2] == blue &&
                       q.inst.color[1] == 1 - blue;
            });
        };
        h.check_(list->selection() == 5 && bar_over(first + 5.4 * row, 0) &&
                     m9("over") == 5 && bar_over(first + 5.4 * row, 1),
                 "M9 the row clicked is the row drawn as selected and as under "
                 "the mouse (" + std::to_string(list->selection()) + ")");

        h.dispatch_.on_scroll(-1.0);
        h.frame();
        h.check_(top() == 1, "M9 the wheel scrolls the list by a line");
        const Point down = {bar_at(0).x, m9("bar.DownButton.Top()") + 3};
        click(down);
        h.check_(top() == 2, "M9 the arrow scrolls it by a line (" +
                                 std::to_string(top()) + ")");
        click(bar_at(0.9)); // the track under a thumb that ends at 22 of 40
        h.check_(top() == 20, "M9 the track below the thumb scrolls it by a page, "
                              "and no further than the last (" +
                                  std::to_string(top()) + ")");

        // The thumb: half the bar, now at the end of it. A quarter of the bar
        // is ten rows, wherever the thumb was taken.
        const Point hold = bar_at(0.7), half_way = bar_at(0.45);
        h.press(hold.x, hold.y);
        h.mouse_to(half_way.x + 300, half_way.y); // well off the bar
        const int dragged = top();
        h.mouse_to(half_way.x, bar_at(0).y - 200);
        const int above = top();
        h.release(half_way.x, bar_at(0).y - 200);
        h.mouse_to(hold.x, hold.y);
        h.check_(dragged == 10 && above == 0 && top() == 0,
                 "M9 dragging the thumb a quarter of the bar moved the list from "
                 "20 to " + std::to_string(dragged) + ", then to " +
                     std::to_string(above) + ", and stopped with the button");

        h.lua("rawget(_G, '__m9').list:ScrollToBottom()", "M9");
        const int bottom = top();
        h.lua("rawget(_G, '__m9').list:ShowItem(25)", "M9");
        const int seen = top();
        h.lua("rawget(_G, '__m9').list:ShowItem(3)", "M9");
        h.check_(bottom == 20 && seen == 20 && top() == 3,
                 "M9 ScrollToBottom shows the last page (" + std::to_string(bottom) +
                     "), ShowItem moves only for a row out of sight (" +
                     std::to_string(seen) + ", " + std::to_string(top()) + ")");

        h.lua("rawget(_G, '__m9').list:AcquireKeyboardFocus(true)", "M9");
        h.key(GLFW_KEY_DOWN);
        const int next = list->selection();
        h.key(GLFW_KEY_END);
        h.check_(next == 6 && list->selection() == 39 && top() == 20 &&
                     m9("keyed") == 39,
                 "M9 the Down and End keys move the selection (" +
                     std::to_string(next) + ", " +
                     std::to_string(list->selection()) + ") and show it");
        h.lua("local t = rawget(_G, '__m9') t.list:AbandonKeyboardFocus() "
              "t.list:Destroy()", "M9");
        h.frame();
    }

    /// The same bar on a control that scrolls in Lua, as most of the game's do.
    void script_scrolling() {
        if (!h.lua("M9", scripts::diagnostics::mouse_grid))
            return;
        h.frame();
        const auto top = [&] { return m9("grid._top.Vert"); };
        const double shown = m9("grid._visible.Vert()");
        const double at_first = top();
        click(bar_at(0.95));
        const double paged = top();
        const Point hold = bar_at(paged / 40 + 0.01);
        const Point quarter_on = bar_at(paged / 40 + 0.26);
        h.press(hold.x, hold.y);
        h.mouse_to(quarter_on.x, quarter_on.y);
        h.release(quarter_on.x, quarter_on.y);
        // grid.lua counts rows from one here and from nought in what it tells
        // the scrollbar, so a drag lands one short.
        h.check_(at_first == 1 && paged == 1 + shown && near(top(), paged + 9),
                 "M9 a Grid of 40 rows, " + num(shown) + " shown, pages to " +
                     num(paged) + " and drags to " + num(top()));
        h.lua("rawget(_G, '__m9').grid:Destroy()", "M9");
        h.frame();
    }

    // ---- M10 -------------------------------------------------------------

    void drawn_is_clickable() {
        // With a builder selected, for the build panel: FAF pins three values
        // that disagree on its background.
        const u32 id = unit_under("uel0001", in_drag(2));
        if (id == 0) return;
        h.select({id});
        int seen = 0, disagree = 0, missed = 0, stray = 0;
        std::string worst;
        for (const auto& c : h.ctx_.ui_registry.all()) {
            if (!c || c->destroyed() || c->hidden() || c->hit_test_disabled() ||
                c->lua_table_ref() < 0 || !c->children().empty())
                continue;
            const auto var = [&](const char* name) {
                return static_cast<double>(ui::layout_var(h.L_, *c, name));
            };
            const double left = var("Left"), top = var("Top");
            const double right = var("Right"), bottom = var("Bottom");
            if (right - left < 4 || bottom - top < 4) continue;
            ++seen;
            if (!near(var("Width"), right - left, 1) ||
                !near(var("Height"), bottom - top, 1))
                ++disagree;
            const auto hit = [&](double x, double y) {
                return h.dispatch_.hit_test(h.L_, c.get(), x, y) == c.get();
            };
            if (!hit(left + 1, top + 1) || !hit(right - 1, bottom - 1)) {
                ++missed;
                worst = c->texture_path();
            }
            stray += hit(right + 1, bottom - 1) || hit(right - 1, bottom + 1);
        }
        h.check_(seen > 20 && missed == 0 && stray == 0,
                 "M10 of " + std::to_string(seen) + " controls (" +
                     std::to_string(disagree) + " with a size that is not their "
                     "edges') " + std::to_string(missed) + " are drawn where the "
                     "mouse misses them and " + std::to_string(stray) +
                     " answer beside themselves" +
                     (worst.empty() ? "" : " (" + worst + ")"));
        h.select({});
    }

    // ---- M18 to M20 ------------------------------------------------------

    bool bring_to(const sim::Vector3& place, Point at) {
        for (int i = 0; i < 6; ++i) {
            f32 x = 0, y = 0, z = 0;
            if (!ground(at, x, y, z)) return false;
            h.camera_.set_target(h.camera_.target_x() + place.x - x,
                                 h.camera_.target_z() + place.z - z);
        }
        f32 sx = 0, sy = 0;
        return view.project(place.x, place.y, place.z, sx, sy) && near(sx, at.x, 20) &&
               near(sy, at.y, 20);
    }

    /// The nearest place to (x, z) in this direction where the game lets one build it.
    u32 build_beside(const char* blueprint, f32 x, f32 z, int dx, int dz) {
        for (int i = 1; i < 12; ++i) {
            const f32 bx = x + dx * i, bz = z + dz * i;
            if (h.ctx_.sim_state->can_build_at(blueprint, bx, bz))
                return h.create_unit(blueprint, bx, bz);
        }
        return 0;
    }

    void side_by_side() {
        auto& sim = *h.ctx_.sim_state;
        // Level ground with room for all of it.
        f32 x = 0, z = 0;
        const auto room = [&] {
            for (z = 100.5f; z < 900; z += 8)
                for (x = 100.5f; x < 900; x += 8) {
                    bool good = true;
                    for (int dz = -16; dz <= 16 && good; dz += 4)
                        for (int dx = -16; dx <= 16 && good; dx += 4)
                            good = sim.can_build_at("ueb1101", x + dx, z + dz);
                    if (good && sim.can_build_at("ueb0101", x, z)) return true;
                }
            return false;
        };
        if (!room()) {
            h.check_(false, "M18 level ground for a factory and its neighbours (precondition)");
            return;
        }
        // No tree is left where somebody builds.
        for (u32 id : sim.entity_registry().collect_in_radius(x, z, 24))
            if (sim.entity_registry().find(id)->is_prop())
                h.destroy_unit(id);
        std::vector<u32> ids{h.create_unit("ueb0101", x, z)};
        ids.push_back(build_beside("ueb1101", x, z, 1, 0));
        const auto place = [&](u32 id) {
            const auto* e = sim.entity_registry().find(id);
            return e ? e->position() : sim::Vector3{x, 0, z};
        };
        const auto at = place(ids[1]);
        ids.push_back(build_beside("ueb5101", at.x, at.z, 1, 0));
        const auto wall = place(ids[2]);
        ids.push_back(build_beside("ueb2101", wall.x, wall.z, 1, 0));
        ids.push_back(build_beside("ueb1101", x, z, -1, 0));
        ids.push_back(build_beside("ueb1101", x, z, 0, 1));
        ids.push_back(build_beside("ueb2101", x, z, 0, -1));
        if (std::count(ids.begin(), ids.end(), 0u)) {
            h.check_(false, "M18 six buildings close around a factory (precondition)");
            return;
        }
        h.select({});
        // No two neighbours one after the other: that is a double click to the engine.
        const std::vector<u32> order{ids[1], ids[4], ids[2], ids[5], ids[3], ids[6], ids[0]};
        int clicks = 0, wrong = 0, not_shown = 0;
        std::string first;
        for (const f32 zoom : {35.0f, 60.0f, 110.0f})
            for (const auto& [fx, fy] : std::vector<std::pair<double, double>>{
                     {.5, .5}, {.05, .5}, {.95, .5}, {.5, .08}, {.5, .85},
                     {.05, .08}, {.95, .08}, {.05, .85}, {.95, .85}}) {
                h.camera_.set_distance(zoom);
                if (!bring_to({x, sim.surface_height(x, z), z},
                              {std::floor(h.width_ * fx), std::floor(h.height_ * fy)}))
                    continue;
                h.frame();
                for (const u32 id : order) {
                    const auto& b = *sim.entity_registry().find(id);
                    const auto* mesh = b.bone_data();
                    const auto& p = b.position();
                    f32 sx = 0, sy = 0;
                    if (!mesh || !view.project(p.x, p.y + mesh->mesh_max.y * mesh->model_scale / 4,
                                               p.z, sx, sy) ||
                        sx < 0 || sy < 0 || sx >= h.width_ || sy >= h.height_ ||
                        !over_world(sx, sy))
                        continue; // off the screen, or a panel is there
                    ++clicks;
                    h.press(sx, sy);
                    h.release(sx, sy);
                    not_shown += h.number("(GetRolloverInfo() or {entityId = 0}).entityId") != id;
                    if (h.input_.selected() == std::set<u32>{id}) continue;
                    if (wrong++ == 0)
                        first = ", the first: " + b.blueprint_id() + " at (" + num(sx) + ", " +
                                num(sy) + "), zoom " + num(zoom);
                }
            }
        h.check_(clicks >= 90 && wrong == 0,
                 "M18 of " + std::to_string(clicks) + " clicks on a factory and six buildings "
                 "around it " + std::to_string(wrong) + " selected another" + first);
        h.check_(not_shown == 0, "M18 and GetRolloverInfo was about another for " +
                                     std::to_string(not_shown));
        h.select({});
        build_bot({x + 14, 0, z + 14});
        without_icon({x + 14, 0, z + 14});
        wreck(ids[0]);
        for (const u32 id : ids)
            h.destroy_unit(id);
        h.frame();
    }

    /// The mouse on a point of the ground, 60 away and in the middle of the screen.
    Point look_at(f32 x, f32 z, f32 dx = 0, f32 dz = 0) {
        const auto& sim = *h.ctx_.sim_state;
        h.camera_.set_distance(60.0f);
        bring_to({x, sim.surface_height(x, z), z}, {h.width_ / 2, h.height_ / 2});
        f32 sx = 0, sy = 0;
        view.project(x + dx, sim.surface_height(x + dx, z + dz), z + dz, sx, sy);
        h.mouse_to(sx, sy);
        h.frame();
        return {sx, sy};
    }

    void build_bot(const sim::Vector3& at) {
        const u32 tank = h.create_unit("uel0201", at.x, at.z);
        look_at(at.x, at.z);
        const double shown = h.number("(GetRolloverInfo() or {entityId = 0}).entityId");
        h.destroy_unit(tank);
        const u32 bot = h.create_unit("ura0001", at.x, at.z);
        if (!tank || !bot) return;
        const auto& unit = *h.ctx_.sim_state->entity_registry().find(bot);
        const Point on = look_at(unit.position().x, unit.position().z);
        f32 sx = 0, sy = 0;
        view.project(unit.position().x, unit.position().y, unit.position().z, sx, sy);
        h.mouse_to(sx, sy);
        const bool silent = h.lua("local info = GetRolloverInfo()\n"
                                  "if info then import('/lua/ui/game/unitview.lua')"
                                  ".UpdateWindow(info) end", "M19");
        h.check_(shown == tank && silent && h.truth("GetRolloverInfo() == nil"),
                 "M19 with a tank under the mouse there is something to tell, with a build bot "
                 "there is not");
        h.press(on.x, on.y);
        h.release(on.x, on.y);
        h.check_(h.input_.selected().empty(), "M19 and a click does not select it");
        h.destroy_unit(bot);
    }

    void without_icon(const sim::Vector3& at) {
        namespace script = scripts::diagnostics;
        const std::string wall = diagnostics::ask(h.L_, script::gate_unit_without_icon).text();
        const u32 id = wall.empty() ? 0 : h.create_unit(wall, at.x, at.z);
        if (id == 0) {
            h.check_(false, "M23 a unit without a StrategicIconName (precondition)");
            return;
        }
        look_at(at.x, at.z);
        const auto panel = diagnostics::ask(h.L_, script::gate_panel_names, wall);
        h.check_(!panel.text(1).empty() && panel.text(0).find(panel.text(1)) != std::string::npos,
                 "M23 with " + wall + " under the mouse, which has no icon, the panel says '" + panel.text(0) +
                     "'" + panel.error);
        h.destroy_unit(id);
    }

    /// The factory leaves a wreck; an engineer is told to reclaim it from any point
    /// of it, as from its middle.
    void wreck(u32 factory) {
        auto& sim = *h.ctx_.sim_state;
        const auto p = sim.entity_registry().find(factory)->position();
        const u32 engineer = h.create_unit("uel0105", p.x + 20, p.z + 20);
        const u32 next = sim.entity_registry().next_entity_id();
        h.ctx_.sim_lua_state->do_string("GetEntityById(" + std::to_string(factory) + "):CreateWreckageProp(0)");
        h.destroy_unit(factory);
        u32 id = 0;
        for (u32 i : sim.entity_registry().ordered_ids())
            if (i >= next && sim.entity_registry().find(i)->is_prop()) id = i;
        if (id == 0) {
            h.check_(false, "M20 a wreck of the factory (precondition)");
            return;
        }
        h.select({engineer});
        const auto order = [&] {
            return ui::resolve_right_mouse_order(
                sim, view, h.input_.player_army(), {engineer},
                static_cast<f32>(h.dispatch_.mouse_x()), static_cast<f32>(h.dispatch_.mouse_y()),
                ui::ui_select_tolerance(h.L_));
        };
        std::string out;
        int good = 0;
        for (const auto& [dx, dz] : std::vector<std::pair<f32, f32>>{
                 {0, 0}, {2, 0}, {-2, 0}, {0, 2}, {0, -2}, {2, 2}, {-2, -2}}) {
            look_at(p.x, p.z, dx, dz);
            const auto what = order();
            good += what.name == "RULEUCC_Reclaim" && what.target_id == id;
            out += " " + (what.name.empty() ? "none" : what.name);
        }
        look_at(p.x, p.z, 8, 0);
        const auto beside = order();
        h.check_(good == 7 && beside.target_id != id,
                 "M20 a factory's wreck can be reclaimed by a click on any part of it:" + out +
                     ", and not from beside it: '" + beside.name + "'");
        h.select({});
        h.destroy_unit(id);
        h.destroy_unit(engineer);
    }

    HudFixture& h;
    ui::WorldView& view;
    Point corner, panel;
};

} // namespace

void run_mouse_checks(HudFixture& hud) {
    if (hud.view_) MouseGate(hud).run();
}

} // namespace osc
