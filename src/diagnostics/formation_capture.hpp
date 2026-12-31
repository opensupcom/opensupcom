#pragma once

#include "ui/world_view.hpp"

struct lua_State;
namespace osc::sim { class SimState; }
namespace osc::renderer { class Renderer; }
namespace osc::ui { class InputHandler; }

namespace osc::diagnostics {
// Only for --capture-formation, in a hidden window.
class FormationCapture {
public:
    FormationCapture(bool capturing, sim::SimState* sim, lua_State* sim_L,
                     renderer::Renderer& renderer, const std::string& blueprint,
                     float scale, float x, float z);
    void step(int frame, renderer::Renderer& renderer, lua_State* ui_L,
              ui::InputHandler& input);
private:
    sim::SimState* sim_ = nullptr;
    ui::WorldView view_;
    std::vector<u32> ids_;
    float scale_ = 2, x_ = 128, z_ = 128;
};
}
