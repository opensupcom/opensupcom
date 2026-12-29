#pragma once
/// What `--orders-test` and `--liveunits-test` share: a lobby-style session with
/// the shipped HUD on open ground, Lua both ways, a selection the interface
/// hears of, and clicks that go in where the window system's do.

#include "diagnostics/answer.hpp"
#include "diagnostics/main_helpers.hpp"
#include "diagnostics/gates.hpp"

#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace osc::diagnostics {

struct Gate {
    std::string tag; ///< the name in front of every line
    int pass = 0;
    int fail = 0;
    bool check(bool ok, const std::string& what) {
        if (ok) {
            ++pass;
            spdlog::info("[{}] [PASS] {}", tag, what);
        } else {
            ++fail;
            spdlog::error("[{}] [FAIL] {}", tag, what);
        }
        return ok;
    }
};

struct Fixture {
    const osc::BootContext& ctx;
    osc::renderer::InputHandler ih;
    osc::renderer::Camera cam;
    osc::sim::SimCallbackQueue queue;
    osc::ui::WorldView* wv = nullptr;
    osc::f32 origin_x = 0, origin_z = 0;
    int spawned = 0;
    Gate g;

    Fixture(const osc::BootContext& c, const char* tag) : ctx(c) { g.tag = tag; }
    ~Fixture() {
        if (supplied_view_) registry_pointer("__osc_world_view", nullptr);
        if (up_) registry_pointer("__osc_sim_callback_queue", nullptr);
    }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;

    /// Boot the lobby-style session with the shipped HUD, and give the UI what
    /// the windowed loop gives it: the selection, the order queue and a view of
    /// some open ground.
    bool stand_up() {
        if (!ctx.map_path.empty()) {
            spdlog::error("[{}] this gate runs from the no-map front-end boot; "
                          "omit --map", g.tag);
            return false;
        }
        if (!order_path_boot(ctx, ih, g.tag.c_str())) return false;
        int tried = 0;
        if (!order_path_open_site(sim(), "ueb0101", origin_x, origin_z, tried)) {
            g.check(false, "open ground in " + std::to_string(tried) +
                               " candidates");
            return false;
        }
        wv = order_path_worldview(ctx, cam, origin_x, origin_z, g.tag.c_str());
        if (!wv) return false;
        up_ = true;
        registry_pointer("__osc_sim_callback_queue", &queue);
        lua_pushstring(ui(), "__osc_world_view");
        lua_rawget(ui(), LUA_REGISTRYINDEX);
        supplied_view_ = lua_touserdata(ui(), -1) == nullptr;
        lua_pop(ui(), 1);
        if (supplied_view_) registry_pointer("__osc_world_view", wv);
        return true;
    }
    bool supplied_view() const { return supplied_view_; }

    lua_State* ui() { return ctx.ui_lua_state.raw(); }
    lua_State* sim_lua() { return ctx.sim_lua_state->raw(); }
    osc::sim::SimState& sim() { return *ctx.sim_state; }

    /// Run a chunk in one of the two states; its first result as a string
    /// ("true"/"false" for booleans, "" for nil). A raise fails the gate.
    std::string eval(osc::lua::LuaState& state, const std::string& chunk) {
        auto r = state.do_string(chunk);
        lua_State* L = state.raw();
        if (!r) {
            g.check(false, "probe raised: " + r.error().message);
            lua_settop(L, 0);
            return {};
        }
        std::string out;
        if (lua_gettop(L) > 0) {
            if (lua_isboolean(L, -1)) out = lua_toboolean(L, -1) ? "true" : "false";
            else if (lua_isstring(L, -1)) out = lua_tostring(L, -1);
        }
        lua_settop(L, 0);
        return out;
    }
    std::string ui_eval(const std::string& c) { return eval(ctx.ui_lua_state, c); }
    std::string sim_eval(const std::string& c) { return eval(*ctx.sim_lua_state, c); }

    /// The same for a .lua file of ours, with the values that it takes.
    template <typename... Args>
    Answer ui_ask(const scripts::EmbeddedScript& file, const Args&... args) {
        return checked(ask(ui(), file, args...));
    }
    template <typename... Args>
    Answer sim_ask(const scripts::EmbeddedScript& file, const Args&... args) {
        return checked(ask(sim_lua(), file, args...));
    }

    osc::sim::Unit* unit(osc::u32 id) {
        auto* e = sim().entity_registry().find(id);
        return e && e->is_unit() && !e->destroyed()
                   ? static_cast<osc::sim::Unit*>(e) : nullptr;
    }

    /// A finished unit of the focus army, on its own spot of a grid.
    osc::u32 spawn(const std::string& bp) {
        // Rows of eight, and from the first again before the map ends: no unit
        // can be told to go to a place that is not on it.
        const int i = spawned++;
        const int rows = std::max(1, static_cast<int>(
            (static_cast<osc::f32>(sim().terrain()->map_height()) - 20.0f - origin_z) / 14.0f));
        const osc::f32 x = origin_x + static_cast<osc::f32>(i % 8) * 14.0f;
        const osc::f32 z = origin_z + static_cast<osc::f32>(i / 8 % rows) * 14.0f;
        const osc::u32 id = order_path_spawn(*ctx.sim_lua_state, bp.c_str(), x, z);
        // A silo builds missiles by itself, and the army pays for them.
        if (auto* u = unit(id); u && u->auto_mode()) u->switch_auto_mode(false, ctx.sim_lua_state->raw());
        return id;
    }

