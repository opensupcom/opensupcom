#pragma once

#include "core/types.hpp"

namespace osc { struct BootContext; }
namespace osc::cli { class CommandLine; }

namespace osc::diagnostics {

/// What the options --capture-unit, --capture-build, --capture-fell-trees and --capture-beam-duel put in
/// front of the camera, before the scene is built.
void prepare_capture(const BootContext& ctx, const cli::CommandLine& args);

/// --capture-quit-dialog, --capture-lobby and --capture-lobby-launch, whose launch button is clicked at
/// frame 120 by the frame loop.
void open_capture_dialog(const BootContext& ctx, const cli::CommandLine& args);

/// --capture-map-paint: FAF's own shapes on the map, which are drawn by OnRenderWorld.
class CaptureMapPaint {
public:
    CaptureMapPaint(const BootContext& ctx, const cli::CommandLine& args);
    void stage();

private:
    const BootContext& ctx_;
    f32 x_, y_ = 0.35f, z_; ///< a little above the ground
    bool staged_;
};

} // namespace osc::diagnostics
