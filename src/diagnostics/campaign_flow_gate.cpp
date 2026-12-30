/// `--campaign-flow-test`: a new player goes from the menu into the first mission, through it and
/// into the next, loses, tries again, and leaves; and the last mission ends with its films.
///
/// The films of the missions are watched on the way. While one runs there are black bars and no
/// interface; each wait lasts as long as the script has asked; and when it is over, what the camera
/// was sent to is in the middle of the picture, as large as it was to be. All of that is read from
/// what the scripts ask (gate_mission_film.lua).
///
/// A mission is won by the scripts' own way to their end for testers, OnShiftF3 of each
/// *_script.lua: this is about the way and not about the fight.

#include "diagnostics/gates.hpp"
#include "diagnostics/mission_player.hpp"

#include "ui/control_layout.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <set>
#include <sstream>

namespace osc::diagnostics {
namespace {

constexpr const char* kLaunch = "<LOC opbrief_0003>Launch";
constexpr int kFilm = 3000; // ticks, longer than any film with its talk

struct Player : MissionPlayer {
    Player(UiGate& gate, const osc::BootContext& context) : MissionPlayer(gate, context) {
        each_frame = [this] { watch(); };
    }

    // -- The films --

    int arrivals = 0, followed = 0, missed = 0, looks = 0, disturbed = 0;
    std::string how;
    bool there = true;
    int film_frames = 0;

    void begin_to_watch() {
        arrivals = followed = missed = looks = disturbed = film_frames = 0;
        there = true;
        how.clear();
        ask(ctx.sim_lua_state->raw(), script::gate_mission_film, "watch").logged(g.name);
    }

    /// Where a place is in the picture: from -1 to 1 to both sides of the middle.
    std::array<f32, 2> in_picture(const Answer& place) const {
        const auto m = camera.view_proj(1600.0f / 900);
        const f32 x = static_cast<f32>(place.number(0)), y = static_cast<f32>(place.number(1)),
                  z = static_cast<f32>(place.number(2));
        const f32 w = m[3] * x + m[7] * y + m[11] * z + m[15];
        return {(m[0] * x + m[4] * y + m[8] * z + m[12]) / w, (m[1] * x + m[5] * y + m[9] * z + m[13]) / w};
    }

    /// The two bars: black, as wide as the screen, one at its top and one at its bottom.
    int bars() const {
        lua_State* L = ctx.ui_lua_state.raw();
        int found = 0;
        for (const auto& c : ctx.ui_registry.all()) {
            if (!c || c->destroyed() || c->hidden() || !c->has_solid_color() || c->solid_color() != 0xff000000u ||
                !c->parent() || c->parent()->parent())
                continue;
            const auto& frame = *c->parent();
            const auto at = [&](const ui::UIControl& control, const char* side) {
                return ui::layout_var(L, control, side);
            };
            const f32 height = at(*c, "Bottom") - at(*c, "Top"), whole = at(frame, "Bottom");
            found += at(*c, "Left") == 0 && at(*c, "Right") == at(frame, "Right") &&
                     (at(*c, "Top") == 0 || at(*c, "Bottom") == whole) && height >= whole / 10 && height < whole / 4;
        }
        return found;
    }

    void watch() {
        if (!ctx.sim_state) return;
        const bool now = camera.arrival().is_done();
        if (now && !std::exchange(there, now)) {
            const Answer order = ask(ctx.sim_lua_state->raw(), script::gate_mission_film, "order").logged(g.name);
            const auto [x, y] = in_picture(order);
            ++arrivals;
            followed += order.yes(4);
            if (std::abs(x) > 0.02f || std::abs(y) > 0.02f ||
                std::abs(camera.distance() / order.number(3) - 1) > 1e-3) {
                ++missed;
                how += fmt::format("({:.2f}, {:.2f}) in the picture, zoom {} and not {}; ", x, y, camera.distance(),
                                   order.text(3));
            }
        }
        there = now;
        // The bars grow in the film's first second.
        const Answer screen = film_frames % 30 == 0 ? ask(ctx.ui_lua_state.raw(), script::gate_mission_screen) : Answer{};
        if (film_frames % 30 == 0 && !screen.yes(0)) {
            film_frames = 0;
            return;
        }
        if (film_frames >= 60 && film_frames % 30 == 0) {
            ++looks;
            const int black = bars();
            if (black != 2 || screen.whole(1) != 0) {
                ++disturbed;
                if (disturbed == 1) how += fmt::format("{} bars and {} panels; ", black, screen.text(1));
            }
        }
        ++film_frames;
    }

