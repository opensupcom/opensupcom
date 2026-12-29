/// The shipped minimap, in both games.
///   M15  it is a WorldView with a camera of its own, and shows the whole map
///   M16  the mouse in it is on the ground it shows; the left button moves the main camera there and keeps moving it, the right one gives orders, the wheel and the middle button are for its own camera
///   M17  GetRolloverInfo knows the unit under the mouse, in either view
/// Built by minimap.lua. What is expected comes from the map's size and the control's
/// rectangle.
#include "diagnostics/minimap_gate.hpp"

#include "diagnostics/hud_fixture.hpp"

#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <cmath>

namespace osc {
namespace {

class MinimapGate {
public:
    explicit MinimapGate(HudFixture& hud) : h(hud) {}

    void run() {
        const auto* terrain = h.ctx_.sim_state->terrain();
        map_w = terrain->map_width();
        map_h = terrain->map_height();
        h.lua(R"(
            local m = import('/lua/ui/game/minimap.lua')
            if not m.GetMinimapState() then m.ToggleMinimap() end
        )", "M15");
        h.frames(3);
        mini = dynamic_cast<ui::WorldView*>(h.control(kMini));
        if (!mini || mini == h.view_ || !mini->is_minimap() || mini->hidden()) {
            h.check_(false, "M15 minimap.lua built its WorldView and shows it "
                            "(precondition)");
            return;
        }
        left = h.number(std::string(kMini) + ".Left()");
        top = h.number(std::string(kMini) + ".Top()");
        width = h.number(std::string(kMini) + ".Width()");
        height = h.number(std::string(kMini) + ".Height()");

        own_camera();
        whole_map();
        mouse_on_ground();
        left_button();
        right_button();
        wheel_and_middle_button();
        unit_under_the_mouse();
    }

private:
    static constexpr const char* kMini =
        "import('/lua/ui/game/minimap.lua').controls.miniMap";

    static bool near(double a, double b, double by) {
        return std::abs(a - b) < by;
    }

    /// Where on the screen a share of the map's width and depth is shown: the
    /// whole map in the middle, as large as it fits with 5 ogrids to spare.
    void shown_at(double fx, double fz, double& sx, double& sy) const {
        const double per_px = std::max((map_w + 5) / width, (map_h + 5) / height);
        sx = left + width / 2 + (fx - 0.5) * map_w / per_px;
        sy = top + height / 2 + (fz - 0.5) * map_h / per_px;
    }

    void own_camera() {
        const double main0 = h.number("GetCamera('WorldCamera'):GetZoom()");
        const double mini0 = h.number("GetCamera('MiniMap'):GetZoom()");
        h.lua("GetCamera('MiniMap'):SetZoom(100, 0)", "M15");
        const double main1 = h.number("GetCamera('WorldCamera'):GetZoom()");
        const double mini1 = h.number("GetCamera('MiniMap'):GetZoom()");
        h.lua("GetCamera('MiniMap'):Reset()", "M15");
        const double mini2 = h.number("GetCamera('MiniMap'):GetZoom()");
        h.check_(near(main0, main1, 0.01) && near(mini1, 100, 0.01) &&
                     mini0 > 101 && near(mini2, mini0, 0.01),
                 "M15 GetCamera('MiniMap') is the minimap's own camera: zooms " +
                     num(mini0) + " -> " + num(mini1) + " -> " + num(mini2) +
                     ", the main one's stays " + num(main1));
        h.check_(h.truth("GetCamera('NoSuchView') == nil"),
                 "M15 GetCamera is nil for a name no view has");
    }

    void whole_map() {
        // The scripts' own way there: SetMaxZoomMult(1.0) after the reset.
        const double want = std::max(map_w + 5.0, (map_h + 5.0) * width / height);
        const double zoom = h.number("GetCamera('MiniMap'):GetZoom()");
        h.check_(near(zoom, want, want * 0.01),
                 "M15 zoomed out it is as wide as the map needs: " + num(zoom) +
                     " for " + num(want));
        bool right_place = true;
        for (const double fx : {0.0, 0.5, 1.0})
            for (const double fz : {0.0, 0.5, 1.0}) {
                const std::string p = std::string(kMini) + ":Project(Vector(" +
                                      num(fx * map_w) + ", 20, " +
                                      num(fz * map_h) + "))";
                double sx = 0, sy = 0;
                shown_at(fx, fz, sx, sy);
                // Project answers in the control's own coordinates.
                right_place &= near(h.number(p + ".x"), sx - left, 1.0) &&
                               near(h.number(p + ".y"), sy - top, 1.0);
            }
        h.check_(right_place, "M15 Project puts the corners, the edges and the "
                              "middle of the map where they are shown, north up");
    }

