/// `--clicks-test`: as many orders as clicks. The shipped scripts make the buttons of the
/// construction panel anew while a player clicks, so most clicks land on a button that has
/// never seen the mouse move. Presses and releases go in where the window system's do. Every
/// check says what it counted.
///   I  a unit's picture: at three speeds and all in one frame, with Shift, with a queue that is empty, long or at work, for one factory and three
///   Q  a picture in the queue: one more, one less
///   E  a building's picture, for an engineer
///   R  a row of buildings dragged out in the world, and a template
///   M  what can move and is built in the field: where it is let
///   B  the Repair button on a wreck: FAF's scripts have it built anew, vanilla's do nothing
///   H  how high the preview and the order are: at the mouse on land and on the water, or on the sea floor

#include "diagnostics/orders_fixture.hpp"

#include "core/game_state.hpp"
#include "lua/factory_queue.hpp"
#include "lua/sync_channel.hpp"
#include "map/pathfinding_grid.hpp"
#include "ui/build_in_hand.hpp"
#include "ui/command_mode.hpp"
#include "ui/selection_events.hpp"
#include "ui/ui_dispatch.hpp"
#include "ui/world_view.hpp"

#include <GLFW/glfw3.h>
#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <cmath>
#include <map>

namespace osc::diagnostics {
namespace {

constexpr const char* kUnit = "uel0105";

/// The interface and the simulation, sixty frames and ten beats a second.
class Player {
public:
    explicit Player(Fixture& fixture) : f(fixture) {
        mouse_.set_frame_context(1600, 900, &f.cam);
        keep(&shown_);
    }
    ~Player() { keep(nullptr); }

    void frame() {
        int beats = 0;
        if (++frames_ % 6 == 0) {
            f.sim().tick();
            lua::sync_beat(f.sim_lua(), f.ui());
            ++beats;
        }
        drain(f);
        f.ih.prune_hidden_selection(f.sim());
        ui::announce_selection(f.ui(), f.ih.selected(), false, announced_);
        f.ctx.ui_thread_manager.resume_all(++f.ctx.ui_frame_count);
        if (beats) core::call_on_beat(f.ui(), sim::SimState::SECONDS_PER_TICK);
        const bool refresh = f.ih.take_selection_refresh(f.sim(), announced_);
        ui::announce_selection(f.ui(), f.ih.selected(), refresh, announced_);
        lua::dispatch_queue_changed(f.ui(), f.sim(), shown_, watched_, rows_);
        ui::sync_build_ghost(f.ui());
        mouse_.run_frame(f.ui(), f.ctx.ui_registry, 1.0 / 60.0);
    }
    void frames(int n) {
        while (n-- > 0) frame();
    }
    void select(const std::set<u32>& ids) {
        f.ih.set_selected(ids);
        frames(3);
    }
    void mouse_to(double x, double y) {
        x_ = x;
        y_ = y;
        mouse_.on_cursor_pos(x, y);
        frame();
    }
    double mouse_x() const { return x_; }
    double mouse_y() const { return y_; }
    void press(int button, int mods) { mouse_.on_mouse_button(button, GLFW_PRESS, mods); }
    void release(int button, int mods) { mouse_.on_mouse_button(button, GLFW_RELEASE, mods); }
    void nudge(double by) { mouse_.on_cursor_pos(x_ + by, y_); }

    /// The engineer and what to build, as after a click on its picture.
    void begin(u32 engineer, const std::string& id) {
        select({engineer});
        f.ui_eval("import('/lua/ui/game/commandmode.lua').StartCommandMode('build', {name = '" + id + "'})");
    }
    void over(f32 x, f32 z) {
        f32 sx = 0, sy = 0;
        f.wv->project(x, f.sim().surface_height(x, z), z, sx, sy);
        mouse_to(sx, sy);
    }
    /// Press, drag, look at what is shown, let go.
    std::vector<ui::PlannedBuilding> drag(f32 ax, f32 az, f32 bx, f32 bz) {
        over(ax, az);
        press(0, 0);
        frame();
        over(bx, bz);
        const auto a = ui::build_in_hand(f.ui()).press.value_or(Vector3{});
        f32 y = 0;
        f.wv->get_mouse_world_pos(static_cast<f32>(x_), static_cast<f32>(y_), bx, y, bz);
        const auto shown = ui::planned_buildings(f.ui(), f.sim(), a.x, a.z, bx, bz, 0);
        release(0, 0);
        frames(2);
        return shown;
    }

