// The tests that run inside the program and need the menu, the lobby or a network.

#include "diagnostics/lobby_gates.hpp"
#include "core/utf8.hpp"
#include "diagnostics/answer.hpp"
#include "diagnostics/main_helpers.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace osc::diagnostics {

/// Two that do nothing agree, so the first unit has to have carried out its order.
static bool has_left(const sim::SimState& sim, u32 id, const sim::Vector3& start) {
    const auto* e = sim.entity_registry().find(id);
    const bool left = e && std::hypot(e->position().x - start.x, e->position().z - start.z) > 1.0f;
    if (!left) spdlog::error("[mp] the first order moved nothing: this run compares two idle sims");
    return left;
}

// -- Two programs in step over a network --
// One runs with --mp-host and the other with --mp-join <address>. Both make the same small
// simulation; the host gives orders by send_input, as a player does. Each says at the end
// how far it came, its checksum, and whether the two went apart.
int run_mp_lan_test(bool is_host, const std::string& address,
                           osc::u16 port, osc::u32 frames, bool inject_desync) {
    using namespace osc;
    namespace chrono = std::chrono;

    // By the same way as the lobby's HostGame and JoinGame.
    auto& mp = lua::mp_net_state();
    mp.reset();
    const bool ok = is_host ? lua::mp_begin_host(port)
                            : lua::mp_begin_join(address, port);
    if (!ok) {
        spdlog::error("[mp] transport setup failed ({})",
                      is_host ? "host" : "join");
        return 1;
    }

    if (is_host) {
        spdlog::info("[mp] host listening on port {} — waiting for a peer...",
                     mp.port);
        bool connected = false;
        for (int i = 0; i < 6000 && !connected; ++i) { // up to ~60s
            if (lua::mp_poll_connections() >= 1) connected = true;
            else std::this_thread::sleep_for(chrono::milliseconds(10));
        }
        if (!connected) {
            spdlog::error("[mp] host: no peer connected, aborting");
            lua::mp_teardown();
            return 1;
        }
        spdlog::info("[mp] host: peer connected");
    } else {
        spdlog::info("[mp] client connected to {}:{}", address, port);
    }

    // The same on both sides.
    lua_State* L = lua_open();
    auto sim = std::make_unique<sim::SimState>(L, nullptr);
    sim->add_army("ARMY_1", "ARMY_1");
    sim->set_local_source(mp.local_source);
    std::vector<u32> unit_ids;
    for (int i = 0; i < 3; ++i) {
        auto u = std::make_unique<sim::Unit>();
        u->set_army(0);
        u->set_max_speed(4.0f);
        u->set_motion_type("RULEUMT_Land"); // else no order moves it
        u->set_position({static_cast<f32>(i * 10), 0.0f, 0.0f});
        unit_ids.push_back(
            sim->entity_registry().register_entity(std::move(u)));
    }

    // As the program does it at the start of a match.
    sim->set_seed(mp.seed);
    lua::mp_attach_session(*sim);
    auto* session = mp.session.get();

    auto issue = [&](u32 unit_id, const sim::UnitCommand& cmd) {
        sim->send_input({.unit_ids = {unit_id}, .what = sim::SimInput::Order{cmd}});
    };
    auto issue_move = [&](u32 unit_id, f32 x, f32 z) {
        sim::UnitCommand cmd;
        cmd.type = sim::CommandType::Move;
        cmd.target_pos = {x, 0.0f, z};
        issue(unit_id, cmd);
    };
    auto issue_stop = [&](u32 unit_id) {
        sim::UnitCommand cmd;
        cmd.type = sim::CommandType::Stop;
        issue(unit_id, cmd);
    };

    bool stalled = false;
    // To the end also when the two have gone apart, or the other side would never get the frame
    // that shows it.
    for (u32 round = 0; round < frames; ++round) {
        if (is_host) {
            if (round == 1) issue_move(unit_ids[0], 500.0f, 0.0f);
            if (round == 10) issue_move(unit_ids[1], -300.0f, 200.0f);
            if (round == 20) issue_move(unit_ids[2], 100.0f, -400.0f);
            if (round == 30) issue_stop(unit_ids[0]); // mid-move Stop → must sync
            if (inject_desync && round == 15) {
                // For the case that must fail: an order on this side only.
                sim::UnitCommand cmd;
                cmd.type = sim::CommandType::Move;
                cmd.target_pos = {999.0f, 0.0f, 999.0f};
                sim->route_command({unit_ids[1]}, cmd, true);
            }
        }
        session->send_frame();
        // Until this side has made one tick.
        for (int i = 0; i < 20000 && sim->tick_count() <= round; ++i) {
            lua::mp_pump(); // drain the mux (game channel) + accept peers
            session->receive_and_advance();
            if (sim->tick_count() <= round)
                std::this_thread::sleep_for(chrono::milliseconds(1));
        }
        if (sim->tick_count() <= round) {
            spdlog::error("[mp] stalled at round {} (tick {})", round,
                          sim->tick_count());
            stalled = true;
            break;
        }
    }

    const u32 final_tick = sim->tick_count();
    const bool moved = has_left(*sim, unit_ids[0], {0, 0, 0});
    const u32 checksum = sim->compute_sync_checksum();
    const bool desynced = session->desynced();
    spdlog::info("[mp] {} RESULT: tick={} checksum={:#010x} desynced={}",
                 is_host ? "HOST" : "CLIENT", final_tick, checksum, desynced);
    // The test reads this line.
    std::printf("MP_RESULT role=%s tick=%u checksum=%08x desynced=%d stalled=%d\n",
                is_host ? "host" : "client", final_tick, checksum,
                desynced ? 1 : 0, stalled ? 1 : 0);
    std::fflush(stdout);

    sim->clear_network_sink();
    lua::mp_teardown();
    sim.reset();
    lua_close(L);

    if (!moved) return 4;
    if (inject_desync) {
        // In that case the two must have gone apart.
        return (desynced && !stalled) ? 0 : 3;
    }
    return (desynced || stalled) ? 2 : 0;
}

// -- Two programs and the LAN lobby --
// --lan-host and --lan-join <ip>: the host offers the map and the seed, the guest says that it
// is ready, the host starts. Then both play in step over the same connection. The map, the
// seed, a random number and the checksum have to be the same. With a small simulation, because
// this is about the network.
int run_lan_lobby_test(bool is_host, const std::string& address,
                              osc::u16 port, osc::u32 frames, osc::u32 drop_at) {
    using namespace osc;
    namespace chrono = std::chrono;

    auto& mp = lua::mp_net_state();
    mp.reset();
    const u64 host_seed = 0xA5A5F00DCAFEBABEull;
    const std::string scenario = "/maps/SCMP_009/SCMP_009_scenario.lua";

    const bool ok = is_host ? lua::mp_begin_host(port)
                            : lua::mp_begin_join(address, port);
    if (!ok) {
        spdlog::error("[lan] transport setup failed ({})",
                      is_host ? "host" : "join");
        return 1;
    }

    if (is_host) {
        spdlog::info("[lan] host listening on port {} — waiting for a peer...",
                     mp.port);
        bool connected = false;
        for (int i = 0; i < 6000 && !connected; ++i) {
            if (lua::mp_poll_connections() >= 1) connected = true;
            else std::this_thread::sleep_for(chrono::milliseconds(10));
        }
        if (!connected) {
            spdlog::error("[lan] host: no peer connected, aborting");
            lua::mp_teardown();
            return 1;
        }
        mp.lobby->set_host_config(lua::LanSessionConfig{scenario, host_seed});
    }

    auto* lob = mp.lobby.get();
    for (int i = 0; i < 10000 && !lob->launch_ready(); ++i) {
        lua::mp_pump();
        lob->poll();
        if (is_host && lob->state() == lua::LanLobby::State::Ready)
            lob->request_launch();
        if (!lob->launch_ready())
            std::this_thread::sleep_for(chrono::milliseconds(1));
    }
    if (!lob->launch_ready()) {
        spdlog::error("[lan] lobby handshake did not reach launch");
        lua::mp_teardown();
        return 2;
    }
    spdlog::info("[lan] {} launch barrier reached: scenario='{}' seed={:#018x}",
                 is_host ? "HOST" : "CLIENT", lob->config().scenario,
                 lob->config().seed);

    mp.seed = lob->config().seed;
    lua_State* L = lua_open();
    auto sim = std::make_unique<sim::SimState>(L, nullptr);
    sim->add_army("ARMY_1", "ARMY_1");
    sim->set_local_source(mp.local_source);
    std::vector<u32> unit_ids;
    for (int i = 0; i < 3; ++i) {
        auto u = std::make_unique<sim::Unit>();
        u->set_army(0);
        u->set_max_speed(4.0f);
        u->set_motion_type("RULEUMT_Land"); // else no order moves it
        u->set_position({static_cast<f32>(i * 10), 0.0f, 0.0f});
        unit_ids.push_back(sim->entity_registry().register_entity(std::move(u)));
    }
    sim->set_seed(mp.seed); // start_session's part of the launch
    lua::mp_attach_session(*sim);
    auto* session = mp.session.get();
    const u32 rng_probe = sim->sim_rand(); // identical iff the seed propagated

    auto issue_move = [&](u32 id, f32 x, f32 z) {
        sim::UnitCommand cmd;
        cmd.type = sim::CommandType::Move;
        cmd.target_pos = {x, 0.0f, z};
        sim->send_input({.unit_ids = {id}, .what = sim::SimInput::Order{cmd}});
    };

    bool stalled = false;
    u32 dropped_count = 0;
    for (u32 round = 0; round < frames; ++round) {
        // The guest may leave in the middle.
        if (!is_host && drop_at > 0 && round == drop_at) {
            spdlog::warn("[lan] client leaving at round {} (--mp-drop-at)", round);
            std::fflush(stdout);
            std::exit(0);
        }
        if (is_host) {
            if (round == 1) issue_move(unit_ids[0], 500.0f, 0.0f);
            if (round == 10) issue_move(unit_ids[1], -300.0f, 200.0f);
        }
        session->send_frame();
        auto last_resend = chrono::steady_clock::now();
        for (int i = 0; i < 20000 && sim->tick_count() <= round; ++i) {
            lua::mp_pump();
            session->receive_and_advance();
            for (u32 s : session->take_dropped()) {
                ++dropped_count;
                spdlog::warn("[lan] peer {} dropped — continuing solo", s);
            }
            if (sim->tick_count() <= round) {
                // Again at ten times a second while the other side is silent: more often would
                // look as if it had been gone for long.
                auto now = chrono::steady_clock::now();
                if (now - last_resend >= chrono::milliseconds(100)) {
                    session->send_frame();
                    last_resend = now;
                }
                std::this_thread::sleep_for(chrono::milliseconds(1));
            }
        }
        if (sim->tick_count() <= round) { stalled = true; break; }
    }

    const bool moved = has_left(*sim, unit_ids[0], {0, 0, 0});
    const u32 checksum = sim->compute_sync_checksum();
    const bool desynced = session->desynced();
    spdlog::info("[lan] {} RESULT tick={} checksum={:#010x} rng={:#010x} desynced={} dropped={}",
                 is_host ? "HOST" : "CLIENT", sim->tick_count(), checksum,
                 rng_probe, desynced, dropped_count);
    std::printf("LAN_RESULT role=%s scenario=%s seed=%08x%08x rng=%08x tick=%u "
                "checksum=%08x desynced=%d stalled=%d dropped=%d\n",
                is_host ? "host" : "client", lob->config().scenario.c_str(),
                static_cast<u32>(lob->config().seed >> 32),
                static_cast<u32>(lob->config().seed & 0xFFFFFFFFull), rng_probe,
                sim->tick_count(), checksum, desynced ? 1 : 0, stalled ? 1 : 0,
                dropped_count > 0 ? 1 : 0);
    std::fflush(stdout);

    sim->clear_network_sink();
    lua::mp_teardown();
    sim.reset();
    lua_close(L);
    if (!moved) return 4;
    return (desynced || stalled) ? 2 : 0;
}