    void check_film(const std::string& mission, bool follows) {
        const Answer waits = ask(ctx.sim_lua_state->raw(), script::gate_mission_film, "waits").logged(g.name);
        std::istringstream list(waits.text());
        int count = 0, wrong = 0;
        std::string said;
        for (double asked, took; list >> asked >> took; ++count) {
            // The order and the answer each go with a beat.
            const bool ok = took >= asked - 0.001 && took <= asked + 0.301;
            wrong += !ok;
            said += fmt::format("{:g} {}", asked, ok ? "" : fmt::format("(took {:g}) ", took));
        }
        g.check(count > 0 && wrong == 0,
                fmt::format("{}: {} waits of the film last as long as asked: {}", mission, count, said));
        g.check(arrivals >= count && missed == 0 && (!follows || followed > 0),
                fmt::format("{}: the camera is where it was sent, {} times, {} of them with a unit {}", mission,
                            arrivals, followed, how));
        g.check(looks > 0 && disturbed == 0,
                fmt::format("{}: black bars and no interface all the while, looked at {} times {}", mission, looks, how));
        for (int i = 0; i < 20; ++i) beat(); // the bars fade
        const Answer screen = ask(ctx.ui_lua_state.raw(), script::gate_mission_screen).logged(g.name);
        g.check(!screen.yes(0) && screen.whole(1) >= 2 && bars() == 0,
                fmt::format("{}: afterwards the interface is back ({} panels), and the bars are gone", mission,
                            screen.text(1)));
        g.check(!camera.spinning() && camera.yaw() == 0, mission + ": and north is up again");
    }

    // -- The way --

    std::string mission() const { return ctx.sim_state ? ctx.scenario_meta.name : ""; }

    bool may_choose(const std::string& name) {
        return lua("return import('/lua/ui/campaign/campaignmanager.lua').IsOperationSelectable('uef', '" + name +
                   "')") == "true";
    }

    /// The films that ran and could not be seen.
    std::set<std::string> unseen;
    /// From side to side or from top to bottom, whichever its shape allows.
    bool fills_the_screen(const ui::UIControl& film) const {
        lua_State* L = ctx.ui_lua_state.raw();
        const auto* frame = &film;
        while (frame->parent()) frame = frame->parent();
        const auto size = [&](const ui::UIControl& c, const char* from, const char* to) {
            return ui::layout_var(L, c, to) - ui::layout_var(L, c, from);
        };
        return size(film, "Left", "Right") >= size(*frame, "Left", "Right") - 2 ||
               size(film, "Top", "Bottom") >= size(*frame, "Top", "Bottom") - 2;
    }

    /// Until a button can be pressed. The films before it are left with a key, and their names kept.
    /// Without one no key is pressed: at the score it would be Continue.
    bool on_to(const std::string& button, std::set<std::string>* films = nullptr) {
        return wait(60, [&] {
            if (can_press(button)) return true;
            std::string film;
            for (const auto& c : ctx.ui_registry.all())
                if (c && !c->destroyed() && c->movie_playing() &&
                    c->movie_filename().find("menu_background") == std::string::npos) {
                    film = c->movie_filename();
                    if (!fills_the_screen(*c)) unseen.insert(film);
                }
            if (film.empty()) return false;
            if (films) films->insert(film);
            key(GLFW_KEY_ESCAPE);
            return false;
        });
    }

    /// *Launch*, and the film, until the player has a commander and may move it.
    bool launch(const std::string& name) {
        raised->take();
        if (!g.check(press(kLaunch) && wait(120, [&] { return ctx.sim_state != nullptr; }) && mission() == name,
                     name + ": Launch, and the match starts"))
            return false;
        return see_the_opening(name);
    }
    bool see_the_opening(const std::string& name) {
        begin_to_watch();
        const bool over = play_until("ScenarioInfo.PlayerCDR and ScenarioInfo.M1P1 and not ScenarioInfo.OpEnded", kFilm);
        if (!g.check(over, name + ": after the film there are a commander and an objective")) return false;
        check_film(name, name == "X1CA_001");
        no_faults(name);
        return true;
    }

    /// Beats until the interface has this button.
    bool play_to(const std::string& button, int ticks) {
        for (int i = 0; i < ticks; ++i) {
            if (i % 10 == 0 && can_press(button)) return true;
            beat();
        }
        return false;
    }

