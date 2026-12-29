#pragma once

#include "core/engine_stats.hpp"

#include <vector>

namespace osc {
struct BootContext;
namespace renderer { class Renderer; }

/// What the scripts find in __EngineStats, under the original's names and as it counts
/// them. What we have no number for is not there.
std::vector<EngineStatGroup> engine_stats(const BootContext& ctx,
                                          const renderer::Renderer& renderer);

} // namespace osc
