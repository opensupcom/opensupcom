#include "app/engine_stats.hpp"

#include "boot_context.hpp"
#include "core/frame_meter.hpp"
#include "map/terrain.hpp"
#include "platform/system_facts.hpp"
#include "renderer/camera.hpp"
#include "renderer/renderer.hpp"
#include "sim/sim_state.hpp"
#include "ui/world_view.hpp"

#include <spdlog/fmt/fmt.h>

#include <cmath>

namespace osc {
namespace {

EngineStat whole(std::string name, u64 value) {
    return {std::move(name), static_cast<i64>(value)};
}
EngineStat real(std::string name, f64 value) { return {std::move(name), value}; }

/// "512.0M", "18.21M": four figures, as the original writes them.
std::string megabytes(u64 bytes) {
    const f64 value = static_cast<f64>(bytes) / (1 << 20);
    return fmt::format("{:.{}f}M", value, value < 10 ? 3 : value < 100 ? 2 : value < 1000 ? 1 : 0);
}

/// exe 0x007ffe60
EngineStat frame() {
    const f64 seconds = EngineFrameTime::instance().seconds;
    EngineStat out{"Frame"};
    out.children.push_back(real("Time", seconds * 1000));
    if (seconds > 0) out.children.push_back(real("FPS", 1 / seconds));
    return out;
}

/// The calls and what they draw only while the performance overlay counts them.
EngineStat render(const renderer::Renderer& renderer) {
    EngineStat out{"Render"};
    out.children.push_back(whole("UnitCount", renderer.unit_draw_stats().units));
    out.children.push_back(whole("ActiveEmitters", renderer.particle_active_emitter_count()));
    if (FrameMeter::on()) {
        const auto drawn = FrameMeter::instance().figures();
        out.children.push_back(whole("DrawPrimCalls", drawn.draws));
        out.children.push_back(whole("PrimitiveCount", drawn.triangles));
    }
    return out;
}

/// Every entity there is, and by kind (exe 0x0068aac0).
EngineStat entities(const sim::SimState* sim) {
    EngineStat out{"EntityCount"};
    if (!sim) return out;
    const auto& registry = sim->entity_registry();
    u64 projectiles = 0, shields = 0, others = 0;
    registry.for_each_other([&](const sim::Entity& e) {
        ++(e.is_projectile() ? projectiles : e.is_shield() ? shields : others);
    });
    const u64 all = registry.count(), units = registry.unit_count();
    out.value = static_cast<i64>(all);
    out.children = {whole("Prop", all - units - projectiles - shields - others),
                    whole("Unit", units), whole("Projectile", projectiles),
                    whole("Shield", shields), whole("Other", others)};
    return out;
}

EngineStat heap() {
    EngineStat out{"Heap"};
    if (const auto use = platform::heap_use())
        out.children = {{"Committed", megabytes(use->committed)},
                        {"InUse", megabytes(use->in_use)}};
    return out;
}

/// Of the main view, where the mouse is on the ground or the water of it (exe 0x00874c70).
EngineStat camera(const ui::UIControlRegistry& registry) {
    EngineStat out{"Camera"};
    const auto* view = ui::find_world_view(registry, "WorldCamera");
    if (!view || !view->camera()) return out;
    const auto& mouse = registry.world_cursor();
    if (mouse.view == view && view->terrain()) {
        const auto plane = view->camera()->lod_plane();
        const auto cell = [](f32 at) { return static_cast<int>(std::nearbyint(at - 0.5f)); };
        out.children.push_back(
            {"Cursor", {},
             {{"Position", fmt::format("x={:.2f},y={:.2f},z={:.2f}", mouse.world_x,
                                       mouse.world_y, mouse.world_z)},
              real("Elevation", view->terrain()->get_terrain_height(mouse.world_x,
                                                                    mouse.world_z)),
              {"OCell", fmt::format("x={},z={}", cell(mouse.world_x), cell(mouse.world_z))},
              real("LODMetric", renderer::lod_metric(plane, mouse.world_x, mouse.world_y,
                                                     mouse.world_z))}});
    }
    out.children.push_back(real("FocusDistance", view->camera()->distance()));
    return out;
}

} // namespace

std::vector<EngineStatGroup> engine_stats(const BootContext& ctx,
                                          const renderer::Renderer& renderer) {
    return {{"Heap", heap},
            {"Frame", frame},
            {"Render", [&renderer] { return render(renderer); }},
            {"EntityCount", [&ctx] { return entities(ctx.sim_state.get()); }},
            {"Tick",
             [&ctx] {
                 return whole("Tick", ctx.sim_state ? ctx.sim_state->tick_count() : 0);
             }},
            {"Camera", [&ctx] { return camera(ctx.ui_registry); }}};
}

} // namespace osc