    void mouse_on_ground() {
        bool all = true;
        std::string seen;
        for (const auto& [fx, fz] : {std::pair{0.25, 0.3}, {0.6, 0.7}}) {
            double sx = 0, sy = 0;
            shown_at(fx, fz, sx, sy);
            all &= h.under(sx, sy) == mini;
            h.mouse_to(sx, sy);
            const double x = h.number("GetMouseWorldPos()[1]");
            const double z = h.number("GetMouseWorldPos()[3]");
            const double pixel = map_w / width * 2;
            all &= near(x, fx * map_w, pixel) && near(z, fz * map_h, pixel);
            seen += " (" + num(x) + ", " + num(z) + ")";
        }
        h.check_(all, "M16 GetMouseWorldPos() is the ground shown under the "
                      "mouse:" + seen);
    }

    void left_button() {
        auto& cam = h.camera_;
        cam.set_distance(80.0f);
        cam.set_target(static_cast<f32>(map_w / 2), static_cast<f32>(map_h / 2));
        const auto selected = h.input_.selected();
        const double pixel = map_w / width * 2;
        const auto at = [&](double fx, double fz) {
            return near(cam.target_x(), fx * map_w, pixel) &&
                   near(cam.target_z(), fz * map_h, pixel);
        };
        double sx = 0, sy = 0;
        shown_at(0.25, 0.3, sx, sy);
        h.press(sx, sy);
        const bool pressed = at(0.25, 0.3);
        shown_at(0.6, 0.7, sx, sy);
        h.mouse_to(sx, sy);
        const bool dragged = at(0.6, 0.7);
        h.mouse_to(left - 40, top - 40);
        const bool waited = at(0.6, 0.7);
        shown_at(0.4, 0.4, sx, sy);
        h.mouse_to(sx, sy);
        const bool back = at(0.4, 0.4);
        h.release(sx, sy);
        shown_at(0.7, 0.3, sx, sy);
        h.mouse_to(sx, sy);
        h.check_(pressed && dragged && at(0.4, 0.4),
                 "M16 the left button moves the main camera there at the press, "
                 "with the mouse, and no more after the release");
        h.check_(waited && back, "M16 outside the minimap the camera waits for "
                                 "the mouse to come back");
        h.check_(h.input_.selected() == selected &&
                     near(cam.distance(), 80, 0.01),
                 "M16 the left button selects nothing and leaves the zoom alone");
    }

    void right_button() {
        // Beside the start of the first army, whatever is there.
        const double ux = map_w * 0.5, uz = map_h * 0.5;
        const u32 id = h.create_unit("uel0201", ux, uz);
        if (id == 0) return;
        h.select({id});
        double sx = 0, sy = 0;
        shown_at(0.3, 0.6, sx, sy);
        h.press(sx, sy, 1);
        h.release(sx, sy, 1);
        const auto* e = h.ctx_.sim_state->entity_registry().find(id);
        const auto* unit = e && e->is_unit() ? static_cast<const sim::Unit*>(e)
                                             : nullptr;
        const double pixel = map_w / width * 2;
        const bool ordered = unit && !unit->command_queue().empty();
        const auto to = ordered ? unit->command_queue().front().target_pos
                                : sim::Vector3{};
        h.check_(ordered && near(to.x, 0.3 * map_w, pixel) &&
                     near(to.z, 0.6 * map_h, pixel),
                 "M16 the right button orders a move to the ground shown there: (" +
                     num(to.x) + ", " + num(to.z) + ")");
        h.select({});
    }

