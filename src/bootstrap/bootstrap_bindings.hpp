#pragma once

#include <string>

#include "bootstrap/bootstrap_api.hpp"
#include "bootstrap/shell_model.hpp"
#include "bootstrap/shell_raster.hpp"

struct lua_State;

// The functions that the Lua of the setup screen has, one for each method of BootstrapHost and
// no others. It must not call register_ui_bindings, which would make a root frame that gets in
// the way of the game's. The folder dialog is asked by C++, because it gives its answer only
// once.

namespace osc::bootstrap {

// Kept in the Lua registry and not in a static, because there may be two screens at once in a
// test.
struct BindingContext {
    BootstrapHost* host = nullptr;

    // For measuring text. The screen's own.
    const BootstrapResources* resources = nullptr;

    // Where Bootstrap.SubmitFrame writes. The screen's own.
    ShellFrame* submitted = nullptr;
    bool frame_submitted = false;

    // Set by what the host has answered, not by what the Lua says.
    bool dialog_open = false;
    bool left = false; // by Quit or by Back
};

// `ctx` has to live longer than the state.
void install_bootstrap_bindings(lua_State* L, BindingContext* ctx);

// Before the state is closed, so that whatever is still called raises an error instead of using
// a host that is gone.
void detach_bootstrap_bindings(lua_State* L);

// For a test, which checks that it is gone afterwards.
extern const char* const kBootstrapContextKey;

}  // namespace osc::bootstrap