/// --stress-test: 10000 ticks of AI against AI, for crashes and threads that die. Returns the
/// exit code.
int run_stress_test(osc::sim::SimState* sim_state) {
    spdlog::info("=== STRESS TEST: 10000-tick AI-vs-AI ===");

    osc::i32 peak_entities = 0;
    osc::i32 tick_target = 10000;
    bool over = false;

    for (osc::i32 t = 0; t < tick_target; t++) {
        sim_state->tick();

        osc::i32 entity_count = 0;
        sim_state->entity_registry().for_each([&](const osc::sim::Entity& e) {
            if (!e.destroyed()) entity_count++;
        });
        if (entity_count > peak_entities) peak_entities = entity_count;

        if ((t + 1) % 1000 == 0) {
            spdlog::info("  tick {}/{} — {} entities (peak {})",
                         t + 1, tick_target, entity_count, peak_entities);
        }

        if (sim_state->game_ended() && !std::exchange(over, true))
            spdlog::info("  Game over at tick {}: {}", t + 1,
                         sim_state->winners());
    }

    spdlog::info("=== STRESS TEST COMPLETE ===");
    spdlog::info("  Peak entities: {}", peak_entities);

    for (size_t i = 0; i < sim_state->army_count(); i++) {
        auto* brain = sim_state->army_at(i);
        if (!brain || brain->is_civilian()) continue;
        spdlog::info("  Army {} ({}): kills={:.0f} losses={:.0f} built={:.0f} mass={:.0f}",
                     i, brain->name(),
                     brain->get_stat("Enemies_Killed"),
                     brain->get_stat("Units_Killed"),
                     brain->get_stat("Units_Built"),
                     brain->get_stat("Economy_TotalProduced_Mass"));
    }

    // A thread that has died makes no noise otherwise.
    if (osc::test::check_thread_errors(*sim_state, "stress-test") > 0)
        return 1;

    spdlog::info("  PASS — no crashes in {} ticks", tick_target);
    return 0;
}

/// --dialog-skin-test: the lobby's connect prompt has its pictures and is not bare text. Made
/// by lobby.CreateLobby, as main.lua does it.
int run_dialog_skin_test(osc::lua::LuaState& ui_lua_state,
                                osc::ui::UIControlRegistry& ui_registry,
                                const std::string& map_path) {
    if (!map_path.empty()) {
        spdlog::error("--dialog-skin-test runs from the no-map front-end "
                      "boot; omit --map");
        return 1;
    }
    spdlog::info("=== Dialog Skin Test (B19) ===");
    int pass = 0, fail = 0;
    auto report = [&](bool ok, const char* name) {
        if (ok) { pass++; spdlog::info("[PASS] {}", name); }
        else { fail++; spdlog::error("[FAIL] {}", name); }
    };
    lua_State* uL = ui_lua_state.raw();
    // False on an error, or if it is no number.
    auto eval_num = [&](const char* expr, double& out) -> bool {
        std::string chunk = std::string("__b19_r = (") + expr + ")";
        auto r = ui_lua_state.do_string(chunk.c_str());
        if (!r) { spdlog::error("  eval: {}", r.error().message); return false; }
        lua_pushstring(uL, "__b19_r");
        lua_rawget(uL, LUA_GLOBALSINDEX);
        bool ok = lua_isnumber(uL, -1) != 0;
        out = ok ? lua_tonumber(uL, -1) : 0.0;
        lua_pop(uL, 1);
        return ok;
    };

    // 1. The skin is there when the menu starts, and it is the usual one.
    {
        auto r = ui_lua_state.do_string(
            "local U = import('/lua/ui/uiutil.lua')\n"
            "local ok, path = pcall(U.UIFile, "
            "  '/scx_menu/small-btn/small_btn_up.dds')\n"
            "__b19_uifile_ok = ok\n"
            "__b19_uifile = ok and tostring(path) or tostring(path)\n");
        bool ran = static_cast<bool>(r);
        if (!ran) spdlog::error("  UIFile probe: {}", r.error().message);
        lua_pushstring(uL, "__b19_uifile_ok");
        lua_rawget(uL, LUA_GLOBALSINDEX);
        bool uifile_ok = lua_toboolean(uL, -1) != 0;
        lua_pop(uL, 1);
        lua_pushstring(uL, "__b19_uifile");
        lua_rawget(uL, LUA_GLOBALSINDEX);
        std::string path = lua_isstring(uL, -1) ? lua_tostring(uL, -1) : "";
        lua_pop(uL, 1);
        spdlog::info("  UIUtil.UIFile('/scx_menu/small-btn/small_btn_up.dds')"
                     " -> ok={} {}", uifile_ok, path);
        // The file has to come from the skin's folder. Without a skin UIFile raises an error or
        // returns the name as it is.
        bool right = ran && uifile_ok &&
                     path.rfind("/textures/ui/", 0) == 0 &&
                     path.find("/scx_menu/small-btn/small_btn_up.dds") !=
                         std::string::npos;
        report(right,
               "B19.1: UIUtil.UIFile resolves through a skin at boot "
               "(no Options visit)");
    }

    // 2. The prompt that lobby.lua makes: its button has a size.
    {
        auto r = ui_lua_state.do_string(
            "local U = import('/lua/ui/uiutil.lua')\n"
            "__b19_dlg = U.ShowInfoDialog(GetFrame(0),\n"
            "    '<LOC lobui_0205>Trying to connect',\n"
            "    '<LOC lobui_0204>Abort Connect', function() end)\n");
        bool built = static_cast<bool>(r);
        if (!built) spdlog::error("  ShowInfoDialog: {}", r.error().message);
        report(built, "B19.2: UIUtil.ShowInfoDialog builds the Abort "
                      "Connect prompt");
        if (built) {
            double w = 0, h = 0;
            bool okw = eval_num("__b19_dlg._button1.Width()", w);
            bool okh = eval_num("__b19_dlg._button1.Height()", h);
            spdlog::info("  Abort Connect button size: {}x{}", w, h);
            // From its texture. 0 x 0 means that there is none.
            report(okw && okh && w > 1.0 && h > 1.0,
                   "B19.3: the Abort Connect button has a sized skin "
                   "texture (not bare text)");
        } else {
            report(false, "B19.3: the Abort Connect button has a sized skin "
                          "texture (not bare text)");
        }
    }

    // 3. The way a player goes: from the menu to Skirmish, nothing else before.
    {
        ui_lua_state.do_string("if __b19_dlg then __b19_dlg:Destroy() end "
                               "__b19_dlg = nil");
        // Looked at once, because the prompt is gone after a few frames.
        auto trigger = ui_lua_state.do_string(
            "local Prefs = import('/lua/user/prefs.lua')\n"
            "local lobby = import('/lua/ui/lobby/lobby.lua')\n"
            "local playerName = Prefs.GetCurrentProfile().Name or 'Player'\n"
            "lobby.CreateLobby('None', 0, playerName, nil, nil,\n"
            "                  GetFrame(0), function() end)\n");
        if (!trigger)
            spdlog::error("  CreateLobby: {}", trigger.error().message);
        // By its label "Abort Connect", whose parent is the button, because lobby.lua keeps its
        // controls to itself.
        const osc::ui::UIControl* label = nullptr;
        for (auto& p : ui_registry.all()) {
            auto* c = p.get();
            if (!c || c->destroyed()) continue;
            if (c->text_content().find("Abort Connect") == std::string::npos)
                continue;
            label = c;
            break;
        }
        report(label != nullptr,
               "B19.4: skirmish lobby built its Abort Connect prompt");
        if (label && label->parent()) {
            const osc::ui::UIControl* btn = label->parent();
            osc::ui::UIDispatch d;
            const osc::f32 l = d.read_control_edge(uL, btn, "Left");
            const osc::f32 t = d.read_control_edge(uL, btn, "Top");
            const osc::f32 r = d.read_control_edge(uL, btn, "Right");
            const osc::f32 b = d.read_control_edge(uL, btn, "Bottom");
            spdlog::info("  lobby Abort Connect button rect: "
                         "L={:.0f} T={:.0f} R={:.0f} B={:.0f}", l, t, r, b);
            report((r - l) > 1.0f && (b - t) > 1.0f,
                   "B19.5: the LOBBY Abort Connect button has a sized skin "
                   "texture (not bare text)");
            // For the log: how many textures are still to be read, for the prompt is only there
            // for a few frames.
            std::set<std::string> tex_paths;
            for (auto& q : ui_registry.all()) {
                auto* c = q.get();
                if (!c || c->destroyed()) continue;
                if (!c->texture_path().empty())
                    tex_paths.insert(c->texture_path());
            }
            spdlog::info("  [DIAG] lobby wants {} distinct UI textures",
                         tex_paths.size());
        } else {
            report(false, "B19.5: the LOBBY Abort Connect button has a "
                          "sized skin texture (not bare text)");
        }
    }

    spdlog::info("Dialog skin test: {}/{} passed", pass, pass + fail);
    return fail == 0 ? 0 : 1;
}