    void wheel_and_middle_button() {
        auto& own = *mini->camera();
        const double main_zoom = h.camera_.target_distance();
        const double before = own.target_distance();
        double sx = 0, sy = 0;
        shown_at(0.5, 0.5, sx, sy);
        h.mouse_to(sx, sy);
        for (int i = 0; i < 4; ++i) h.dispatch_.on_scroll(1.0);
        h.frames(120);
        const double after = own.distance(), aim = own.target_distance();
        h.check_(aim < before * 0.5 && near(after, aim, aim * 0.01) &&
                     near(h.camera_.target_distance(), main_zoom, 0.01),
                 "M16 the wheel zooms the minimap in, " + num(before) + " -> " +
                     num(after) + " (for " + num(aim) + "), and not the main "
                     "view, " + num(main_zoom) + " -> " +
                     num(h.camera_.target_distance()));
        const double x0 = own.target_x(), main_x = h.camera_.target_x();
        h.press(sx, sy, 2);
        h.mouse_to(sx + 20, sy);
        h.release(sx + 20, sy, 2);
        const double want = after * 20 / width;
        h.check_(near(x0 - own.target_x(), want, want * 0.05) &&
                     near(h.camera_.target_x(), main_x, 0.01),
                 "M16 the middle button drags the minimap's ground along: " +
                     num(x0 - own.target_x()) + " of " + num(want));
        h.lua((std::string(kMini) + ":CameraReset()").c_str(), "M16");
        h.frame();
    }

    void unit_under_the_mouse() {
        // On its own: nothing else within reach of the mouse.
        const double ux = map_w * 0.3, uz = map_h * 0.62;
        const u32 id = h.create_unit("uel0201", ux, uz);
        if (id == 0) return;
        h.select({});
        const auto* unit = h.ctx_.sim_state->entity_registry().find(id);
        const auto known = [&] {
            h.frame(); // the views look after the mouse has moved
            return h.number("(GetRolloverInfo() or {entityId = 0}).entityId");
        };
        h.camera_.set_distance(60.0f);
        h.camera_.set_target(static_cast<f32>(ux), static_cast<f32>(uz));
        h.frame();
        const auto& at = unit->position();
        f32 sx = 0, sy = 0;
        const bool seen = h.view_->project(at.x, at.y, at.z, sx, sy);
        h.mouse_to(sx, sy);
        const double over = known();
        h.mouse_to(sx + 200, sy + 60);
        const double beside = known();
        h.mouse_to(sx, sy);
        h.view_->set_highlight_enabled(false);
        const double without = known();
        h.view_->set_highlight_enabled(true);
        h.check_(seen && over == id && beside == 0 && without == 0,
                 "M17 the unit under the mouse, #" + std::to_string(id) + ": " +
                     num(over) + ", beside it " + num(beside) +
                     ", with highlights off " + num(without));

        double mx = 0, my = 0;
        shown_at(at.x / map_w, at.z / map_h, mx, my);
        h.mouse_to(mx, my);
        const double on_map = known();
        double nx = 0, ny = 0;
        shown_at(0.75, 0.2, nx, ny);
        h.mouse_to(nx, ny);
        const double off_it = known();
        h.check_(on_map == id && off_it == 0,
                 "M17 and in the minimap: " + num(on_map) + ", elsewhere " +
                     num(off_it));

        // An enemy there, in the fog and without it. GetRolloverInfo gives no id for
        // another army's, but its army.
        auto& sim = *h.ctx_.sim_state;
        const u32 enemy = h.create_unit("ueb1101", map_w * 0.75, map_h * 0.2, 2);
        const auto army = [&] {
            h.frame();
            return h.number("(GetRolloverInfo() or {armyIndex = -1}).armyIndex");
        };
        const bool fog = sim.fog_presentation_enabled();
        const double hidden = army();
        sim.set_fog_presentation_enabled(false);
        const double open = army();
        sim.set_fog_presentation_enabled(fog);
        h.check_(fog && hidden == -1 && open == 1,
                 "M17 an enemy in the fog is not under the mouse on the minimap (" + num(hidden) +
                     "), without fog it is (" + num(open) + ")");
        h.destroy_unit(enemy);
    }

    HudFixture& h;
    ui::WorldView* mini = nullptr;
    double map_w = 0, map_h = 0;
    double left = 0, top = 0, width = 0, height = 0;
};

} // namespace

void run_minimap_checks(HudFixture& hud) { MinimapGate(hud).run(); }

} // namespace osc
