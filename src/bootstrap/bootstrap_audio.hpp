#pragma once

#include <memory>
#include <string>

#include "bootstrap/bootstrap_resources.hpp"
#include "bootstrap/setup_shell.hpp"

// The music of the setup screen. Silence is no error: no music in the bundle, no sound device
// or no window. It ends before the screen does. The file is found by the manifest, so the check
// of licences sees it.

namespace osc::bootstrap {

// Null if there is no music, which means silence.
std::unique_ptr<FallbackAudio> make_bootstrap_audio(
    const BootstrapResources& resources, float gain = 0.5f,
    bool headless = false);

}  // namespace osc::bootstrap