/// --uiutil-restart-test: UIUtil and RestartSession are the scripts' own. Without a match
/// nothing is started again, with one that match is.
int run_uiutil_restart_test(osc::lua::LuaState& ui_lua_state,
                                   osc::ui::UIControlRegistry& ui_registry,
                                   const std::string& map_path) {
    if (!map_path.empty()) {
        spdlog::error("--uiutil-restart-test runs from the no-map "
                      "front-end boot; omit --map");
        return 1;
    }
    spdlog::info("=== UIUtil / RestartSession Test (B9) ===");
    int pass = 0, fail = 0;
    auto report = [&](bool ok, const char* name) {
        if (ok) { pass++; spdlog::info("[PASS] {}", name); }
        else { fail++; spdlog::error("[FAIL] {}", name); }
    };
    lua_State* uL = ui_lua_state.raw();
    auto lua_true = [&](const char* code) {
        std::string chunk = std::string("__b9_r = (") + code + ")";
        auto r = ui_lua_state.do_string(chunk.c_str());
        if (!r) { spdlog::error("  {}", r.error().message); return false; }
        lua_pushstring(uL, "__b9_r");
        lua_rawget(uL, LUA_GLOBALSINDEX);
        bool v = lua_toboolean(uL, -1) != 0;
        lua_pop(uL, 1);
        return v;
    };
    auto reg_bool = [&](const char* key) {
        lua_pushstring(uL, key);
        lua_rawget(uL, LUA_REGISTRYINDEX);
        bool v = lua_toboolean(uL, -1) != 0;
        lua_pop(uL, 1);
        return v;
    };
    auto reg_str = [&](const char* key) {
        lua_pushstring(uL, key);
        lua_rawget(uL, LUA_REGISTRYINDEX);
        std::string v = lua_isstring(uL, -1) ? lua_tostring(uL, -1) : "";
        lua_pop(uL, 1);
        return v;
    };
    auto reg_clear = [&](const char* key) {
        lua_pushstring(uL, key);
        lua_pushnil(uL);
        lua_rawset(uL, LUA_REGISTRYINDEX);
    };

    // 1. There is no global UIUtil: the name is in neither program, so one of ours would only
    // hide the module.
    report(lua_true("rawget(_G, 'UIUtil') == nil"),
           "B9.1: _G.UIUtil does not exist (UIUtil is a Lua module)");

    // 2. The module has retail's functions.
    report(lua_true(
               "type(import('/lua/ui/uiutil.lua').CreateButtonStd) == "
               "'function' and "
               "type(import('/lua/ui/uiutil.lua').SetCurrentSkin) == "
               "'function'"),
           "B9.2: the uiutil module exposes CreateButtonStd/SetCurrentSkin");

    // 3. Our LAN dialog was built. By its button, which has a size only if
    // UIUtil.CreateButtonStd has run.
    {
        const osc::ui::UIControl* label = nullptr;
        for (auto& p : ui_registry.all()) {
            auto* c = p.get();
            if (!c || c->destroyed()) continue;
            if (c->text_content().find("LAN Game") != std::string::npos) {
                label = c;
                break;
            }
        }
        bool sized = false;
        if (label && label->parent()) {
            osc::ui::UIDispatch d;
            const osc::f32 l = d.read_control_edge(uL, label->parent(), "Left");
            const osc::f32 t = d.read_control_edge(uL, label->parent(), "Top");
            const osc::f32 r = d.read_control_edge(uL, label->parent(), "Right");
            const osc::f32 b = d.read_control_edge(uL, label->parent(), "Bottom");
            spdlog::info("  LAN Game button rect: L={:.0f} T={:.0f} R={:.0f} "
                         "B={:.0f}", l, t, r, b);
            sized = (r - l) > 1.0f && (b - t) > 1.0f;
        }
        report(label != nullptr && sized,
               "B9.3: the debug LAN dialog built a real CreateButtonStd "
               "button");
    }

    // 4. RestartSession is a real function, and does nothing without a match.
    reg_clear("__osc_launch_requested");
    reg_clear("__osc_launch_scenario");
    reg_clear("__osc_scenario_path");
    report(lua_true("type(RestartSession) == 'function'"),
           "B9.4: RestartSession is bound");
    ui_lua_state.do_string("RestartSession()");
    report(!reg_bool("__osc_launch_requested"),
           "B9.5: RestartSession with no session requests no launch");

    // 5. With one it asks for that map.
    {
        const char* kScenario = "/maps/SCMP_009/SCMP_009_scenario.lua";
        lua_pushstring(uL, "__osc_scenario_path");
        lua_pushstring(uL, kScenario);
        lua_rawset(uL, LUA_REGISTRYINDEX);
        ui_lua_state.do_string("RestartSession()");
        const bool requested = reg_bool("__osc_launch_requested");
        const std::string sc = reg_str("__osc_launch_scenario");
        spdlog::info("  RestartSession -> requested={} scenario='{}'",
                     requested, sc);
        report(requested && sc == kScenario,
               "B9.6: RestartSession relaunches the current scenario");
        reg_clear("__osc_launch_requested");
        reg_clear("__osc_launch_scenario");
        reg_clear("__osc_scenario_path");
    }

    spdlog::info("UIUtil/RestartSession test: {}/{} passed", pass,
                 pass + fail);
    return fail == 0 ? 0 : 1;
}

