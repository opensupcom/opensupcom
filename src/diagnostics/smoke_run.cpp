#include "diagnostics/smoke_run.hpp"

#include "boot_context.hpp"
#include "diagnostics/gates.hpp"
#include "lua/smoke_test.hpp"

#include <spdlog/spdlog.h>

namespace osc::diagnostics {

/// --smoke-test: everything unknown that scripts ask for is noted, in both states.
int run_smoke_test_harness(const osc::BootContext& ctx) {
    auto& sim_state = ctx.sim_state;
    auto& store = ctx.store;
    auto& ui_store = ctx.ui_store;
    auto& ui_lua_state = ctx.ui_lua_state;
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& ui_thread_manager = ctx.ui_thread_manager;

    osc::lua::SmokeTestHarness harness;

    harness.install_panic_handler(sim_lua_state->raw());
    harness.install_global_interceptor(sim_lua_state->raw());
    harness.install_all_method_interceptors(sim_lua_state->raw());

    harness.install_panic_handler(ui_lua_state.raw());
    harness.install_global_interceptor(ui_lua_state.raw());
    harness.install_all_method_interceptors(ui_lua_state.raw());

    spdlog::info("=== Smoke Test: Running 100 sim ticks ===");
    for (int i = 0; i < 100; i++) {
        sim_state->tick();
    }

    spdlog::info("=== Smoke Test: Running 100 UI frame dispatches ===");
    for (int i = 0; i < 100; i++) {
        ui_thread_manager.resume_all(static_cast<osc::u32>(i));
    }

    harness.print_report(false);

    // Every blueprint can still be found.
    if (!b5_blueprint_lookup_gate("after smoke test", store,
                                  sim_lua_state->raw(), ui_store,
                                  ui_lua_state.raw(), sim_state.get()))
        return 1;

    spdlog::info("=== Smoke Test Complete ===");
    return 0;  // fell off the end: main() carries on
}

} // namespace osc::diagnostics
