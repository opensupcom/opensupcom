/// Orders by the mouse, and what comes of them: `--build-click-test`, `--assist-test`,
/// `--linebuild-test`.

#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"
#include "diagnostics/main_helpers.hpp"

#include "app/match_start.hpp"
#include "boot_context.hpp"
#include "core/game_profile.hpp"
#include "core/game_state.hpp"
#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_callbacks.hpp"
#include "map/terrain.hpp"
#include "renderer/input_handler.hpp"
#include "sim/sim_callback_queue.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"
#include "ui/command_mode.hpp"
#include "ui/ui_control.hpp"
#include "ui/ui_dispatch.hpp"
#include "ui/wld_ui_provider.hpp"
#include "ui/world_view.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace osc::diagnostics {

/// A click on a factory's build button starts production. By itself and not in
/// --reload-select-test, whose later parts depend on how many ticks have gone.
int run_build_click_test(const osc::BootContext& ctx) {
    auto& ui_lua_state = ctx.ui_lua_state;
    auto& ui_registry = ctx.ui_registry;
    auto& wld_provider = ctx.wld_provider;
    auto& ui_thread_manager = ctx.ui_thread_manager;
    auto& ui_frame_count = ctx.ui_frame_count;
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    auto& map_path = ctx.map_path;

    if (!map_path.empty()) {
        spdlog::error("--build-click-test runs from the no-map front-end "
                      "boot; omit --map");
        return 1;
    }
    spdlog::info("=== Build Click Test ===");

    // Begins as --reload-select-test does: a new match from the lobby on SCMP_039, with the
    // shipped interface.
    osc::renderer::InputHandler input_handler;
    input_handler.set_player_army(0);
    {
        lua_State* uL = ui_lua_state.raw();
        lua_pushstring(uL, "__osc_input_handler");
        lua_pushlightuserdata(uL, &input_handler);
        lua_rawset(uL, LUA_REGISTRYINDEX);
        lua_State* sL = sim_lua_state->raw();
        lua_pushstring(sL, "__osc_input_handler");
        lua_pushlightuserdata(sL, &input_handler);
        lua_rawset(sL, LUA_REGISTRYINDEX);
    }
    const bool reload_ok = started(osc::launch_match(
        ctx, "/maps/SCMP_039/SCMP_039_scenario.lua", {.input = &input_handler}));
    if (!reload_ok) {
        spdlog::error("[FAIL] reload sequence failed");
        return 1;
    }
    wld_provider.create_game_interface(ui_lua_state.raw(), false);
    pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                 ui_registry, 480, ui_frame_count);
    {
        // The interface comes in by frames and by the clock.
        auto ui_revealed = [&ui_lua_state]() {
            lua_State* uL = ui_lua_state.raw();
            int top = lua_gettop(uL);
            bool revealed = false;
            lua_pushstring(uL, "__modules");
            lua_rawget(uL, LUA_GLOBALSINDEX);
            if (lua_istable(uL, -1)) {
                lua_pushstring(uL, "/lua/ui/game/gamemain.lua");
                lua_rawget(uL, -2);
                if (lua_istable(uL, -1)) {
                    lua_pushstring(uL, "gameUIHidden");
                    lua_rawget(uL, -2);
                    revealed = lua_isboolean(uL, -1) && !lua_toboolean(uL, -1);
                }
            }
            lua_settop(uL, top);
            return revealed;
        };
        auto load_complete = [&]() {
            return ui_revealed() && ui_registry.input_capture_top() == nullptr;
        };
        pump_ui_frames_realtime(ui_lua_state, ui_thread_manager, ui_registry,
                                10.0, ui_frame_count, load_complete);
        if (!load_complete()) {
            spdlog::error("[FAIL] build click: UI never revealed (fade, "
                          "InitialAnimations or UnlockInput stuck)");
            return 1;
        }
    }
    if (!sim_state || !sim_lua_state) {
        spdlog::error("[FAIL] build click: no sim after reload (precondition)");
        return 1;
    }
    lua_State* uL = ui_lua_state.raw();
    lua_State* sL = sim_lua_state->raw();

    // Where the click puts its order.
    osc::sim::SimCallbackQueue click_queue;
    lua_pushstring(uL, "__osc_sim_callback_queue");
    lua_pushlightuserdata(uL, &click_queue);
    lua_rawset(uL, LUA_REGISTRYINDEX);

    // A UEF T3 air factory. The commander stands within (0,0,120,120) on this map.
    auto mk = sim_lua_state->do_string(R"(
        local fac = CreateUnit('ueb0302', GetFocusArmy(),
                               40, GetSurfaceHeight(40, 140), 140, 0, 0, 0)
        if not fac then return 0 end
        return fac:GetEntityId()
    )");
    const osc::u32 fac_id = (mk && lua_isnumber(sL, -1))
        ? static_cast<osc::u32>(lua_tonumber(sL, -1)) : 0;
    if (mk) lua_pop(sL, 1);
    if (fac_id == 0) {
        spdlog::error("[FAIL] build click: could not create ueb0302 ({})",
                      mk ? "CreateUnit returned nil" : mk.error().message);
        return 1;
    }

    // By the interface's own way, which fills the panel.
    input_handler.set_selected({fac_id});
    if (osc::core::push_gamemain_or_global(uL, "OnSelectionChanged")) {
        lua_newtable(uL);                          // old = {}
        osc::lua::push_selected_units_for_ui(uL);  // new (the factory)
        lua_pushvalue(uL, -1);                     // added = new
        lua_newtable(uL);                          // removed = {}
        if (lua_pcall(uL, 4, 0, 0) != 0) {
            spdlog::error("[FAIL] build click: OnSelectionChanged(factory) "
                          "errored: {}", lua_tostring(uL, -1));
            lua_pop(uL, 1);
            return 1;
        }
    } else {
        spdlog::error("[FAIL] build click: OnSelectionChanged not resolvable");
        lua_pop(uL, 1);
        return 1;
    }
    pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                 ui_registry, 10, ui_frame_count);

    // The gunship's button. The number of buttons is logged.
    const Answer find = ask(uL, script::gate_find_build_button, "uea0305");
    if (!find) {
        spdlog::error("[FAIL] build click: panel probe errored: {}",
                      find.error);
        return 1;
    }
    const bool btn_found = find.yes();
    const int n_item = find.whole(1);
    const std::string offered = find.text(2);
    if (!btn_found || n_item == 0) {
        spdlog::error("[FAIL] build click: the build panel offered {} item "
                      "buttons ({}){} — the click has no target, and an "
                      "EMPTY panel would prove nothing",
                      n_item, offered,
                      n_item == 0 ? "" : " but no uea0305");
        return 1;
    }
    const double cx = find.number(3), cy = find.number(4);
    spdlog::info("[PASS] build click: build panel offers {} buildable item(s)"
                 " ({}) incl. uea0305 at ({:.0f},{:.0f})",
                 n_item, offered, cx, cy);

    // First with an error in the button's OnRolloverEvent: button.lua notes the mouse only
    // after that, so the same click must order nothing. Then without it.
    const Answer inject = ask(uL, script::gate_break_rollover);
    if (!inject) {
        spdlog::error("[FAIL] build click mechanism: could not inject the rollover "
                      "raise: {}", inject.error);
        return 1;
    }
    {
        osc::ui::UIDispatch dispatch;
        dispatch.on_cursor_pos(cx, cy);
        dispatch.dispatch_events(uL, ui_registry);
        dispatch.on_mouse_button(0, 1, 0);
        dispatch.dispatch_events(uL, ui_registry);
        dispatch.on_mouse_button(0, 0, 0);
        dispatch.dispatch_events(uL, ui_registry);
    }
    if (!click_queue.empty()) {
        spdlog::error("[FAIL] build click mechanism: a click WITH a raising "
                      "rollover still issued a command — the mMouseOver "
                      "ordering no longer disarms the click");
        return 1;
    }
    // The mouse has to come in again afterwards.
    {
        osc::ui::UIDispatch park;
        park.on_cursor_pos(50, 50);
        park.dispatch_events(uL, ui_registry);
    }
    auto restore = ui_lua_state.do_string(R"(
        local cons = import('/lua/ui/game/construction.lua')
        for i, b in cons.controls.choices.Items do
            if b.Data and b.Data.id == 'uea0305' then
                b.OnRolloverEvent = rawget(_G, '__bc_real_rollover')
            end
        end
        rawset(_G, '__bc_real_rollover', nil)
        return true
    )");
    if (!restore) {
        spdlog::error("[FAIL] build click mechanism: could not restore the "
                      "rollover handler: {}", restore.error().message);
        return 1;
    }
    spdlog::info("[PASS] build click mechanism: an injected rollover raise disarms "
                 "the click");

    // FAF calls RefreshUI() after such a click and vanilla does not. A wrapper counts it, so
    // neither can pass without the click.
    const Answer refresh_wrap = ask(uL, script::gate_count_refreshes);
    if (!refresh_wrap) {
        spdlog::error("[FAIL] refresh mechanism: could not wrap RefreshUI: {}",
                      refresh_wrap.error);
        return 1;
    }

    // In, down and up, as a mouse does it.
    {
        osc::ui::UIDispatch dispatch;
        dispatch.on_cursor_pos(cx, cy);
        dispatch.dispatch_events(uL, ui_registry);
        dispatch.on_mouse_button(0, 1, 0); // left press
        dispatch.dispatch_events(uL, ui_registry);
        dispatch.on_mouse_button(0, 0, 0); // left release
        dispatch.dispatch_events(uL, ui_registry);
    }

    // Before the orders are handed on, so that only the click can have done it.
    lua_pushstring(uL, "__bc_refresh_missing");
    lua_rawget(uL, LUA_GLOBALSINDEX);
    const bool refresh_missing = lua_toboolean(uL, -1) != 0;
    lua_pop(uL, 1);
    lua_pushstring(uL, "__bc_refresh_calls");
    lua_rawget(uL, LUA_GLOBALSINDEX);
    const int refresh_calls = lua_isnumber(uL, -1)
                                  ? static_cast<int>(lua_tonumber(uL, -1))
                                  : -1;
    lua_pop(uL, 1);
    const bool faf_profile = osc::game_profile() == osc::GameProfile::FafExe;
    if (refresh_missing) {
        spdlog::error("[FAIL] refresh {}: construction.lua exposes no "
                      "module-level RefreshUI to wrap — the profile "
                      "difference cannot be asserted",
                      faf_profile ? "faf" : "vanilla");
        return 1;
    }
    if (faf_profile) {
        if (refresh_calls < 1) {
            spdlog::error("[FAIL] refresh faf: the click reached the FAF item "
                          "branch's RefreshUI() 0 times — FAF's "
                          "OnClickHandler ends in RefreshUI "
                          "(construction.lua:1434)");
            return 1;
        }
        spdlog::info("[PASS] refresh faf: the click fired RefreshUI() {} time(s) "
                     "— the FAF item branch's own tail ran",
                     refresh_calls);
    } else {
        if (refresh_calls != 0) {
            spdlog::error("[FAIL] refresh vanilla: RefreshUI fired {} time(s) "
                          "during the click — vanilla's item branch has no "
                          "RefreshUI call",
                          refresh_calls);
            return 1;
        }
        spdlog::info("[PASS] refresh vanilla: RefreshUI did not fire during the "
                     "click — the vanilla item branch has no RefreshUI call");
    }
    osc::lua::drain_sim_callbacks(click_queue, *sim_state, sL);

    auto* fac_e = sim_state->entity_registry().find(fac_id);
    if (!fac_e || !fac_e->is_unit()) {
        spdlog::error("[FAIL] build click: factory #{} gone after the click",
                      fac_id);
        return 1;
    }
    auto* fac_u = static_cast<osc::sim::Unit*>(fac_e);
    bool queued = false;
    for (const auto& c : fac_u->command_queue()) {
        if (c.type == osc::sim::CommandType::BuildFactory &&
            c.blueprint_id == "uea0305")
            queued = true;
    }
    if (!queued) {
        spdlog::error("[FAIL] build click: the click never became a "
                      "BuildFactory command — factory queue holds {} "
                      "command(s), none BuildFactory/uea0305. The break is "
                      "between OnClick and route_command.",
                      fac_u->command_queue().size());
        return 1;
    }
    spdlog::info("[PASS] build click: the click became a BuildFactory/uea0305 "
                 "command on the factory (OnClick → IssueBlueprintCommand → "
                 "SimCallback → route_command)");

    // And it begins to build.
    bool started = false;
    osc::f32 frac0 = 0.0f, frac1 = 0.0f;
    for (int i = 0; i < 400 && !started; ++i) {
        sim_state->tick();
        if (fac_u->is_building()) {
            auto* t = sim_state->entity_registry().find(
                fac_u->build_target_id());
            if (t && t->blueprint_id() == "uea0305") {
                started = true;
                frac0 = t->fraction_complete();
            }
        }
    }
    if (!started) {
        spdlog::error("[FAIL] build click: 400 ticks after the order the "
                      "factory is not building a uea0305 (factory alive={}, "
                      "destroyed={}) — the command is queued but production "
                      "does not start",
                      sim_state->entity_registry().find(fac_id) != nullptr,
                      fac_u->destroyed());
        return 1;
    }
    for (int i = 0; i < 100; ++i) sim_state->tick();
    {
        auto* t = sim_state->entity_registry().find(
            fac_u->build_target_id());
        frac1 = t ? t->fraction_complete() : 1.0f;
    }
    if (frac1 <= frac0 && fac_u->is_building()) {
        spdlog::error("[FAIL] build click: production STALLED — fraction "
                      "{:.3f} -> {:.3f} over 100 ticks", frac0, frac1);
        return 1;
    }
    spdlog::info("[PASS] build click: the build click starts production — "
                 "uea0305 fraction {:.3f} -> {:.3f}", frac0, frac1);

    // The same click with somebody who walks to the place: that only takes a building in hand
    // and orders nothing yet.
    {
        auto text = [uL]() {
            std::string s = lua_isstring(uL, -1) ? lua_tostring(uL, -1) : "";
            lua_settop(uL, 0);
            return s;
        };
        osc::u32 commander = 0;
        for (const osc::u32 id : sim_state->entity_registry().ordered_unit_ids(0))
            if (const auto* e = sim_state->entity_registry().find(id);
                e && commander == 0 &&
                static_cast<const osc::sim::Unit*>(e)->has_category("COMMAND"))
                commander = id;
        input_handler.set_selected({commander});
        lua_settop(uL, 0);
        if (osc::core::push_gamemain_or_global(uL, "OnSelectionChanged")) {
            lua_newtable(uL);
            osc::lua::push_selected_units_for_ui(uL);
            lua_pushvalue(uL, -1);
            lua_newtable(uL);
            if (lua_pcall(uL, 4, 0, 0) != 0)
                spdlog::error("[FAIL] structure click: OnSelectionChanged(commander): {}", text());
        }
        pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                     ui_registry, 10, ui_frame_count);
        const Answer at = ask(uL, script::gate_find_build_button, "ueb1101");
        const double bx = at.number(3), by = at.number(4);
        (void)click_queue.drain();
        osc::ui::UIDispatch dispatch;
        for (const int press : {-1, 1, 0}) {
            if (press < 0) dispatch.on_cursor_pos(bx, by);
            else dispatch.on_mouse_button(0, press, 0);
            dispatch.dispatch_events(uL, ui_registry);
        }
        lua_settop(uL, 0);
        const auto asked = ui_lua_state.do_string(R"(
            local mode = import('/lua/ui/game/commandmode.lua').GetCommandMode()
            return tostring(mode[1]) .. ' ' .. tostring(mode[2] and mode[2].name)
        )");
        const std::string mode = text();
        if (!at || !asked || bx < 0 || mode != "build ueb1101" || !click_queue.empty()) {
            spdlog::error("[FAIL] structure click: a commander's button for ueb1101 at "
                          "({:.0f},{:.0f}) leaves the mode '{}' and {} command(s)",
                          bx, by, mode, click_queue.pending().size());
            return 1;
        }
        spdlog::info("[PASS] structure click: a click on a building puts it in the "
                     "commander's hand ({})", mode);
    }

    lua_pushstring(uL, "__osc_sim_callback_queue");
    lua_pushnil(uL);
    lua_rawset(uL, LUA_REGISTRYINDEX); // click_queue is stack-local
    return 0;
}