/// --gameui-test: the panels that gamemain.lua builds, without a map.
int run_gameui_test(osc::lua::LuaState& ui_lua_state,
                           osc::ui::UIControlRegistry& ui_registry,
                           const std::string& map_path,
                           osc::ui::WldUIProvider& wld_provider) {
    if (!map_path.empty()) {
        spdlog::error("--gameui-test runs from the no-map front-end boot; omit --map");
        return 1;
    }
    spdlog::info("=== Game UI Test ===");
    int pass = 0, fail = 0;
    auto report = [&](bool ok, const char* name) {
        if (ok) { pass++; spdlog::info("[PASS] {}", name); }
        else { fail++; spdlog::error("[FAIL] {}", name); }
    };
    auto lua_ok = [&](const char* code, std::string* err = nullptr) {
        auto r = ui_lua_state.do_string(code);
        if (!r && err) *err = r.error().message;
        return static_cast<bool>(r);
    };
    auto passes = [&](const osc::scripts::EmbeddedScript& file, std::string* err, const auto&... values) {
        const Answer answer = ask(ui_lua_state.raw(), file, values...);
        *err = answer.error;
        return static_cast<bool>(answer);
    };

    // 1. worldview.lua can be loaded
    {
        std::string err;
        bool ok = lua_ok("import('/lua/ui/game/worldview.lua') return true", &err);
        if (!ok) spdlog::error("  worldview import: {}", err);
        report(ok, "Test 1: worldview.lua imports (GPG bitwise syntax)");
    }

    // 2. GetArmyAvatars returns a table
    {
        std::string err;
        bool ok = lua_ok(
            "return type(GetArmyAvatars) == 'function'"
            " and type(GetArmyAvatars()) == 'table'", &err);
        if (!ok) spdlog::error("  GetArmyAvatars: {}", err);
        report(ok, "Test 2: GetArmyAvatars returns table");
    }

    // 3. tabs.Create makes its controls
    {
        std::string err;
        bool ok = lua_ok(R"(
            local Group = import('/lua/maui/group.lua').Group
            local g = Group(GetFrame(0))
            g.Left:Set(0) g.Top:Set(0) g.Width:Set(1600) g.Height:Set(900)
            local tabs = import('/lua/ui/game/tabs.lua')
            tabs.Create(g)
            tabs.InitialAnimation()
            return true
        )", &err);
        if (!ok) spdlog::error("  tabs.Create: {}", err);
        report(ok, "Test 3: tabs.Create + InitialAnimation (collapseArrow:Show)");
    }

    // 4. the whole interface, by the provider's CreateGameInterface
    {
        std::string err;
        bool ok = lua_ok("import('/lua/ui/uimain.lua').StartGameUI() return true", &err);
        if (!ok) {
            spdlog::error("  StartGameUI: {}", err);
            report(false, "Test 4: provider:CreateGameInterface (gamemain.CreateUI)");
        } else {
            // The provider's table, handed over to Lua.
            lua_State* uL = ui_lua_state.raw();
            lua_pushstring(uL, "__osc_wld_ui_provider_table");
            lua_rawget(uL, LUA_REGISTRYINDEX);
            bool have_table = lua_istable(uL, -1);
            lua_setglobal(uL, "__gameui_test_provider");
            if (!have_table) {
                spdlog::error("  no __osc_wld_ui_provider_table in registry");
                report(false, "Test 4: provider:CreateGameInterface (gamemain.CreateUI)");
            } else {
                // As the program does it.
                wld_provider.create_game_interface(ui_lua_state.raw(),
                                                   false);
                ok = lua_ok(R"(
                    local gm = import('/lua/ui/game/gamemain.lua')
                    return gm.GetGameParent() ~= nil
                )", &err);
                if (!ok) spdlog::error("  CreateGameInterface: {}", err);
                report(ok, "Test 4: provider:CreateGameInterface (gamemain.CreateUI)");
            }
        }
    }

    // 5. The options: a table can be saved and read again, optionsLogic.GetCurrent works, and
    // SavePreferences writes the file.
    {
        std::string err;
        bool ok = passes(script::gate_ui_options, &err);
        if (!ok) spdlog::error("  prefs/options flow: {}", err);
        report(ok, "Test 5: prefs table round-trip + optionsLogic.GetCurrent + SavePreferences");
    }

    // 6. Sound() and PlaySound/StopSound in the menu.
    {
        std::string err;
        bool ok = passes(script::gate_ui_sounds, &err);
        if (!ok) spdlog::error("  UI audio chain: {}", err);
        report(ok, "Test 6: Sound()/PlaySound/StopSound on front-end SoundManager");
    }

    // 7. The interface is hidden after 4, as the scripts build it, and the provider has the
    // functions for the loading screen. That it fades in is for --reload-select-test, which has
    // units.
    {
        std::string err;
        bool ok = passes(script::gate_ui_built_hidden, &err);
        if (!ok) spdlog::error("  built-hidden contract: {}", err);
        report(ok, "Test 7: HUD built hidden + provider loading-dialog methods live");
    }

    // 8. The hook of maui/window.lua has run: only that file fills `styles.backgrounds` and
    // `styles.configButton`.
    {
        std::string err;
        bool ok = lua_ok(R"(
            local w = import('/lua/maui/window.lua')
            assert(w and w.styles, 'window module must have a styles table')
            assert(w.styles.backgrounds ~= nil,
                   'styles.backgrounds must be populated by the schook hook')
            assert(w.styles.configButton ~= nil,
                   'styles.configButton exists ONLY in the schook overlay')
            return true
        )", &err);
        if (!ok) spdlog::error("  schook window.styles: {}", err);
        report(ok, "Test 8: schook overlay fills window.styles (+configButton, hook-only)");
    }

    // 8b. BitmapWidth and BitmapHeight answer without `self`: the construction panel's layout
    // calls them like that, and in FAF would keep a 0.
    {
        std::string err;
        bool ok = passes(script::gate_ui_bitmap_size, &err);
        if (!ok) spdlog::error("  self-less BitmapWidth: {}", err);
        report(ok, "Test 8b: BitmapWidth/Height answer without self");
    }

    // 8c. A picture between two edges is stretched. SetNewTexture must not set Width to a
    // number, because that would replace the function of the layout.
    {
        std::string err;
        bool ok = passes(script::gate_ui_bitmap_between_edges, &err);
        if (!ok) spdlog::error("  edge-pinned stretch: {}", err);
        report(ok, "Test 8c: an edge-pinned bitmap stretches (Right-Left wins)");
    }

    // 8d. The same when its edges are those of other controls, as in the shipped layout.
    {
        std::string err;
        bool ok = passes(script::gate_ui_bitmap_between_controls, &err);
        if (!ok) spdlog::error("  chained-edge stretch: {}", err);
        report(ok, "Test 8d: edges chained to other controls still stretch");
    }

    // 9. Esc is the interface's. It goes to the control with the focus, the captured input and
    // the key map, and at last to uimain.EscapeHandler, which ends a command mode. It must not
    // close the program.
    {
        std::string err;
        osc::ui::UIDispatch d;
        lua_State* uL = ui_lua_state.raw();

        bool ok = passes(script::gate_ui_start_order_mode, &err);
        if (!ok) spdlog::error("  command mode setup: {}", err);
        if (ok) {
            if (auto* cap = ui_registry.input_capture_top()) {
                spdlog::error("  input still captured by '{}' — Esc cannot "
                              "reach EscapeHandler", cap->name());
                ok = false;
            }
        }

        if (ok) {
            d.on_key(256, 1, 0); // GLFW_KEY_ESCAPE, GLFW_PRESS
            d.dispatch_events(uL, ui_registry);
            ok = lua_ok(R"(
                local cm = import('/lua/ui/game/commandmode.lua')
                assert(cm.GetCommandMode()[1] == false,
                       'Esc must reach eschandler.HandleEsc and end the mode')
                return true
            )", &err);
            if (!ok) spdlog::error("  Esc → HandleEsc: {}", err);
        }
        if (ok) {
            lua_pushstring(uL, "__osc_exit_requested");
            lua_rawget(uL, LUA_REGISTRYINDEX);
            ok = !lua_toboolean(uL, -1);
            lua_pop(uL, 1);
            if (!ok) spdlog::error("  in-game Esc asked the app to exit");
        }
        report(ok, "Test 9: in-game Esc ends the command mode, does not quit");
    }

    // 10. Leaving a match by the menu: the button, the panel that folds up, the dialog and its
    // buttons. The dialog is found by its captured input, so it is modal too.
    {
        std::string err;
        osc::ui::UIDispatch d10;
        lua_State* uL = ui_lua_state.raw();
        bool ok = true;

        auto pump = [&](int frames) {
            for (int i = 0; i < frames; ++i)
                d10.update_controls(uL, ui_registry, 0.05);
        };
        auto click_menu_item = [&](const char* loc_tag) {
            if (!passes(script::gate_ui_find_menu_item, &err, loc_tag)) return false;
            pump(40); // BuildContent's fade-in
            if (!lua_ok("__t10_item:OnClick() return true", &err)) return false;
            pump(40); // CollapseWindow's animation, then the action
            return true;
        };
        // The dialog, by its name in uiutil.lua.
        auto grab_modal_dialog = [&]() {
            auto* cap = ui_registry.input_capture_top();
            if (!cap || cap->lua_table_ref() < 0) return false;
            if (cap->name() != "quickDialogGroup") {
                spdlog::error("  input capture top is '{}', not the quit dialog",
                              cap->name());
                return false;
            }
            lua_rawgeti(uL, LUA_REGISTRYINDEX, cap->lua_table_ref());
            lua_setglobal(uL, "__t10_dlg");
            return true;
        };

        // "End Game" asks Yes, Save or No. No is taken, because there are no armies here to end
        // a match with.
        if (ok) {
            ok = click_menu_item("<LOC _End_Game>");
            if (!ok) spdlog::error("  End Game: {}", err);
        }
        if (ok) {
            ok = grab_modal_dialog();
            if (!ok)
                spdlog::error("  End Game raised instead of opening a dialog");
        }
        if (ok) {
            ok = lua_ok(R"(
                local b1, b3 = rawget(__t10_dlg, '_button1'), rawget(__t10_dlg, '_button3')
                assert(b1 and b1.label:GetText() == LOC('<LOC _Yes>'),
                       'End Game button 1 must be Yes')
                assert(b3 and b3.label:GetText() == LOC('<LOC _No>'),
                       'End Game button 3 must be No')
                b3.OnClick(b3)
                return true
            )", &err);
            if (!ok) spdlog::error("  End Game dialog: {}", err);
        }

        // "Exit Game", and Yes has to get to ExitApplication.
        if (ok) {
            pump(10); // let the dismissed dialog's Destroy drop its capture
            ok = click_menu_item("<LOC _Exit_to_Windows>");
            if (!ok) spdlog::error("  Exit Game: {}", err);
        }
        if (ok) {
            ok = grab_modal_dialog();
            if (!ok)
                spdlog::error("  Exit Game raised instead of opening a dialog");
        }
        if (ok) {
            ok = lua_ok(R"(
                local b1 = rawget(__t10_dlg, '_button1')
                assert(b1 and b1.label:GetText() == LOC('<LOC _Yes>'),
                       'Exit Game button 1 must be Yes')
                b1.OnClick(b1)
                return true
            )", &err);
            if (!ok) spdlog::error("  Exit Game dialog: {}", err);
        }
        if (ok) {
            // Which sets this for the main loop.
            lua_pushstring(uL, "__osc_exit_requested");
            lua_rawget(uL, LUA_REGISTRYINDEX);
            ok = lua_toboolean(uL, -1) != 0;
            lua_pop(uL, 1);
            if (!ok) spdlog::error("  Yes did not reach ExitApplication");
        }
        report(ok, "Test 10: in-game menu End Game / Exit Game → modal dialog "
                   "→ ExitApplication");
    }

    // 11. SetText must not set Width or Height, which are functions of the layout. If it did,
    // the box of the tooltip would get narrower with every text, until its lines were a word
    // each and the layout ran out of stack. With the real Text class. Height is tested by a
    // larger font after SetText: it has to grow.
    {
        std::string err;
        bool ok = passes(script::gate_ui_text_size, &err);
        if (!ok) spdlog::error("  scripted text size: {}", err);
        report(ok, "Test 11: SetText leaves a scripted Width/Height alone "
                   "(the tooltip shrink)");
    }

    // 12. The tooltip of a build button: the tenth is as wide as the first, with several
    // blueprints in turn, because their texts differ. And every control in it can be laid out.
    {
        std::string err;
        bool ok = passes(script::gate_ui_tooltip_width, &err);
        if (!ok) spdlog::error("  rollover tooltip: {}", err);
        report(ok, "Test 12: rollover tooltip is width-stable over 10 shows "
                   "and every control it builds resolves");
    }

    // 12b. The same for every unit there is, because FAF's looks for abilities, and which of
    // its functions run depends on the unit. The number of aircraft is checked, too.
    {
        std::string err;
        bool ok = passes(script::gate_ui_tooltip_every_unit, &err);
        if (!ok) spdlog::error("  rollover sweep: {}", err);
        report(ok, "Test 12b: UnitViewDetail.Show runs clean over EVERY unit "
                   "blueprint, aircraft included");
    }

    // 12c. SetPaused is a global function in the interface. Only its type is asked, since
    // nothing is selected here.
    {
        std::string err;
        bool ok = lua_ok(R"(
            local fn = rawget(_G, 'SetPaused')
            assert(type(fn) == 'function',
                   "the orders panel's SetPaused global is "..type(fn)
                   ..' — the pause button cannot work')
            return true
        )", &err);
        if (!ok) spdlog::error("  SetPaused: {}", err);
        report(ok, "Test 12c: the pause button's SetPaused global exists");
    }

    // 13. The nine pieces round a dialog, in FAF only: each lies where it should and has its
    // size. A corner has only two edges and gets the rest from its picture, so without one it
    // would vanish.
    {
        std::string err;
        const bool has_ninepatch = lua_ok(
            "assert(rawget(import('/lua/ui/uiutil.lua'), "
            "'CreateNinePatchStd')) return true");
        bool ok = !has_ninepatch || passes(script::gate_ui_nine_patch, &err);
        if (!ok) spdlog::error("  nine-patch dialog: {}", err);
        report(ok, has_ninepatch
                   ? "Test 13: nine-patch dialog background places all 9 "
                     "pieces, corners at native size"
                   : "Test 13: SKIPPED — this build has no "
                     "CreateNinePatchStd (retail; NinePatch is FAF-only)");
    }

    spdlog::info("Game UI test: {}/{} passed", pass, pass + fail);
    // A line for each different call. That nothing was called does not prove that nothing ever
    // is.
    osc::lua::dump_deprecation_evidence();
    return fail > 0 ? 1 : 0;
}

