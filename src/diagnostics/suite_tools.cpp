#include "diagnostics/suite_tools.hpp"
#include "diagnostics/integration_tests.hpp"

#include "map/terrain.hpp"
#include "sim/entity.hpp"
#include "sim/sim_state.hpp"

#include <spdlog/spdlog.h>

#include <memory>
#include <utility>

namespace osc::test {

u32 spawn(lua_State* L, std::string_view blueprint, f32 x, f32 z) {
    return ask(L, script::suite_spawn, blueprint, x, z).id();
}

void clear_ground(sim::SimState& sim, f32 x, f32 z, f32 reach) {
    for (const u32 id : sim.entity_registry().collect_in_radius(x, z, reach))
        if (auto* e = sim.entity_registry().find(id); e && e->is_prop()) sim.queue_destroy(*e);
}

// A thread of the scripts that dies only leaves a warning and the game goes on, as in retail.
// This makes the test fail for it.
int check_thread_errors(sim::SimState& sim, const char* label) {
    size_t n = sim.thread_manager().error_count();
    if (n > 0) {
        spdlog::error("[FAIL] {}: {} forked sim thread(s) died with a Lua "
                      "error (see 'Forked-thread error' logs above)",
                      label, n);
    }
    sim.thread_manager().reset_error_count();
    return static_cast<int>(n);
}

void watch_everything(sim::SimState& sim, int army, const char* sense) {
    auto marker = std::make_unique<sim::Entity>();
    const f32 w = static_cast<f32>(sim.terrain()->map_width());
    const f32 h = static_cast<f32>(sim.terrain()->map_height());
    marker->set_position({w * 0.5f, 0.0f, h * 0.5f});
    marker->set_intel_army(army);
    marker->init_intel(sense, w + h);
    marker->enable_intel(sense);
    sim.entity_registry().register_entity(std::move(marker));
}

} // namespace osc::test
