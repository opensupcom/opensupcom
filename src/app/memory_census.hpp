#pragma once
/// What the process holds, as one line in the log:
///   [memory] while playing: tick=6000 units=412 ... gpu_mb=611 process_mb=1890
/// Written every ten minutes of a match and around the end of one, so that the log of a long
/// evening says what grew. `tools/memory_run.py` compares the lines of several matches.

#include <string_view>

namespace osc {

struct BootContext;
namespace renderer {
class Renderer;
}

/// `renderer` may be null (headless).
void log_memory(const BootContext& ctx, renderer::Renderer* renderer,
                std::string_view when);

/// Call it after the ticks of a frame. OSC_MEMORY_TICKS sets another distance
/// between two lines than 6000 ticks.
void log_memory_while_playing(const BootContext& ctx, renderer::Renderer* renderer);

} // namespace osc