/// --lobby-ai-test: the lobby's list of computer players, by the shipped scripts.
int run_lobby_ai_test(osc::lua::LuaState& ui_lua_state,
                             osc::ui::UIControlRegistry& ui_registry,
                             const std::string& map_path,
                             osc::u32& ui_frame_count,
                             osc::sim::ThreadManager& ui_thread_manager) {
    if (!map_path.empty()) {
        spdlog::error("--lobby-ai-test runs from the no-map front-end boot; omit --map");
        return 1;
    }
    spdlog::info("=== Lobby AI Test ===");
    auto trigger = ui_lua_state.do_string(R"(
        import('/lua/user/prefs.lua').SetToCurrentProfile('MenuTutorialPrompt', true)
        local main_menu = import('/lua/ui/menus/main.lua')
        main_menu.ButtonSkirmish()
    )");
    if (!trigger) {
        spdlog::error("ButtonSkirmish error: {}", trigger.error().message);
        return 1;
    }
    // The menu waits by the clock before it hosts, so this takes real time, until the lobby is
    // there.
    bool hosting_fired = false;
    pump_ui_frames_realtime(
        ui_lua_state, ui_thread_manager, ui_registry, 6.0, ui_frame_count,
        [&]() {
            lua_State* uL = ui_lua_state.raw();
            lua_pushstring(uL, "__osc_lobby_hosting_callback_fired");
            lua_rawget(uL, LUA_GLOBALSINDEX);
            const bool fired = lua_isboolean(uL, -1) && lua_toboolean(uL, -1);
            lua_pop(uL, 1);
            if (fired) hosting_fired = true;
            return fired;
        });
    if (!hosting_fired) {
        spdlog::error("[FAIL] lobby: the ButtonSkirmish -> HostGame -> "
                      "Hosting chain never completed in 6 s of real time — "
                      "the lobby UI was never built");
        return 1;
    }

    lua_State* uL = ui_lua_state.raw();
    int total = 0, with_items = 0;
    for (auto& p : ui_registry.all()) {
        auto* c = p.get();
        if (!c || c->destroyed() ||
            c->control_type() != osc::ui::UIControl::ControlType::ItemList)
            continue;
        total++;
        if (c->item_count() <= 0) {
            spdlog::info("  ItemList #{} '{}': EMPTY", c->control_id(),
                         c->name());
            continue;
        }
        with_items++;
        osc::f32 h = -1.0f;
        if (c->lua_table_ref() >= 0) {
            lua_rawgeti(uL, LUA_REGISTRYINDEX, c->lua_table_ref());
            lua_pushstring(uL, "Height");
            lua_rawget(uL, -2);
            if (lua_istable(uL, -1) &&
                lua_pcall(uL, 0, 1, 0) == 0 && lua_isnumber(uL, -1)) {
                h = static_cast<osc::f32>(lua_tonumber(uL, -1));
            } else if (lua_isnumber(uL, -1)) {
                h = static_cast<osc::f32>(lua_tonumber(uL, -1));
            }
            lua_pop(uL, 2);
        }
        spdlog::info("  ItemList #{} '{}': {} items, height={:.1f}, "
                     "font={}@{}, [0]='{}' [1]='{}'",
                     c->control_id(), c->name(), c->item_count(), h,
                     c->font_family(), c->font_pointsize(),
                     c->get_item(0),
                     c->item_count() > 1 ? c->get_item(1) : "");
    }
    spdlog::info("Lobby AI test: {} ItemLists, {} with items",
                 total, with_items);
    if (with_items == 0) {
        spdlog::error("[FAIL] no ItemList has items — AI dropdown is "
                      "data-empty");
        return 1;
    }
    spdlog::info("[PASS] slot ItemLists populated");

    // The first list with 14 entries is that of an open place. Click its box and look at what
    // opens.
    osc::ui::UIControl* ai_list = nullptr;
    for (auto& p : ui_registry.all()) {
        auto* c = p.get();
        if (c && !c->destroyed() &&
            c->control_type() == osc::ui::UIControl::ControlType::ItemList &&
            c->item_count() == 14) {
            ai_list = c;
            break;
        }
    }
    if (!ai_list) {
        spdlog::error("[FAIL] no 14-item AI list found");
        return 1;
    }
    lua_rawgeti(uL, LUA_REGISTRYINDEX, ai_list->lua_table_ref());
    lua_setglobal(uL, "__ai_list");

    // For the log: where the boxes of the lobby are, in case two overlap.
    for (auto& p : ui_registry.all()) {
        auto* c = p.get();
        if (!c || c->destroyed() || c->lua_table_ref() < 0) continue;
        if (c->name().find("Slot") == std::string::npos &&
            c->name() != "Combo")
            continue;
        lua_rawgeti(uL, LUA_REGISTRYINDEX, c->lua_table_ref());
        lua_setglobal(uL, "__dump_ctrl");
        auto dr = ui_lua_state.do_string(R"(
            local h = rawget(_G, '__dump_ctrl')
            local p = h:GetParent()
            LOG('ctrl [', h:GetName(), '] parent=[',
                p and p:GetName() or 'nil',
                '] bounds=', h:Left(), h:Top(), h:Right(), h:Bottom())
            return true
        )");
        if (!dr) spdlog::warn("bounds dump error");
    }

    const Answer dump = ask(uL, script::gate_lobby_describe_list);
    if (!dump) {
        spdlog::error("dump error: {}", dump.error);
        return 1;
    }

    double cx = 0, cy = 0;
    {
        auto rc = ui_lua_state.do_string(
            "local c = rawget(_G, '__ai_combo')\n"
            "return c.Left() + c.Width() / 2, c.Top() + c.Height() / 2");
        if (rc) {
            cy = lua_tonumber(uL, -1);
            cx = lua_tonumber(uL, -2);
            lua_pop(uL, 2);
        }
    }
    {
        osc::ui::UIDispatch dispatch;
        dispatch.on_cursor_pos(cx, cy);
        dispatch.on_mouse_button(0, 1, 0);
        dispatch.dispatch_events(uL, ui_registry);
    }
    pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                 ui_registry, 3,
                                 ui_frame_count);

    const Answer dump2 = ask(uL, script::gate_lobby_describe_open_list);
    if (!dump2) {
        spdlog::error("dump2 error: {}", dump2.error);
        return 1;
    }
    const double rx = dump2.number(0), ry = dump2.number(1);
    {
        osc::ui::UIDispatch dispatch;
        osc::ui::UIControl* root = nullptr;
        lua_pushstring(uL, "__osc_root_frame");
        lua_rawget(uL, LUA_REGISTRYINDEX);
        if (lua_istable(uL, -1)) {
            lua_pushstring(uL, "_c_object");
            lua_rawget(uL, -2);
            if (lua_islightuserdata(uL, -1))
                root = static_cast<osc::ui::UIControl*>(lua_touserdata(uL, -1));
            lua_pop(uL, 1);
        }
        lua_pop(uL, 1);
        auto* hit = dispatch.hit_test(uL, root, rx, ry);
        spdlog::info("hit_test at row0 ({:.0f},{:.0f}): {} (expect ItemList)",
                     rx, ry,
                     hit == ai_list ? "ItemList OK"
                         : hit ? "OTHER control" : "NOTHING");
        if (hit && hit != ai_list && hit->lua_table_ref() >= 0) {
            lua_rawgeti(uL, LUA_REGISTRYINDEX, hit->lua_table_ref());
            lua_setglobal(uL, "__ai_hit");
            auto d3 = ui_lua_state.do_string(R"(
                local h = rawget(_G, '__ai_hit')
                LOG('hit ctrl name=[', h:GetName(), '] depth=', h:Depth(),
                    ' bounds=', h:Left(), h:Top(), h:Right(), h:Bottom())
                local p = h:GetParent()
                if p then
                    LOG('hit parent name=[', p:GetName(), '] depth=', p:Depth())
                end
                return true
            )");
            if (!d3) spdlog::warn("hit dump error: {}", d3.error().message);
        }
        auto* hit2 = dispatch.hit_test(uL, root, cx, cy);
        if (hit2 && hit2->lua_table_ref() >= 0) {
            lua_rawgeti(uL, LUA_REGISTRYINDEX, hit2->lua_table_ref());
            lua_setglobal(uL, "__ai_hit2");
            const Answer d4 = ask(uL, script::gate_lobby_describe_hit);
            if (!d4) spdlog::warn("hit2 dump error: {}", d4.error);
        }
    }
    // The lists of colors and teams are pictures: click one, and then its first entry.
    osc::ui::UIControl* bmp_combo = nullptr;
    for (auto& p : ui_registry.all()) {
        auto* c = p.get();
        if (c && !c->destroyed() && c->name() == "BitmapCombo") {
            bmp_combo = c;
            break;
        }
    }
    if (!bmp_combo) {
        spdlog::error("[FAIL] no BitmapCombo found in lobby");
        return 1;
    }
    lua_rawgeti(uL, LUA_REGISTRYINDEX, bmp_combo->lua_table_ref());
    lua_setglobal(uL, "__bmp_combo");
    const Answer bd1 = ask(uL, script::gate_lobby_picture_box);
    if (!bd1) {
        spdlog::error("BitmapCombo dump error: {}", bd1.error);
        return 1;
    }
    const double bcx = bd1.number(0), bcy = bd1.number(1);
    {
        osc::ui::UIDispatch dispatch;
        dispatch.on_cursor_pos(bcx, bcy);
        dispatch.on_mouse_button(0, 1, 0);
        dispatch.dispatch_events(uL, ui_registry);
    }
    pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                 ui_registry, 2,
                                 ui_frame_count);
    const Answer bd2 = ask(uL, script::gate_lobby_picture_list);
    if (!bd2) {
        spdlog::error("BitmapCombo open dump error: {}", bd2.error);
        return 1;
    }
    const double bix = bd2.number(0), biy = bd2.number(1);
    {
        osc::ui::UIDispatch dispatch;
        osc::ui::UIControl* root = nullptr;
        lua_pushstring(uL, "__osc_root_frame");
        lua_rawget(uL, LUA_REGISTRYINDEX);
        if (lua_istable(uL, -1)) {
            lua_pushstring(uL, "_c_object");
            lua_rawget(uL, -2);
            if (lua_islightuserdata(uL, -1))
                root = static_cast<osc::ui::UIControl*>(lua_touserdata(uL, -1));
            lua_pop(uL, 1);
        }
        lua_pop(uL, 1);
        auto* hit = dispatch.hit_test(uL, root, bix, biy);
        if (hit && hit->lua_table_ref() >= 0) {
            lua_rawgeti(uL, LUA_REGISTRYINDEX, hit->lua_table_ref());
            lua_setglobal(uL, "__bc_hit");
            ask(uL, script::gate_lobby_picture_hit).logged("lobbyai");
        } else {
            spdlog::info("BitmapCombo item hit: NOTHING at ({:.0f},{:.0f})",
                         bix, biy);
        }
        osc::ui::UIDispatch dispatch2;
        dispatch2.on_cursor_pos(bix, biy);
        dispatch2.on_mouse_button(0, 1, 0);
        dispatch2.dispatch_events(uL, ui_registry);
    }
    pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                 ui_registry, 2,
                                 ui_frame_count);
    auto bd3 = ui_lua_state.do_string(R"(
        local bc = rawget(_G, '__bmp_combo')
        LOG('BitmapCombo after select: curIndex=', bc._curIndex,
            ' (was ', rawget(_G, '__bc_before'), ')',
            ' dd hidden=', bc._dropdown:IsHidden())
        return true
    )");
    if (!bd3) spdlog::warn("BitmapCombo select dump error");

    // The list of factions: the one whose last entry is the picture for a random one.
    {
        osc::ui::UIControl* faction = nullptr;
        for (auto& p : ui_registry.all()) {
            auto* c = p.get();
            if (!c || c->destroyed() || c->name() != "BitmapCombo" ||
                c->lua_table_ref() < 0)
                continue;
            lua_rawgeti(uL, LUA_REGISTRYINDEX, c->lua_table_ref());
            lua_setglobal(uL, "__probe");
            bool is_faction = false;
            if (ui_lua_state.do_string(
                    "local c = rawget(_G, '__probe')\n"
                    "local a = c._array\n"
                    "if not a then return false end\n"
                    "local n = 0\n"
                    "for k, v in a do n = n + 1 end\n"
                    "local last = a[n]\n"
                    "return type(last) == 'string' and "
                    "string.find(last, 'random_ico') ~= nil")) {
                is_faction = lua_toboolean(uL, -1) != 0;
                lua_pop(uL, 1);
            }
            if (is_faction) { faction = c; break; }
        }
        if (!faction) {
            spdlog::error("[FAIL] B17: no faction BitmapCombo in the lobby "
                          "— lobby.lua:2005 never ran, or factionBmps lost "
                          "its random entry");
            return 1;
        }
        lua_rawgeti(uL, LUA_REGISTRYINDEX, faction->lua_table_ref());
        lua_setglobal(uL, "__fc");
        const Answer f1 = ask(uL, script::gate_lobby_faction_box);
        if (!f1) {
            spdlog::error("B17 dump error: {}", f1.error);
            return 1;
        }
        const double fx = f1.number(0), fy = f1.number(1);
        {
            osc::ui::UIDispatch d;
            d.on_cursor_pos(fx, fy);
            d.on_mouse_button(0, 1, 0);
            d.dispatch_events(uL, ui_registry);
        }
        pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                     ui_registry, 2, ui_frame_count);
        const Answer f2 = ask(uL, script::gate_lobby_faction_list);
        if (!f2) {
            spdlog::error("B17 open error: {}", f2.error);
            return 1;
        }
        const double rx2 = f2.number(0), ry2 = f2.number(1);
        // For the log: what is in front if it is not the entry.
        {
            osc::ui::UIDispatch d;
            osc::ui::UIControl* root = nullptr;
            lua_pushstring(uL, "__osc_root_frame");
            lua_rawget(uL, LUA_REGISTRYINDEX);
            if (lua_istable(uL, -1)) {
                lua_pushstring(uL, "_c_object");
                lua_rawget(uL, -2);
                if (lua_islightuserdata(uL, -1))
                    root = static_cast<osc::ui::UIControl*>(
                        lua_touserdata(uL, -1));
                lua_pop(uL, 1);
            }
            lua_pop(uL, 1);
            auto* hit = d.hit_test(uL, root, rx2, ry2);
            lua_getglobal(uL, "__fc_row");
            auto* want = static_cast<osc::ui::UIControl*>(nullptr);
            if (lua_istable(uL, -1)) {
                lua_pushstring(uL, "_c_object");
                lua_rawget(uL, -2);
                if (lua_islightuserdata(uL, -1))
                    want = static_cast<osc::ui::UIControl*>(
                        lua_touserdata(uL, -1));
                lua_pop(uL, 1);
            }
            lua_pop(uL, 1);
            if (hit != want) {
                spdlog::warn("[DIAG] B17: row2 at ({:.0f},{:.0f}) is won by "
                             "'{}' #{} instead of the row #{}",
                             rx2, ry2, hit ? hit->name() : "NOTHING",
                             hit ? hit->control_id() : -1,
                             want ? want->control_id() : -1);
                // And where it is among its parent's children, which decides between two of the
                // same depth.
                if (hit && hit->parent()) {
                    int idx = 0;
                    for (auto* ch : hit->parent()->children()) {
                        if (ch == hit) break;
                        ++idx;
                    }
                    spdlog::warn("[DIAG] B17: winner is child {} of {} "
                                 "under '{}' #{}", idx,
                                 hit->parent()->children().size(),
                                 hit->parent()->name(),
                                 hit->parent()->control_id());
                }
            }
            osc::ui::UIDispatch d2;
            d2.on_cursor_pos(rx2, ry2);
            d2.on_mouse_button(0, 1, 0);
            d2.dispatch_events(uL, ui_registry);
        }
        pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                     ui_registry, 2, ui_frame_count);
        auto f3 = ui_lua_state.do_string(R"(
            local c = rawget(_G, '__fc')
            LOG('B17 after select: curIndex=', c._curIndex,
                ' (was ', rawget(_G, '__fc_before'), ')',
                ' dd hidden=', c._dropdown:IsHidden())
            return c._curIndex ~= rawget(_G, '__fc_before')
        )");
        if (!f3) {
            spdlog::error("B17 select error: {}", f3.error().message);
            return 1;
        }
        const bool changed = lua_toboolean(uL, -1) != 0;
        lua_pop(uL, 1);
        if (!changed) {
            spdlog::error("[FAIL] B17: clicking a faction row did not "
                          "change the combo's selection");
            return 1;
        }
        spdlog::info("[PASS] B17: faction combo opens and a row click "
                     "changes the selection");
    }

    spdlog::info("[PASS] AI dropdown introspection complete");
    return 0;
}