    /// Put the mouse on the picture of `id` in one of the panel's two rows.
    bool point_at(const char* row, const std::string& id) {
        const Answer at = f.ui_ask(script::gate_find_picture, row, id);
        if (at.values.size() != 2) return false;
        mouse_to(at.number(0), at.number(1));
        return true;
    }

    /// Count the calls of OnClick from now on, on the buttons there are and on those
    /// the panel makes later.
    void count_calls() {
        f.ui_ask(script::gate_count_clicks);
    }
    int calls() { return std::atoi(f.ui_eval("return __clicks").c_str()); }

    /// What the panel says is ordered of `id`.
    int shown(const std::string& id) {
        return f.ui_ask(script::gate_count_ordered, id).whole(0, 0);
    }

private:
    void keep(lua::FactoryQueueDisplay* display) {
        lua_pushstring(f.ui(), "__osc_factory_queue");
        if (display) lua_pushlightuserdata(f.ui(), display);
        else lua_pushnil(f.ui());
        lua_rawset(f.ui(), LUA_REGISTRYINDEX);
    }

    Fixture& f;
    ui::UIDispatch mouse_;
    lua::FactoryQueueDisplay shown_;
    std::set<u32> announced_;
    u32 watched_ = 0;
    std::vector<sim::BuildQueueEntry> rows_;
    int frames_ = 0;
    double x_ = 0, y_ = 0;
};

std::string num_text(f32 v) { return std::to_string(static_cast<int>(v)); }

/// How somebody clicks.
struct Hand {
    std::string says;
    int down = 3, up = 3; // frames
    bool moves = false;
    int mods = 0;
    int button = 0;
    int times = 10;
};

int ordered(Fixture& f, u32 factory, const std::string& id) {
    const auto* u = f.unit(factory);
    int n = 0;
    if (u)
        for (const auto& row : u->display_build_queue())
            if (row.blueprint_id == id) n += row.count;
    return n;
}

struct Counted {
    int calls = 0;
    int lag = 0; // frames from the last release until the panel said what was ordered
};

/// Click, and wait for the panel to say what `factory` was given.
Counted click_away(Fixture& f, Player& p, const Hand& hand, u32 factory = 0, const std::string& id = kUnit) {
    Counted out;
    const int before = p.calls();
    for (int i = 0; i < hand.times; ++i) {
        p.press(hand.button, hand.mods);
        p.frames(hand.down);
        if (hand.moves) p.nudge(i % 2 ? -1 : 1);
        p.release(hand.button, hand.mods);
        if (i + 1 < hand.times) p.frames(hand.up);
    }
    p.frame();
    p.frame(); // the order is given in the first and carried out in the second
    out.lag = 2;
    while (factory && out.lag < 120 && p.shown(id) != ordered(f, factory, id)) {
        p.frame();
        ++out.lag;
    }
    out.calls = p.calls() - before;
    return out;
}

std::string said(const Hand& hand, const Counted& got, int orders) {
    return hand.says + ": " + std::to_string(hand.times) + " clicks, " + std::to_string(got.calls) +
           " heard, " + std::to_string(orders) + " ordered, shown after " + std::to_string(got.lag) +
           " frames";
}

const std::vector<Hand> kHands{
    {"100 ms, the mouse still", 3, 3},
    {"60 ms, the mouse still", 2, 2},
    {"150 ms, the mouse still", 4, 5},
    {"100 ms, the mouse moving", 3, 3, true},
    {"60 ms, the mouse still, with Shift", 2, 2, false, GLFW_MOD_SHIFT},
    {"all in one long frame, the mouse still", 0, 0},
};

void fill_stores(Fixture& f) {
    f.sim_eval("local b = ArmyBrains[1]\n"
               "b:GiveStorage('MASS', 1e7) b:GiveStorage('ENERGY', 1e7)\n"
               "b:GiveResource('MASS', 1e7) b:GiveResource('ENERGY', 1e7)");
}

void build_rate(Fixture& f, u32 id, const char* rate) {
    f.sim_eval("GetEntityById(" + std::to_string(id) + "):SetBuildRate(" + rate + ")");
}

/// What one click asks for, read from the mounted panel: a click with Shift is worth
/// more than one, in both games the same for a unit's picture and one in the queue.
int worth(const Hand& hand) { return hand.mods & GLFW_MOD_SHIFT ? 5 : 1; }

void check_items(Fixture& f, Player& p) {
    const u32 hall = f.spawn("ueb0101");
    if (!f.g.check(hall != 0, "I0 a factory (precondition)")) return;
    build_rate(f, hall, "0.0001"); // nothing is finished until a check wants it
    p.select({hall});
    p.count_calls();
    if (!f.g.check(p.point_at("choices", kUnit), "I0 the panel has its picture (precondition)")) return;
    const auto run = [&](const std::string& tag, const Hand& hand) {
        const int before = ordered(f, hall, kUnit);
        const auto got = click_away(f, p, hand, hall);
        const int orders = ordered(f, hall, kUnit) - before;
        f.g.check(got.calls == hand.times && orders == hand.times * worth(hand) &&
                      p.shown(kUnit) == ordered(f, hall, kUnit),
                  tag + " " + said(hand, got, orders));
    };
    for (const Hand& hand : kHands) {
        f.unit(hall)->clear_commands("clicks gate");
        p.frames(12);
        run("I1 queue empty,", hand);
    }
    for (const Hand& hand : kHands) run("I2 one in the making,", hand);

    f.unit(hall)->clear_commands("clicks gate");
    for (int i = 0; i < 12; ++i)
        for (const char* kind : {"uel0201", "uel0106"})
            f.ui_eval("IssueBlueprintCommand('UNITCOMMAND_BuildFactory', '" + std::string(kind) + "', 1, false)");
    p.frames(12);
    p.point_at("choices", kUnit);
    for (const Hand& hand : kHands) {
        const int before = ordered(f, hall, kUnit);
        const auto got = click_away(f, p, hand);
        const int orders = ordered(f, hall, kUnit) - before;
        f.g.check(got.calls == hand.times && orders == hand.times * worth(hand),
                  "I3 behind 24 others, " + said(hand, got, orders));
    }

    // Units come out while the player clicks: what is made and what is still to come are
    // together what was ordered.
    const auto made = [&] {
        const auto units = f.own_units();
        return static_cast<int>(std::count_if(units.begin(), units.end(), [&](u32 id) {
            const auto* u = f.unit(id);
            return u->blueprint_id() == kUnit && !u->is_being_built();
        }));
    };
    const auto rolls_out = [&] {
        const auto& orders = f.unit(hall)->command_queue();
        return !orders.empty() && orders.front().factory_finish_pending;
    };
    for (Hand hand : kHands) {
        if (hand.down == 0) continue; // nothing is finished within a frame
        hand.times = 60;
        f.unit(hall)->clear_commands("clicks gate");
        p.frames(60);
        p.point_at("choices", kUnit);
        fill_stores(f);
        const int before = made();
        build_rate(f, hall, "100000");
        const auto got = click_away(f, p, hand);
        build_rate(f, hall, "0.0001");
        for (int i = 0; i < 1200 && rolls_out(); ++i) p.frame();
        const int finished = made() - before, orders = finished + ordered(f, hall, kUnit);
        f.g.check(finished > 0 && got.calls == hand.times && orders == hand.times * worth(hand),
                  "I4 " + std::to_string(finished) + " finished meanwhile, " + said(hand, got, orders));
    }

    const u32 second = f.spawn("ueb0101"), third = f.spawn("ueb0101");
    build_rate(f, second, "0.0001");
    build_rate(f, third, "0.0001");
    for (const Hand& hand : kHands) {
        for (u32 id : {hall, second, third}) f.unit(id)->clear_commands("clicks gate");
        p.select({hall, second, third});
        p.point_at("choices", kUnit);
        const auto got = click_away(f, p, hand);
        const int least = std::min({ordered(f, hall, kUnit), ordered(f, second, kUnit), ordered(f, third, kUnit)}),
                  most = std::max({ordered(f, hall, kUnit), ordered(f, second, kUnit), ordered(f, third, kUnit)});
        f.g.check(got.calls == hand.times && least == most && least == hand.times * worth(hand),
                  "I5 three factories, " + said(hand, got, least));
    }
}

void check_queue_pictures(Fixture& f, Player& p) {
    const u32 hall = f.spawn("ueb0101");
    build_rate(f, hall, "0.0001");
    p.select({hall});
    f.ui_eval("IssueBlueprintCommand('UNITCOMMAND_BuildFactory', 'uel0201', 3, false)\n"
              "IssueBlueprintCommand('UNITCOMMAND_BuildFactory', '" + std::string(kUnit) + "', 80, false)");
    p.frames(12);
    if (!f.g.check(p.point_at("secondaryChoices", kUnit), "Q0 the queue shows its picture (precondition)")) return;
    for (const int button : {0, 1})
        for (Hand hand : kHands) {
            hand.button = button;
            const int before = ordered(f, hall, kUnit);
            const auto got = click_away(f, p, hand, hall);
            const int orders = ordered(f, hall, kUnit) - before;
            f.g.check(got.calls == hand.times && orders == (button ? -1 : 1) * hand.times * worth(hand) &&
                          p.shown(kUnit) == ordered(f, hall, kUnit),
                      std::string(button ? "Q2 one less, " : "Q1 one more, ") + said(hand, got, orders));
        }
}

void check_buildings(Fixture& f, Player& p) {
    const u32 engineer = f.spawn("uel0105");
    p.select({engineer});
    f.ui_eval("rawset(_G, '__started', 0)\n"
              "local mode = import('/lua/ui/game/commandmode.lua')\n"
              "rawset(_G, '__start', mode.StartCommandMode)\n"
              "mode.StartCommandMode = function(m, d)\n"
              "  if m == 'build' and d.name == 'ueb1101' then __started = __started + 1 end\n"
              "  return __start(m, d)\n"
              "end");
    if (!f.g.check(p.point_at("choices", "ueb1101"), "E0 the panel has a generator (precondition)")) return;
    const auto started = [&] { return std::atoi(f.ui_eval("return __started").c_str()); };
    for (const Hand& hand : kHands) {
        const int before = started();
        const auto got = click_away(f, p, hand);
        f.g.check(got.calls == hand.times && started() - before == hand.times,
                  "E1 a building, " + said(hand, got, started() - before));
    }
    f.ui_eval("local mode = import('/lua/ui/game/commandmode.lua')\n"
              "mode.StartCommandMode = __start\n"
              "mode.EndCommandMode(true)");
}

/// R: what a drag shows is what it orders. How far apart the buildings stand, and which of
/// them come in rows, is read from the mounted blueprints: the two games differ.
void check_rows(Fixture& f, Player& p) {
    // Ground that takes a factory wherever it is asked, and the engineer beside it.
    f32 mx = 0, mz = 0;
    const auto open = [&](f32 x, f32 z) {
        for (f32 dz = -12; dz <= 12; dz += 4)
            for (f32 dx = -12; dx <= 12; dx += 4)
                if (!f.sim().can_order_build_at("ueb0101", x + dx, z + dz, 0)) return false;
        return true;
    };
    const auto& map = *f.sim().terrain();
    for (f32 z = 40; !mx && z < static_cast<f32>(map.map_height()) - 40; z += 4)
        for (f32 x = 40; !mx && x < static_cast<f32>(map.map_width()) - 40; x += 4)
            if (open(x, z)) mx = x + 0.3f, mz = z + 0.3f; // between two cells is nobody's
    if (!f.g.check(mx > 0, "R0 open ground (precondition)")) return;
    f.cam.set_target(mx, mz);
    f.cam.set_distance(90.0f);
    const u32 engineer = order_path_spawn(*f.ctx.sim_lua_state, "uel0105", mx, mz + 15);
    for (const std::string id : {"ueb1101", "ueb0101", "ueb5101", "ueb2101", "ueb1103", "ueb1106"}) {
        const Answer skirt = f.ui_ask(script::gate_skirt, id);
        const f32 step = static_cast<f32>(skirt.number(0));
        const bool rows = skirt.yes(1);
        for (const auto [dx, dz] : {std::pair{24.0f, 0.0f}, {0.0f, -23.0f}, {-24.0f, 11.0f}}) {
            p.begin(engineer, id);
            const auto shown = p.drag(mx - dx / 2, mz - dz / 2, mx + dx / 2, mz + dz / 2);
            const auto& queue = f.unit(engineer)->command_queue();
            size_t allowed = 0;
            std::string refused;
            bool same = true, beside = true;
            for (size_t i = 0; i < shown.size(); ++i) {
                if (i > 0)
                    beside = beside && std::max(std::abs(shown[i].at.x - shown[i - 1].at.x),
                                                std::abs(shown[i].at.z - shown[i - 1].at.z)) == step;
                if (!shown[i].allowed) {
                    refused = " (" + shown[i].refusal + ")";
                    continue;
                }
                same = same && allowed < queue.size() && queue[allowed].blueprint_id == id &&
                       queue[allowed].target_pos.x == shown[i].at.x && queue[allowed].target_pos.z == shown[i].at.z;
                ++allowed;
            }
            const f32 along = std::max(std::abs(dx), std::abs(dz));
            const bool whole = rows ? std::abs(static_cast<f32>(shown.size() - 1) * step - along) <= step + 1 &&
                                          shown.size() > 1
                                    : shown.size() == 1;
            f.g.check(same && beside && whole && allowed == queue.size() && (id == "ueb1103" || allowed == shown.size()),
                      "R1 " + id + (rows ? ", " + num_text(step) + " apart" : ", which comes alone") + ", " +
                          num_text(along) + " along: " + std::to_string(shown.size()) + " shown, " +
                          std::to_string(allowed) + " of them green" + refused + ", " + std::to_string(queue.size()) + " ordered");
            f.unit(engineer)->clear_commands("clicks gate");
            p.frames(12);
        }
    }

    // A template of two that stand there, as the shipped scripts take it from a selection
    // and begin with it.
    const u32 first = order_path_spawn(*f.ctx.sim_lua_state, "ueb1101", mx - 10.5f, mz - 12.5f);
    const u32 other = order_path_spawn(*f.ctx.sim_lua_state, "ueb2101", mx - 5.5f, mz - 10.5f);
    p.select({first, other});
    f.ui_eval("GenerateBuildTemplateFromSelection()\nrawset(_G, '__two', GetActiveBuildTemplate())");
    p.begin(engineer, f.ui_eval("return __two[3][1]"));
    f.ui_eval("SetActiveBuildTemplate(__two)");
    const auto pair = p.drag(mx, mz, mx, mz);
    const auto& queue = f.unit(engineer)->command_queue();
    f.g.check(pair.size() == 2 && queue.size() == 2 && queue[1].target_pos.x - queue[0].target_pos.x == 5 &&
                  queue[1].target_pos.z - queue[0].target_pos.z == 2,
              "R2 a click with a template of two orders both, as they stood: " + std::to_string(queue.size()));
    f.ui_eval("rawset(_G, '__two', nil)");
}

/// M: an experimental, an Atlantis: all that can move and an engineer builds, by the mounted
/// blueprints. Where one is let is held against where a real one of its kind may stand.
void check_mobile_sites(Fixture& f, Player& p) {
    std::istringstream list(f.sim_eval(
        "local ids = {}\n"
        "for id, bp in __blueprints do\n"
        "  local c = type(id) == 'string' and bp.CategoriesHash\n"
        "  if c and c.NEEDMOBILEBUILD and c.MOBILE and not c.STRUCTURE then table.insert(ids, id) end\n"
        "end\n"
        "table.sort(ids)\n"
        "return table.concat(ids, ' ')"));
    auto& sim = f.sim();
    const auto& grid = *sim.pathfinding_grid();
    const auto remove = [&](u32 id) {
        f.sim_ask(script::gate_destroy_unit, std::to_string(id));
        p.frames(6);
    };
    int kinds = 0;
    for (std::string id; list >> id; ++kinds) {
        const u32 sample = f.spawn(id);
        if (!f.g.check(f.unit(sample) != nullptr, "M0 one " + id + " (precondition)")) continue;
        map::Footprint body = f.unit(sample)->footprint();
        const bool flies = f.unit(sample)->is_air_unit();
        if (flies) body.caps = map::kLayerAir;
        if (f.unit(sample)->motion_type() == "RULEUMT_SurfacingSub") body.caps |= map::kLayerSub;
        body.flags = 0;
        remove(sample);

        struct Place { f32 x = 0, z = 0, away = 1e9f; } good, bad;
        int may = 0, may_not = 0, wrong = 0;
        std::string rule;
        for (f32 z = 2; z < static_cast<f32>(grid.grid_height()); z += 3)
            for (f32 x = 2; x < static_cast<f32>(grid.grid_width()); x += 3) {
                const bool stands = grid.may_stand(body, body.origin(x, z));
                ++(stands ? may : may_not);
                wrong += sim.can_build_at(id, x, z) != stands;
                std::string why;
                const bool let = sim.can_order_build_at(id, x, z, 0, &why);
                // The player's order knows nothing of rocks and wrecks (exe 0x008c7620).
                wrong += let && !grid.ground_layers(body, body.origin(x, z));
                Place& nearest = let ? good : bad;
                const f32 away = std::hypot(x - f.origin_x, z - f.origin_z);
                if ((let || !stands) && away < nearest.away) {
                    nearest = {x, z, away};
                    if (!let) rule = why;
                }
            }
        f.g.check(wrong == 0 && may > 0 && may_not > 0,
                  "M1 " + id + " is begun where it may stand: " + std::to_string(may) + " places, and " +
                      std::to_string(may_not) + " where not, " + std::to_string(wrong) + " wrong");
        if (good.away > 1e8f || bad.away > 1e8f) continue;

        // An engineer of its kind, just clear of the place.
        const f32 side = static_cast<f32>(f.sim_ask(script::gate_skirt, id).number(0));
        const auto engineer_at = [&](const Place& at) {
            f.cam.set_target(at.x, at.z);
            f.cam.set_distance(90.0f);
            const f32 to = at.x < static_cast<f32>(grid.grid_width()) / 2 ? 1.0f : -1.0f;
            const std::string maker = std::string(id[1] == 's' ? "x" : "u") + id[1] + "l0309";
            return order_path_spawn(*f.ctx.sim_lua_state, maker.c_str(), at.x + to * (side / 2 + 3), at.z);
        };
        u32 engineer = engineer_at(bad);
        p.begin(engineer, id);
        const auto red = p.drag(bad.x, bad.z, bad.x, bad.z);
        const size_t none = f.unit(engineer)->command_queue().size();
        f.g.check(red.size() == 1 && !red[0].allowed && none == 0,
                  "M2 " + id + " at a place refused (" + rule + ") is red and not ordered: " + std::to_string(none));

        // The computer's order for that place goes to one that will do.
        const bool says_no = f.sim_ask(script::gate_ai_build_at, std::to_string(engineer), id, bad.x, bad.z).text() == "false";
        const auto& moved = f.unit(engineer)->command_queue();
        const bool one = moved.size() == 1 && moved.front().blueprint_id == id;
        const f32 far = one ? std::hypot(moved.front().target_pos.x - bad.x, moved.front().target_pos.z - bad.z) : 0;
        f.g.check(says_no && one && far > 1 && sim.can_build_at(id, moved.front().target_pos.x, moved.front().target_pos.z),
                  "M3 " + id + " ordered there by a computer goes " + num_text(far) + " ogrids off");
        remove(engineer);

        engineer = engineer_at(good);
        p.begin(engineer, id);
        const auto green = p.drag(good.x, good.z, good.x, good.z);
        const bool ordered = f.unit(engineer)->command_queue().size() == 1;
        const sim::Unit* begun = nullptr;
        // Trees that stand there are reclaimed first, each for itself in vanilla.
        for (int i = 0; i < 1500 && !begun && f.unit(engineer) && !f.unit(engineer)->command_queue().empty(); ++i) {
            p.frames(12);
            for (u32 own : f.own_units())
                if (const auto* u = f.unit(own); u->blueprint_id() == id && u->is_being_built()) begun = u;
        }
        const bool there = begun && !green.empty() && std::abs(begun->position().x - green[0].at.x) < 1 &&
                           std::abs(begun->position().z - green[0].at.z) < 1;
        f.g.check(green.size() == 1 && green[0].allowed && ordered && there,
                  "M4 " + id + " at a place that is green is ordered and begun there" +
                      (begun ? ", on layer " + begun->layer() : ": it was not"));
        if (begun) remove(begun->entity_id());
        remove(engineer);
    }
    f.g.check(kinds >= 10, "M5 kinds that can move and need an engineer: " + std::to_string(kinds));
}

void check_repair_of_wreck(Fixture& f, Player& p) {
    const std::string id = "ueb1101";
    const Vector3 at = f.sim().build_place(id, f.origin_x + 6, f.origin_z + 6);
    const u32 engineer = order_path_spawn(*f.ctx.sim_lua_state, "uel0105", at.x - 6, at.z);
    const u32 built = order_path_spawn(*f.ctx.sim_lua_state, id.c_str(), at.x, at.z);
    const u32 next = f.sim().entity_registry().next_entity_id();
    f.sim_eval("local u = GetEntityById(" + std::to_string(built) + ")\nu:CreateWreckageProp(0)\nu:Destroy()");
    p.frames(12);
    const sim::Entity* wreck = nullptr;
    for (const u32 i : f.sim().entity_registry().ordered_ids())
        if (const auto* e = f.sim().entity_registry().find(i); i >= next && e->is_prop()) wreck = e;
    if (!f.g.check(wreck && f.unit(engineer), "B0 a wreck and an engineer (precondition)")) return;
    const u32 wreck_id = wreck->entity_id();
    f.cam.set_target(at.x, at.z);
    f.cam.set_distance(60.0f);
    p.select({engineer});
    f.ui_eval("import('/lua/ui/game/commandmode.lua').StartCommandMode('order', {name = 'RULEUCC_Repair'})");
    p.over(at.x, at.z);
    p.press(0, 0);
    p.release(0, 0);
    p.frames(18);
    const auto& queue = f.unit(engineer)->command_queue();
    const bool ordered = queue.size() == 1 && queue.front().type == sim::CommandType::BuildMobile &&
                         queue.front().blueprint_id == id && queue.front().target_pos.x == at.x && queue.front().target_pos.z == at.z;
    const bool faf = game_profile() == GameProfile::FafExe;
    f.g.check(faf ? ordered : queue.empty(),
              std::string("B1 Repair on a wreck of ") + id + (faf ? " has it built anew: " : ", which vanilla has no use for: ") +
                  std::to_string(queue.size()) + " orders");
    f.unit(engineer)->clear_commands("clicks gate");
    if (f.sim().entity_registry().find(wreck_id)) f.sim_eval("GetEntityById(" + std::to_string(wreck_id) + "):Destroy()");
    f.sim_ask(script::gate_destroy_unit, std::to_string(engineer));
    p.frames(12);
}

/// H: what is put on the water is shown and ordered there, so that it is under the mouse whatever
/// way the camera looks; what may stand on the sea floor is straight below.
void check_heights(Fixture& f, Player& p) {
    auto& sim = f.sim();
    const auto& map = *sim.terrain();
    const std::string floor = f.sim_eval(
        "local ids = {}\n"
        "for id, bp in __blueprints do\n"
        "  local on = bp.Physics.BuildOnLayerCaps\n"
        "  if type(id) == 'string' and string.sub(id, 1, 3) == 'ueb' and type(on) == 'table' and on.LAYER_Seabed\n"
        "     and (bp.Physics.BuildRestriction or 'RULEUBR_None') == 'RULEUBR_None' then table.insert(ids, id) end\n"
        "end table.sort(ids) return ids[1]");
    struct Kind { std::string id; bool wet, on_floor; };
    for (const Kind& kind : {Kind{"ueb1101", false, false}, Kind{"ueb0103", true, false}, Kind{floor, true, true}}) {
        if (kind.id.empty()) continue; // vanilla has only extractors for it
        // Where the water is deepest, or on dry land.
        f32 x = 0, z = 0, depth = kind.wet ? 2.0f : -1.0f;
        for (f32 pz = 40; pz < static_cast<f32>(map.map_height()) - 40; pz += 4)
            for (f32 px = 40; px < static_cast<f32>(map.map_width()) - 40; px += 4) {
                const f32 here = sim.surface_height(px, pz) - map.get_terrain_height(px, pz);
                if ((kind.wet ? here <= depth : here > 0 || depth >= 0) || !sim.can_order_build_at(kind.id, px, pz, 0))
                    continue;
                x = px, z = pz, depth = here;
            }
        if (!f.g.check(x > 0, "H0 a place for " + kind.id + (kind.wet ? " at sea" : " on land") + " (precondition)")) continue;
        const u32 engineer = order_path_spawn(*f.ctx.sim_lua_state, "uel0309", x, z + 12);
        for (const f32 pitch : {0.6f, 1.55f}) {
            const Vector3 middle = sim.build_place(kind.id, x, z);
            f.cam.set_terrain(sim.terrain()); // or it would look at height 0
            f.cam.set_target(x, z);
            f.cam.set_distance(60.0f);
            f.cam.set_pitch(pitch);
            p.begin(engineer, kind.id);
            const auto shown = p.drag(middle.x, middle.z, middle.x, middle.z);
            const auto& queue = f.unit(engineer)->command_queue();
            const f32 want = kind.on_floor ? map.get_terrain_height(middle.x, middle.z) : sim.surface_height(middle.x, middle.z);
            f32 sx = 0, sy = 0;
            const bool seen = shown.size() == 1 && f.wv->project(shown[0].at.x, shown[0].at.y, shown[0].at.z, sx, sy);
            const f64 away = std::hypot(sx - p.mouse_x(), sy - p.mouse_y());
            f.g.check(seen && shown[0].at.y == want && (kind.on_floor || away < 2),
                      fmt::format("H1 {} in {:.1f} of water, the camera at {}: shown {:.2f} from its height, {:.1f} "
                                  "pixels from the mouse", kind.id, depth, pitch, seen ? shown[0].at.y - want : 999, away));
            f.g.check(queue.size() == 1 && queue.front().target_pos.y == want, "H2 and ordered at that height");
            f.unit(engineer)->clear_commands("clicks gate");
            p.frames(12);
        }
        f.sim_ask(script::gate_destroy_unit, std::to_string(engineer));
    }
    f.cam.set_pitch(1.1f);
}

/// W: the window that makes units for a test opens with all it holds, and shows each army by
/// its name. FAF's keeps what is ticked by the name of each filter, and one is called `sort`.
void check_spawn_window(Fixture& f, Player& p) {
    // How often each player's army is named on the screen: "ARMY_1", or "1" where FAF has no room
    // for more. The other panels have some of these from the start of the match.
    const auto named = [&] {
        std::map<std::string, int> times;
        for (size_t i = 0; i < f.sim().army_count(); ++i) {
            const auto& army = *f.sim().army_at(i);
            if (army.is_civilian()) continue; // "Neutral" in FAF
            int& n = times[army.name()];
            for (const auto& c : f.ctx.ui_registry.all())
                n += c && !c->destroyed() && (c->text_content() == army.name() ||
                                              c->text_content() == army.name().substr(army.name().rfind('_') + 1));
        }
        return times;
    };
    // Nobody is called as the army is, or the window would show that.
    for (size_t i = 0; i < f.sim().army_count(); ++i) f.sim().army_at(i)->set_nickname("Somebody");
    const auto before = named();
    const std::string said = f.ui_eval(
        "local ok, why = pcall(import('/lua/ui/dialogs/createunit.lua').CreateDialog, 100, 100)\n"
        "return ok and 'open' or tostring(why)");
    p.frames(12);
    f.g.check(said == "open", "W1 the window that makes units: " + said);
    size_t shown = 0;
    std::string names;
    for (const auto& [name, times] : named()) {
        shown += times > before.at(name);
        names += " " + name;
    }
    f.g.check(before.size() > 1 && shown == before.size(),
              "W2 it shows the names of " + std::to_string(shown) + " of " + std::to_string(before.size()) +
                  " armies:" + names);
}

} // namespace

int run_clicks_gate(const BootContext& ctx) {
    Fixture f(ctx, "clicks");
    if (!f.stand_up()) return 1;
    fill_stores(f);
    {
        Player p(f);
        check_items(f, p);
        check_queue_pictures(f, p);
        check_buildings(f, p);
        check_rows(f, p);
        check_mobile_sites(f, p);
        check_repair_of_wreck(f, p);
        check_heights(f, p);
        check_spawn_window(f, p);
    }
    spdlog::info("[clicks] RESULT: {} passed, {} failed", f.g.pass, f.g.fail);
    return f.g.fail == 0 ? 0 : 1;
}

} // namespace osc::diagnostics
