#pragma once

namespace osc::bootstrap {

// Where the start of the program is. Not having found the game is one of these states and no
// error.
enum class BootState {
    // Reading the command line, the environment, config.json and the usual places. No window
    // yet.
    Resolving,

    // The game has not been found, or is no longer where it was, and the setup screen is shown.
    // Never without a window: such a run ends with a message.
    Configuring,

    // Found and saved. The setup screen is about to go.
    Validated,

    // The ordinary start of the game.
    NormalBoot,
};

const char* boot_state_name(BootState state);

}  // namespace osc::bootstrap