/// --lobby-flow-test: from the menu into a hosted lobby, as main.lua does it.
int run_lobby_flow_test(osc::lua::LuaState& ui_lua_state,
                               osc::ui::UIControlRegistry& ui_registry,
                               const std::string& map_path,
                               osc::u32& ui_frame_count,
                               osc::sim::ThreadManager& ui_thread_manager) {
    if (!map_path.empty()) {
        spdlog::error("--lobby-flow-test runs from the no-map front-end boot; omit --map");
        return 1;
    }

    static osc::lua::SmokeTestHarness lobby_harness;
    lobby_harness.activate();
    lobby_harness.set_phase("LOBBY_FLOW");
    lobby_harness.install_panic_handler(ui_lua_state.raw());
    lobby_harness.install_global_interceptor(ui_lua_state.raw());
    lobby_harness.install_all_method_interceptors(ui_lua_state.raw());

    spdlog::info("=== Lobby Flow Test: ButtonSkirmish -> hosted lobby ===");
    const Answer trigger_result = ask(ui_lua_state.raw(), script::gate_lobby_click_skirmish);
    if (!trigger_result) {
        spdlog::error("Lobby flow ButtonSkirmish error: {}",
                      trigger_result.error);
        lobby_harness.print_report(true);
        lobby_harness.write_report_to_file("smoke_report.txt");
        lobby_harness.deactivate();
        return 1;
    }

    pump_ui_frames_with_controls(ui_lua_state, ui_thread_manager,
                                 ui_registry, 180,
                                 ui_frame_count);

    const Answer verify_result = ask(ui_lua_state.raw(), script::gate_lobby_is_hosted);
    if (!verify_result) {
        spdlog::error("Lobby flow verification error: {}",
                      verify_result.error);
        lobby_harness.print_report(true);
        lobby_harness.write_report_to_file("smoke_report.txt");
        lobby_harness.deactivate();
        return 1;
    }

    lua_State* uL = ui_lua_state.raw();
    const bool hosted = verify_result.yes();

    if (!hosted) {
        lua_getglobal(uL, "__osc_lobby_host_game_called");
        const bool host_game_called = lua_toboolean(uL, -1) != 0;
        lua_pop(uL, 1);
        lua_getglobal(uL, "__osc_lobby_hosting_callback_fired");
        const bool hosting_callback = lua_toboolean(uL, -1) != 0;
        lua_pop(uL, 1);
        lua_getglobal(uL, "__osc_lobby_connection_callback_fired");
        const bool connection_callback = lua_toboolean(uL, -1) != 0;
        lua_pop(uL, 1);
        lua_getglobal(uL, "__osc_pending_host_comm");
        const bool pending_host_comm = !lua_isnil(uL, -1);
        lua_pop(uL, 1);
        lua_getglobal(uL, "__osc_lobby_flow_button_skirmish_type");
        const char* button_type = lua_tostring(uL, -1);
        std::string button_type_text = button_type ? button_type : "<nil>";
        lua_pop(uL, 1);

        spdlog::error(
            "Lobby flow did not reach hosted lobby state "
            "(ButtonSkirmish={}, HostGame={}, Hosting={}, Connection={}, pending_comm={})",
            button_type_text, host_game_called, hosting_callback,
            connection_callback, pending_host_comm);
        lobby_harness.print_report(true);
        lobby_harness.write_report_to_file("smoke_report.txt");
        lobby_harness.deactivate();
        return 1;
    }

    spdlog::info("=== Lobby Flow Test Complete ===");

    // FAF's lobby warns when it is updated before its controls are there. What the host sends
    // to itself must come with a later frame, so there may be no such warning.
    lua_State* uL2 = ui_lua_state.raw();
    lua_getglobal(uL2, "__osc_pre_ui_updategame_warns");
    const int pre_ui_warns = lua_isnumber(uL2, -1) ? static_cast<int>(lua_tonumber(uL2, -1)) : -1;
    lua_pop(uL2, 1);
    spdlog::info(
        "[lobbyflow] pre-UI UpdateGame warnings = {} (must be 0; 30 means "
        "the host's boot-time broadcasts delivered before UI creation)",
        pre_ui_warns);
    if (pre_ui_warns != 0) {
        spdlog::error(
            "FAIL: shipped lobby reported {} pre-UI UpdateGame call(s); "
            "BroadcastData must not deliver the host's own broadcasts "
            "synchronously",
            pre_ui_warns);
        lobby_harness.print_report(true);
        lobby_harness.write_report_to_file("smoke_report.txt");
        lobby_harness.deactivate();
        return 1;
    }
    spdlog::info("[lobbyflow] PASS: no pre-UI UpdateGame warnings");

    // CreateTimer is FAF's own (/lua/system/utils.lua) and in none of the programs, so it must
    // not be ours. It is there, and starting and stopping one works.
    const Answer ct_result = ask(ui_lua_state.raw(), script::gate_lobby_timer);
    if (!ct_result) {
        spdlog::error("[createtimer] FAIL: probe errored: {}",
                      ct_result.error);
        lobby_harness.print_report(true);
        lobby_harness.write_report_to_file("smoke_report.txt");
        lobby_harness.deactivate();
        return 1;
    }
    const std::string ct_type = ct_result.text(0);
    const bool ct_ok = ct_result.yes(1), ct_analyzer = ct_result.yes(2);
    spdlog::info("[createtimer] RESULT: type={} roundtrip={} unitsanalyzer_module={}",
                 ct_type, ct_ok, ct_analyzer);
    if (!ct_ok) {
        spdlog::error("[createtimer] FAIL: shipped CreateTimer global missing "
                      "or Start/Stop round-trip failed");
        lobby_harness.print_report(true);
        lobby_harness.write_report_to_file("smoke_report.txt");
        lobby_harness.deactivate();
        return 1;
    }
    spdlog::info("[createtimer] PASS: shipped CreateTimer global works "
                 "(unitsanalyzer imported: {})", ct_analyzer);

    lobby_harness.print_report(true);
    lobby_harness.write_report_to_file("smoke_report.txt");
    lobby_harness.deactivate();
    return 0;
}