// == Orders by the mouse ==
// A click on the world, by the real view, commandmode.lua and the assist button of orders.lua,
// and what order comes out of it. Other tests give orders directly.

int run_assist_gate(const osc::BootContext& ctx) {
    auto& ui_lua_state = ctx.ui_lua_state;
    auto& ui_registry = ctx.ui_registry;
    auto& ui_thread_manager = ctx.ui_thread_manager;
    auto& ui_frame_count = ctx.ui_frame_count;
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;

    if (!ctx.map_path.empty()) {
        spdlog::error("--assist-test runs from the no-map front-end boot; "
                      "omit --map");
        return 1;
    }
    spdlog::info("=== Assist gate ===");

    osc::renderer::InputHandler input_handler;
    if (!order_path_boot(ctx, input_handler, "assist")) return 1;
    lua_State* uL = ui_lua_state.raw();
    lua_State* sL = sim_lua_state->raw();

    osc::sim::SimCallbackQueue click_queue;
    lua_pushstring(uL, "__osc_sim_callback_queue");
    lua_pushlightuserdata(uL, &click_queue);
    lua_rawset(uL, LUA_REGISTRYINDEX);

    // Ground first. ueb0101 takes about 600 ticks to build, long enough for both measurements.
    osc::f32 rx = 0, rz = 0;
    int rows_tried = 0;
    if (!order_path_open_site(*sim_state, "ueb0101", rx, rz, rows_tried)) {
        spdlog::error("[FAIL] assist: no buildable ueb0101 site with a clear "
                      "approach in {} candidates — the fixture cannot stand up",
                      rows_tried);
        return 1;
    }
    const osc::f32 PX = rx, PZ = rz;             // where the target builds
    const osc::f32 AX = rx - 20.0f, AZ = rz;     // the assister
    const osc::f32 BX = rx - 12.0f, BZ = rz;     // the target it assists
    const osc::u32 a_id = order_path_spawn(*sim_lua_state, "uel0105", AX, AZ);
    const osc::u32 b_id = order_path_spawn(*sim_lua_state, "uel0105", BX, BZ);
    if (a_id == 0 || b_id == 0) {
        spdlog::error("[FAIL] assist: could not create the two engineers "
                      "(a={}, b={})", a_id, b_id);
        return 1;
    }
    spdlog::info("assist fixture ({} sites scanned): assister #{} at "
                 "({:.1f},{:.1f}), target #{} at ({:.1f},{:.1f}), ueb0101 "
                 "site ({:.1f},{:.1f})", rows_tried, a_id, AX, AZ, b_id, BX,
                 BZ, PX, PZ);

    osc::renderer::Camera cam;
    osc::ui::WorldView* wv =
        order_path_worldview(ctx, cam, (AX + BX) * 0.5f, BZ, "assist");
    if (!wv) return 1;

    auto* b_e = sim_state->entity_registry().find(b_id);
    const auto bpos = b_e->position();
    osc::f32 bsx = 0, bsy = 0;
    if (!wv->project(bpos.x, bpos.y, bpos.z, bsx, bsy)) {
        spdlog::error("[FAIL] assist: target #{} does not project", b_id);
        return 1;
    }
    // On the world and not on a panel.
    {
        osc::ui::UIDispatch probe;
        probe.set_frame_context(1600, 900, &cam);
        probe.on_cursor_pos(bsx, bsy);
        probe.dispatch_events(uL, ui_registry);
        if (dynamic_cast<osc::ui::WorldView*>(probe.hover_control()) ==
            nullptr) {
            spdlog::error("[FAIL] assist: the target's screen point "
                          "({:.0f},{:.0f}) is covered by the HUD, not the "
                          "WorldView — the gate would click a panel",
                          bsx, bsy);
            return 1;
        }
    }
    spdlog::info("assist: target #{} projects to ({:.0f},{:.0f}) over the "
                 "WorldView", b_id, bsx, bsy);

    int failures = 0;

    // -- 1: a right click on a friend --
    // Cursor and order have the same answer, and both are checked.
    input_handler.set_selected({a_id});
    {
        const std::vector<osc::u32> sel{a_id};
        const osc::ui::RightMouseOrder rmb = osc::ui::resolve_right_mouse_order(
            *sim_state, *wv, input_handler.player_army(), sel, bsx, bsy,
            osc::ui::ui_select_tolerance(uL));
        if (rmb.name != "RULEUCC_Guard" || rmb.target_id != b_id) {
            spdlog::error("[FAIL] assist phase 1 resolver: a right-click on "
                          "friendly #{} resolves to '{}' target #{}; retail's "
                          "GetRightMouseButtonOrder returns RULEUCC_Guard for "
                          "a friendly (FAF engine docs "
                          "User__CUIWorldView.lua:40-50)",
                          b_id, rmb.name.empty() ? "<none>" : rmb.name,
                          rmb.target_id);
            ++failures;
        } else {
            spdlog::info("[PASS] assist phase 1 resolver: right-click on "
                         "friendly #{} -> RULEUCC_Guard target #{}",
                         b_id, rmb.target_id);
        }
    }
    {
        osc::ui::UIDispatch dispatch;
        dispatch.set_frame_context(1600, 900, &cam);
        dispatch.on_cursor_pos(bsx, bsy);
        dispatch.dispatch_events(uL, ui_registry);
        dispatch.on_mouse_button(1, 1, 0); // right press
        dispatch.dispatch_events(uL, ui_registry);
        dispatch.on_mouse_button(1, 0, 0); // right release
        dispatch.dispatch_events(uL, ui_registry);
    }
    {
        const auto c = order_path_front(*sim_state, a_id);
        if (c.type != osc::sim::CommandType::Guard || c.target_id != b_id) {
            spdlog::error("[FAIL] assist phase 1 click: engineer #{}'s front "
                          "command after right-clicking friendly #{} is {} "
                          "target #{} — expected Guard target #{}",
                          a_id, b_id, order_path_cmd_name(c.type),
                          c.target_id, b_id);
            ++failures;
        } else {
            spdlog::info("[PASS] assist phase 1 click: right-click on friendly "
                         "#{} put Guard(target={}) on engineer #{}",
                         b_id, c.target_id, a_id);
        }
    }

    // -- 2: the assist button and then a click on the unit --
    // By the real button, which calls StartCommandMode.
    if (osc::core::push_gamemain_or_global(uL, "OnSelectionChanged")) {
        lua_newtable(uL);
        osc::lua::push_selected_units_for_ui(uL);
        lua_pushvalue(uL, -1);
        lua_newtable(uL);
        if (lua_pcall(uL, 4, 0, 0) != 0) {
            spdlog::error("[FAIL] assist phase 2: OnSelectionChanged errored: {}",
                          lua_tostring(uL, -1));
            lua_pop(uL, 1);
            return 1;
        }
    } else {
        spdlog::error("[FAIL] assist phase 2: OnSelectionChanged not resolvable");
        lua_pop(uL, 1);
        return 1;
    }
    pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager, ui_registry,
                                 10, ui_frame_count);
    const Answer find_btn = ask(uL, script::gate_find_order_button, "RULEUCC_Guard");
    if (!find_btn) {
        spdlog::error("[FAIL] assist phase 2: order-panel probe errored: {}",
                      find_btn.error);
        return 1;
    }
    const bool btn_found = find_btn.yes();
    const int n_orders = find_btn.whole(1);
    const std::string offered = find_btn.text(2);
    if (!btn_found) {
        spdlog::error("[FAIL] assist phase 2: the order panel offers {} order "
                      "button(s) ({}) and none is RULEUCC_Guard — an engineer "
                      "has no assist button to press", n_orders, offered);
        ++failures;
    } else {
        const double cx = find_btn.number(3), cy = find_btn.number(4);
        spdlog::info("[PASS] assist phase 2 panel: {} order button(s) ({}), "
                     "assist at ({:.0f},{:.0f})", n_orders, offered, cx, cy);
        // So that 1 does not count for 2.
        static_cast<osc::sim::Unit*>(sim_state->entity_registry().find(a_id))
            ->clear_commands("assist_gate:phase2");
        {
            osc::ui::UIDispatch dispatch;
            dispatch.set_frame_context(1600, 900, &cam);
            dispatch.on_cursor_pos(cx, cy);
            dispatch.dispatch_events(uL, ui_registry);
            dispatch.on_mouse_button(0, 1, 0);
            dispatch.dispatch_events(uL, ui_registry);
            dispatch.on_mouse_button(0, 0, 0);
            dispatch.dispatch_events(uL, ui_registry);
        }
        osc::ui::CommandMode cm = osc::ui::query_command_mode(uL);
        if (!cm.is_order() || cm.name != "RULEUCC_Guard") {
            spdlog::error("[FAIL] assist phase 2 button: clicking assist left "
                          "command mode active={} mode='{}' name='{}' — "
                          "StandardOrderBehavior never reached "
                          "StartCommandMode('order', RULEUCC_Guard)",
                          cm.active(), cm.mode, cm.name);
            ++failures;
        } else {
            spdlog::info("[PASS] assist phase 2 button: the assist click armed "
                         "command mode order/RULEUCC_Guard");
            osc::ui::UIDispatch dispatch;
            dispatch.set_frame_context(1600, 900, &cam);
            dispatch.on_cursor_pos(bsx, bsy);
            dispatch.dispatch_events(uL, ui_registry);
            dispatch.on_mouse_button(0, 1, 0);
            dispatch.dispatch_events(uL, ui_registry);
            dispatch.on_mouse_button(0, 0, 0);
            dispatch.dispatch_events(uL, ui_registry);
            osc::lua::drain_sim_callbacks(click_queue, *sim_state, sL);
            const auto c = order_path_front(*sim_state, a_id);
            if (c.type != osc::sim::CommandType::Guard || c.target_id != b_id) {
                spdlog::error("[FAIL] assist phase 2 target: the armed assist "
                              "click on friendly #{} left engineer #{} with "
                              "{} target #{} — expected Guard target #{}",
                              b_id, a_id, order_path_cmd_name(c.type),
                              c.target_id, b_id);
                ++failures;
            } else {
                spdlog::info("[PASS] assist phase 2 target: the armed assist "
                             "click put Guard(target={}) on engineer #{}",
                             c.target_id, a_id);
            }
        }
    }

    // -- 3: and it helps --
    // B builds and A guards B: the same building has to go up faster than before.
    {
        auto* a_u = static_cast<osc::sim::Unit*>(
            sim_state->entity_registry().find(a_id));
        auto* b_u = static_cast<osc::sim::Unit*>(
            sim_state->entity_registry().find(b_id));
        a_u->clear_commands("assist_gate:phase3");
        b_u->clear_commands("assist_gate:phase3");
        osc::ui::end_command_mode(uL, true);
        const Answer start = ask(sL, script::gate_assist_build, b_id, PX, PZ);
        if (!start) {
            spdlog::error("[FAIL] assist phase 3: IssueBuildMobile errored: {}",
                          start.error);
            return 1;
        }
        int wait = 0;
        for (; wait < 1200 && !b_u->is_building(); ++wait) sim_state->tick();
        if (!b_u->is_building()) {
            spdlog::error("[FAIL] assist phase 3: target #{} never started its "
                          "ueb0101 at ({:.1f},{:.1f}) in {} ticks — the "
                          "FIXTURE failed, so the assist verdict would be a "
                          "misdiagnosis", b_id, PX, PZ, wait);
            return 1;
        }
        auto frac = [&]() {
            auto* t = sim_state->entity_registry().find(b_u->build_target_id());
            return t ? t->fraction_complete() : 1.0f;
        };
        // Two windows of the same length, short enough that the building is not finished in the
        // second.
        const int WINDOW = 60;
        const osc::f32 f0 = frac();
        for (int i = 0; i < WINDOW; ++i) sim_state->tick();
        const osc::f32 f1 = frac();
        osc::sim::UnitCommand g;
        g.type = osc::sim::CommandType::Guard;
        g.target_id = b_id;
        g.command_id = sim_state->next_command_id();
        sim_state->route_command({a_id}, g, true);
        int settle = 0;
        for (; settle < 400; ++settle) {
            if (a_u->is_building() &&
                a_u->build_target_id() == b_u->build_target_id() &&
                a_u->build_target_id() != 0)
                break;
            sim_state->tick();
        }
        const osc::f32 f2 = frac();
        for (int i = 0; i < WINDOW; ++i) sim_state->tick();
        const osc::f32 f3 = frac();
        spdlog::info("assist phase 3 settle: the guard engaged after {} tick(s) "
                     "(bounded at 400)", settle);
        spdlog::info("assist phase 3 windows: target #{} build_target={} "
                     "is_building={} | f0={:.4f} f1={:.4f} (solo) f2={:.4f} "
                     "f3={:.4f} (guarded) | assister build_target={} "
                     "is_building={}",
                     b_id, b_u->build_target_id(), b_u->is_building(),
                     f0, f1, f2, f3, a_u->build_target_id(),
                     a_u->is_building());
        const osc::f32 solo = f1 - f0;
        const osc::f32 assisted = f3 - f2;
        const bool engaged = a_u->is_building() &&
                             a_u->build_target_id() == b_u->build_target_id();
        if (f1 >= 1.0f || f2 >= 1.0f || f3 >= 1.0f) {
            spdlog::error("[FAIL] assist phase 3: the structure finished inside "
                          "the measurement window (f0={:.3f} f1={:.3f} "
                          "f2={:.3f} f3={:.3f}) — the windows measure "
                          "nothing", f0, f1, f2, f3);
            ++failures;
        } else if (!engaged || assisted <= solo) {
            const auto ac = order_path_front(*sim_state, a_id);
            const auto& apos = a_u->position();
            const auto& bpos2 = b_u->position();
            const osc::f32 gap = std::sqrt(
                (apos.x - bpos2.x) * (apos.x - bpos2.x) +
                (apos.z - bpos2.z) * (apos.z - bpos2.z));
            spdlog::error("[FAIL] assist phase 3 doer: 60 ticks solo advanced "
                          "the factory {:.4f}, 60 ticks with the guard "
                          "advanced it {:.4f} (assister engaged={}, "
                          "is_building={}, front={} target={}, "
                          "build_target={} vs target's {}, gap {:.1f} ogrids) "
                          "— the Guard order is accepted but nothing assists",
                          solo, assisted, engaged, a_u->is_building(),
                          order_path_cmd_name(ac.type), ac.target_id,
                          a_u->build_target_id(), b_u->build_target_id(), gap);
            ++failures;
        } else {
            spdlog::info("[PASS] assist phase 3 doer: the factory advances {:.4f} "
                         "per 60 ticks solo and {:.4f} with the assist "
                         "({:.2f}x); the assister shares build target #{}",
                         solo, assisted, solo > 0.0f ? assisted / solo : 0.0f,
                         a_u->build_target_id());
        }
    }

    lua_pushstring(uL, "__osc_sim_callback_queue");
    lua_pushnil(uL);
    lua_rawset(uL, LUA_REGISTRYINDEX);
    if (failures == 0) spdlog::info("[PASS] assist gate");
    else spdlog::info("[FAIL] assist gate ({} failure(s))", failures);
    return failures == 0 ? 0 : 1;
}