    /// Any unit of any army (counted from 1), where it is wanted.
    osc::u32 put(const std::string& bp, int army, osc::f32 x, osc::f32 z) {
        return sim_ask(script::gate_put_unit, "__osc_put", bp, army, x, z).id();
    }

    std::vector<osc::u32> own_units() {
        std::vector<osc::u32> out;
        for (osc::u32 id : sim().entity_registry().ordered_ids()) {
            auto* u = unit(id);
            if (u && u->army() == 0) out.push_back(id);
        }
        return out;
    }

private:
    Answer checked(Answer answer) {
        if (!answer) g.check(false, "probe raised: " + answer.error);
        return answer;
    }
    void registry_pointer(const char* key, void* p) {
        lua_pushstring(ui(), key);
        if (p) lua_pushlightuserdata(ui(), p);
        else lua_pushnil(ui());
        lua_rawset(ui(), LUA_REGISTRYINDEX);
    }
    bool up_ = false, supplied_view_ = false;
};

inline std::vector<std::string> lines_of(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream in(s);
    for (std::string line; std::getline(in, line);)
        if (!line.empty()) out.push_back(line);
    return out;
}

/// Select `ids` the way the session does: the shipped gamemain.lua hears of it,
/// and rebuilds the orders panel.
inline void select_units(Fixture& f, const std::set<osc::u32>& ids) {
    f.ih.set_selected(ids);
    lua_State* L = f.ui();
    if (osc::core::push_gamemain_or_global(L, "OnSelectionChanged")) {
        lua_newtable(L);
        osc::lua::push_selected_units_for_ui(L);
        lua_pushvalue(L, -1);
        lua_newtable(L);
        if (lua_pcall(L, 4, 0, 0) != 0)
            f.g.check(false, std::string("OnSelectionChanged raised: ") +
                      (lua_isstring(L, -1) ? lua_tostring(L, -1) : "?"));
    } else {
        f.g.check(false, "gamemain.lua has no OnSelectionChanged");
    }
    lua_settop(L, 0);
    pump_ui_frames_with_controls(f.ctx.ui_lua_state, f.ctx.ui_thread_manager,
                                 f.ctx.ui_registry, 2, f.ctx.ui_frame_count);
}

/// Click a screen point with a real press and release, `mods` held.
inline void click_at(Fixture& f, double x, double y, int button, int mods = 0) {
    osc::ui::UIDispatch d;
    d.set_frame_context(1600, 900, &f.cam);
    d.on_cursor_pos(x, y);
    d.dispatch_events(f.ui(), f.ctx.ui_registry);
    d.on_mouse_button(button, 1, mods);
    d.dispatch_events(f.ui(), f.ctx.ui_registry);
    d.on_mouse_button(button, 0, mods);
    d.dispatch_events(f.ui(), f.ctx.ui_registry);
}

/// Click the shipped orders panel's button for `order`. False when the panel
/// has none.
inline bool click_order_button(Fixture& f, const std::string& order, int button) {
    const Answer at = f.ui_ask(script::gate_find_order_button, order);
    if (!at.yes()) return false;
    click_at(f, at.number(3), at.number(4), button);
    return true;
}

/// Look at ground with no unit within `around` to bind an order to. Vanilla's map is
/// 256 wide, and the computer builds on it too: where the wide steps find nothing the
/// narrow ones go over all of it.
inline bool look_at_empty_ground(Fixture& f, osc::f32 around) {
    const auto empty = [&](osc::f32 x, osc::f32 z) {
        for (osc::u32 id : f.sim().entity_registry().ordered_ids()) {
            const auto* u = f.unit(id);
            if (u && std::abs(u->position().x - x) <= around && std::abs(u->position().z - z) <= around)
                return false;
        }
        return f.sim().can_build_at("ueb0101", x, z, 0, 0);
    };
    const auto look = [&](osc::f32 from, osc::f32 to_x, osc::f32 to_z, osc::f32 step) {
        for (osc::f32 z = from; z <= to_z; z += step)
            for (osc::f32 x = from; x <= to_x; x += step) {
                if (!empty(x, z)) continue;
                f.cam.set_target(x, z);
                f.cam.set_distance(60.0f);
                return true;
            }
        return false;
    };
    const auto& map = *f.sim().terrain();
    return look(80, 440, 440, 20) || look(30, static_cast<osc::f32>(map.map_width()) - 30,
                                          static_cast<osc::f32>(map.map_height()) - 30, 4);
}

/// Press a key and let it go, with nothing in the interface holding the keyboard.
inline void press_key(Fixture& f, int key, int mods = 0) {
    f.ctx.ui_registry.set_keyboard_focus(nullptr);
    osc::ui::UIDispatch d;
    d.set_frame_context(1600, 900, &f.cam);
    d.on_key(key, 1, mods);
    d.on_key(key, 0, mods);
    d.dispatch_events(f.ui(), f.ctx.ui_registry);
}

inline std::string id_list(const std::set<osc::u32>& ids) {
    std::string s;
    for (osc::u32 id : ids) s += (s.empty() ? "" : ",") + std::to_string(id);
    return "{" + s + "}";
}

inline void drain(Fixture& f) {
    osc::lua::drain_sim_callbacks(f.queue, f.sim(), f.sim_lua());
}

} // namespace osc::diagnostics