osc::i32 play_to_the_end(osc::sim::SimState& sim, bool first_army_too) {
    lua_State* L = sim.lua_state();
    if (const Answer killed = ask(L, script::gate_kill_commanders, first_army_too ? 1 : 2); !killed) {
        spdlog::error("play_to_the_end: {}", killed.error);
        return 0;
    }
    // Vanilla looks every 3 s, waits 15 s and ends the game 3 s later.
    for (int i = 0; i < 300 && !sim.game_ended(); ++i) sim.tick();
    return sim.result_of(0);
}

/// --draw-test: every commander dies in one tick. The shipped module takes all
/// the armies out together and ends the game, and nobody has won.
int run_draw_test(osc::sim::SimState* sim_state) {
    spdlog::info("=== DRAW TEST: simultaneous ACU death ===");
    for (int i = 0; i < 20; ++i) sim_state->tick();
    const osc::i32 result = play_to_the_end(*sim_state, true);
    if (result == 3) {
        spdlog::info("  PASS — simultaneous defeat returns Draw (3)");
    } else {
        spdlog::error("  FAIL — expected Draw (3), got {}", result);
        return 1;
    }
    return 0;
}

/// --dispatch-test: events of the interface get to the scripts.
int run_dispatch_test(osc::lua::LuaState& ui_lua_state,
                             osc::ui::UIControlRegistry& ui_registry,
                             const std::string& map_path) {
    if (!map_path.empty()) {
        spdlog::error("--dispatch-test runs from the no-map front-end boot; omit --map");
        return 1;
    }
    int failures = osc::test::test_dispatch_parity(ui_lua_state, ui_registry);
    failures += osc::test::test_dragger_retail(ui_lua_state, ui_registry);
    failures += osc::test::test_input_capture(ui_lua_state, ui_registry);
    failures += osc::test::test_keyboard_focus(ui_lua_state, ui_registry);
    return failures > 0 ? 1 : 0;
}