int run_linebuild_gate(const osc::BootContext& ctx) {
    auto& ui_lua_state = ctx.ui_lua_state;
    auto& ui_registry = ctx.ui_registry;
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;

    if (!ctx.map_path.empty()) {
        spdlog::error("--linebuild-test runs from the no-map front-end boot; "
                      "omit --map");
        return 1;
    }
    spdlog::info("=== Line-build gate ===");

    int failures = 0;

    // First the places by themselves, which the preview and the orders both use.
    {
        const auto a = osc::ui::build_line_sites(50.5f, 50.5f, 58.5f, 50.5f,
                                                 1.0f, 1.0f, 1.0f, 1.0f);
        const auto b = osc::ui::build_line_sites(50.0f, 50.0f, 58.0f, 50.0f,
                                                 2.0f, 2.0f, 2.0f, 2.0f);
        const auto c = osc::ui::build_line_sites(50.5f, 50.5f, 50.5f, 50.5f,
                                                 1.0f, 1.0f, 1.0f, 1.0f);
        bool spaced = a.size() == 9 && b.size() == 5 && c.size() == 1;
        for (size_t i = 1; i < a.size() && spaced; ++i)
            spaced = (a[i].x - a[i - 1].x) == 1.0f && a[i].z == a[0].z;
        for (size_t i = 1; i < b.size() && spaced; ++i)
            spaced = (b[i].x - b[i - 1].x) == 2.0f;
        if (!spaced) {
            spdlog::error("[FAIL] linebuild spacing: an 8-ogrid drag gives {} 1x1 "
                          "site(s) (want 9 at 1-ogrid pitch), {} 2x2 site(s) "
                          "(want 5 at 2-ogrid pitch), and a zero-length drag "
                          "gives {} (want 1)", a.size(), b.size(), c.size());
            ++failures;
        } else {
            spdlog::info("[PASS] linebuild spacing: 8-ogrid drag -> 9 adjacent 1x1 "
                         "sites and 5 adjacent 2x2 sites; a zero-length drag "
                         "-> 1 site, so a plain click is unchanged");
        }
    }

    osc::renderer::InputHandler input_handler;
    if (!order_path_boot(ctx, input_handler, "linebuild")) return 1;
    lua_State* uL = ui_lua_state.raw();

    osc::f32 rx = 0, rz = 0;
    int rows_tried = 0;
    if (!order_path_open_row(*sim_state, "ueb1101", 24, rx, rz, rows_tried)) {
        spdlog::error("[FAIL] linebuild: no run of 24 buildable sites anywhere in "
                      "{} candidate rows — a drag that placed nothing would "
                      "be the MAP's verdict, not the engine's", rows_tried);
        return 1;
    }
    const osc::u32 eng =
        order_path_spawn(*sim_lua_state, "uel0105", rx, rz - 8.0f);
    if (eng == 0) {
        spdlog::error("[FAIL] linebuild: could not create the engineer");
        return 1;
    }
    input_handler.set_selected({eng});
    const osc::f32 P1X = rx + 2.0f, P2X = rx + 18.0f, PZ = rz;
    spdlog::info("linebuild fixture ({} rows scanned): engineer #{}, drag "
                 "({:.1f},{:.1f}) -> ({:.1f},{:.1f})",
                 rows_tried, eng, P1X, PZ, P2X, PZ);

    osc::renderer::Camera cam;
    osc::ui::WorldView* wv = order_path_worldview(
        ctx, cam, (P1X + P2X) * 0.5f, PZ, "linebuild");
    if (!wv) return 1;

    auto arm = ui_lua_state.do_string(R"(
        local cm = import('/lua/ui/game/commandmode.lua')
        cm.StartCommandMode('build', { name = 'ueb1101' })
        return true
    )");
    if (!arm) {
        spdlog::error("[FAIL] linebuild: StartCommandMode('build') errored: {}",
                      arm.error().message);
        return 1;
    }
    osc::ui::sync_build_ghost(uL, *sim_state);
    if (sim_state->build_ghost_bp() != "ueb1101") {
        spdlog::error("[FAIL] linebuild: build ghost not published (bp='{}') — the "
                      "world click would have no pending build to consume",
                      sim_state->build_ghost_bp());
        return 1;
    }

    auto project = [&](osc::f32 wx, osc::f32 wz, osc::f32& sx, osc::f32& sy) {
        const osc::f32 wy =
            sim_state->terrain()
                ? sim_state->terrain()->get_terrain_height(wx, wz) : 0.0f;
        return wv->project(wx, wy, wz, sx, sy);
    };
    osc::f32 s1x = 0, s1y = 0, s2x = 0, s2y = 0;
    if (!project(P1X, PZ, s1x, s1y) || !project(P2X, PZ, s2x, s2y)) {
        spdlog::error("[FAIL] linebuild: the drag endpoints do not project");
        return 1;
    }
    {
        osc::ui::UIDispatch probe;
        probe.set_frame_context(1600, 900, &cam);
        probe.on_cursor_pos(s1x, s1y);
        probe.dispatch_events(uL, ui_registry);
        const bool a_ok =
            dynamic_cast<osc::ui::WorldView*>(probe.hover_control()) != nullptr;
        probe.on_cursor_pos(s2x, s2y);
        probe.dispatch_events(uL, ui_registry);
        const bool b_ok =
            dynamic_cast<osc::ui::WorldView*>(probe.hover_control()) != nullptr;
        if (!a_ok || !b_ok) {
            spdlog::error("[FAIL] linebuild: a drag endpoint is covered by the HUD "
                          "(start over world={}, end over world={})",
                          a_ok, b_ok);
            return 1;
        }
    }

    auto* eng_u = static_cast<osc::sim::Unit*>(
        sim_state->entity_registry().find(eng));
    auto build_orders = [&]() {
        int n = 0;
        for (const auto& c : eng_u->command_queue())
            if (c.type == osc::sim::CommandType::BuildMobile &&
                c.blueprint_id == "ueb1101") ++n;
        return n;
    };

    // The press alone must order nothing.
    osc::ui::UIDispatch dispatch;
    dispatch.set_frame_context(1600, 900, &cam);
    dispatch.on_cursor_pos(s1x, s1y);
    dispatch.dispatch_events(uL, ui_registry);
    dispatch.on_mouse_button(0, 1, 0); // press at P1
    dispatch.dispatch_events(uL, ui_registry);
    if (build_orders() != 0) {
        spdlog::error("[FAIL] linebuild press: the press alone already queued {} "
                      "build order(s) — placement is still per-click and a "
                      "drag can never become a line", build_orders());
        ++failures;
    } else if (!sim_state->build_drag_active()) {
        spdlog::error("[FAIL] linebuild press: the press queued nothing but also "
                      "anchored no drag — the release has no line to issue");
        ++failures;
    } else {
        spdlog::info("[PASS] linebuild press: the press anchors the drag at "
                     "({:.1f},{:.1f}) and issues nothing",
                     sim_state->build_drag_anchor().x,
                     sim_state->build_drag_anchor().z);
    }

    dispatch.on_cursor_pos(s2x, s2y);
    dispatch.dispatch_events(uL, ui_registry);
    dispatch.on_mouse_button(0, 0, 0); // release at P2
    dispatch.dispatch_events(uL, ui_registry);

    const int placed = build_orders();
    if (placed < 2) {
        spdlog::error("[FAIL] linebuild drag: a {:.0f}-ogrid drag placed {} "
                      "building(s) — retail places a ROW, we place one per "
                      "click", P2X - P1X, placed);
        ++failures;
    } else {
        osc::f32 minx = 1e9f, maxx = -1e9f;
        for (const auto& c : eng_u->command_queue()) {
            if (c.type != osc::sim::CommandType::BuildMobile) continue;
            minx = std::min(minx, c.target_pos.x);
            maxx = std::max(maxx, c.target_pos.x);
        }
        spdlog::info("[PASS] linebuild drag: a {:.0f}-ogrid drag queued {} ueb1101 "
                     "build orders on engineer #{}, spanning x {:.1f}..{:.1f}",
                     P2X - P1X, placed, eng, minx, maxx);
        if (maxx - minx < 4.0f) {
            spdlog::error("[FAIL] linebuild drag: the {} orders span only {:.1f} "
                          "ogrids — they are stacked, not a line",
                          placed, maxx - minx);
            ++failures;
        }
    }
    if (sim_state->build_drag_active()) {
        spdlog::error("[FAIL] linebuild release: the drag anchor survived the "
                      "release — the next press would draw a line from the "
                      "wrong place");
        ++failures;
    }

    if (failures == 0) spdlog::info("[PASS] line-build gate");
    else spdlog::info("[FAIL] line-build gate ({} failure(s))", failures);
    return failures == 0 ? 0 : 1;
}

} // namespace osc::diagnostics
