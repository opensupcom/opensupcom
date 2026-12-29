#pragma once

#include "core/types.hpp"
#include "sim/entity.hpp" // Vector3

#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace osc::sim {
class SimState;
}

namespace osc::renderer {

class Camera;
class Renderer;

/// What the player has selected, and in which of the numbered sets each unit is. The keys for
/// these sets come through the game's key map and selection.lua, and clicks into the world
/// through the WorldView (UIDispatch::handle_world_view_click).
class InputHandler {
public:
    /// Whose eyes the interface sees with and whose units it commands (0-based), or -1 for an
    /// observer: the sim's focus army, which prune_hidden_selection keeps up with.
    void set_player_army(i32 army) { player_army_ = army; }
    i32 player_army() const { return player_army_; }

    /// Once a frame, after poll_events.
    void update(Renderer& renderer, sim::SimState& sim, f64 dt);

    /// Follows the focus army, which a script changes after a defeat and in a replay, and drops
    /// what this player can no longer see. Buildings that were seen once stay selected.
    void prune_hidden_selection(const sim::SimState& sim);

    /// In the order of their ids, always: scripts get a list of them, orders go to a list of
    /// them, and the first one stands for all in the build panel.
    const std::set<u32>& selected() const { return selected_; }

    /// Those of them that the player commands. Others may be selected to look at them and are
    /// never given an order.
    std::vector<u32> commanded(const sim::SimState& sim) const;

    /// Another selection, from a script or from the mouse.
    void set_selected(const std::set<u32>& sel) { selected_ = sel; }

    /// Has one of the selected asked for a refresh (Entity::request_ui_refresh)? Then the
    /// scripts hear of the same selection again. Asking takes it back. What one that was not
    /// selected the last time has asked for since the match began is passed over: the scripts
    /// have just heard of it. What they are to hear of as new leaves `announced`, the selection
    /// they were told last.
    bool take_selection_refresh(sim::SimState& sim, std::set<u32>& announced);

    // -- In which sets a unit is --
    // selection.lua says it for each unit, and FAF's asks for it again. Only the interface
    // knows it, as in retail, and never the simulation.
    void selection_set_add(u32 entity_id, const std::string& name) {
        selection_set_membership_[entity_id].insert(name);
    }
    void selection_set_remove(u32 entity_id, const std::string& name) {
        auto it = selection_set_membership_.find(entity_id);
        if (it == selection_set_membership_.end()) return;
        it->second.erase(name);
        if (it->second.empty()) selection_set_membership_.erase(it);
    }
    /// In order. FAF goes through the values.
    std::vector<std::string> selection_sets_of(u32 entity_id) const {
        auto it = selection_set_membership_.find(entity_id);
        if (it == selection_set_membership_.end()) return {};
        return {it->second.begin(), it->second.end()};
    }

private:
    i32 player_army_ = 0;
    std::set<u32> selected_;
    std::set<u32> watched_; ///< selected when a refresh was last asked for

    // The right button, for one order a click.
    bool rmb_was_pressed_ = false;

    std::unordered_map<u32, std::set<std::string>> selection_set_membership_;
};

} // namespace osc::renderer