/// --combo-test: the scripts' drop-down list.
int run_combo_test(osc::lua::LuaState& ui_lua_state,
                          osc::ui::UIControlRegistry& ui_registry,
                          const std::string& map_path) {
    if (!map_path.empty()) {
        spdlog::error("--combo-test runs from the no-map front-end boot; omit --map");
        return 1;
    }
    return osc::test::test_combo(ui_lua_state, ui_registry) > 0 ? 1 : 0;
}

/// Numbers with commas between them, from the environment.
static std::vector<long> stage_numbers(const char* name, const char* otherwise) {
    const char* text = std::getenv(name);
    std::vector<long> out;
    for (std::istringstream in(text ? text : otherwise); in;) {
        std::string one;
        if (std::getline(in, one, ',') && !one.empty())
            out.push_back(std::strtol(one.c_str(), nullptr, 10));
    }
    return out;
}

/// The renderer that shows the state's interface, or null.
static osc::renderer::Renderer* stage_renderer(lua_State* L) {
    lua_pushstring(L, "__osc_renderer");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* renderer = static_cast<osc::renderer::Renderer*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return renderer;
}

/// The view is moved for some frames, see the header.
static void stage_move(lua_State* L, long frame_index) {
    static const auto frames = stage_numbers("OSC_STAGE_MOVE_FRAMES", "");
    static const auto keys = stage_numbers("OSC_STAGE_MOVE_KEY", "");
    static const auto side = stage_numbers("OSC_STAGE_MOVE_SIDE", "");
    if (frames.size() != 2 || (frame_index != frames[0] && frame_index != frames[1])) return;
    auto* renderer = stage_renderer(L);
    if (!renderer) return;
    auto& ui = renderer->ui_dispatch();
    const bool down = frame_index == frames[0];
    for (const long key : keys)
        ui.on_key(static_cast<osc::i32>(key), down ? GLFW_PRESS : GLFW_RELEASE, 0);
    if (side.size() == 2)
        ui.push_screen_side(down ? static_cast<osc::i32>(side[0]) : 0,
                            down ? static_cast<osc::i32>(side[1]) : 0);
}

/// A global that the chunk has left, taken from it: the value is on the stack, and gone.
static void take_global(lua_State* L, const char* name) {
    lua_pushstring(L, name);
    lua_rawget(L, LUA_GLOBALSINDEX);
    lua_pushstring(L, name);
    lua_pushnil(L);
    lua_rawset(L, LUA_GLOBALSINDEX);
}

/// `osc_stage_texts`, `osc_stage_keys` and `osc_stage_click`, see the header.
static bool stage_after(lua_State* L, osc::ui::UIDispatch& ui) {
    lua_pushstring(L, "osc_ui_registry");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const auto* controls = static_cast<const osc::ui::UIControlRegistry*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    if (!controls) return false;
    struct Box { osc::f32 left, top, right, bottom; };
    const auto box = [&](const osc::ui::UIControl& c) {
        return Box{ui.read_control_edge(L, &c, "Left"), ui.read_control_edge(L, &c, "Top"),
                   ui.read_control_edge(L, &c, "Right"), ui.read_control_edge(L, &c, "Bottom")};
    };
    const auto seen = [](const osc::ui::UIControl* c) {
        return c && !c->destroyed() && !c->hidden() && c->alpha() > 0;
    };
    take_global(L, "osc_stage_texts");
    if (lua_isstring(L, -1)) {
        const std::string what = lua_tostring(L, -1);
        struct Fill { int n = 0; Box at{1e9f, 1e9f, -1e9f, -1e9f}; };
        std::map<osc::u32, Fill> fills;
        for (const auto& one : controls->all()) {
            if (!seen(one.get())) continue;
            if (!one->text_content().empty()) {
                const Box b = box(*one);
                spdlog::info("[stage-ui] {} text {:.0f},{:.0f},{:.0f},{:.0f} {:08x} '{}'", what, b.left,
                             b.top, b.right, b.bottom, one->text_color(), one->text_content());
            } else if (one->has_solid_color()) {
                const Box b = box(*one);
                auto& fill = fills[one->solid_color()];
                ++fill.n;
                fill.at = {std::min(fill.at.left, b.left), std::min(fill.at.top, b.top),
                           std::max(fill.at.right, b.right), std::max(fill.at.bottom, b.bottom)};
            }
        }
        for (const auto& [colour, fill] : fills)
            spdlog::info("[stage-ui] {} fill {:.0f},{:.0f},{:.0f},{:.0f} {:08x} x{}", what, fill.at.left,
                         fill.at.top, fill.at.right, fill.at.bottom, colour, fill.n);
    }
    take_global(L, "osc_stage_keys");
    if (lua_isstring(L, -1)) {
        const std::string keys = lua_tostring(L, -1);
        for (size_t at = 0; at < keys.size();) {
            const osc::u32 sign = osc::utf8::next(keys, at);
            const int key = sign == '\n'   ? GLFW_KEY_ENTER
                            : sign == '\b' ? GLFW_KEY_BACKSPACE
                            : sign == 127  ? GLFW_KEY_DELETE
                                           : GLFW_KEY_ESCAPE;
            if (sign >= ' ' && sign != 127) {
                ui.on_char(sign);
            } else {
                ui.on_key(key, GLFW_PRESS, 0);
                ui.on_key(key, GLFW_RELEASE, 0);
            }
        }
    }
    take_global(L, "osc_stage_click");
    double x = 0, y = 0;
    if (lua_istable(L, -1)) {
        lua_rawgeti(L, -1, 1);
        lua_rawgeti(L, -2, 2);
        x = lua_tonumber(L, -2);
        y = lua_tonumber(L, -1);
    } else if (lua_isstring(L, -1)) {
        const std::string text = lua_tostring(L, -1);
        const osc::ui::UIControl* found = nullptr;
        for (const auto& one : controls->all())
            if (seen(one.get()) && one->text_content() == text) found = one.get();
        if (!found) {
            spdlog::error("[stage-ui] there is no '{}' to click", text);
            return false;
        }
        const Box b = box(*found);
        x = (b.left + b.right) / 2;
        y = (b.top + b.bottom) / 2;
        spdlog::info("[stage-ui] a click on '{}' at {:.0f},{:.0f}", text, x, y);
    } else {
        return false;
    }
    ui.on_cursor_pos(x, y);
    ui.on_mouse_button(GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
    return true;
}

/// See the header. The log says that it ran, or a chunk that did nothing would look like a
/// fault.
void stage_ui_lua_once(osc::lua::LuaState& ui_lua_state, long frame_index) {
    static const char* const chunk = std::getenv("OSC_STAGE_UI_LUA");
    if (!chunk) return;
    // One frame, or several with commas between them: the chunk runs at each and
    // finds which time it is, from 1, in the global `osc_stage_run`.
    static const auto at_frames = stage_numbers("OSC_STAGE_UI_FRAME", "300");
    stage_move(ui_lua_state.raw(), frame_index);
    static bool pressed = false;
    if (auto* renderer = pressed ? stage_renderer(ui_lua_state.raw()) : nullptr)
        renderer->ui_dispatch().on_mouse_button(GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE, 0);
    pressed = false;
    const auto now = std::find(at_frames.begin(), at_frames.end(), frame_index);
    if (now == at_frames.end()) return;
    lua_State* L = ui_lua_state.raw();
    lua_pushstring(L, "osc_stage_run");
    lua_pushnumber(L, static_cast<lua_Number>(now - at_frames.begin() + 1));
    lua_rawset(L, LUA_GLOBALSINDEX);
    // Keys and the mouse, for a picture of what they show.
    if (auto* renderer = stage_renderer(L)) {
        if (const char* key = std::getenv("OSC_STAGE_HOLD_KEY"))
            renderer->ui_dispatch().on_key(std::atoi(key), GLFW_PRESS, 0);
        static const auto mouse = stage_numbers("OSC_STAGE_MOUSE", "");
        const auto time = now - at_frames.begin();
        if (mouse.size() == 4 && time == 1)
            renderer->ui_dispatch().on_mouse_button(GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
        else if (mouse.size() == 4 && time > 1)
            renderer->ui_dispatch().on_cursor_pos(static_cast<double>(mouse[2]), static_cast<double>(mouse[3]));
        else if (mouse.size() >= 2)
            renderer->ui_dispatch().on_cursor_pos(static_cast<double>(mouse[0]), static_cast<double>(mouse[1]));
    }
    auto r = ui_lua_state.do_string(chunk);
    if (!r)
        spdlog::error("[stage-ui] OSC_STAGE_UI_LUA raised at frame {}: {}",
                      frame_index, r.error().message);
    else
        spdlog::info("[stage-ui] OSC_STAGE_UI_LUA ran at frame {} ({} chars)",
                     frame_index, std::strlen(chunk));
    take_global(L, "osc_stage_run");
    take_global(L, "osc_stage_close");
    const bool close = lua_toboolean(L, -1) != 0;
    if (auto* renderer = stage_renderer(L)) {
        pressed = stage_after(L, renderer->ui_dispatch());
        if (close) renderer->ask_to_close();
    }
    lua_settop(L, 0);
}

} // namespace osc::diagnostics
