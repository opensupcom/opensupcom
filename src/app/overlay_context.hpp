#pragma once

#include "platform/system_facts.hpp"
#include "renderer/performance_overlay.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace osc {
struct BootContext;
class GameStateManager;
namespace lua { struct ScenarioMetadata; }
namespace renderer { class Renderer; }
namespace sim { class SimState; }

/// The map as the lobby shows it, how long the match lasts, and what is not as usual
/// about it. `map` is the map's name in the player's language.
std::vector<std::string> match_facts(const sim::SimState& sim, const GameStateManager& state,
                                     const lua::ScenarioMetadata& scenario, std::string_view map);
/// Who plays: how many, which AIs, how many units each may have; and the map's props.
std::vector<std::string> army_facts(const sim::SimState& sim);
std::vector<std::string> machine_facts(const platform::Machine& machine,
                                       std::string_view graphics_chip);
/// Empty when nothing holds the computer back.
std::vector<std::string> strain_facts(const platform::MachineState& state);

/// For the performance overlay: what is said of the match, while it rests, and all the rest. `about`: the
/// versions of the program and of the game, for the last line.
std::vector<std::vector<std::string>> match_lines(const BootContext& ctx);
renderer::PerformanceOverlay::Context overlay_context(const renderer::Renderer& renderer, const std::string& about);

} // namespace osc
