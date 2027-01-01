// The Renderer's part in the cartographic WorldViews: which there are this frame, and what goes
// on top of each one's map. The map itself is CartographicRenderer.
#include "renderer/renderer.hpp"

#include "renderer/bloom.hpp"
#include "ui/ui_control.hpp"
#include "ui/world_view.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace osc::renderer {

void Renderer::init_cartographic() {
    cartographic_renderer_.init(device_, allocator_, whole_scene_pass(), samples_,
                                render_pass_, texture_ds_layout_,
                                scene_ubo_ds_layout_, kSceneColorFormat,
                                depth_format_, texture_sampler_);
}

void Renderer::collect_cartographic_views(const ui::UIControlRegistry* registry,
                                          const UIViewport& window) {
    // Retail makes the map's textures when the first view asks for them, and draws the views in
    // the order they were added.
    cartographic_views_.clear();
    if (!registry || !cartographic_renderer_.ready()) return;
    for (const auto* control : registry->world_views()) {
        const auto* view = static_cast<const ui::WorldView*>(control);
        if (view->destroyed() || view->hidden() || !view->is_cartographic() ||
            !view->camera() ||
            cartographic_views_.size() >= MAX_CARTOGRAPHIC_VIEWS)
            continue;
        CartographicView out;
        out.view = view;
        if (view->has_own_camera()) {
            const auto px = [&](f32 v) {
                return static_cast<i32>(std::lround(v * window.pixel_scale));
            };
            out.pixels.offset = {px(view->left()), px(view->top())};
            out.pixels.extent = {
                static_cast<u32>(px(static_cast<f32>(view->viewport_width()))),
                static_cast<u32>(px(static_cast<f32>(view->viewport_height())))};
            out.ui = {view->viewport_width(), view->viewport_height(),
                      window.pixel_scale, out.pixels.offset.x,
                      out.pixels.offset.y};
        } else {
            out.pixels.extent = {window_width_, window_height_};
            out.ui = window;
        }
        if (out.ui.layout_w > 0 && out.ui.layout_h > 0)
            cartographic_views_.push_back(out);
    }
    // The main view fills the window; whatever else there is lies on top.
    std::stable_partition(
        cartographic_views_.begin(), cartographic_views_.end(),
        [](const CartographicView& v) { return !v.view->has_own_camera(); });
}

void Renderer::draw_cartographic_view(VkCommandBuffer cmd, size_t index,
                                      const ui::UIControlRegistry& registry,
                                      bool draw_ui, f32 time) {
    const CartographicView& v = cartographic_views_[index];
    if (v.target == CartographicRenderer::NO_VIEW) return;
    cartographic_renderer_.draw(cmd, v.target);

    if (draw_ui) {
        // CUIWorldView's overlay (exe 0x008749e0): brackets, resources, icons, shots.
        cartographic_selection_[index].render(
            cmd, cartographic_renderer_.scene_ubo(v.target), frame_index_);
        if (v.view->resources_shown())
            strategic_icon_renderer_.render_resources(
                cmd, resource_icon_screen_pipeline_, VK_NULL_HANDLE,
                resource_icon_layout_, v.ui, time, v.icons);
        if (strategic_icon_pipeline_)
            strategic_icon_renderer_.render(cmd, strategic_icon_pipeline_,
                                            ui_layout_, v.ui, v.icons);
        overlay_renderer_.render_projectiles(cmd, ui_pipeline_, VK_NULL_HANDLE, ui_layout_,
                                             v.ui, v.marks);
    }

    // WRenViewport::RenderCameraOutline (Moho 0x103c44f0): in a minimap, what every other view
    // sees of the plane through the point it looks at. TYellow on the first head.
    if (!v.view->is_minimap()) return;
    for (const auto* control : registry.world_views()) {
        const auto* other = static_cast<const ui::WorldView*>(control);
        if (other == v.view || other->destroyed() || other->hidden() ||
            !other->camera() || other->viewport_width() == 0 ||
            other->viewport_height() == 0)
            continue;
        const Camera& seen_by = *other->camera();
        const f32 w = static_cast<f32>(other->viewport_width());
        const f32 h = static_cast<f32>(other->viewport_height());
        const f32 corners[4][2] = {{0, 0}, {w, 0}, {w, h}, {0, h}};
        std::array<std::optional<std::array<f32, 2>>, 4> at;
        for (size_t i = 0; i < at.size(); ++i) {
            f32 x = 0, z = 0, sx = 0, sy = 0;
            // A corner above the horizon is nowhere, and its lines with it.
            if (!seen_by.screen_to_world(corners[i][0], corners[i][1], w, h,
                                         seen_by.target_y(), x, z) ||
                !v.view->project(x, seen_by.target_y(), z, sx, sy))
                continue;
            at[i] = {(sx - v.view->left()) / v.ui.push_w(),
                     (sy - v.view->top()) / v.ui.push_h()};
        }
        for (size_t i = 0; i < at.size(); ++i) {
            const auto& from = at[i];
            const auto& to = at[(i + 1) % at.size()];
            if (from && to)
                cartographic_renderer_.draw_line(
                    cmd, v.target, *from, *to, {1.0f, 1.0f, 0.0f, 1.0f},
                    std::max(1.0f, v.ui.pixel_scale));
        }
    }
}

} // namespace osc::renderer
