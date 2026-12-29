#include "diagnostics/capture_fixtures.hpp"

#include "boot_context.hpp"
#include "config/command_line.hpp"
#include "map/terrain.hpp"
#include "scripts/diagnostics.hpp"
#include "sim/entity_registry.hpp"
#include "sim/sim_state.hpp"

#include <cmath>
#include <spdlog/spdlog.h>
#include <string>
#include <utility>

extern "C" {
#include <lua.h>
}

namespace osc::diagnostics {
namespace {

/// Where the camera will look.
f32 camera_x(const cli::CommandLine& args) { return static_cast<f32>(args.number("--camera-x", 512.0)); }
f32 camera_z(const cli::CommandLine& args) { return static_cast<f32>(args.number("--camera-z", 512.0)); }

/// --capture-unit: a unit for a picture. The commanders are no good for that, because
/// they only appear after some seconds, with effects.
void create_subject(const BootContext& ctx, const cli::CommandLine& args) {
    auto& sim_state = ctx.sim_state;
    auto& sim_lua_state = ctx.sim_lua_state;
    const std::string capture_unit =
        args.text("--capture-unit");
    const long capture_unit_kill_frame = args.integer("--capture-unit-kill-frame", -1);
    const bool capturing = args.has("--capture-frames");
    if (sim_state && capturing && !capture_unit.empty()) {
        const osc::f32 x = static_cast<osc::f32>(args.number("--camera-x", 512.0));
        const osc::f32 z = static_cast<osc::f32>(args.number("--camera-z", 512.0));
        const osc::f32 y = sim_state->terrain()
            ? sim_state->terrain()->get_terrain_height(x, z)
            : 0.0f;
        lua_State* L = sim_lua_state->raw();
        lua_getglobal(L, "CreateUnit");
        if (lua_isfunction(L, -1)) {
            lua_pushstring(L, capture_unit.c_str());
            lua_pushnumber(L, 1); // focused ARMY_1, retail 1-based API
            lua_pushnumber(L, x);
            lua_pushnumber(L, y);
            lua_pushnumber(L, z);
            if (lua_pcall(L, 5, 1, 0) == 0) {
                spdlog::info("[capture] spawned subject '{}' at "
                             "({:.1f}, {:.1f}, {:.1f})",
                             capture_unit, x, y, z);

                if (capture_unit_kill_frame >= 0) {
                    // For later frames.
                    lua_pushvalue(L, -1);
                    lua_setglobal(L, "__osc_capture_subject");
                    spdlog::info("[capture] subject will be Kill()ed at "
                                 "frame {}", capture_unit_kill_frame);
                }

                // Without its shield, to compare the two.
                if (args.has("--capture-unit-disable-shield")) {
                    const int subject = lua_gettop(L);
                    lua_pushstring(L, "DisableShield");
                    lua_gettable(L, subject);
                    if (lua_isfunction(L, -1)) {
                        lua_pushvalue(L, subject);
                        if (lua_pcall(L, 1, 0, 0) == 0) {
                            spdlog::info(
                                "[capture] disabled subject shield");
                        } else {
                            spdlog::warn(
                                "[capture] DisableShield failed: {}",
                                lua_tostring(L, -1)
                                    ? lua_tostring(L, -1)
                                    : "unknown error");
                            lua_pop(L, 1);
                        }
                    } else {
                        lua_pop(L, 1);
                        spdlog::warn(
                            "[capture] '{}' has no DisableShield method",
                            capture_unit);
                    }
                }

                // And on the move, by the scripts' IssueMove.
                const osc::f32 move_x = static_cast<osc::f32>(args.number("--capture-unit-move-x", NAN));
                const osc::f32 move_z = static_cast<osc::f32>(args.number("--capture-unit-move-z", NAN));
                if (!std::isnan(move_x) || !std::isnan(move_z)) {
                    const osc::f32 target_x =
                        std::isnan(move_x) ? x : move_x;
                    const osc::f32 target_z =
                        std::isnan(move_z) ? z : move_z;
                    const osc::f32 target_y = sim_state->terrain()
                        ? sim_state->terrain()->get_surface_height(
                              target_x, target_z)
                        : y;
                    const int subject = lua_gettop(L);
                    lua_getglobal(L, "IssueMove");
                    if (lua_isfunction(L, -1)) {
                        lua_newtable(L);
                        lua_pushvalue(L, subject);
                        lua_rawseti(L, -2, 1);
                        lua_newtable(L);
                        lua_pushnumber(L, target_x);
                        lua_rawseti(L, -2, 1);
                        lua_pushnumber(L, target_y);
                        lua_rawseti(L, -2, 2);
                        lua_pushnumber(L, target_z);
                        lua_rawseti(L, -2, 3);
                        if (lua_pcall(L, 2, 0, 0) == 0) {
                            spdlog::info(
                                "[capture] moving subject to "
                                "({:.1f}, {:.1f}, {:.1f})",
                                target_x, target_y, target_z);
                        } else {
                            spdlog::warn(
                                "[capture] IssueMove failed: {}",
                                lua_tostring(L, -1)
                                    ? lua_tostring(L, -1)
                                    : "unknown error");
                            lua_pop(L, 1);
                        }
                    } else {
                        lua_pop(L, 1);
                        spdlog::warn(
                            "[capture] IssueMove unavailable for '{}'",
                            capture_unit);
                    }
                }
                lua_pop(L, 1);
            } else {
                spdlog::warn("[capture] failed to spawn subject '{}': {}",
                             capture_unit,
                             lua_tostring(L, -1) ? lua_tostring(L, -1)
                                                 : "unknown error");
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1);
            spdlog::warn("[capture] CreateUnit unavailable for subject '{}'",
                         capture_unit);
        }
    } else if (!capture_unit.empty() && !capturing) {
        spdlog::warn("[capture] --capture-unit requires --capture-frames; "
                     "subject '{}' was not spawned",
                     capture_unit);
    }
}

/// --capture-build: a building that an engineer builds during the pictures. One that is only created would
/// have no tarmac, and the ground under it would be level from the start.
void build_something(const BootContext& ctx, const cli::CommandLine& args) {
    const std::string blueprint = args.text("--capture-build");
    if (!ctx.sim_state || blueprint.empty()) return;
    if (!args.has("--capture-frames")) {
        spdlog::warn("[capture] --capture-build requires --capture-frames");
        return;
    }
    lua_State* L = ctx.sim_lua_state->raw();
    const f32 x = camera_x(args), z = camera_z(args);
    std::string answer = "raised";
    if (!scripts::call(L, scripts::diagnostics::capture_build, 1, blueprint, x, z)) {
        answer = lua_tostring(L, -1);
        lua_pop(L, 1);
    }
    spdlog::info("[capture] --capture-build '{}' at ({:.1f}, {:.1f}) -> {}", blueprint, x, z, answer);
}

/// --capture-fell-trees: damage of the kind 'Force' around the camera, so that the
/// scripts fell the trees.
void fell_trees(const BootContext& ctx, const cli::CommandLine& args) {
    const bool capturing = args.has("--capture-frames");
    auto& sim_state = ctx.sim_state;
    auto& sim_lua_state = ctx.sim_lua_state;
    if (sim_state && capturing && args.has("--capture-fell-trees")) {
        const osc::f32 radius =
            static_cast<osc::f32>(args.number("--capture-fell-trees", 0.0));
        const osc::f32 x = static_cast<osc::f32>(args.number("--camera-x", 512.0));
        const osc::f32 z = static_cast<osc::f32>(args.number("--camera-z", 512.0));
        const osc::f32 y = sim_state->terrain()
            ? sim_state->terrain()->get_terrain_height(x, z)
            : 0.0f;
        lua_State* L = sim_lua_state->raw();
        lua_getglobal(L, "DamageArea");
        if (lua_isfunction(L, -1) && radius > 0.0f) {
            lua_pushnil(L);                       // instigator
            lua_newtable(L);                      // position
            lua_pushnumber(L, x); lua_rawseti(L, -2, 1);
            lua_pushnumber(L, y); lua_rawseti(L, -2, 2);
            lua_pushnumber(L, z); lua_rawseti(L, -2, 3);
            lua_pushnumber(L, radius);            // radius
            lua_pushnumber(L, 1);                 // amount
            lua_pushstring(L, "Force");           // damage type
            lua_pushboolean(L, 1);                // damage friendly
            if (lua_pcall(L, 6, 0, 0) == 0) {
                // How many, and where one is.
                osc::u32 felled = 0;
                osc::f32 fx = 0, fy = 0, fz = 0;
                for (osc::u32 eid :
                     sim_state->entity_registry().ordered_ids()) {
                    const auto* e =
                        sim_state->entity_registry().find(eid);
                    if (!e || !e->is_prop()) continue;
                    if (e->mesh_override().empty()) continue;
                    if (felled == 0) {
                        fx = e->position().x;
                        fy = e->position().y;
                        fz = e->position().z;
                    }
                    felled++;
                }
                spdlog::info("[capture] DamageArea('Force') within {:.0f} "
                             "of ({:.1f}, {:.1f}, {:.1f}): {} prop(s) now "
                             "draw a wrecked mesh, first at "
                             "({:.1f}, {:.1f}, {:.1f})",
                             radius, x, y, z, felled, fx, fy, fz);
                if (felled == 0)
                    spdlog::warn("[capture] --capture-fell-trees felled "
                                 "NOTHING — no tree in range, so the "
                                 "capture shows no felled tree");
            } else {
                spdlog::warn("[capture] DamageArea failed: {}",
                             lua_tostring(L, -1) ? lua_tostring(L, -1)
                                                 : "unknown error");
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1);
            spdlog::warn("[capture] --capture-fell-trees needs DamageArea "
                         "and a positive radius (got {})", radius);
        }
    }
}

/// --capture-beam-duel: a unit that fires a beam, since otherwise there is none to be seen.
void begin_beam_duel(const BootContext& ctx, const cli::CommandLine& args) {
    if (!ctx.sim_state || !args.has("--capture-frames") || !args.has("--capture-beam-duel")) return;
    lua_State* L = ctx.sim_lua_state->raw();
    if (auto error = scripts::call(L, scripts::diagnostics::capture_beam_duel, 1, camera_x(args), camera_z(args))) {
        spdlog::warn("[capture] --capture-beam-duel setup failed: {}", *error);
        return;
    }
    const std::string answer = lua_tostring(L, -1);
    lua_pop(L, 1);
    if (answer == "none")
        spdlog::warn("[capture] --capture-beam-duel found no beam weapon or no unarmed structure in this corpus — "
                     "the capture shows no beam");
    else spdlog::info("[capture] beam duel: {}", answer);
}

} // namespace

void prepare_capture(const BootContext& ctx, const cli::CommandLine& args) {
    create_subject(ctx, args);
    build_something(ctx, args);
    fell_trees(ctx, args);
    begin_beam_duel(ctx, args);
}

void open_capture_dialog(const BootContext& ctx, const cli::CommandLine& args) {
    if (!args.has("--capture-frames")) return;
    const auto open = [&](const scripts::EmbeddedScript& script, const char* what, const char* done) {
        if (auto error = scripts::run(ctx.ui_lua_state.raw(), script))
            spdlog::error("[capture] {} fixture raised: {}", what, *error);
        else spdlog::info("[capture] {}", done);
    };
    if (args.has("--capture-quit-dialog"))
        open(scripts::diagnostics::capture_quit_dialog, "quit-dialog", "opened shipped QuickDialog");
    if (args.has("--capture-lobby"))
        open(scripts::diagnostics::capture_open_lobby, "lobby", "started shipped skirmish-lobby chain");
    if (args.has("--capture-lobby-launch"))
        open(scripts::diagnostics::capture_open_lobby, "lobby-launch",
             "started shipped skirmish-lobby chain with launch click");
}

CaptureMapPaint::CaptureMapPaint(const BootContext& ctx, const cli::CommandLine& args)
    : ctx_(ctx), x_(camera_x(args)), z_(camera_z(args)),
      staged_(!ctx.sim_state || !args.has("--capture-frames") || !args.has("--capture-map-paint")) {
    if (ctx.sim_state && ctx.sim_state->terrain()) y_ += ctx.sim_state->terrain()->get_terrain_height(x_, z_);
}

void CaptureMapPaint::stage() {
    if (std::exchange(staged_, true)) return;
    if (auto error = scripts::call(ctx_.ui_lua_state.raw(), scripts::diagnostics::capture_map_paint, 0, x_, y_, z_))
        spdlog::error("[capture] map-paint fixture raised: {}", *error);
    else
        spdlog::info("[capture] shipped map-paint shapes staged at ({:.1f}, {:.1f}, {:.1f})", x_, y_, z_);
}

} // namespace osc::diagnostics
