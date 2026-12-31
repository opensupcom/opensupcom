#include "diagnostics/formation_capture.hpp"
#include "renderer/renderer.hpp"
#include "renderer/input_handler.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit_command.hpp"
#include <spdlog/spdlog.h>
#include <string>
extern "C" {
#include <lua.h>
}

namespace osc::diagnostics {
FormationCapture::FormationCapture(bool capturing, sim::SimState* sim, lua_State* L,
                                  renderer::Renderer& renderer, const std::string& bp,
                                  float scale, float x, float z) {
    if (!capturing || !sim || !L) return;
    if (bp.empty()) return;
    scale_ = scale;
    if (scale_ != 1 && scale_ != 2) {
        spdlog::error("[formation-capture] scale must be 1 or 2; fixture disabled");
        return;
    }
    x_ = x;
    z_ = z;
    sim_ = sim;
    for (int i = 0; i < 8; ++i) {
        const float x = x_ + (i % 4 - 1.5f) * 8;
        const float z = z_ - 25 - (i / 4) * 10;
        const int top = lua_gettop(L);
        lua_getglobal(L, "CreateUnit");
        lua_pushstring(L, bp.c_str());
        lua_pushnumber(L, 1);
        lua_pushnumber(L, x);
        lua_pushnumber(L, sim_->surface_height(x, z));
        lua_pushnumber(L, z);
        if (lua_pcall(L, 5, 1, 0) == 0 && lua_istable(L, -1)) {
            lua_pushstring(L, "_c_object");
            lua_rawget(L, -2);
            auto* e = static_cast<sim::Entity*>(lua_touserdata(L, -1));
            if (e) ids_.push_back(e->entity_id());
        }
        lua_settop(L, top);
    }
    renderer.look_again();
    view_.register_camera("WorldCamera", &renderer.camera());
    view_.set_terrain(sim_->terrain());
    spdlog::info("[formation-capture] spawned {}/8 {} scale={}", ids_.size(), bp, scale_);
}

void FormationCapture::step(int frame, renderer::Renderer& renderer,
                            lua_State* L, renderer::InputHandler& input) {
    if (!sim_ || ids_.empty() ||
        (frame != 20 && frame != 60 && frame != 120 && frame != 180)) return;
    view_.set_viewport(static_cast<u32>(renderer.width() / scale_),
                       static_cast<u32>(renderer.height() / scale_));
    if (frame == 20) input.set_selected(std::set<u32>(ids_.begin(), ids_.end()));
    ui::UIEvent event{};
    event.key_code = 1;
    event.type = frame == 20 ? ui::UIEventType::BUTTON_PRESS :
        frame == 180 ? ui::UIEventType::BUTTON_RELEASE : ui::UIEventType::MOUSE_MOTION;
    const float x = x_ + (frame == 60 ? 20.f : 0.f);
    const float z = z_ + (frame >= 120 ? 20.f : 0.f);
    float sx, sy;
    if (!view_.project(x, sim_->surface_height(x, z), z, sx, sy)) return;
    event.mouse_x = sx; event.mouse_y = sy;
    const auto before = sim_->compute_sync_digest().aggregate();
    renderer.ui_dispatch().handle_world_view_click(L, &view_, event);
    const auto& drag = renderer.ui_dispatch().formation_drag();
    spdlog::info("[formation-capture] frame={} active={} slots={} heading={} digest={:016x}->{:016x}",
        frame, drag.active(), drag.locations().size(), drag.command().formation_heading,
        before, sim_->compute_sync_digest().aggregate());
}
}
