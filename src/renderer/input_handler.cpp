#include "renderer/input_handler.hpp"
#include "renderer/renderer.hpp"

#include "sim/sim_state.hpp"

#include <GLFW/glfw3.h>

namespace osc::renderer {

void InputHandler::update(Renderer& renderer, sim::SimState& sim,
                          f64 /*dt*/) {
    // The number keys are not here: the game's key map and selection.lua have them.

    bool rmb = renderer.is_mouse_pressed(GLFW_MOUSE_BUTTON_RIGHT);

    prune_hidden_selection(sim);
    renderer.set_player_army(player_army_);

    rmb_was_pressed_ = rmb;
}

std::vector<u32> InputHandler::commanded(const sim::SimState& sim) const {
    std::vector<u32> out;
    for (u32 id : selected_) {
        const auto* e = sim.entity_registry().find(id);
        if (e && e->is_unit() && !e->destroyed() && player_army_ >= 0 && e->army() == player_army_)
            out.push_back(id);
    }
    return out;
}

void InputHandler::prune_hidden_selection(const sim::SimState& sim) {
    player_army_ = sim.focus_army();
    for (auto it = selected_.begin(); it != selected_.end();) {
        if (!sim.selectable_by_id(*it, player_army_)) {
            it = selected_.erase(it);
        } else {
            ++it;
        }
    }
}

bool InputHandler::take_selection_refresh(sim::SimState& sim, std::set<u32>& announced) {
    bool asked = false;
    for (u32 id : selected_) {
        auto* e = sim.entity_registry().find(id);
        const auto refresh = e ? e->take_ui_refresh() : sim::Entity::UiRefresh::None;
        if (refresh == sim::Entity::UiRefresh::None || !watched_.contains(id)) continue;
        asked = true;
        if (refresh == sim::Entity::UiRefresh::AsNew) announced.erase(id);
    }
    watched_ = selected_;
    return asked;
}

} // namespace osc::renderer