    bool leave() { return osc::serve_exit_request(ctx, nullptr, &input); }
};

/// From the menu to the briefing of the first mission.
bool to_the_first(Player& p) {
    p.g.check(!p.may_choose("X1CA_002"), "menu: a new player cannot choose the second mission");
    return p.g.check(p.in_menu() && p.press("<LOC _Campaign>") && p.on_to(kLaunch),
                     "menu: Campaign, a film, and the briefing of the first mission");
}

void check_followed_to_death(Player& p) {
    constexpr int kSeconds = 4;
    ask(p.ctx.sim_lua_state->raw(), script::gate_mission_follow, kSeconds).logged(p.g.name);
    p.play_until("rawget(_G, 'osc_followed')", kSeconds * 20);
    const std::string took = p.sim("return rawget(_G, 'osc_followed') or 0");
    const double seconds = std::atof(took.c_str());
    p.g.check(seconds >= kSeconds - 0.001 && seconds <= kSeconds + 0.301,
              fmt::format("X1CA_001: a unit that the camera follows is gone on the way, and the script waits {} of its {} "
                          "seconds",
                          took, kSeconds));
}

/// Won: the result, the score, and the briefing of the next, which can be chosen now.
bool win(Player& p, const std::string& name, const std::string& next) {
    p.sim("ScenarioInfo.Env.OnShiftF3()");
    if (!p.g.check(p.play_to("<LOC _Ok>", 100) && p.press("<LOC _Ok>") && p.on_to("<LOC _Continue>"),
                   name + ": it is won, and there is the score"))
        return false;
    p.no_faults(name);
    if (!p.g.check(p.press("<LOC _Continue>") && p.wait(10, [&] { return p.leave(); }) && p.on_to(kLaunch),
                   name + ": Continue, and there is a briefing"))
        return false;
    p.g.check(p.may_choose(next), name + ": and the profile lets one choose " + next);
    return true;
}

/// Lost: the camera goes to the wreck, and Restart begins again.
bool lose(Player& p, const std::string& name) {
    p.begin_to_watch();
    const bool dead = p.play_until("ScenarioInfo.OpComplete == false", 200, [&] {
        ask(p.ctx.sim_lua_state->raw(), script::gate_mission_lose).logged(p.g.name);
    });
    if (!p.g.check(dead, name + ": the commander dies, and it is lost")) return false;
    const bool lost = p.play_to("<LOC _Ok>", 1000);
    p.g.check(p.arrivals > 0 && p.missed == 0 && p.disturbed == 0, name + ": the camera goes to the place " + p.how);
    if (!p.g.check(lost && p.press("<LOC _Ok>") && p.on_to("<LOC _Restart>Restart"),
                   name + ": there is the score, with Restart"))
        return false;
    p.no_faults(name);
    const u32 old = p.ctx.sim_state->tick_count();
    return p.g.check(p.press("<LOC _Restart>Restart") &&
                         p.wait(120, [&] { return p.ctx.sim_state && p.ctx.sim_state->tick_count() < old; }) &&
                         p.mission() == name && p.ctx.sim_state->tick_count() < 20,
                     name + ": Restart, and it begins again") &&
           p.see_the_opening(name);
}

void leave_by_the_menu(Player& p, const std::string& name) {
    p.lua("import('/lua/ui/game/tabs.lua').ToggleTab('main')");
    for (int i = 0; i < 10; ++i) p.beat(); // it slides open, and a click before that confuses it
    p.g.check(p.play_to("<LOC _End_Game>", 50) && p.press("<LOC _End_Game>") && p.play_to("<LOC _Yes>", 50) &&
                  p.press("<LOC _Yes>") && p.wait(10, [&] { return p.leave(); }) && p.in_menu(),
              name + ": End Game, and back in the menu");
    p.no_faults(name);
}

/// The last mission: its own film at the end, three films, the score, and the menu.
void finish(Player& p) {
    const std::string last = "X1CA_006";
    lua::LuaValue asked;
    if (!p.start(last, 2, 1, asked) || !p.see_the_opening(last)) return;
    p.begin_to_watch();
    p.sim("ScenarioInfo.Env.PlayerWin()");
    std::set<std::string> films;
    const bool won = p.play_to("<LOC _Ok>", kFilm);
    p.g.check(won && p.arrivals > 0 && p.missed == 0 && p.disturbed == 0,
              fmt::format("{}: a film of {} places at the end {}", last, p.arrivals, p.how));
    p.no_faults(last);
    if (!p.g.check(won && p.press("<LOC _Ok>") && p.on_to("<LOC _Continue>", &films), last + ": it is won")) return;
    std::string names;
    for (const auto& film : films) names += film + " ";
    p.g.check(films.size() >= 3, last + ": after it come the end, the credits and what is behind them: " + names);
    p.g.check(p.press("<LOC _Continue>") && p.wait(10, [&] { return p.leave(); }) && p.in_menu(),
              last + ": no mission is left, so Continue goes to the menu");
}

} // namespace

int run_campaign_flow_gate(const osc::BootContext& ctx) {
    UiGate g{.name = "campaign"};
    {
        Player p(g, ctx);
        if (to_the_first(p) && p.launch("X1CA_001")) {
            check_followed_to_death(p);
            if (win(p, "X1CA_001", "X1CA_002") && p.launch("X1CA_002") && lose(p, "X1CA_002"))
                leave_by_the_menu(p, "X1CA_002");
        }
        finish(p);
        std::string names;
        for (const auto& film : p.unseen) names += film + " ";
        g.check(p.unseen.empty(), "each film between the menus fills the screen " + names);
    }
    spdlog::info("[campaign] RESULT: {} passed, {} failed", g.pass, g.fail);
    return g.fail == 0 ? 0 : 1;
}

} // namespace osc::diagnostics
