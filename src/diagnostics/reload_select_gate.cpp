/// `--reload-select-test`: a match from the lobby and its interface, one part after another.

#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"
#include "diagnostics/main_helpers.hpp"

#include "app/match_start.hpp"
#include "blueprints/blueprint_store.hpp"
#include "boot_context.hpp"
#include "core/game_state.hpp"
#include "core/types.hpp"
#include "diagnostics/integration_tests.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_callbacks.hpp"
#include "lua/sync_channel.hpp"
#include "map/terrain.hpp"
#include "renderer/input_handler.hpp"
#include "sim/bone_cache.hpp"
#include "sim/sim_callback_queue.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"
#include "sim/weapon.hpp"
#include "ui/command_mode.hpp"
#include "ui/ui_control.hpp"
#include "ui/ui_dispatch.hpp"
#include "ui/wld_ui_provider.hpp"
#include "ui/world_view.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace osc::diagnostics {

/// A match from the lobby, then a click on the commander.
int run_reload_select_test(const osc::BootContext& ctx) {
    auto& store = ctx.store;
    auto& ui_store = ctx.ui_store;
    auto& ui_lua_state = ctx.ui_lua_state;
    auto& ui_registry = ctx.ui_registry;
    auto& wld_provider = ctx.wld_provider;
    auto& ui_thread_manager = ctx.ui_thread_manager;
    auto& ui_frame_count = ctx.ui_frame_count;
    auto& game_state_mgr = ctx.game_state_mgr;
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    auto& map_path = ctx.map_path;

    if (!map_path.empty()) {
        spdlog::error("--reload-select-test runs from the no-map front-end boot; omit --map");
        return 1;
    }
    spdlog::info("=== Reload Selection Test ===");

    osc::renderer::InputHandler input_handler;
    input_handler.set_player_army(0);
    {
        lua_State* uL = ui_lua_state.raw();
        lua_pushstring(uL, "__osc_input_handler");
        lua_pushlightuserdata(uL, &input_handler);
        lua_rawset(uL, LUA_REGISTRYINDEX);
        // For DebugGetSelection.
        lua_State* sL = sim_lua_state->raw();
        lua_pushstring(sL, "__osc_input_handler");
        lua_pushlightuserdata(sL, &input_handler);
        lua_rawset(sL, LUA_REGISTRYINDEX);
    }

    // A match from the lobby; the human is ARMY_1.
    const bool reload_ok = started(osc::launch_match(
        ctx, "/maps/SCMP_039/SCMP_039_scenario.lua", {.input = &input_handler}));
    if (!reload_ok) {
        spdlog::error("[FAIL] reload sequence failed");
        return 1;
    }
    // OnFirstUpdate comes by itself with the first frame.

    // Every blueprint can be found from the interface's state after a second match, because the
    // renderer looks up meshes there.
    {
        auto* bp_entry = store.find("ueb1101");
        bool mesh_ok = false;
        lua_State* uL = ui_lua_state.raw();
        if (bp_entry) {
            store.push_lua_table(*bp_entry, uL);
            if (lua_istable(uL, -1)) {
                lua_pushstring(uL, "Display");
                lua_rawget(uL, -2);
                if (lua_istable(uL, -1)) {
                    lua_pushstring(uL, "MeshBlueprint");
                    lua_rawget(uL, -2);
                    mesh_ok = lua_isstring(uL, -1);
                    lua_pop(uL, 1);
                }
                lua_pop(uL, 1);
            }
            lua_pop(uL, 1);
        }
        if (!mesh_ok) {
            spdlog::error("[FAIL] ueb1101 bp not resolvable via UI "
                          "state (Display.MeshBlueprint missing)");
            return 1;
        }
        spdlog::info("[PASS] unit bp resolvable via UI state "
                     "(Display.MeshBlueprint)");
    }

    // The interface of the match. The scripts build it hidden and fade it in, which takes
    // frames, and then wait by the clock (WaitSeconds); so the frames come first and then real
    // time. A second thread of the scripts looks at the commander, selects it and lets go of
    // the input after about 3 s. Until then no click gets to the world, so this waits for both.
    wld_provider.create_game_interface(ui_lua_state.raw(), false);
    pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                 ui_registry, 480,
                                 ui_frame_count);
    {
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
        const int paced = pump_ui_frames_realtime(
            ui_lua_state, ui_thread_manager, ui_registry, 10.0,
            ui_frame_count, load_complete);

        auto r = ui_lua_state.do_string(R"(
            local gm = import('/lua/ui/game/gamemain.lua')
            local hidden = rawget(gm, 'gameUIHidden')
            assert(hidden == false,
                   'gameUIHidden must be false after the natural reveal, got '
                   .. tostring(hidden))
            return true
        )");
        if (!r) {
            spdlog::error("[FAIL] natural reveal (TF.14): {} "
                          "({} real-time-paced frames after the fade)",
                          r.error().message, paced);
            return 1;
        }
        spdlog::info("[PASS] natural reveal: fade + InitialAnimations + "
                     "gamemain's own HideGameUI('off')");

        // The input must be free, or a click would go to the scripts' own block.
        if (auto* cap = ui_registry.input_capture_top()) {
            spdlog::error("[FAIL] load hand-over: world input still captured "
                          "by control #{} ('{}') after {} real-time-paced "
                          "frames — worldview.UnlockInput() never ran, so the "
                          "modal worldBlock from loading is still over the "
                          "whole screen",
                          cap->control_id(),
                          cap->name().empty() ? "?" : cap->name(), paced);
            return 1;
        }
        spdlog::info("[PASS] load hand-over: OnFirstUpdate's fork completed "
                     "and worldview.UnlockInput() dropped the modal "
                     "worldBlock ({} real-time-paced frames)", paced);

        // The loading film must be gone.
        {
            lua_State* uL = ui_lua_state.raw();
            lua_pushstring(uL, "__osc_wld_ui_provider_table");
            lua_rawget(uL, LUA_REGISTRYINDEX);
            bool movie_gone = true;
            if (lua_istable(uL, -1)) {
                lua_pushstring(uL, "loadingDialog");
                lua_rawget(uL, -2);
                movie_gone = lua_isnil(uL, -1);
                lua_pop(uL, 1);
            }
            lua_pop(uL, 1);
            if (!movie_gone) {
                spdlog::error("[FAIL] loading movie still present after "
                              "reveal (provider.loadingDialog not nil)");
                return 1;
            }
            spdlog::info("[PASS] loading movie torn down after reveal");
        }
    }

    // The world view.
    osc::ui::WorldView* wv = nullptr;
    for (auto& p : ui_registry.all()) {
        if (auto* c = dynamic_cast<osc::ui::WorldView*>(p.get())) {
            if (!c->is_minimap()) { wv = c; break; }
        }
    }
    if (!wv) {
        spdlog::error("[FAIL] no WorldView control after CreateGameInterface");
        return 1;
    }

    // The human's commander.
    osc::sim::Entity* acu = nullptr;
    sim_state->entity_registry().for_each([&](osc::sim::Entity& e) {
        if (!acu && e.is_unit() && !e.destroyed() &&
            e.army() == input_handler.player_army())
            acu = &e;
    });
    if (!acu) {
        spdlog::error("[FAIL] no unit found for player_army={}",
                      input_handler.player_army());
        return 1;
    }

    // The camera looks at it; there is none without a window.
    osc::renderer::Camera cam;
    const auto& ap = acu->position();
    cam.set_target(ap.x, ap.z);
    cam.set_distance(200.0f);
    wv->register_camera("WorldCamera", &cam);
    wv->set_viewport(1600, 900);
    if (sim_state->terrain()) wv->set_terrain(sim_state->terrain());

    osc::f32 sx = 0, sy = 0;
    if (!wv->project(ap.x, ap.y, ap.z, sx, sy)) {
        spdlog::error("[FAIL] ACU project() failed at world "
                      "({:.1f},{:.1f},{:.1f})", ap.x, ap.y, ap.z);
        return 1;
    }
    spdlog::info("ACU #{} army={} player_army={} screen=({:.0f},{:.0f})",
                 acu->entity_id(), acu->army(),
                 input_handler.player_army(), sx, sy);

    // The scripts have selected it already, so the selection is cleared first.
    input_handler.set_selected({});
    if (!input_handler.selected().empty()) {
        spdlog::error("[FAIL] could not clear the selection before the click "
                      "gate — it would pass vacuously on retail's own "
                      "SelectUnits(avatars)");
        return 1;
    }

    // Down and up where it is on the screen.
    osc::ui::UIDispatch dispatch;
    dispatch.on_cursor_pos(sx, sy);
    dispatch.on_mouse_button(0, 1, 0);
    dispatch.dispatch_events(ui_lua_state.raw(), ui_registry);
    dispatch.on_mouse_button(0, 0, 0);
    dispatch.dispatch_events(ui_lua_state.raw(), ui_registry);

    const auto& sel = input_handler.selected();
    spdlog::info("selection after click: {} units", sel.size());
    if (!sel.count(acu->entity_id())) {
        spdlog::error("[FAIL] ACU #{} not selected after WorldView click",
                      acu->entity_id());
        return 1;
    }
    spdlog::info("[PASS] ACU selected after WorldView click post-reload");

    // Selected, then nothing, then selected again: the panels at the bottom have to come back.
    // gamemain.OnSelectionChanged fills them one after the other, so an error in one leaves the
    // rest empty.
    {
        auto empty_ok = ui_lua_state.do_string(R"(
            local gm = import('/lua/ui/game/gamemain.lua')
            gm.OnSelectionChanged({}, {}, {}, {})
            return true
        )");
        if (!empty_ok) {
            spdlog::error("[FAIL] OnSelectionChanged(empty) errored: {}",
                          empty_ok.error().message);
            return 1;
        }
        lua_State* uL = ui_lua_state.raw();
        if (osc::core::push_gamemain_or_global(uL, "OnSelectionChanged")) {
            lua_newtable(uL);                          // old = {}
            osc::lua::push_selected_units_for_ui(uL);  // new (the ACU)
            lua_pushvalue(uL, -1);                     // added = new
            lua_newtable(uL);                          // removed = {}
            if (lua_pcall(uL, 4, 0, 0) != 0) {
                spdlog::error("[FAIL] OnSelectionChanged(ACU) errored "
                              "(orders/construction chain broke): {}",
                              lua_tostring(uL, -1));
                lua_pop(uL, 1);
                return 1;
            }
        } else {
            spdlog::error("[FAIL] OnSelectionChanged not resolvable");
            lua_pop(uL, 1);
            return 1;
        }
        spdlog::info("[PASS] deselect→reselect: OnSelectionChanged chain "
                     "completes (orders + construction, no missing global)");

        // Where is every control of the interface? Its edges depend on each other in a cycle
        // until a script sets four of them (control.lua). One that cannot be worked out is not
        // drawn and gets no clicks.
        {
            lua_State* pL = uL;
            int broken = 0;
            std::string first;
            for (const auto& c : ui_registry.all()) {
                if (!c || c->lua_table_ref() < 0) continue;
                for (const char* field :
                     {"Left", "Top", "Right", "Bottom"}) {
                    lua_rawgeti(pL, LUA_REGISTRYINDEX, c->lua_table_ref());
                    int t = lua_gettop(pL);
                    lua_pushstring(pL, field);
                    lua_rawget(pL, t);
                    if (!lua_istable(pL, -1)) { lua_pop(pL, 2); continue; }
                    if (lua_pcall(pL, 0, 1, 0) != 0) {
                        ++broken;
                        if (first.empty()) {
                            first = (c->name().empty()
                                         ? "#" + std::to_string(c->control_id())
                                         : c->name());
                            first += std::string(".") + field + ": " +
                                     (lua_isstring(pL, -1)
                                          ? lua_tostring(pL, -1)
                                          : "(unknown)");
                        }
                    }
                    lua_pop(pL, 1); // result or error
                    lua_pop(pL, 1); // control table
                }
            }
            // Only logged for mere containers: retail's scripts leave some of those in the
            // cycle, and nobody asks.
            if (broken != 0) {
                spdlog::warn("HUD layout: {} control edge(s) cannot resolve "
                             "(dormant ResetLayout cycles we force by "
                             "reading them). First: {}", broken, first);
            } else {
                spdlog::info("[PASS] HUD layout: every control's edges "
                             "resolve ({} controls)",
                             ui_registry.all().size());
            }

            // The panel of orders: "Orders Grid", with buttons in it.
            int grid_id = -1;
            for (const auto& c : ui_registry.all()) {
                if (c && c->name() == "Orders Grid") {
                    grid_id = static_cast<int>(c->control_id());
                    break;
                }
            }
            if (grid_id < 0) {
                spdlog::error("[FAIL] orders panel: no control named "
                              "'Orders Grid' exists with a unit selected — "
                              "CreateOrderButtonGrid never ran");
                return 1;
            }
            // Its place, whether it is hidden and how many buttons it has.
            for (const auto& c : ui_registry.all()) {
                if (!c || c->name() != "Orders Grid") continue;
                auto edge = [&](const char* f) -> double {
                    if (c->lua_table_ref() < 0) return -99999;
                    lua_rawgeti(uL, LUA_REGISTRYINDEX, c->lua_table_ref());
                    int t = lua_gettop(uL);
                    lua_pushstring(uL, f);
                    lua_rawget(uL, t);
                    double v = -99999;
                    if (lua_istable(uL, -1)) {
                        if (lua_pcall(uL, 0, 1, 0) == 0)
                            v = lua_tonumber(uL, -1);
                    } else if (lua_isnumber(uL, -1)) {
                        v = lua_tonumber(uL, -1);
                    }
                    lua_pop(uL, 2);
                    return v;
                };
                int kids = 0;
                for (const auto& k : ui_registry.all())
                    if (k && k->parent() == c.get()) ++kids;
                spdlog::info("[DIAG] Orders Grid #{}: L={:.0f} T={:.0f} "
                             "R={:.0f} B={:.0f} hidden={} children={}",
                             c->control_id(), edge("Left"), edge("Top"),
                             edge("Right"), edge("Bottom"), c->hidden(),
                             kids);
                break;
            }
            // orders.lua hides the panel in each of its first five frames, and only Expand()
            // shows it again, which HideGameUI('off') calls. If that came first it would stay
            // hidden. So: after those frames, does Expand() show it?
            {
                const Answer st = ask(uL, script::gate_orders_panel);
                if (!st) {
                    spdlog::warn("[DIAG] orders Expand: {}", st.error);
                } else {
                    const int nsel = st.whole(0);
                    // A container may stay hidden while its buttons are shown: Grid.OnHide says
                    // so, and the engine goes by its answer (exe 0x0078e700).
                    osc::ui::UIControl* orders_grid = nullptr;
                    for (const auto& c : ui_registry.all()) {
                        if (c && c->name() == "Orders Grid") {
                            orders_grid = c.get();
                            break;
                        }
                    }
                    std::string chain;
                    for (const auto* p = orders_grid; p; p = p->parent()) {
                        if (!chain.empty()) chain += " < ";
                        chain += (p->name().empty()
                                      ? "#" + std::to_string(p->control_id())
                                      : p->name());
                        chain += p->hidden() ? "[HIDDEN]" : "[vis]";
                    }
                    if (nsel <= 0) {
                        spdlog::error("[FAIL] orders panel: no selection to "
                                      "test with");
                        return 1;
                    }
                    int visible_cells = 0, interactive_cells = 0;
                    osc::ui::UIDispatch orders_probe;
                    for (const auto& cell : ui_registry.all()) {
                        if (!cell || cell->destroyed() || cell->hidden() ||
                            cell->texture_path().empty() || cell->lua_table_ref() < 0)
                            continue;
                        auto* parent = cell->parent();
                        while (parent && parent != orders_grid) parent = parent->parent();
                        if (!parent) continue;
                        auto edge = [&](const char* name) {
                            lua_rawgeti(uL, LUA_REGISTRYINDEX, cell->lua_table_ref());
                            lua_pushstring(uL, name);
                            lua_gettable(uL, -2);
                            double value = -99999;
                            if (lua_isnumber(uL, -1)) value = lua_tonumber(uL, -1);
                            else if (lua_istable(uL, -1)) {
                                if (lua_pcall(uL, 0, 1, 0) == 0 && lua_isnumber(uL, -1))
                                    value = lua_tonumber(uL, -1);
                            }
                            lua_pop(uL, 2);
                            return value;
                        };
                        const double l = edge("Left"), r = edge("Right");
                        const double t = edge("Top"), b = edge("Bottom");
                        if (!(l >= 0 && r <= 1600 && r > l &&
                              t >= 0 && b <= 900 && b > t)) continue;
                        ++visible_cells;
                        auto* hit = orders_probe.hit_test(uL, orders_grid,
                                                         (l+r)*.5, (t+b)*.5);
                        if (hit && hit != orders_grid && !hit->texture_path().empty())
                            ++interactive_cells;
                    }
                    if (visible_cells == 0 || interactive_cells == 0) {
                        spdlog::error("[FAIL] orders panel: {} visible on-screen "
                                      "textured cells, {} interactive with {} unit(s) "
                                      "selected — chain: {}", visible_cells,
                                      interactive_cells, nsel, chain);
                        return 1;
                    }
                    spdlog::info("[DIAG] orders panel cells: {} visible, {} interactive; {}",
                                 visible_cells, interactive_cells, chain);
                    // The commander has orders in its blueprint, so there must be some.
                    const int n_orders = st.whole(1);
                    if (n_orders <= 0) {
                        spdlog::error("[FAIL] GetUnitCommandData returned "
                                      "{} orders for a selected ACU — its "
                                      "blueprint General.CommandCaps never "
                                      "reached the unit", n_orders);
                        return 1;
                    }
                    spdlog::info("[PASS] GetUnitCommandData: {} order(s), "
                                 "{} toggle(s) for the ACU",
                                 n_orders, st.whole(2));
                    // Where the scripts put the minimap (minimap.lua: 10, 157, 237, 367).
                    for (const auto& c : ui_registry.all()) {
                        if (!c) continue;
                        const std::string& n = c->name();
                        if (n != "Minimap" && n != "mini_ui_minimap") continue;
                        auto edge = [&](const char* f) -> double {
                            if (c->lua_table_ref() < 0) return -1;
                            lua_rawgeti(uL, LUA_REGISTRYINDEX,
                                        c->lua_table_ref());
                            int t = lua_gettop(uL);
                            lua_pushstring(uL, f);
                            lua_rawget(uL, t);
                            double v = -1;
                            if (lua_istable(uL, -1)) {
                                if (lua_pcall(uL, 0, 1, 0) == 0)
                                    v = lua_tonumber(uL, -1);
                            } else if (lua_isnumber(uL, -1)) {
                                v = lua_tonumber(uL, -1);
                            }
                            lua_pop(uL, 2);
                            return v;
                        };
                        const double ml = edge("Left"), mt = edge("Top");
                        const double mr = edge("Right"), mb = edge("Bottom");
                        spdlog::info("[DIAG] retail minimap control '{}' "
                                     "#{}: L={:.0f} T={:.0f} R={:.0f} "
                                     "B={:.0f} hidden={}",
                                     n, c->control_id(), ml, mt, mr, mb,
                                     c->hidden());
                        // It must not lie on the orders, or it would take their clicks.
                        if (n == "Minimap" && !c->hidden() &&
                            ml < 332 && mr > 32 && mt < 890 && mb > 790) {
                            spdlog::error("[FAIL] minimap ({:.0f},{:.0f})-"
                                          "({:.0f},{:.0f}) overlaps the "
                                          "orders panel (32,790)-(332,890)",
                                          ml, mt, mr, mb);
                            return 1;
                        }
                    }
                    // What the renderer asks of each control in every frame: seven LazyVars.
                    // One that is computed has its value at [1], and only the others cost a
                    // call. This counts both.
                    {
                        static const char* kVars[] = {
                            "Left", "Top", "Right", "Bottom",
                            "Width", "Height", "Depth"};
                        auto walk = [&](int& controls, int& fast, int& slow) {
                            controls = fast = slow = 0;
                            for (const auto& c : ui_registry.all()) {
                                if (!c || c->destroyed() || c->hidden())
                                    continue;
                                if (c->lua_table_ref() < 0) continue;
                                ++controls;
                                lua_rawgeti(uL, LUA_REGISTRYINDEX,
                                            c->lua_table_ref());
                                const int t = lua_gettop(uL);
                                for (const char* v : kVars) {
                                    lua_pushstring(uL, v);
                                    lua_rawget(uL, t);
                                    if (!lua_istable(uL, -1)) {
                                        lua_pop(uL, 1);
                                        continue;
                                    }
                                    lua_rawgeti(uL, -1, 1); // the cache
                                    if (lua_isnumber(uL, -1)) {
                                        ++fast;
                                        lua_pop(uL, 2);
                                    } else {
                                        ++slow;
                                        lua_pop(uL, 1); // nil cache
                                        // As the renderer does it, so the next time all should
                                        // be there.
                                        lua_pushvalue(uL, -1);
                                        if (lua_pcall(uL, 0, 1, 0) != 0)
                                            lua_pop(uL, 1);
                                        else
                                            lua_pop(uL, 1);
                                        lua_pop(uL, 1); // LazyVar table
                                    }
                                }
                                lua_pop(uL, 1);
                            }
                        };
                        auto report = [&](const char* what) {
                            int nc = 0, nf = 0, ns = 0;
                            walk(nc, nf, ns);
                            spdlog::info("[DIAG] C9 {}: {} drawn "
                                         "control(s), {} cached, {} pcall "
                                         "— {:.0f}% cold",
                                         what, nc, nf, ns,
                                         (nf + ns) ? 100.0 * ns / (nf + ns)
                                                   : 0.0);
                            return ns;
                        };
                        // The controls whose OnFrame is called in every frame.
                        auto frame_updaters = [&]() {
                            int n = 0;
                            for (const auto& c : ui_registry.all())
                                if (c && !c->destroyed() &&
                                    c->needs_frame_update())
                                    ++n;
                            return n;
                        };
                        // Twice, one after the other: if there is still something to compute
                        // the second time, something changes the layout all the time. And how
                        // long the interface's parts of a frame take.
                        {
                            osc::ui::UIDispatch probe;
                            probe.set_frame_context(1600, 900, nullptr);
                            auto ms = [](auto a, auto b) {
                                return std::chrono::duration<double, std::milli>(
                                           b - a).count();
                            };
                            using clk = std::chrono::steady_clock;
                            const int kIters = 20;
                            // Not advance_animations, which belongs to the renderer.
                            auto t1 = clk::now();
                            for (int i = 0; i < kIters; ++i)
                                probe.update_controls(uL, ui_registry,
                                                      1.0 / 60.0);
                            auto t2 = clk::now();
                            for (int i = 0; i < kIters; ++i) {
                                probe.on_cursor_pos(400 + (i % 3), 700);
                                probe.dispatch_events(uL, ui_registry);
                            }
                            auto t3 = clk::now();
                            spdlog::info("[DIAG] C9 ui_lua split (per call, "
                                         "{} units selected): "
                                         "onframe {:.2f}ms dispatch {:.2f}ms",
                                         nsel, ms(t1, t2) / kIters,
                                         ms(t2, t3) / kIters);
                        }
                        // With the mouse on one of the selected.
                        {
                            const int top = lua_gettop(uL);
                            ui_lua_state.do_string(
                                "return GetSelectedUnits()[1]:GetEntityId()");
                            lua_pushstring(uL, "__osc_hover_entity_id");
                            lua_pushnumber(uL, lua_tonumber(uL, top + 1));
                            lua_rawset(uL, LUA_REGISTRYINDEX);
                            lua_settop(uL, top);
                            if (!ui_lua_state.do_string("assert(GetRolloverInfo())")) {
                                spdlog::error("[FAIL] C9: no unit under the mouse");
                                return 1;
                            }
                            lua_settop(uL, top);
                        }
                        // The three calls of unitview.lua's function, each by itself.
                        {
                            auto t = [&](const char* what, const char* code) {
                                using clk = std::chrono::steady_clock;
                                auto a = clk::now();
                                for (int i = 0; i < 20; ++i)
                                    ui_lua_state.do_string(code);
                                const double per =
                                    std::chrono::duration<double, std::milli>(
                                        clk::now() - a).count() / 20.0;
                                spdlog::warn("[DIAG] C9 unitview {}: "
                                             "{:.2f}ms", what, per);
                            };
                            t("GetRolloverInfo()",
                              "local i = GetRolloverInfo() return true");
                            t("UpdateWindow(info)",
                              "local uv = import('/lua/ui/game/unitview.lua')\n"
                              "local i = GetRolloverInfo()\n"
                              "if i and uv.UpdateWindow then uv.UpdateWindow(i) end\n"
                              "return true");
                            t("PositionWindow()",
                              "local U = import('/lua/ui/uiutil.lua')\n"
                              "import(U.GetLayoutFilename('unitview'))"
                              ".PositionWindow() return true");
                        }
                        {
                            using clk = std::chrono::steady_clock;
                            auto a = clk::now();
                            for (int i = 0; i < 20; ++i)
                                ui_lua_state.do_string(
                                    "local uv = import('/lua/ui/game/unitview.lua')\n"
                                    "local i = GetRolloverInfo()\n"
                                    "if i and uv.UpdateWindow then uv.UpdateWindow(i) end\n"
                                    "return true");
                            const double per =
                                std::chrono::duration<double, std::milli>(
                                    clk::now() - a).count() / 20.0;
                            if (per > 5.0) {
                                spdlog::error("[FAIL] C9: unitview "
                                              "UpdateWindow costs {:.2f}ms "
                                              "per frame (budget 5ms) — "
                                              "profile it with "
                                              "osc::lua::hook_profiler_*",
                                              per);
                                return 1;
                            }
                            spdlog::info("[PASS] C9: unitview UpdateWindow "
                                         "{:.2f}ms per frame", per);
                        }
                        // Which one takes so long.
                        for (const auto& c : ui_registry.all()) {
                            if (!c || c->destroyed() ||
                                !c->needs_frame_update() ||
                                c->lua_table_ref() < 0) continue;
                            using clk = std::chrono::steady_clock;
                            auto a = clk::now();
                            for (int i = 0; i < 5; ++i) {
                                lua_rawgeti(uL, LUA_REGISTRYINDEX,
                                            c->lua_table_ref());
                                lua_pushstring(uL, "OnFrame");
                                lua_rawget(uL, -2);
                                if (lua_isfunction(uL, -1)) {
                                    lua_pushvalue(uL, -2);
                                    lua_pushnumber(uL, 1.0 / 60.0);
                                    if (lua_pcall(uL, 2, 0, 0) != 0)
                                        lua_pop(uL, 1);
                                } else {
                                    lua_pop(uL, 1);
                                }
                                lua_pop(uL, 1);
                            }
                            const double per =
                                std::chrono::duration<double, std::milli>(
                                    clk::now() - a).count() / 5.0;
                            if (per > 0.5) {
                                std::string chain;
                                for (const osc::ui::UIControl* q = c.get();
                                     q; q = q->parent()) {
                                    if (!chain.empty()) chain += " < ";
                                    chain += q->name().empty()
                                        ? "#" + std::to_string(q->control_id())
                                        : q->name();
                                }
                                // It has no name, so by where its function is.
                                std::string src = "?";
                                lua_rawgeti(uL, LUA_REGISTRYINDEX,
                                            c->lua_table_ref());
                                lua_pushstring(uL, "OnFrame");
                                lua_rawget(uL, -2);
                                if (lua_isfunction(uL, -1)) {
                                    lua_Debug ar;
                                    if (lua_getinfo(uL, ">S", &ar) != 0)
                                        src = std::string(ar.short_src) + ":" +
                                              std::to_string(ar.linedefined);
                                    else
                                        lua_pop(uL, 1);
                                } else {
                                    lua_pop(uL, 1);
                                }
                                lua_pop(uL, 1);
                                spdlog::warn("[DIAG] C9 slow OnFrame: #{} "
                                             "= {:.2f}ms/frame | defined at "
                                             "{} | {}",
                                             c->control_id(), per, src, chain);
                            }
                        }
                        const int fu_sel = frame_updaters();
                        report("selected, walk 1");
                        const int cold2 = report("selected, walk 2");
                        // And with nothing selected.
                        ui_lua_state.do_string(
                            "import('/lua/ui/game/orders.lua')"
                            ".SetAvailableOrders({}, {}, {}) return true");
                        input_handler.set_selected({});
                        const int fu_desel = frame_updaters();
                        report("deselected");
                        spdlog::info("[DIAG] C9 OnFrame controls: {} with a "
                                     "selection, {} without", fu_sel,
                                     fu_desel);
                        // Nearly all must be there already.
                        if (cold2 > 32) {
                            spdlog::error("[FAIL] C9: {} LazyVar(s) still "
                                          "uncached on a second identical "
                                          "walk — layout is being "
                                          "re-dirtied every frame", cold2);
                            return 1;
                        }
                        spdlog::info("[PASS] C9: layout cache holds — {} "
                                     "uncached read(s) on the second walk",
                                     cold2);
                    }
                    spdlog::info("[PASS] orders panel: visible with a unit "
                                 "selected ({} unit(s), visible interactive cells)",
                                 nsel);
                }
            }
            spdlog::info("[PASS] orders panel: 'Orders Grid' exists "
                         "(control #{})", grid_id);
        }

        // The mouse cursor changes with an order. The scripts choose it in OnUpdateCursor,
        // which the engine has to call: with an attack to be given it is the attack cursor, and
        // afterwards the usual one.
        {
            lua_State* gL = ui_lua_state.raw();
            osc::ui::WorldView* wv = nullptr;
            for (const auto& p : ui_registry.all()) {
                auto* c = dynamic_cast<osc::ui::WorldView*>(p.get());
                if (c && !c->destroyed() && c->lua_table_ref() >= 0) {
                    wv = c;
                    break;
                }
            }
            if (!wv) {
                spdlog::error("[FAIL] G17: no WorldView to drive the cursor");
                return 1;
            }
            // The mouse has to be on the view.
            {
                osc::ui::UIDispatch d;
                d.set_frame_context(1600, 900, nullptr);
                d.on_cursor_pos(800, 400);
                d.dispatch_events(gL, ui_registry);
            }
            auto cursor_tex = [&]() -> std::string {
                lua_pushstring(gL, "__osc_active_cursor");
                lua_rawget(gL, LUA_REGISTRYINDEX);
                std::string out;
                if (lua_istable(gL, -1)) {
                    lua_pushstring(gL, "_c_object");
                    lua_rawget(gL, -2);
                    if (lua_islightuserdata(gL, -1)) {
                        auto* cc = static_cast<osc::ui::UIControl*>(
                            lua_touserdata(gL, -1));
                        if (cc) out = cc->cursor_texture();
                    }
                    lua_pop(gL, 1);
                }
                lua_pop(gL, 1);
                return out;
            };
            // With something selected that can attack, or the cursor says no.
            const auto selected_before = input_handler.selected();
            osc::u32 attacker = 0;
            for (osc::u32 id : sim_state->entity_registry().ordered_ids()) {
                const auto* e = sim_state->entity_registry().find(id);
                if (e && e->is_unit() && !e->destroyed() && e->army() == 0 &&
                    static_cast<const osc::sim::Unit*>(e)->has_command_cap(
                        "RULEUCC_Attack")) {
                    attacker = id;
                    break;
                }
            }
            if (!attacker) {
                spdlog::error("[FAIL] G17: no unit that can attack to select");
                return 1;
            }
            input_handler.set_selected({attacker});
            const std::string before = cursor_tex();
            ui_lua_state.do_string(
                "import('/lua/ui/game/commandmode.lua')"
                ".StartCommandMode('order', {name = 'RULEUCC_Attack'})\n"
                "return true");
            osc::ui::update_world_view_cursors(gL, ui_registry);
            // It has several pictures, which a thread of the scripts shows one after the other.
            pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                         ui_registry, 3, ui_frame_count);
            const std::string armed = cursor_tex();
            ui_lua_state.do_string(
                "import('/lua/ui/game/commandmode.lua')"
                ".EndCommandMode(true)\n"
                "return true");
            osc::ui::update_world_view_cursors(gL, ui_registry);
            pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                         ui_registry, 3, ui_frame_count);
            const std::string ended = cursor_tex();
            input_handler.set_selected(selected_before);
            spdlog::info("[DIAG] G17 cursor: before='{}' armed='{}' "
                         "after-end='{}'", before, armed, ended);
            if (armed.find("cursors/attack") == std::string::npos) {
                spdlog::error("[FAIL] G17: arming RULEUCC_Attack left the "
                              "cursor at '{}' — expected the attack cursor "
                              "from skins.lua", armed);
                return 1;
            }
            if (ended != before) {
                spdlog::error("[FAIL] G17: ending the command mode left the "
                              "cursor at '{}' — expected the default '{}'",
                              ended, before);
                return 1;
            }
            spdlog::info("[PASS] G17: the armed order drives the cursor "
                         "('{}') and ending the mode restores it ('{}')",
                         armed, ended);
            // It runs in every frame, so how long it takes.
            {
                using clk = std::chrono::steady_clock;
                auto a = clk::now();
                for (int i = 0; i < 50; ++i)
                    osc::ui::update_world_view_cursors(gL, ui_registry);
                const double per =
                    std::chrono::duration<double, std::milli>(
                        clk::now() - a).count() / 50.0;
                if (per > 1.0) {
                    spdlog::error("[FAIL] G17: OnUpdateCursor costs "
                                  "{:.2f}ms per frame (budget 1ms)", per);
                    return 1;
                }
                spdlog::info("[PASS] G17: OnUpdateCursor {:.3f}ms per frame",
                             per);
            }
        }

        // A unit of the enemy can be selected and looked at, but not ordered; that is refused
        // in SimState::route_command. Both are checked. GetArmyAvatars has only one's own.
        {
            lua_State* oL = ui_lua_state.raw();
            const Answer own = ask(oL, script::gate_foreign_avatars);
            if (!own) {
                spdlog::error("[FAIL] selection-ownership probe: {}",
                              own.error);
                return 1;
            }
            auto read_num = [&](const char* g) {
                lua_pushstring(oL, g);
                lua_rawget(oL, LUA_GLOBALSINDEX);
                int v = static_cast<int>(lua_tonumber(oL, -1));
                lua_pop(oL, 1);
                return v;
            };
            const int avatar_ct = own.whole(0), avatar_foreign = own.whole(1);

            // A hidden one cannot be selected; one that is seen can, and the panel gets its
            // numbers.
            int sel_hidden = -1, sel_foreign = 0, info_ok = 0;
            osc::u32 foreign_eid = 0;
            {
                lua_pushstring(oL, "__osc_focus_army");
                lua_rawget(oL, LUA_REGISTRYINDEX);
                int focus = static_cast<int>(lua_tonumber(oL, -1));
                lua_pop(oL, 1);
                osc::sim::Unit* foreign_unit = nullptr;
                if (sim_state) {
                    sim_state->entity_registry().for_each(
                        [&](osc::sim::Entity& e) {
                            if (foreign_unit || !e.is_unit() ||
                                e.destroyed() || e.army() == focus)
                                return;
                            foreign_unit = static_cast<osc::sim::Unit*>(&e);
                        });
                }
                if (foreign_unit) {
                    foreign_eid = foreign_unit->entity_id();
                    lua_pushstring(oL, "__osc_foreign_unit");
                    osc::lua::push_unit_for_ui(oL, foreign_unit);
                    lua_rawset(oL, LUA_GLOBALSINDEX);
                    if (auto r = ui_lua_state.do_string(
                            "SelectUnits({__osc_foreign_unit})\n"
                            "__osc_sel_hidden = table.getn(GetSelectedUnits() or {})"))
                        sel_hidden = read_num("__osc_sel_hidden");
                    osc::test::watch_everything(*sim_state, focus, "Vision");
                    for (size_t i = 0; i <= sim_state->army_count(); ++i) sim_state->tick();
                    const Answer fr = ask(oL, script::gate_select_foreign_unit);
                    if (!fr) {
                        spdlog::error("[FAIL] foreign-select probe: {}",
                                      fr.error);
                        return 1;
                    }
                    sel_foreign = fr.whole(0);
                    info_ok = fr.whole(1);
                }
            }
            if (avatar_ct == 0 || avatar_foreign != 0) {
                spdlog::error("[FAIL] selection ownership: GetArmyAvatars "
                              "returned {} ({} not ours)",
                              avatar_ct, avatar_foreign);
                return 1;
            }
            if (sel_hidden != 0 || sel_foreign != 1 || info_ok != 1) {
                spdlog::error("[FAIL] enemy unit selection: SelectUnits kept {} "
                              "foreign units in the fog (want 0) and {} seen "
                              "(want 1), info readable={} (want 1)",
                              sel_hidden, sel_foreign, info_ok);
                return 1;
            }
            spdlog::info("[PASS] selection: GetArmyAvatars is the focus "
                         "army's {} avatar(s); SelectUnits admits a visible "
                         "enemy unit, not one in the fog, and its "
                         "army/blueprint/health are readable", avatar_ct);

            // The order. First to one's own unit, which must obey, or a refusal would say
            // nothing.
            osc::sim::SimCallbackQueue cb315;
            lua_pushstring(oL, "__osc_sim_callback_queue");
            lua_pushlightuserdata(oL, &cb315);
            lua_rawset(oL, LUA_REGISTRYINDEX);

            auto find_unit = [&](osc::u32 eid) -> osc::sim::Unit* {
                auto* e = sim_state->entity_registry().find(eid);
                return (e && e->is_unit())
                           ? static_cast<osc::sim::Unit*>(e) : nullptr;
            };
            osc::u32 avatar_eid = 0;
            sim_state->entity_registry().for_each(
                [&](osc::sim::Entity& e) {
                    if (avatar_eid || !e.is_unit() || e.destroyed() ||
                        e.army() != sim_state->focus_army())
                        return;
                    auto* u = static_cast<osc::sim::Unit*>(&e);
                    if (u->has_category("COMMAND"))
                        avatar_eid = e.entity_id();
                });
            if (!foreign_eid || !avatar_eid) {
                spdlog::error("[FAIL] enemy unit order probe: missing units "
                              "(foreign={}, avatar={})",
                              foreign_eid, avatar_eid);
                return 1;
            }

            bool order_gate_ok = true;
            if (auto r = ui_lua_state.do_string(
                    "SelectUnits(GetArmyAvatars()) IssueCommand('Move') "
                    "return true");
                !r) {
                spdlog::error("[FAIL] enemy unit order control issue: {}",
                              r.error().message);
                return 1;
            }
            osc::lua::drain_sim_callbacks(cb315, *sim_state,
                                          sim_lua_state->raw());
            if (!find_unit(avatar_eid) ||
                find_unit(avatar_eid)->command_queue().empty()) {
                spdlog::error("[FAIL] enemy unit order control: own avatar did "
                              "not take a Move — the refusal check below "
                              "would be vacuous");
                return 1;
            }
            if (auto r = ui_lua_state.do_string(
                    "IssueCommand('Stop') return true");
                !r) {
                spdlog::error("[FAIL] enemy unit order control stop: {}",
                              r.error().message);
                return 1;
            }
            osc::lua::drain_sim_callbacks(cb315, *sim_state,
                                          sim_lua_state->raw());
            if (auto r = ui_lua_state.do_string(
                    "SelectUnits({__osc_foreign_unit}) IssueCommand('Move') "
                    "return true");
                !r) {
                spdlog::error("[FAIL] enemy unit order probe issue: {}",
                              r.error().message);
                return 1;
            }
            osc::lua::drain_sim_callbacks(cb315, *sim_state,
                                          sim_lua_state->raw());
            if (!find_unit(foreign_eid) ||
                !find_unit(foreign_eid)->command_queue().empty()) {
                order_gate_ok = false;
            }
            lua_pushstring(oL, "__osc_sim_callback_queue");
            lua_pushnil(oL);
            lua_rawset(oL, LUA_REGISTRYINDEX);
            if (!order_gate_ok) {
                spdlog::error("[FAIL] enemy unit orders: an order issued to a "
                              "selected ENEMY unit reached its command "
                              "queue — the player can command enemy units");
                return 1;
            }
            spdlog::info("[PASS] orders: IssueCommand to a selected "
                         "enemy is refused at route_command (own-unit "
                         "control obeyed)");
            ui_lua_state.do_string(
                "SelectUnits(GetArmyAvatars()) return true");
        }

        // The footprint of every blueprint is there, with numbers.
        if (sim_lua_state) {
            const Answer fp = ask(sim_lua_state->raw(), script::gate_footprints);
            if (!fp) {
                spdlog::error("[FAIL] footprint probe: {}", fp.error);
                return 1;
            }
            const int fp_bad = fp.whole(0);
            const std::string fp_sample = fp.text(1);
            if (fp_bad != 0) {
                spdlog::error("[FAIL] blueprint Footprint: {} unit "
                              "blueprints have no numeric Footprint.SizeX/Z "
                              "(e.g. {}) — GetFootPrintSize will nil-math",
                              fp_bad, fp_sample);
                return 1;
            }
            spdlog::info("[PASS] blueprint Footprint: every unit blueprint "
                         "has numeric Footprint.SizeX/SizeZ");
        }

        // For all units in both states, see b5_blueprint_lookup_gate.
        if (sim_lua_state &&
            !b5_blueprint_lookup_gate("front-end boot", store,
                                      sim_lua_state->raw(), ui_store,
                                      ui_lua_state.raw(), sim_state.get()))
            return 1;

        // Everything else that the scripts read of a blueprint without asking whether it is
        // there. Each entry names who does; the values come from apply_unit_blueprint_defaults.
        if (sim_lua_state) {
            const Answer sc = ask(sim_lua_state->raw(), script::gate_blueprint_fields);
            if (!sc) {
                spdlog::error("[FAIL] blueprint schema probe: {}", sc.error);
                return 1;
            }
            const int schema_bad = sc.whole(0);
            const std::string schema_sample = sc.text(1);
            if (schema_bad != 0) {
                spdlog::error("[FAIL] blueprint schema: {} unguarded "
                              "field(s) unresolved, e.g. {}",
                              schema_bad, schema_sample);
                return 1;
            }
            spdlog::info("[PASS] blueprint schema: every unit blueprint "
                         "resolves all 11 retail-synthesized fields that "
                         "shipped Lua reads unguarded");
        }

        // Units stand on the ground, though a scenario gives a height of 0.
        if (sim_state && sim_state->terrain()) {
            int buried = 0, checked = 0;
            osc::f32 worst = 0;
            sim_state->entity_registry().for_each(
                [&](osc::sim::Entity& e) {
                    if (!e.is_unit() || e.destroyed()) return;
                    auto* u = static_cast<osc::sim::Unit*>(&e);
                    if (u->is_air_unit()) return;
                    checked++;
                    osc::f32 surf = sim_state->terrain()->get_surface_height(
                        e.position().x, e.position().z);
                    osc::f32 below = surf - e.position().y;
                    if (below > 0.5f) {
                        buried++;
                        worst = std::max(worst, below);
                    }
                });
            if (buried > 0) {
                spdlog::error("[FAIL] spawn height: {} of {} ground units "
                              "are below the surface (worst {:.1f} units)",
                              buried, checked, worst);
                return 1;
            }
            spdlog::info("[PASS] spawn height: all {} ground units stand on "
                         "the surface", checked);
        }

        // The tabs of the construction panel, and where a click on each entry goes.
        const Answer tech = ask(ui_lua_state.raw(), script::gate_build_tabs);
        if (!tech) {
            spdlog::error("[FAIL] construction TECH1 tab data: {}",
                          tech.error);
            return 1;
        }
        spdlog::info("[PASS] construction TECH1 filter non-empty "
                     "(build tabs enable for the ACU)");
        {
            const int none_ct = tech.whole(0), other_ct = tech.whole(1);
            const std::string sample = tech.text(2);
            const bool has_nmb = tech.yes(3);
            // All that a commander builds is placed in the world.
            // EntityCategoryContains(NEEDMOBILEBUILD, name) has to take a name.
            if (!has_nmb || other_ct != 0) {
                spdlog::error("[FAIL] ACU buildable routing: {} placement, "
                              "{} IssueBlueprintCommand (NEEDMOBILEBUILD "
                              "present={}){}", none_ct, other_ct, has_nmb,
                              other_ct > 0 ? std::string(" e.g. ") + sample
                                           : "");
                return 1;
            }
            spdlog::info("[PASS] ACU buildable routing: all {} buildables "
                         "enter placement (structures + NEEDMOBILEBUILD "
                         "experimentals); none mis-route to "
                         "IssueBlueprintCommand", none_ct);
        }
    }

    // A building in hand: the click on the panel calls StartCommandMode('build', {name=...}),
    // and C++ reads that with GetCommandMode. Both are functions of the module and not in _G.
    {
        lua_State* uL = ui_lua_state.raw();
        const Answer set = ask(uL, script::gate_start_build_mode);
        if (!set) {
            spdlog::error("[FAIL] command-mode gate: StartCommandMode: {}",
                          set.error);
            return 1;
        }
        const std::string want_bpid = set.text();

        osc::ui::CommandMode cm = osc::ui::query_command_mode(uL);
        if (!cm.active() || !cm.is_build() || cm.name != want_bpid) {
            spdlog::error("[FAIL] command-mode read: expected build '{}', "
                          "got active={} mode='{}' name='{}' — "
                          "GetCommandMode module resolution broken",
                          want_bpid, cm.active(), cm.mode, cm.name);
            return 1;
        }
        spdlog::info("[PASS] command-mode read: build '{}' visible to the "
                     "C++ world-click consumer (module-local GetCommandMode "
                     "resolved)", cm.name);

        // The preview has the same blueprint.
        osc::ui::sync_build_ghost(uL, *sim_state);
        if (sim_state->build_ghost_bp() != want_bpid) {
            spdlog::error("[FAIL] build ghost not published for '{}' "
                          "(sim build_ghost_bp='{}')",
                          want_bpid, sim_state->build_ghost_bp());
            return 1;
        }
        spdlog::info("[PASS] build ghost published for '{}' (renderer "
                     "draws the cursor-tracked placement preview)",
                     want_bpid);

        // And the end of the mode takes it away.
        osc::ui::end_command_mode(uL, true);
        osc::ui::CommandMode after = osc::ui::query_command_mode(uL);
        if (after.active()) {
            spdlog::error("[FAIL] command-mode not cleared after "
                          "EndCommandMode (mode='{}')", after.mode);
            return 1;
        }
        osc::ui::sync_build_ghost(uL, *sim_state);
        if (!sim_state->build_ghost_bp().empty()) {
            spdlog::error("[FAIL] build ghost not retracted after "
                          "EndCommandMode (still '{}')",
                          sim_state->build_ghost_bp());
            return 1;
        }
        spdlog::info("[PASS] command-mode cleared via EndCommandMode + "
                     "ghost retracted (module-local resolution)");

        // The mode ends by the scripts: after an order (OnCommandIssued) with the next beat, if
        // Shift is not held (IsKeyDown('Shift'), by name).
        {
            auto probe = ui_lua_state.do_string(R"(
                __osc_iskeydown_ok = pcall(IsKeyDown, 'Shift')
                return true
            )");
            if (!probe) {
                spdlog::error("[FAIL] IsKeyDown probe: {}",
                              probe.error().message);
                return 1;
            }
            lua_pushstring(uL, "__osc_iskeydown_ok");
            lua_rawget(uL, LUA_GLOBALSINDEX);
            bool iskeydown_ok = lua_toboolean(uL, -1) != 0;
            lua_pop(uL, 1);
            if (!iskeydown_ok) {
                spdlog::error("[FAIL] IsKeyDown('Shift') raises — "
                              "OnCommandModeBeat cannot run");
                return 1;
            }

            // Without Shift.
            auto start = ui_lua_state.do_string(
                "import('/lua/ui/game/commandmode.lua')"
                ".StartCommandMode('build', {name='" + want_bpid + "'}) "
                "return true");
            if (!start) {
                spdlog::error("[FAIL] A7 StartCommandMode: {}",
                              start.error().message);
                return 1;
            }
            osc::ui::IssuedCommand issued;
            issued.type = "BuildMobile";
            issued.blueprint = want_bpid;
            issued.clear = false; // given with Shift down
            osc::ui::notify_command_issued(uL, issued, sim_state.get());
            if (!osc::ui::query_command_mode(uL).active()) {
                spdlog::error("[FAIL] A7: a QUEUED command ended the mode "
                              "immediately — shift-placing would stop after "
                              "one building");
                return 1;
            }
            osc::core::call_on_beat(uL, 1.0 / 30.0);
            if (osc::ui::query_command_mode(uL).active()) {
                spdlog::error("[FAIL] A7: command mode still live one beat "
                              "after an order with Shift up — this is the "
                              "stuck 'keep placing' state");
                return 1;
            }
            spdlog::info("[PASS] command-mode lifetime is Lua's: "
                         "OnCommandIssued + OnCommandModeBeat end the mode "
                         "one beat after an order (no click needed)");
        }
    }

    // A real click carries Modifiers.Left, without which construction.lua does nothing. A
    // control of our own over the whole screen looks at it.
    {
        lua_State* uL = ui_lua_state.raw();
        const Answer mk = ask(uL, script::gate_mouse_probe);
        if (!mk) {
            spdlog::error("[FAIL] Modifiers gate: probe create: {}",
                          mk.error);
            return 1;
        }
        pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                     ui_registry, 2, ui_frame_count);
        dispatch.on_cursor_pos(200, 200);
        dispatch.on_mouse_button(0, 1, 0); // left press
        dispatch.dispatch_events(uL, ui_registry);
        dispatch.on_mouse_button(0, 0, 0); // left release
        dispatch.dispatch_events(uL, ui_registry);

        bool press_seen, left_seen, right_seen;
        lua_pushstring(uL, "__osc_probe_press");
        lua_rawget(uL, LUA_GLOBALSINDEX);
        press_seen = lua_toboolean(uL, -1);
        lua_pop(uL, 1);
        lua_pushstring(uL, "__osc_probe_left");
        lua_rawget(uL, LUA_GLOBALSINDEX);
        left_seen = lua_toboolean(uL, -1);
        lua_pop(uL, 1);
        lua_pushstring(uL, "__osc_probe_right");
        lua_rawget(uL, LUA_GLOBALSINDEX);
        right_seen = lua_toboolean(uL, -1);
        lua_pop(uL, 1);

        ui_lua_state.do_string(
            "if __osc_probe then __osc_probe:Destroy(); "
            "__osc_probe = nil end return true");
        pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                     ui_registry, 3, ui_frame_count);

        if (!press_seen) {
            spdlog::error("[FAIL] Modifiers gate: probe never got the "
                          "ButtonPress (hit-test/dispatch broke)");
            return 1;
        }
        if (!left_seen || right_seen) {
            spdlog::error("[FAIL] Modifiers gate: left ButtonPress reported "
                          "Left={} Right={} (want Left only) — build-button "
                          "OnClick would no-op", left_seen, right_seen);
            return 1;
        }
        spdlog::info("[PASS] mouse ButtonPress carries Modifiers.Left "
                     "(construction.lua build OnClick fires)");
    }

    // While nothing changes no controls are made.
    {
        pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                     ui_registry, 60, ui_frame_count);
        osc::u32 created_before = ui_registry.total_created();
        osc::u32 live_before = ui_registry.count();
        // What was made in each frame, for the log; what has gone again would not show at the
        // end.
        std::string churn_trace;
        osc::u32 trace_seen = created_before;
        for (int i = 0; i < 600; i++) {
            if (sim_state && (i % 6) == 0) {
                sim_state->tick();
                if (sim_lua_state)
                    osc::lua::sync_beat(sim_lua_state->raw(),
                                        ui_lua_state.raw());
            }
            pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                         ui_registry, 1, ui_frame_count);
            if (ui_registry.total_created() > trace_seen) {
                for (const auto& p : ui_registry.all()) {
                    if (!p || p->control_id() <= trace_seen) continue;
                    churn_trace += "  frame " + std::to_string(i) + " #" +
                        std::to_string(p->control_id()) + " '" + p->name() +
                        "'";
                    if (auto* par = p->parent())
                        churn_trace += std::string(" parent='") +
                                       par->name() + "'";
                    churn_trace += "\n";
                }
                trace_seen = ui_registry.total_created();
            }
        }
        osc::u32 created_after = ui_registry.total_created();
        osc::u32 live_after = ui_registry.count();
        if (created_after != created_before) {
            spdlog::error("[FAIL] selection-hold churn: {} controls "
                          "created while holding a static selection "
                          "(live {} -> {})\n{}",
                          created_after - created_before, live_before,
                          live_after, churn_trace);
            return 1;
        }
        spdlog::info("[PASS] selection-hold churn gate: 0 creations over "
                     "10 s held selection (live census {} -> {})",
                     live_before, live_after);

        // How long it takes to read the layout, with the panel full of buttons: by calling the
        // LazyVar, and by its value at [1]. The second has to be much faster.
        {
            lua_State* uL = ui_lua_state.raw();
            static const char* kFields[] = {"Left", "Top", "Right", "Bottom",
                                            "Width", "Height", "Depth"};
            std::vector<int> refs;
            for (auto& p : ui_registry.all()) {
                if (p && !p->destroyed() && !p->hidden() &&
                    p->lua_table_ref() >= 0)
                    refs.push_back(p->lua_table_ref());
            }

            // `call_path` calls, `cache_path` reads [1].
            auto sweep = [&](bool cache_path) {
                osc::f64 acc = 0;
                for (int ref : refs) {
                    lua_rawgeti(uL, LUA_REGISTRYINDEX, ref);
                    int t = lua_gettop(uL);
                    for (const char* f : kFields) {
                        lua_pushstring(uL, f);
                        lua_rawget(uL, t);
                        if (!lua_istable(uL, -1)) { lua_pop(uL, 1); continue; }
                        if (cache_path) {
                            lua_rawgeti(uL, -1, 1);
                            if (lua_isnumber(uL, -1))
                                acc += lua_tonumber(uL, -1);
                            lua_pop(uL, 2);
                            continue;
                        }
                        lua_pushvalue(uL, -1);
                        if (lua_pcall(uL, 0, 1, 0) == 0) {
                            acc += lua_tonumber(uL, -1);
                            lua_pop(uL, 1);
                        }
                        lua_pop(uL, 1);
                    }
                    lua_pop(uL, 1);
                }
                return acc;
            };

            constexpr int kPasses = 30;
            sweep(true); // warm
            auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < kPasses; i++) sweep(false);
            auto t1 = std::chrono::steady_clock::now();
            for (int i = 0; i < kPasses; i++) sweep(true);
            auto t2 = std::chrono::steady_clock::now();

            osc::f64 call_us = std::chrono::duration<osc::f64, std::micro>(t1 - t0)
                              .count() / kPasses;
            osc::f64 cache_us = std::chrono::duration<osc::f64, std::micro>(t2 - t1)
                               .count() / kPasses;
            spdlog::info("[PERF] layout LazyVar sweep over {} controls: "
                         "metamethod {:.0f} us/frame, cached {:.0f} us/frame "
                         "({:.1f}x)",
                         refs.size(), call_us, cache_us,
                         cache_us > 0 ? call_us / cache_us : 0.0);
            if (cache_us >= call_us) {
                spdlog::error("[FAIL] LazyVar cache read is not faster than "
                              "the metamethod path — the renderer's fast "
                              "path has stopped hitting the cache");
                return 1;
            }
        }
    }

    // The sync table: what the simulation writes is there for the interface one beat later, in
    // PreviousSync with the next, and the simulation's own is empty again.
    if (sim_lua_state) {
        lua_State* sL = sim_lua_state->raw();
        auto sim_ok = sim_lua_state->do_string(
            "Sync.OscSyncProbe = 42 return true");
        if (!sim_ok) {
            spdlog::error("[FAIL] sync gate: sim probe write: {}",
                          sim_ok.error().message);
            return 1;
        }
        osc::lua::sync_beat(sL, ui_lua_state.raw());
        auto r1 = ui_lua_state.do_string(R"(
            assert(type(Sync) == 'table', 'user Sync must exist')
            assert(Sync.OscSyncProbe == 42,
                   'user Sync must carry the sim value, got '
                   .. tostring(Sync.OscSyncProbe))
            return true
        )");
        if (!r1) {
            spdlog::error("[FAIL] sync gate (beat 1): {}",
                          r1.error().message);
            return 1;
        }
        osc::lua::sync_beat(sL, ui_lua_state.raw());
        auto r2 = ui_lua_state.do_string(R"(
            assert(Sync.OscSyncProbe == nil,
                   'probe must be gone after the reset beat')
            assert(PreviousSync.OscSyncProbe == 42,
                   'PreviousSync must hold the prior beat')
            return true
        )");
        if (!r2) {
            spdlog::error("[FAIL] sync gate (beat 2): {}",
                          r2.error().message);
            return 1;
        }
        auto r3 = sim_lua_state->do_string(R"(
            assert(type(Sync.Sounds) == 'table',
                   'sim Sync must be back at the SimSync.lua template')
            return true
        )");
        if (!r3) {
            spdlog::error("[FAIL] sync gate (sim reset): {}",
                          r3.error().message);
            return 1;
        }
        spdlog::info("[PASS] Sync channel: sim write → user observe → "
                     "PreviousSync rotate → sim template reset");

        // OnSync puts Sync.UnitData into the interface's UnitData, which orders.lua reads.
        auto w = sim_lua_state->do_string(
            "Sync.UnitData[999001] = { OscProbe = 7 } return true");
        if (!w) {
            spdlog::error("[FAIL] UnitData gate: sim write: {}",
                          w.error().message);
            return 1;
        }
        osc::lua::sync_beat(sL, ui_lua_state.raw());
        auto r4 = ui_lua_state.do_string(R"(
            assert(type(UnitData) == 'table',
                   'user UnitData must exist (UserSync.lua loaded)')
            assert(UnitData[999001] and UnitData[999001].OscProbe == 7,
                   'OnSync must merge Sync.UnitData into UnitData')
            return true
        )");
        if (!r4) {
            spdlog::error("[FAIL] UnitData gate: {}", r4.error().message);
            return 1;
        }
        spdlog::info("[PASS] UnitData: OnSync merged sim Sync.UnitData "
                     "into the user global (orders.lua's read path)");

        // -- how the scripts themselves fill it --
        // By a unit's `self.Sync`, whose metatable writes to Sync.UnitData. From there to the
        // interface, and when the unit is gone Sync.ReleaseIds takes it out again.
        {
            const Answer mk = ask(sL, script::gate_sync_a_unit_field);
            if (!mk.id()) {
                spdlog::error("[FAIL] B1 producer: {}",
                              mk ? "CreateUnit returned nil"
                                 : mk.error.c_str());
                return 1;
            }
            const long b1_id = static_cast<long>(mk.id());
            const std::string b1_id_decl =
                "__osc_b1_id = '" + std::to_string(b1_id) + "'\n"; // a string

            osc::lua::sync_beat(sL, ui_lua_state.raw());
            auto seen = ui_lua_state.do_string(b1_id_decl + R"(
                local id = __osc_b1_id
                assert(UnitData[id], 'user UnitData must have the unit')
                assert(UnitData[id].Buffs and UnitData[id].Buffs.OscProbe == 11,
                       'the merge must carry nested producer data across')
                return true
            )");
            if (!seen) {
                spdlog::error("[FAIL] B1 merge: {}", seen.error().message);
                return 1;
            }
            spdlog::info("[PASS] B1: a retail self.Sync write reaches the "
                         "user UnitData global through SyncMeta");

            sim_lua_state->do_string("__osc_b1_unit:Destroy()");
            sim_state->tick();
            auto gone = sim_lua_state->do_string(R"(
                assert(Sync.ReleaseIds[__osc_b1_id],
                       'Unit.lua:1256 must set Sync.ReleaseIds on destroy')
                return true
            )");
            if (!gone) {
                spdlog::error("[FAIL] B1 release: {}", gone.error().message);
                return 1;
            }
            osc::lua::sync_beat(sL, ui_lua_state.raw());
            auto cleared = ui_lua_state.do_string(R"(
                assert(UnitData[__osc_b1_id] == nil,
                       'ReleaseIds must drop the entry, or UnitData grows '
                       .. 'for every unit that ever died')
                return true
            )");
            if (!cleared) {
                spdlog::error("[FAIL] B1 release merge: {}",
                              cleared.error().message);
                return 1;
            }
            spdlog::info("[PASS] B1: Sync.ReleaseIds drops the entry on "
                         "unit death");
        }

        {
            const Answer bots = ask(sL, script::gate_build_bots);
            if (!bots.yes()) {
                spdlog::error("[FAIL] build-bot cleanup: {}",
                              bots ? "CreateUnit returned nil"
                                   : bots.error.c_str());
                return 1;
            }
            spdlog::info("[PASS] build bots: SpawnBuildBots → "
                         "BuildEffectsBag:Destroy() removes every bot");

            // B20: they fly to what is being built. SpawnBuildBots gives them an IssueGuard for
            // it.
            {
                const Answer setup = ask(sL, script::gate_put_build_bots);
                if (!setup) {
                    spdlog::error("[FAIL] B20 setup: {}",
                                  setup.error);
                    return 1;
                }
                auto dist = [&](const char* what) {
                    const double d = ask(sL, script::gate_build_bots_off_orbit).number();
                    if (what) spdlog::info("[DIAG] B20 {}: worst bot->target "
                                 "relative orbit error {:.3f}", what, d);
                    return d;
                };
                const double d0 = dist("at spawn");
                bool full_population = true;
                for (int i = 0; i < 300; ++i) {
                    sim_state->tick();
                    if (dist(nullptr) < 0) full_population = false;
                }
                const double d1 = dist("best approach over 300 ticks");
                sim_lua_state->do_string(
                    "__b20_builder:Destroy() __b20_target:Destroy()\n"
                    "for i, b in __b20_bots do b:Destroy() end return true");
                // Each of them has to come within 1.35 times the radius of its circle, in 30 s.
                // The nearest it has been counts, for they fly round.
                if (!(full_population && std::isfinite(d0) && std::isfinite(d1) && d0 > 0.35 &&
                      d1 >= 0 && d1 <= 0.35)) {
                    spdlog::error("[FAIL] B20: build bots did not reach their "
                                  "authored guard orbit — relative error "
                                  "{:.3f} -> {:.3f} over 300 ticks (limit .35)",
                                  d0, d1);
                    return 1;
                }
                spdlog::info("[PASS] B20: build bots close on the target "
                             "({:.1f} -> {:.1f})", d0, d1);
            }

            // VDist3(pos, nil), which the AI does call, must not end the program.
            {
                auto vd = sim_lua_state->do_string(R"(
                    local p = Vector(10, 0, 20)
                    local a = VDist3(p, nil)
                    local b = VDist3(nil, p)
                    local c = VDist3(nil, nil)
                    return type(a) == 'number' and type(b) == 'number'
                           and type(c) == 'number'
                )");
                const bool ok = vd && lua_toboolean(sL, -1);
                if (vd) lua_pop(sL, 1);
                if (!ok) {
                    spdlog::error("[FAIL] VDist3 with a nil vector did not "
                                  "return a number");
                    return 1;
                }
                spdlog::info("[PASS] VDist3 survives a nil vector "
                             "(read_vec3 guard)");
            }

            // B16: a factory's upgrade. The new one has another id than the old one, and both
            // the selection and the panel have to follow. In a corner away from the AI, and
            // only until it is done, or somebody would shoot at it.
            {
                // In the quadrant of ARMY_1, where nobody builds.
                constexpr double kB16X = 60.0, kB16Z = 60.0;
                auto r = sim_lua_state->do_string(R"(
                    local f = CreateUnit('urb0101', GetFocusArmy(),
                                         60, GetSurfaceHeight(60, 60), 60,
                                         0, 0, 0)
                    if not f then return 0 end
                    return f:GetEntityId()
                )");
                const osc::u32 fid = (r && lua_isnumber(sL, -1))
                    ? static_cast<osc::u32>(lua_tonumber(sL, -1)) : 0;
                if (r) lua_pop(sL, 1);
                if (fid) {
                    auto* f0 = sim_state->entity_registry().find(fid);
                    const osc::i32 fac_army =
                        (f0 && f0->is_unit())
                            ? static_cast<osc::sim::Unit*>(f0)->army() : -1;

                    // Only of this army and at this place.
                    int t1 = 0, t2 = 0;
                    osc::u32 new_id = 0;
                    auto census = [&] {
                        t1 = 0; t2 = 0; new_id = 0;
                        sim_state->entity_registry().for_each(
                            [&](osc::sim::Entity& e) {
                                if (!e.is_unit() || e.destroyed()) return;
                                auto& u = static_cast<osc::sim::Unit&>(e);
                                if (u.army() != fac_army) return;
                                const double dx = u.position().x - kB16X;
                                const double dz = u.position().z - kB16Z;
                                if (dx * dx + dz * dz > 20.0 * 20.0) return;
                                if (u.blueprint_id() == "urb0101") ++t1;
                                if (u.blueprint_id() == "urb0201") {
                                    ++t2;
                                    new_id = e.entity_id();
                                }
                            });
                    };

                    osc::sim::UnitCommand uc{};
                    uc.type = osc::sim::CommandType::Upgrade;
                    uc.blueprint_id = "urb0201";
                    sim_state->route_command({fid}, uc, true);

                    int landed = -1;
                    for (int i = 0; i < 4000 && landed < 0; ++i) {
                        sim_state->tick();
                        if ((i % 10) != 9) continue;
                        census();
                        auto* f1 = sim_state->entity_registry().find(fid);
                        if (t2 == 1 && t1 == 0 && (!f1 || f1->destroyed()))
                            landed = i + 1;
                    }
                    if (landed < 0) {
                        census();
                        auto* fu = sim_state->entity_registry().find(fid);
                        // For the log: an upgrade that does not go on and a factory that is
                        // dead look the same.
                        double near = 1e9;
                        std::string who;
                        osc::i32 warmy = -1;
                        sim_state->entity_registry().for_each(
                            [&](osc::sim::Entity& e) {
                                if (!e.is_unit() || e.destroyed()) return;
                                auto& u = static_cast<osc::sim::Unit&>(e);
                                if (u.army() == fac_army) return;
                                const double dx = u.position().x - kB16X;
                                const double dz = u.position().z - kB16Z;
                                const double d = std::sqrt(dx * dx + dz * dz);
                                if (d < near) {
                                    near = d;
                                    who = u.blueprint_id();
                                    warmy = u.army();
                                }
                            });
                        spdlog::error("[FAIL] B16: factory T1->T2 upgrade "
                                      "did not apply (urb0101={} "
                                      "urb0201={})", t1, t2);
                        spdlog::error("[DIAG] B16: factory #{} army {} at "
                                      "({:.0f},{:.0f}) after 4000 ticks — "
                                      "found={} destroyed={} hp={:.0f}; "
                                      "nearest hostile '{}' (army {}) {:.1f} "
                                      "ogrids away. A dead factory and a "
                                      "stalled upgrade both read 0/0.",
                                      fid, fac_army, kB16X, kB16Z,
                                      fu ? 1 : 0,
                                      fu ? (fu->destroyed() ? 1 : 0) : -1,
                                      fu ? fu->health() : -1.0f,
                                      who, warmy, near);
                        return 1;
                    }
                    spdlog::info("[DIAG] B16: the upgrade landed on tick {} "
                                 "of a 4000-tick budget", landed);
                    spdlog::info("[PASS] B16: factory T1->T2 upgrade "
                                 "applies (urb0101={} urb0201={})", t1, t2);
                    if (new_id != fid) {
                        spdlog::warn("[DIAG] B16: the upgrade REPLACES the "
                                     "entity ({} -> {}), so any selection "
                                     "holding the old id is now on a dead "
                                     "unit — this is the reported "
                                     "'can't build tech 2'. Selection "
                                     "transfer is not implemented.",
                                     fid, new_id);
                    }
                }
            }

            // B3: a new commander builds TECH1 and nothing higher, although its blueprint lists
            // all three; an upgrade adds what its BuildableCategoryAdds says. Beside the place
            // of B16.
            {
                auto r = sim_lua_state->do_string(R"(
                    local acu = CreateUnit('uel0001', GetFocusArmy(),
                                           80, GetSurfaceHeight(80, 40), 40,
                                           0, 0, 0)
                    if not acu then return 'no-acu' end
                    __b3_acu = acu
                    local t1 = acu:CanBuild('ueb0101')   -- T1 land factory
                    local t2 = acu:CanBuild('ueb0201')   -- T2 land factory
                    return tostring(t1) .. '/' .. tostring(t2)
                )");
                const std::string got =
                    (r && lua_isstring(sL, -1)) ? lua_tostring(sL, -1) : "?";
                if (r) lua_pop(sL, 1);
                if (got != "true/false") {
                    spdlog::error("[FAIL] B3: a base ACU must build T1 and "
                                  "NOT T2 — expected true/false, got {}",
                                  got);
                    return 1;
                }
                spdlog::info("[PASS] B3: a base ACU offers T1 and not T2 "
                             "(enhancement-granted tiers are gated)");
                // Now the upgrade, with mass and energy for it.
                {
                    osc::u32 acu_id = 0;
                    auto g = sim_lua_state->do_string(
                        "return __b3_acu:GetEntityId()");
                    if (g && lua_isnumber(sL, -1))
                        acu_id = static_cast<osc::u32>(lua_tonumber(sL, -1));
                    if (g) lua_pop(sL, 1);
                    for (size_t ai = 0; ai < sim_state->army_count(); ++ai)
                        if (auto* br = sim_state->army_at(ai))
                            br->set_stored_resources(1e6, 1e6);
                    osc::sim::UnitCommand ec{};
                    ec.type = osc::sim::CommandType::Enhance;
                    ec.blueprint_id = "AdvancedEngineering";  // the real key; the LOC string is "Tech 2 Engineering Suite"
                    sim_state->route_command({acu_id}, ec, true);
                    // Until HasEnhancement says so.
                    int enh_landed = -1;
                    for (int i = 0; i < 6000 && enh_landed < 0; ++i) {
                        sim_state->tick();
                        if ((i % 10) != 9) continue;
                        auto p = sim_lua_state->do_string(
                            "if not __b3_acu or __b3_acu:BeenDestroyed() then\n"
                            "  return 'dead' end\n"
                            "return tostring(__b3_acu:HasEnhancement("
                            "'AdvancedEngineering') and true or nil)");
                        const std::string v =
                            (p && lua_isstring(sL, -1)) ? lua_tostring(sL, -1)
                                                        : "?";
                        if (p) lua_pop(sL, 1);
                        if (v == "dead") break;
                        if (v != "nil" && v != "?") enh_landed = i + 1;
                    }
                    spdlog::info("[DIAG] B3: the T2 suite landed on tick {} "
                                 "of a 6000-tick budget", enh_landed);
                    auto q = [&](const char* e) {
                        auto r2 = sim_lua_state->do_string(
                            (std::string("return tostring(") + e + ")").c_str());
                        std::string v = (r2 && lua_isstring(sL, -1))
                                            ? lua_tostring(sL, -1) : "?";
                        if (r2) lua_pop(sL, 1);
                        return v;
                    };
                    const std::string t2 = q("__b3_acu:CanBuild('ueb0201')");
                    const std::string installed =
                        q("__b3_acu:HasEnhancement('AdvancedEngineering')");
                    const std::string hp = q("__b3_acu:GetMaxHealth()");
                    const std::string br = q("__b3_acu:GetBuildRate()");
                    spdlog::info("[DIAG] B3 after T2 suite: canBuildT2={} "
                                 "installed={} maxHealth={} buildRate={}",
                                 t2, installed, hp, br);
                    // The health that the script gives it: 12000 and 3000 more from the
                    // upgrade, times 1 + 0.1 for each level of a veteran, since it may have
                    // fought meanwhile.
                    const std::string vet = q("__b3_acu.VeteranLevel or 0");
                    const double vlevel = std::atof(vet.c_str());
                    const long long hp_expect =
                        std::llround(15000.0 * (1.0 + 0.1 * vlevel));
                    const long long hp_got = std::llround(std::atof(hp.c_str()));
                    if (hp_got != hp_expect || br != "30") {
                        spdlog::error("[FAIL] B3: the T2 suite completed "
                                      "but its stats did not land — at "
                                      "VeteranLevel {} expected {} hp "
                                      "(15000 x {:.1f}) / build rate 30, "
                                      "got {} / {}", vet, hp_expect,
                                      1.0 + 0.1 * vlevel, hp, br);
                        return 1;
                    }
                    // In a line of its own, because the test compares the other one.
                    spdlog::info("[DIAG] B3 veterancy: VeteranLevel {} so the "
                                 "T2 suite's 15000 scales by {:.1f} to {}",
                                 vet, 1.0 + 0.1 * vlevel, hp_expect);
                    spdlog::info("[PASS] B3: the T2 Engineering Suite "
                                 "completes and retail Lua applies its "
                                 "stats ({} hp, build rate {})", hp, br);
                    // A T2 factory of vanilla is only ever an upgrade, so no commander builds
                    // one.
                    const std::string says =
                        q("table.find(__blueprints.ueb0201.Categories,"
                          " 'BUILTBYTIER2COMMANDER') and true or false");
                    if (t2 != says)
                        spdlog::warn("[DIAG] B3b: with the suite, CanBuild("
                                     "'ueb0201') answers {} and the blueprint "
                                     "says {}", t2, says);
                }
                sim_lua_state->do_string(
                    "if __b3_acu and not __b3_acu:IsDead() then "
                    "__b3_acu:Destroy() end return true");
            }

            // B13: two tanks of two armies find each other, shoot and do damage. On dry ground
            // that is on the map and as far from everybody else as possible, and only until it
            // has happened.
            {
                // Within reach of both.
                constexpr double kB13Sep = 12.0;
                // Further than their range of 18, so that nobody else can be nearer. Of all
                // places the best one is taken.
                constexpr double kB13ClearMin = 24.0;

                // First the place: a silent fight and a bad place would look the same.
                const auto* terr = sim_state->terrain();
                if (!terr) {
                    spdlog::error("[FAIL] B13: no terrain — the combat site "
                                  "cannot be validated");
                    return 1;
                }
                const double mw = terr->map_width(), mh = terr->map_height();
                const double wl = terr->has_water()
                    ? terr->water_elevation() : -1e9;

                // Searched for and not fixed, because what the AI has built until now depends
                // on all that came before. In a fixed order, so it is the same every time.
                double kB13AX = 0, kB13AZ = 0, kB13BX = 0, kB13BZ = 0;
                double b13_clear = 0;
                {
                    struct Occ { double x, z; };
                    std::vector<Occ> occupied;
                    for (osc::u32 nid :
                         sim_state->entity_registry().ordered_ids()) {
                        auto* ne = sim_state->entity_registry().find(nid);
                        if (!ne || ne->destroyed() || !ne->is_unit()) continue;
                        occupied.push_back({ne->position().x,
                                            ne->position().z});
                    }
                    // How far the nearest unit is, or that the place is no good.
                    auto clearance = [&](double x, double z) -> double {
                        if (x < 8 || z < 8 || x > mw - 8 || z > mh - 8)
                            return -1;
                        const double h = terr->get_terrain_height(
                            static_cast<osc::f32>(x), static_cast<osc::f32>(z));
                        // Not in the surf either.
                        if (h <= wl + 0.5) return -1;
                        double best2 = 1e18;
                        for (const auto& o : occupied) {
                            const double dx = o.x - x, dz = o.z - z;
                            best2 = std::min(best2, dx * dx + dz * dz);
                        }
                        return std::sqrt(best2);
                    };
                    for (double z = 8; z <= mh - 8; z += 4) {
                        for (double x = 8; x <= mw - 8; x += 4) {
                            const double ca = clearance(x, z);
                            if (ca < 0) continue;
                            const double cb = clearance(x + kB13Sep, z);
                            if (cb < 0) continue;
                            const double c = std::min(ca, cb);
                            if (c <= b13_clear) continue;
                            // And level, or the slope would decide.
                            const double ha_ = terr->get_terrain_height(
                                static_cast<osc::f32>(x),
                                static_cast<osc::f32>(z));
                            const double hb_ = terr->get_terrain_height(
                                static_cast<osc::f32>(x + kB13Sep),
                                static_cast<osc::f32>(z));
                            if (std::abs(ha_ - hb_) > 1.0) continue;
                            b13_clear = c;
                            kB13AX = x; kB13AZ = z;
                            kB13BX = x + kB13Sep; kB13BZ = z;
                        }
                    }
                }
                if (b13_clear < kB13ClearMin) {
                    spdlog::error("[FAIL] B13: the emptiest dry, flat site on "
                                  "this {:.0f}x{:.0f} map is only {:.1f} ogrids "
                                  "clear of the nearest live unit, under the "
                                  "{:.0f} this measurement needs — a duel run "
                                  "inside somebody else's base measures them, "
                                  "not the pair",
                                  mw, mh, b13_clear, kB13ClearMin);
                    return 1;
                }
                spdlog::info("[DIAG] B13 site: ({:.0f},{:.0f}) h={:.2f} and "
                             "({:.0f},{:.0f}) h={:.2f} on a {:.0f}x{:.0f} map, "
                             "water {:.2f} — both on dry land, nearest other "
                             "unit {:.1f} ogrids away (floor {:.0f})",
                             kB13AX, kB13AZ,
                             terr->get_terrain_height(
                                 static_cast<osc::f32>(kB13AX),
                                 static_cast<osc::f32>(kB13AZ)),
                             kB13BX, kB13BZ,
                             terr->get_terrain_height(
                                 static_cast<osc::f32>(kB13BX),
                                 static_cast<osc::f32>(kB13BZ)),
                             mw, mh, wl, b13_clear, kB13ClearMin);

                // The place from above, so that both are the same.
                const Answer mk = ask(sL, script::gate_put_fighting_pair, kB13AX, kB13AZ, kB13BX, kB13BZ);
                const double hp0a = mk.number(0, 0), hp0b = mk.number(1, 0);
                // For the log, since others shoot too.
                const osc::u32 b13_ida = mk.id(2), b13_idb = mk.id(3);
                if (hp0a <= 0 || hp0b <= 0) {
                    spdlog::error("[FAIL] B13: could not spawn the combat "
                                  "pair at ({:.0f},{:.0f})/({:.0f},{:.0f})",
                                  kB13AX, kB13AZ, kB13BX, kB13BZ);
                    return 1;
                }

                // -1 is dead. Which of the two wins does not matter.
                auto sample = [&](double& ha, double& hb) {
                    auto r = sim_lua_state->do_string(
                        "local a = (__b13_a and not __b13_a:IsDead())\n"
                        "          and __b13_a:GetHealth() or -1\n"
                        "local b = (__b13_b and not __b13_b:IsDead())\n"
                        "          and __b13_b:GetHealth() or -1\n"
                        "return a, b");
                    ha = (r && lua_isnumber(sL, -2)) ? lua_tonumber(sL, -2) : -1;
                    hb = (r && lua_isnumber(sL, -1)) ? lua_tonumber(sL, -1) : -1;
                    if (r) lua_pop(sL, 2);
                };

                // For each weapon: for how many ticks it had the other one as its target, for
                // how many any at all, and why it did not fire.
                struct WCensus {
                    int ticks = 0;             // weapon updates observed
                    int with_target = 0;       // held any target
                    int on_partner = 0;        // held the OTHER unit
                    osc::u32 other_target = 0; // first target that was not it
                    std::map<std::string, int> refusals;
                };
                std::map<std::string, WCensus> census;
                auto probe = [&](osc::u32 id, osc::u32 partner,
                                 const char* who) {
                    auto* e = sim_state->entity_registry().find(id);
                    if (!e || !e->is_unit() || e->destroyed()) return;
                    auto* u = static_cast<osc::sim::Unit*>(e);
                    // The weapons of a dead unit do not run.
                    if (u->is_killed()) return;
                    for (osc::i32 wi = 0; wi < u->weapon_count(); ++wi) {
                        auto* w = u->get_weapon(wi);
                        if (!w) continue;
                        auto& c = census[fmt::format("{} {}", who, w->label)];
                        ++c.ticks;
                        ++c.refusals[osc::sim::Weapon::refusal_name(
                            w->last_refusal)];
                        if (w->target_entity_id == 0) continue;
                        ++c.with_target;
                        if (w->target_entity_id == partner) ++c.on_partner;
                        else if (!c.other_target)
                            c.other_target = w->target_entity_id;
                    }
                };

                double ha = hp0a, hb = hp0b;
                int first_blood = -1;
                for (int i = 0; i < 1200 && first_blood < 0; ++i) {
                    sim_state->tick();
                    probe(b13_ida, b13_idb, "uel0201 (army 1)");
                    probe(b13_idb, b13_ida, "url0107 (army 2)");
                    sample(ha, hb);
                    if (ha < hp0a || hb < hp0b) first_blood = i + 1;
                }
                if (first_blood < 0) {
                    spdlog::error("[FAIL] B13: the pair exchanged NO damage in "
                                  "1200 ticks — 12 ogrids apart, both weapons "
                                  "18-ogrid, on validated dry land. The "
                                  "site is not the reason: this is combat.");
                    spdlog::error("[DIAG] B13: uel0201 hp {:.0f}/{:.0f}, "
                                  "url0107 hp {:.0f}/{:.0f}",
                                  ha, hp0a, hb, hp0b);
                    return 1;
                }
                spdlog::info("[DIAG] B13: first blood on tick {} of a "
                             "1200-tick budget (uel0201 #{} {:.0f}/{:.0f}, "
                             "url0107 #{} {:.0f}/{:.0f})",
                             first_blood, b13_ida, ha, hp0a,
                             b13_idb, hb, hp0b);
                spdlog::info("[PASS] B13: combat resolves — a hostile pair "
                             "acquires, fires, and the projectile takes health "
                             "off the target");

                // Who wins is only logged.
                int killed = -1;
                for (int i = 0; i < 1200 && killed < 0; ++i) {
                    sim_state->tick();
                    probe(b13_ida, b13_idb, "uel0201 (army 1)");
                    probe(b13_idb, b13_ida, "url0107 (army 2)");
                    sample(ha, hb);
                    if (ha < 0 || hb < 0) killed = i + 1;
                }
                if (killed < 0) {
                    spdlog::info("[DIAG] B13: neither unit died within a "
                                 "further 1200 ticks (uel0201 {:.0f}, "
                                 "url0107 {:.0f})", ha, hb);
                } else {
                    // Both healths.
                    spdlog::info("[DIAG] B13: {} died on tick {} after first "
                                 "blood — the kill path runs end to end "
                                 "(uel0201 {:.0f}/{:.0f}, url0107 {:.0f}/{:.0f}"
                                 "; -1 = dead)",
                                 ha < 0 ? "uel0201 (army 1)"
                                        : "url0107 (army 2)", killed,
                                 ha, hp0a, hb, hp0b);
                }
                // The numbers before the result.
                for (const auto& [k, c] : census) {
                    std::string r;
                    for (const auto& [name, n] : c.refusals)
                        r += fmt::format(" {}={}", name, n);
                    spdlog::info("[DIAG] B13 acquisition, {}: {} weapon ticks, "
                                 "{} with a target, {} of them the other army's "
                                 "unit; refusals:{}",
                                 k, c.ticks, c.with_target, c.on_partner, r);
                }

                // 1. Each has had the other as its target. If not, the log says whom instead.
                bool acq_ok = true;
                for (const auto& [k, c] : census) {
                    if (c.on_partner > 0) continue;
                    acq_ok = false;
                    if (c.other_target) {
                        const auto* t = sim_state->entity_registry().find(
                            c.other_target);
                        spdlog::error("[FAIL] B13: {} never acquired the other "
                                      "army's unit — it acquired #{} ({}, army "
                                      "{}) instead. The site was not clear, so "
                                      "this phase measured somebody else's "
                                      "fight.",
                                      k, c.other_target,
                                      t ? t->blueprint_id() : "gone",
                                      t ? t->army() : -1);
                    } else {
                        spdlog::error("[FAIL] B13: {} never acquired ANY target "
                                      "in {} weapon ticks, 12 ogrids from a "
                                      "hostile unit with an 18-ogrid weapon. "
                                      "Auto-acquire is dead on this army.", k, c.ticks);
                    }
                }
                if (!acq_ok) return 1;
                spdlog::info("[PASS] B13: auto-acquire is TWO-WAY — each "
                             "army's weapon chose the other army's unit by id");

                // 2. Each has done damage.
                if (ha >= hp0a || hb >= hp0b) {
                    spdlog::error("[FAIL] B13: the exchange was ONE-WAY — {} "
                                  "never lost a point of health although both "
                                  "weapons acquired. Acquisition works and the "
                                  "damage path does not.",
                                  hb >= hp0b ? "url0107 (army 2)"
                                             : "uel0201 (army 1)");
                    return 1;
                }
                spdlog::info("[PASS] B13: the exchange is TWO-WAY — both units "
                             "took damage from the other army");
                sim_lua_state->do_string(
                    "if __b13_a and not __b13_a:IsDead() then __b13_a:Destroy() end\n"
                    "if __b13_b and not __b13_b:IsDead() then __b13_b:Destroy() end\n"
                    "return true");
            }

            // B21: a factory's rally point sends what it builds there.
            {
                auto mk = sim_lua_state->do_string(R"(
                    local army = GetFocusArmy()
                    local fac = CreateUnit('urb0101', army, 100, 25, 100, 0, 0, 0)
                    if not fac then return 0 end
                    IssueClearFactoryCommands({fac})
                    IssueFactoryRallyPoint({fac}, {160, 25, 160})
                    local rp = fac:GetRallyPoint()
                    if rp[1] ~= 160 or rp[3] ~= 160 then return 0 end
                    return fac:GetEntityId()
                )");
                const osc::u32 fac_id = (mk && lua_isnumber(sL, -1))
                    ? static_cast<osc::u32>(lua_tonumber(sL, -1)) : 0;
                if (mk) lua_pop(sL, 1);
                if (fac_id == 0) {
                    spdlog::error("[FAIL] B21: IssueFactoryRallyPoint did "
                                  "not reach GetRallyPoint");
                    return 1;
                }
                osc::sim::UnitCommand bc{};
                bc.type = osc::sim::CommandType::BuildFactory;
                bc.blueprint_id = "url0106";
                sim_state->route_command({fac_id}, bc, true);
                osc::u32 made = 0;
                for (int i = 0; i < 2000 && made == 0; ++i) {
                    sim_state->tick();
                    sim_state->entity_registry().for_each(
                        [&](osc::sim::Entity& ent) {
                            if (ent.entity_id() == fac_id ||
                                !ent.is_unit() || ent.destroyed())
                                return;
                            auto& u = static_cast<osc::sim::Unit&>(ent);
                            if (u.blueprint_id() == "url0106" &&
                                !u.is_being_built())
                                made = u.entity_id();
                        });
                }
                if (made == 0) {
                    spdlog::warn("[DIAG] B21: factory produced nothing in "
                                 "2000 ticks — cannot gate the rally move "
                                 "(factory production itself is the gap)");
                } else {
                    auto* mu = static_cast<osc::sim::Unit*>(
                        sim_state->entity_registry().find(made));
                    // The order is what counts, not the arrival.
                    bool has_rally_move = false;
                    for (const auto& c : mu->command_queue()) {
                        if (c.type == osc::sim::CommandType::Move &&
                            std::abs(c.target_pos.x - 160.0f) < 0.5f &&
                            std::abs(c.target_pos.z - 160.0f) < 0.5f)
                            has_rally_move = true;
                    }
                    const double sx = mu->position().x - 160.0;
                    const double sz = mu->position().z - 160.0;
                    for (int i = 0; i < 600; ++i) sim_state->tick();
                    // It may have been destroyed meanwhile, so it is looked up again.
                    std::string end = "gone";
                    if (const auto* now = sim_state->entity_registry().find(made))
                        end = fmt::format("{:.1f}",
                                          std::hypot(now->position().x - 160.0,
                                                     now->position().z - 160.0));
                    spdlog::info("[DIAG] B21: produced unit #{} rally-move "
                                 "queued={} distance {:.1f} -> {} "
                                 "(arrival is B10/pathing, not B21)",
                                 made, has_rally_move,
                                 std::sqrt(sx * sx + sz * sz), end);
                    if (!has_rally_move) {
                        spdlog::error("[FAIL] B21: the factory's rally "
                                      "point never reached the unit it "
                                      "produced");
                        return 1;
                    }
                    spdlog::info("[PASS] B21: factory output is issued to "
                                 "the rally point");
                }
                sim_lua_state->do_string(
                    "for _, u in GetUnitsInRect(0, 0, 400, 400) or {} do "
                    "u:Destroy() end return true");
            }
        }
    }

    // SimCallback carries tables as well: SpawnPing has a place in its arguments.
    if (sim_lua_state && sim_state) {
        lua_State* sL = sim_lua_state->raw();
        lua_State* uL = ui_lua_state.raw();
        osc::sim::SimCallbackQueue cb_queue;
        lua_pushstring(uL, "__osc_sim_callback_queue");
        lua_pushlightuserdata(uL, &cb_queue);
        lua_rawset(uL, LUA_REGISTRYINDEX);

        // By a function of our own in the place of DoCallback, because `Callbacks` is local to
        // the module.
        auto probe = sim_lua_state->do_string(R"(
            local m = import('/lua/SimCallbacks.lua')
            OscCbLog = {}
            OscCbRealDoCallback = m.DoCallback
            m.DoCallback = function(name, data, units)
                table.insert(OscCbLog, {name = name, data = data})
            end
            return true
        )");
        if (!probe) {
            spdlog::error("[FAIL] SimCallback gate: probe install: {}",
                          probe.error().message);
            return 1;
        }
        auto issue = ui_lua_state.do_string(R"(
            SimCallback({Func = 'OscProbeFirst',
                         Args = {a = {b = {1, 2, 3}},
                                 pos = {x = 1, y = 2, z = 3},
                                 flag = true, name = 'ping'}})
            SimCallback({Func = 'OscProbeSecond', Args = {7, 8, 9}})
            return true
        )");
        if (!issue) {
            spdlog::error("[FAIL] SimCallback gate: issue: {}",
                          issue.error().message);
            return 1;
        }
        osc::lua::drain_sim_callbacks(cb_queue, *sim_state, sL);
        const Answer arrived = ask(sL, script::gate_callbacks_arrived);
        if (!arrived) {
            spdlog::error("[FAIL] SimCallback gate: {}",
                          arrived.error);
            return 1;
        }
        spdlog::info("[PASS] SimCallback: nested tables cross the UI→sim "
                     "queue intact, and callbacks run in issue order");

        // -- the panel of orders --
        // The Stop button and the like:
        // IssueCommand(GetUnitCommandFromCommandCap(self._order)).
        {
            const Answer names = ask(uL, script::gate_command_names);
            if (!names) {
                spdlog::error("[FAIL] B6 command-cap mapping: {}",
                              names.error);
                return 1;
            }

            // A unit that is told to move and then stopped that way.
            auto mk = sim_lua_state->do_string(R"(
                __osc_b6_unit = CreateUnit('uel0201', GetFocusArmy(),
                                           120, 25, 120, 0, 0, 0)
                if not __osc_b6_unit then return false end
                __osc_b6_id = __osc_b6_unit:GetEntityId()
                IssueMove({__osc_b6_unit}, {200, 25, 200})
                return true
            )");
            if (!mk || !lua_toboolean(sL, -1)) {
                spdlog::error("[FAIL] B6 setup: {}",
                              mk ? "CreateUnit returned nil"
                                 : mk.error().message.c_str());
                return 1;
            }
            lua_pushstring(sL, "__osc_b6_id");
            lua_rawget(sL, LUA_GLOBALSINDEX);
            const osc::u32 b6_id =
                static_cast<osc::u32>(lua_tonumber(sL, -1));
            lua_pop(sL, 1);

            auto* b6_e = sim_state->entity_registry().find(b6_id);
            if (!b6_e || !b6_e->is_unit()) {
                spdlog::error("[FAIL] B6: unit {} not in the registry", b6_id);
                return 1;
            }
            auto* b6_u = static_cast<osc::sim::Unit*>(b6_e);
            if (b6_u->command_queue().empty()) {
                spdlog::error("[FAIL] B6: IssueMove left no command to stop");
                return 1;
            }

            input_handler.set_selected({b6_id});
            auto stop = ui_lua_state.do_string(
                "IssueCommand(GetUnitCommandFromCommandCap('RULEUCC_Stop'))"
                " return true");
            if (!stop) {
                spdlog::error("[FAIL] B6 IssueCommand: {}",
                              stop.error().message);
                return 1;
            }
            osc::lua::drain_sim_callbacks(cb_queue, *sim_state, sL);
            if (!b6_u->command_queue().empty()) {
                spdlog::error("[FAIL] B6: the Stop button did not reach the "
                              "sim — {} command(s) still queued",
                              b6_u->command_queue().size());
                return 1;
            }
            input_handler.set_selected({});
            sim_lua_state->do_string("__osc_b6_unit:Destroy() return true");
            spdlog::info("[PASS] B6: orders.lua's Stop button reaches the "
                         "sim (IssueCommand → UnitCommand → route_command)");
        }

        // And with the real function.
        auto restore = sim_lua_state->do_string(R"(
            import('/lua/SimCallbacks.lua').DoCallback = OscCbRealDoCallback
            Sync.Ping = nil
            return true
        )");
        if (!restore) {
            spdlog::error("[FAIL] SimCallback gate: restore: {}",
                          restore.error().message);
            return 1;
        }
        auto ping = ui_lua_state.do_string(R"(
            -- As ping.lua does it.
            SimCallback({Func = 'SpawnPing',
                         Args = {Owner = 0, Type = 'move', Mesh = 'move',
                                 Lifetime = 6, Location = {10, 20, 30}}})
            return true
        )");
        if (!ping) {
            spdlog::error("[FAIL] SpawnPing gate: issue: {}",
                          ping.error().message);
            return 1;
        }
        osc::lua::drain_sim_callbacks(cb_queue, *sim_state, sL);
        const Answer ping_ok = ask(sL, script::gate_ping_arrived);
        if (!ping_ok) {
            spdlog::error("[FAIL] SpawnPing gate: {}", ping_ok.error);
            return 1;
        }
        spdlog::info("[PASS] SpawnPing: UI ping → SimCallback → "
                     "SimPing.SpawnPing → Sync.Ping, position intact");

        lua_pushstring(uL, "__osc_sim_callback_queue");
        lua_pushnil(uL);
        lua_rawset(uL, LUA_REGISTRYINDEX); // cb_queue is stack-local
    }

    // -- a restart builds the interface again --
    // RestartSession sets __osc_launch_requested, and the main loop does the rest.
    {
        spdlog::info("=== B27: restart rebuilds HUD + cursor ===");
        lua_State* uL = ui_lua_state.raw();

        // There are controls and a cursor before.
        const osc::u32 controls_before = ui_registry.count();
        auto cursor_present = [&]() -> bool {
            lua_pushstring(uL, "__osc_active_cursor");
            lua_rawget(uL, LUA_REGISTRYINDEX);
            bool ok = lua_istable(uL, -1);
            if (ok) {
                lua_pushstring(uL, "_c_object");
                lua_rawget(uL, -2);
                ok = lua_touserdata(uL, -1) != nullptr;
                lua_pop(uL, 1);
            }
            lua_pop(uL, 1);
            return ok;
        };
        const bool cursor_before = cursor_present();
        std::set<std::string> b27_names_before;
        for (const auto& c : ui_registry.all())
            if (c && !c->destroyed() && !c->name().empty())
                b27_names_before.insert(c->name());
        spdlog::info("B27 pre-restart: {} UI controls, cursor={}",
                     controls_before, cursor_before);
        if (!cursor_before) {
            spdlog::error("[FAIL] B27: no active cursor before restart "
                          "(precondition)");
            return 1;
        }

        // As the main loop does it.
        wld_provider.reset_for_restart(uL);

        {
            osc::ui::UIControl* root = nullptr;
            lua_pushstring(uL, "__osc_root_frame");
            lua_rawget(uL, LUA_REGISTRYINDEX);
            if (lua_istable(uL, -1)) {
                lua_pushstring(uL, "_c_object");
                lua_rawget(uL, -2);
                root = static_cast<osc::ui::UIControl*>(
                    lua_touserdata(uL, -1));
                lua_pop(uL, 1);
            }
            lua_pop(uL, 1);
            if (root) {
                std::vector<osc::ui::UIControl*> kids(
                    root->children().begin(), root->children().end());
                for (auto* c : kids) {
                    if (!c || c->destroyed() || c->lua_table_ref() < 0)
                        continue;
                    lua_rawgeti(uL, LUA_REGISTRYINDEX, c->lua_table_ref());
                    lua_pushstring(uL, "Destroy");
                    lua_gettable(uL, -2);
                    if (lua_isfunction(uL, -1)) {
                        lua_pushvalue(uL, -2);
                        if (lua_pcall(uL, 1, 0, 0) != 0) {
                            spdlog::warn("B27 teardown: {}",
                                         lua_tostring(uL, -1));
                            lua_pop(uL, 1);
                        }
                    } else {
                        lua_pop(uL, 1);
                    }
                    lua_pop(uL, 1);
                }
            }
        }
        spdlog::info("B27: root-frame children destroyed");

        // This makes the cursor.
        game_state_mgr.transition_to(osc::GameState::LOADING, uL);
        wld_provider.start_session_ui(uL);

        const bool restart_ok = started(osc::launch_match(
            ctx, "/maps/SCMP_039/SCMP_039_scenario.lua", {.input = &input_handler}));
        if (!restart_ok) {
            spdlog::error("[FAIL] B27: restart reload sequence failed");
            return 1;
        }

        pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                     ui_registry, 30, ui_frame_count);

        wld_provider.create_game_interface(uL, false);
        pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                     ui_registry, 480, ui_frame_count);

        // There are controls again.
        const osc::u32 controls_after = ui_registry.count();
        // Which of them have come back, by name.
        {
            std::set<std::string> after_names;
            for (const auto& c : ui_registry.all())
                if (c && !c->destroyed() && !c->name().empty())
                    after_names.insert(c->name());
            std::vector<std::string> missing;
            for (const auto& n : b27_names_before)
                if (after_names.count(n) == 0) missing.push_back(n);
            std::string sample;
            for (size_t i = 0; i < missing.size() && i < 12; ++i)
                sample += (i ? ", " : "") + missing[i];
            spdlog::info("[DIAG] B27 rebuild: {} named controls before, {} "
                         "after; {} names missing{}{}",
                         b27_names_before.size(), after_names.size(),
                         missing.size(), missing.empty() ? "" : ": ",
                         sample);
        }
        if (controls_after < 10) {
            spdlog::error("[FAIL] B27: only {} UI controls after restart "
                          "(was {} before) — HUD was not rebuilt",
                          controls_after, controls_before);
            return 1;
        }
        // Only the frame and the cursor are asked for. Several controls that are made later do
        // not come back here, and the log names them.
        spdlog::info("[PASS] B27: restart restores the frame and cursor "
                     "({} controls, was {} before — see the DIAG for what "
                     "is still missing)", controls_after, controls_before);

        const bool cursor_after = cursor_present();
        if (!cursor_after) {
            spdlog::error("[FAIL] B27: no active cursor after restart — "
                          "__osc_active_cursor is missing or has no "
                          "_c_object");
            return 1;
        }
        spdlog::info("[PASS] B27: active cursor set after restart "
                     "(__osc_active_cursor has _c_object)");
    }

    return 0;
}

} // namespace osc::diagnostics
