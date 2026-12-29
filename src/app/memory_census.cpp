#include "app/memory_census.hpp"

#include "boot_context.hpp"
#include "platform/system_facts.hpp"
#include "renderer/renderer.hpp"
#include "sim/ieffect.hpp"

#include <spdlog/spdlog.h>

#include <cstdlib>

extern "C" {
#include <lua.h>
}

namespace osc {
namespace {

/// Entries of the registry: whatever C++ holds of a state's tables.
size_t registry_entries(lua_State* L) {
    size_t count = 0;
    for (lua_pushnil(L); lua_next(L, LUA_REGISTRYINDEX) != 0; lua_pop(L, 1)) ++count;
    return count;
}

} // namespace

void log_memory(const BootContext& ctx, renderer::Renderer* renderer,
                std::string_view when) {
    std::string line;
    const auto add = [&line](std::string_view name, auto value) {
        line += fmt::format(" {}={}", name, value);
    };
    if (auto* sim = ctx.sim_state.get()) {
        size_t units = 0, projectiles = 0, props = 0, shields = 0, others = 0;
        const auto& registry = sim->entity_registry();
        for (const u32 id : registry.ordered_ids()) {
            const auto* entity = registry.find(id);
            if (!entity) continue;
            ++(entity->is_unit()         ? units
               : entity->is_projectile() ? projectiles
               : entity->is_prop()       ? props
               : entity->is_shield()     ? shields
                                         : others);
        }
        add("tick", sim->tick_count());
        add("units", units);
        add("projectiles", projectiles);
        add("props", props);
        add("shields", shields);
        add("others", others);
        add("effects", sim->effect_registry().count());
        add("sim_threads", sim->thread_manager().active_count());
        add("bad_positions", registry.bad_positions());
    }
    if (ctx.sim_lua_state) {
        lua_State* L = ctx.sim_lua_state->raw();
        add("sim_lua_kb", lua_getgccount(L));
        add("sim_refs", registry_entries(L));
    }
    lua_State* ui = ctx.ui_lua_state.raw();
    add("ui_lua_kb", lua_getgccount(ui));
    add("ui_refs", registry_entries(ui));
    add("ui_threads", ctx.ui_thread_manager.active_count());
    add("controls", ctx.ui_registry.count());
    if (renderer) {
        const auto gpu = renderer->gpu_memory();
        add("textures", renderer->texture_cache().texture_count());
        add("descriptor_pools", renderer->texture_cache().descriptor_pool_count());
        add("gpu_allocations", gpu.allocations);
        add("gpu_mb", gpu.bytes >> 20);
    }
    add("process_mb", platform::process_megabytes());
    spdlog::info("[memory] {}:{}", when, line);
}

void log_memory_while_playing(const BootContext& ctx, renderer::Renderer* renderer) {
    static const u32 distance = [] {
        const char* text = std::getenv("OSC_MEMORY_TICKS");
        const long ticks = text ? std::strtol(text, nullptr, 10) : 0;
        return ticks > 0 ? static_cast<u32>(ticks) : 6000u;
    }();
    static u32 last = 0;
    if (!ctx.sim_state) return;
    const u32 now = ctx.sim_state->tick_count();
    if (now < last) last = 0; // another match
    if (now - last < distance) return;
    last = now;
    log_memory(ctx, renderer, "while playing");
}

} // namespace osc
