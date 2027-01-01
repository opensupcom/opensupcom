// The Renderer's part in what is drawn round units: which there are, where they are drawn, and
// how each camera sees them. For the range rings RangeOverlays knows which a unit has and
// RangeRenderer draws them; for the squares round buildings build_squares and SquareRenderer.
#include "renderer/renderer.hpp"

#include "renderer/frustum.hpp"
#include "renderer/presentation_switches.hpp"
#include "sim/bone_data.hpp"
#include "ui/build_in_hand.hpp"
#include "ui/ui_control.hpp"

namespace osc::renderer {

bool Renderer::in_view(const picture::Unit& unit, const Frustum& frustum) const {
    const auto* mesh = unit.bones;
    const auto box = mesh && mesh->has_mesh_bounds
        ? render_transforms_.spatial_bounds(unit, mesh->mesh_min, mesh->mesh_max,
                                            mesh->model_scale)
        : render_transforms_.spatial_bounds(unit, {}, {}, 1);
    return frustum.is_box_visible(box[0].x, box[0].y, box[0].z,
                                  box[1].x, box[1].y, box[1].z);
}

void Renderer::update_range_rings(lua_State* L, const picture::Picture& picture,
                                  const ui::UIControlRegistry* registry,
                                  const std::set<u32>* selected, u32 hovered,
                                  const PresentationSwitches& switches,
                                  const Frustum& frustum) {
    static const std::vector<RangeRingGroup> NONE;
    if (!switches.render_ranges || !switches.draws_ui() ||
        !switches.draws_world() || !registry) {
        range_renderer_.update(NONE, frame_index_);
        return;
    }
    RangeOverlays::Request request;
    request.army = player_army_;
    request.selected = selected;
    request.hovered = hovered;
    request.building = ui::build_in_hand(L).blueprint;
    const auto& cursor = registry->world_cursor();
    request.building_x = cursor.world_x;
    request.building_z = cursor.world_z;
    request.render_selected = switches.render_selected_ranges;
    request.render_highlighted = switches.render_highlighted_ranges;
    request.render_build = switches.render_build_ranges;
    request.position = [&](const picture::Unit& unit) { return render_transforms_.position(unit); };
    request.in_view = [&](const picture::Unit& unit) { return in_view(unit, frustum); };
    range_renderer_.update(range_overlays_.collect(L, picture, request), frame_index_);
}

void Renderer::update_squares(lua_State* L, const picture::Picture& picture,
                              const std::vector<OrderedSite>& sites,
                              const std::vector<ui::PlannedBuilding>* planned,
                              const PresentationSwitches& switches,
                              const Frustum& frustum, f32 view_width, bool scripts) {
    if (!ground_) return;
    SquaresShown shown;
    if (switches.draws_ui()) {
        shown.army = player_army_;
        if (planned || ui_dispatch_.command_graph_shown()) shown.ordered = &sites;
        if (ui_dispatch_.command_graph_shown()) shown.dragged = &ui_dispatch_.mark_drag();
        shown.planned = planned;
    }
    // Near is a unit in view, at a distance at which the building in hand is drawn as itself and not
    // as its icon.
    const auto lod_plane = camera_.lod_plane();
    const auto* icon = strategic_icon_renderer_.blueprint_icon(ui::build_in_hand(L).blueprint);
    const f32 reach = icon ? icon->fade_in_zoom : 0;
    shown.near = [&](const picture::Unit& unit) {
        const auto& at = unit.place.position;
        return lod_metric(lod_plane, at.x, at.y, at.z) < reach && in_view(unit, frustum);
    };
    // They ask a script which neighbours would help.
    if (scripts) squares_ = build_squares(L, picture, shown);
    square_renderer_.update(squares_, *ground_, camera_,
                            view_width, switches.square_min_pixels, frame_index_);
}

} // namespace osc::renderer
