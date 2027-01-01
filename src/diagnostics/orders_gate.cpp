/// `--orders-test`: orders and selecting, as a player does it, by the shipped keyactions.lua,
/// commandmode.lua and orders.lua and with real events of the mouse and the keys. What each
/// part expects comes from the game that is loaded, and each says how much it looked at.
///   K  the two hotkey verbs, `UI_SelectByCategory` and `StartCommandMode`
///   T  what the orders panel offers a selection, and its toggle buttons
///   O  the orders that take a click in the world
///   R  what a click tells a factory, its marker, and what it builds
///   A  an attack clicked on the ground
///   C  a right click on a thing
///   E  an engineer's list, with something to mend at its head
///   G  keys whose work the engine does itself
///   B  the mark on the ground where an order was given
///   H  every key of the default map, once
///   S  the lines of the orders, while Shift is held
///   W  their marks are dragged, and taken out
///   I  whose it is, with another army on the screen and from somebody who only watches
///   D  self-destruct, followed until the unit is dead

#include "diagnostics/orders_fixture.hpp"

#include "core/color.hpp"
#include "lua/sync_channel.hpp"
#include "picture/picture_maker.hpp"
#include "renderer/overlay_renderer.hpp"
#include "renderer/strategic_icon_renderer.hpp"
#include "renderer/texture_cache.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <iterator>
#include <map>
#include <set>
#include <sstream>

namespace osc::diagnostics {
namespace {

/// The selectable blueprints whose `General.<field>[cap]` is true and which
/// keep that button's shipped behaviour (an override may restyle it), fewest
/// caps first so the button is sure of a slot.
std::vector<std::string> blueprints_with_cap(Fixture& f, const char* field,
                                             const std::string& cap) {
    return lines_of(f.ui_ask(script::gate_units_with_cap, field, cap).text());
}

std::string blueprint_with_cap(Fixture& f, const char* field,
                               const std::string& cap) {
    const auto all = blueprints_with_cap(f, field, cap);
    return all.empty() ? std::string() : all.front();
}

/// `<action name>\t<command>` for every mounted key action whose command
/// starts with `verb`, in any case (FAF spells one `Ui_SelectByCategory`).
std::vector<std::pair<std::string, std::string>>
shipped_actions(Fixture& f, const char* verb) {
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& line : lines_of(f.ui_ask(script::gate_key_actions, verb).text())) {
        const auto tab = line.find('\t');
        out.emplace_back(line.substr(0, tab), line.substr(tab + 1));
    }
    return out;
}

/// K, first half: every `UI_SelectByCategory` action.
void check_select_actions(Fixture& f) {
    const auto actions = shipped_actions(f, "ui_selectbycategory");
    f.g.check(!actions.empty(), "K1 the mounted keyactions.lua has " +
              std::to_string(actions.size()) + " UI_SelectByCategory actions");

    struct Case {
        std::string name, command, expr;
        std::set<std::string> flags;
    };
    std::vector<Case> cases;
    for (const auto& [name, command] : actions) {
        Case c{name, command, {}, {}};
        std::istringstream words(command);
        std::string w;
        words >> w; // the verb
        while (words >> w) {
            if (w[0] == '+') {
                std::transform(w.begin(), w.end(), w.begin(),
                               [](unsigned char ch) { return std::tolower(ch); });
                c.flags.insert(w);
            } else {
                c.expr += (c.expr.empty() ? "" : " ") + w;
            }
        }
        cases.push_back(std::move(c));
    }

    // One unit for each expression, from the loaded blueprints. If none fits, the action is
    // named in the log.
    std::set<std::string> have_bp;
    std::vector<std::string> empty_exprs;
    for (const auto& c : cases) {
        const std::string bp = f.ui_ask(script::gate_first_of_category, c.expr,
                                        c.flags.count("+excludeengineers") != 0).text();
        if (bp.empty()) empty_exprs.push_back(c.name + " (" + c.expr + ")");
        else if (have_bp.insert(bp).second) f.spawn(bp);
    }
    // The flags need a population they can tell apart: two extra engineers,
    // one of them with an order, and one unit a construction site away from
    // being selectable.
    const auto engineers = std::vector<osc::u32>{
        f.spawn("uel0105"), f.spawn("uel0105"), f.spawn("uel0208")};
    osc::sim::UnitCommand move;
    move.type = osc::sim::CommandType::Move;
    if (auto* busy = f.unit(engineers[0])) busy->push_command(move, true);
    if (auto* site = f.unit(engineers[1])) site->set_is_being_built(true);

    osc::f32 cx = 0, cy = 0, cz = 0;
    const bool cursor = f.wv->get_mouse_world_pos(0, 0, cx, cy, cz);
    f.g.check(cursor, "K2 the cursor has a world point to measure +nearest from");

    int ran = 0, nonempty = 0, wrong = 0;
    for (const auto& c : cases) {
        std::set<osc::u32> expect;
        osc::u32 nearest = 0;
        osc::f32 best = 0;
        for (osc::u32 id : f.own_units()) {
            auto* u = f.unit(id);
            if (!u->has_category("SELECTABLE") ||
                (u->is_being_built() && !u->has_category("FACTORY")))
                continue;
            if (f.ui_eval("return EntityCategoryContains("
                          "ParseEntityCategory('" + c.expr + "'), GetUnitById(" +
                          std::to_string(id) + "))") != "true")
                continue;
            if (c.flags.count("+excludeengineers") &&
                (u->has_category("ENGINEER") || u->has_category("COMMAND")))
                continue;
            if (c.flags.count("+idle") && !u->command_queue().empty()) continue;
            const auto p = u->position();
            if (c.flags.count("+inview")) {
                osc::f32 sx = 0, sy = 0;
                if (!f.wv->project(p.x, p.y, p.z, sx, sy) || sx < 0 || sy < 0 ||
                    sx > static_cast<osc::f32>(f.wv->viewport_width()) ||
                    sy > static_cast<osc::f32>(f.wv->viewport_height()))
                    continue;
            }
            const osc::f32 d = (p.x - cx) * (p.x - cx) +
                               (p.y - cy) * (p.y - cy) +
                               (p.z - cz) * (p.z - cz);
            if (nearest == 0 || d < best) { nearest = id; best = d; }
            expect.insert(id);
        }
        if (c.flags.count("+nearest")) {
            expect.clear();
            if (nearest) expect.insert(nearest);
        }
        // The camera is part of +inview's answer, and +goto moves it.
        const osc::renderer::Camera before = f.cam;
        f.ih.set_selected({});
        const auto result = osc::ui::console_execute(f.ui(), c.command);
        f.cam = before;
        if (result == osc::ui::ConsoleResult::Ran) ++ran;
        if (!f.ih.selected().empty()) ++nonempty;
        if (result != osc::ui::ConsoleResult::Ran ||
            f.ih.selected() != expect) {
            ++wrong;
            f.g.check(false, "K3 '" + c.name + "' = `" + c.command +
                      "` selected " + id_list(f.ih.selected()) +
                      ", want " + id_list(expect));
        }
    }
    f.g.check(wrong == 0 && ran == static_cast<int>(cases.size()),
              "K3 " + std::to_string(ran) + " of " +
              std::to_string(cases.size()) +
              " selection actions ran and selected the units their categories "
              "and modifiers name");
    std::string named;
    for (const auto& e : empty_exprs) named += " " + e;
    f.g.check(nonempty == static_cast<int>(cases.size() - empty_exprs.size()),
              "K4 " + std::to_string(nonempty) + " of them changed the "
              "selection; no blueprint in this corpus satisfies" +
              (named.empty() ? " (none)" : named));

    // +goto, on whichever shipped actions carry it.
    int gotos = 0;
    for (const auto& c : cases) {
        if (!c.flags.count("+goto")) continue;
        ++gotos;
        f.cam.set_distance(60.0f); // from far out it may not stand over each of them
        f.cam.set_target(f.origin_x + 200.0f, f.origin_z + 200.0f);
        const bool idle = c.flags.count("+idle") != 0;
        auto at_unit = [&]() {
            const auto& sel = f.ih.selected();
            auto* u = sel.size() == 1 ? f.unit(*sel.begin()) : nullptr;
            return u && std::abs(f.cam.target_x() - u->position().x) < 4.0f &&
                   std::abs(f.cam.target_z() - u->position().z) < 4.0f;
        };
        // The idle form moves only on the second press, so the first must not
        // have moved it. The view it measures "nearest" from is the camera's,
        // so put the camera back between the two presses.
        const osc::renderer::Camera away = f.cam;
        f.ih.set_selected({});
        osc::ui::console_execute(f.ui(), c.command);
        const bool first = at_unit();
        if (idle) {
            f.g.check(!first && !f.ih.selected().empty(),
                      "K5 '" + c.name + "' first press selects and leaves the "
                      "camera");
            f.cam = away;
            osc::ui::console_execute(f.ui(), c.command);
        }
        f.g.check(at_unit(), "K5 '" + c.name + "' " +
                  (idle ? "second press" : "press") +
                  " puts the camera on the selected unit");
        f.cam = away;
    }
    f.g.check(gotos > 0, "K5 " + std::to_string(gotos) +
              " shipped actions carry +goto");
}

/// K, second half: every `StartCommandMode` action, by command and by key.
void check_command_mode_actions(Fixture& f) {
    const auto actions = shipped_actions(f, "startcommandmode");
    f.g.check(!actions.empty(), "K6 the mounted keyactions.lua has " +
              std::to_string(actions.size()) + " StartCommandMode actions");

    // A unit per cap, from the mounted blueprints. A cap no blueprint authors
    // arrives with an enhancement script's AddCommandCap (teleport), so give
    // it to a commander through that same call.
    std::map<std::string, osc::u32> holder;
    auto holder_of = [&](const std::string& cap) {
        auto it = holder.find(cap);
        if (it != holder.end()) return it->second;
        const std::string bp = f.ui_ask(script::gate_unit_with_command_cap, cap).text();
        const osc::u32 id = f.spawn(bp.empty() ? "uel0001" : bp);
        if (bp.empty())
            f.sim_eval("GetEntityById(" + std::to_string(id) +
                       "):AddCommandCap('" + cap + "')");
        return holder[cap] = id;
    };
    const osc::u32 wall = f.spawn("ueb5101"); // no order cap at all

    int armed = 0, ended = 0, refused = 0;
    std::set<std::string> caps;
    for (const auto& [name, command] : actions) {
        std::istringstream words(command);
        std::string verb, mode, cap;
        words >> verb >> mode >> cap;
        caps.insert(cap);
        const osc::u32 id = holder_of(cap);

        osc::ui::end_command_mode(f.ui(), true);
        f.ih.set_selected({id});
        osc::ui::console_execute(f.ui(), command);
        auto cm = osc::ui::query_command_mode(f.ui());
        if (cm.mode == mode && cm.name == cap) ++armed;
        else f.g.check(false, "K7 '" + name + "' = `" + command + "` left the "
                       "command mode '" + cm.mode + "' '" + cm.name + "'");
        osc::ui::console_execute(f.ui(), command);
        if (!osc::ui::query_command_mode(f.ui()).active()) ++ended;

        f.ih.set_selected({wall});
        osc::ui::console_execute(f.ui(), command);
        if (!osc::ui::query_command_mode(f.ui()).active()) ++refused;
        osc::ui::end_command_mode(f.ui(), true);
    }
    const int n = static_cast<int>(actions.size());
    f.g.check(armed == n, "K7 " + std::to_string(armed) + " of " +
              std::to_string(n) + " order actions start their command mode (" +
              std::to_string(caps.size()) + " different orders)");
    f.g.check(ended == n, "K8 " + std::to_string(ended) + " of " +
              std::to_string(n) + " end it on the second press");
    f.g.check(refused == n, "K9 " + std::to_string(refused) + " of " +
              std::to_string(n) + " do nothing when no selected unit has the "
              "order");

    // The letters themselves: every plain-letter key the installed map binds
    // to this verb, pressed as a physical key.
    lua_pushstring(f.ui(), "__osc_keymap_registry");
    lua_rawget(f.ui(), LUA_REGISTRYINDEX);
    auto* km = static_cast<osc::ui::KeyMapRegistry*>(
        lua_touserdata(f.ui(), -1));
    lua_pop(f.ui(), 1);
    int letters = 0, worked = 0;
    std::string keys;
    if (km) {
        std::map<std::string, std::string> bound;
        for (const auto& t : km->tables())
            for (const auto& b : t.bindings)
                if (b.key_name.size() == 1 && std::isupper(
                        static_cast<unsigned char>(b.key_name[0])))
                    bound[b.key_name] = b.action_command;
        for (const auto& [key, command] : bound) {
            std::istringstream words(command);
            std::string verb, mode, cap;
            words >> verb >> mode >> cap;
            if (verb != "StartCommandMode") continue;
            ++letters;
            keys += key;
            f.ih.set_selected({holder_of(cap)});
            f.ctx.ui_registry.set_keyboard_focus(nullptr);
            osc::ui::UIDispatch d;
            d.on_key(GLFW_KEY_A + (key[0] - 'A'), 1, 0);
            d.dispatch_events(f.ui(), f.ctx.ui_registry);
            const auto cm = osc::ui::query_command_mode(f.ui());
            if (cm.is_order() && cm.name == cap) ++worked;
            else f.g.check(false, "K10 pressing " + key + " (`" + command +
                           "`) left the command mode '" + cm.mode + "' '" +
                           cm.name + "'");
            osc::ui::end_command_mode(f.ui(), true);
        }
    }
    f.g.check(letters > 0 && worked == letters,
              "K10 pressing each of the " + std::to_string(letters) +
              " letter keys bound to an order (" + keys + ") starts it");
}

using Names = std::set<std::string>;

Names words_of(const std::string& s) {
    std::istringstream in(s);
    return Names(std::istream_iterator<std::string>(in), {});
}

std::string joined(const Names& names) {
    std::string s;
    for (const auto& n : names) s += (s.empty() ? "" : " ") + n;
    return s;
}

/// One of GetUnitCommandData's three answers for a list of units: 1 orders,
/// 2 toggles, 3 the blueprints the buildable categories name.
Names command_data(Fixture& f, const std::vector<osc::u32>& ids, int which) {
    std::string list;
    for (osc::u32 id : ids)
        list += std::to_string(id) + " ";
    return words_of(f.ui_ask(script::gate_command_data, list, which).text());
}

/// T: the panel's data, against the authored blueprints.
void check_command_data(Fixture& f) {
    // One blueprint for every distinct set of authored caps in the corpus.
    const auto kinds = lines_of(f.ui_ask(script::gate_kinds_of_caps).text());
    int exact = 0, scripted = 0, toggles_seen = 0;
    std::string by_script;
    for (const auto& kind : kinds) {
        const auto cut = kind.find(' ');
        const std::string bp = kind.substr(0, cut);
        Names want = cut == std::string::npos ? Names{}
                                              : words_of(kind.substr(cut));
        // The one cap that retail's function does not list.
        want.erase("RULEUCC_Script");
        const osc::u32 id = f.spawn(bp);
        if (!f.unit(id)) {
            f.g.check(false, "T1 could not create " + bp);
            continue;
        }
        Names got = command_data(f, {id}, 1);
        const Names toggles = command_data(f, {id}, 2);
        toggles_seen += static_cast<int>(toggles.size());
        got.insert(toggles.begin(), toggles.end());
        if (got == want) { ++exact; continue; }
        // The unit's own script may have changed its caps since. The sim's
        // TestCommandCaps/TestToggleCaps then agree with what was returned.
        bool explained = true;
        Names differ;
        std::set_symmetric_difference(got.begin(), got.end(), want.begin(),
                                      want.end(),
                                      std::inserter(differ, differ.end()));
        for (const auto& cap : differ) {
            const char* test = cap.compare(0, 8, "RULEUTC_") == 0
                                   ? "TestToggleCaps" : "TestCommandCaps";
            const bool now = f.sim_eval(
                "return GetEntityById(" + std::to_string(id) + "):" + test +
                "('" + cap + "') == true") == "true";
            explained &= now == (got.count(cap) != 0);
        }
        if (explained) {
            ++scripted;
            by_script += " " + bp;
        } else {
            f.g.check(false, "T1 " + bp + " offers {" + joined(got) +
                      "}, its blueprint {" + joined(want) + "}");
        }
    }
    f.g.check(exact + scripted == static_cast<int>(kinds.size()) && exact > 0 &&
                  toggles_seen > 0,
              "T1 " + std::to_string(exact) + " of " +
              std::to_string(kinds.size()) + " distinct cap sets in the corpus "
              "are offered exactly as authored; " + std::to_string(scripted) +
              " changed by the unit's own script:" + by_script);

    // A mixed selection.
    const osc::u32 acu = f.spawn("uel0001"), engineer = f.spawn("uel0105");
    const osc::u32 tank = f.spawn("uel0201"), shield = f.spawn("uel0307");
    for (int which : {1, 2}) {
        Names each, all = command_data(f, {acu, tank, shield}, which);
        for (osc::u32 id : {acu, tank, shield}) {
            const Names one = command_data(f, {id}, which);
            each.insert(one.begin(), one.end());
        }
        const Names tank_only = command_data(f, {tank}, which);
        f.g.check(all == each && all.size() > tank_only.size(),
                  std::string("T2 a mixed selection is offered the union of ") +
                  (which == 1 ? "orders" : "toggles") + ": {" + joined(all) +
                  "}");
    }
    const Names by_acu = command_data(f, {acu}, 3);
    const Names by_engineer = command_data(f, {engineer}, 3);
    Names common;
    std::set_intersection(by_acu.begin(), by_acu.end(), by_engineer.begin(),
                          by_engineer.end(),
                          std::inserter(common, common.end()));
    f.g.check(!common.empty() &&
                  command_data(f, {acu, engineer}, 3) == common,
              "T3 an ACU and an engineer are offered the " +
              std::to_string(common.size()) + " blueprints both can build (" +
              std::to_string(by_acu.size()) + " and " +
              std::to_string(by_engineer.size()) + " alone)");
    f.g.check(command_data(f, {acu, tank}, 3).empty(),
              "T3 an ACU and a tank are offered nothing to build");

    // A factory with its upgrade queued offers what the upgrade will build.
    const osc::u32 factory = f.spawn("ueb0101");
    const Names before = command_data(f, {factory}, 3);
    osc::sim::UnitCommand up;
    up.type = osc::sim::CommandType::Upgrade;
    up.blueprint_id = "ueb0201";
    if (auto* u = f.unit(factory)) u->push_command(up, true);
    const Names after = command_data(f, {factory}, 3);
    f.g.check(before.count("ueb0201") && !before.count("uel0202") &&
                  after.count("uel0202") && !after.count("ueb0201"),
              "T3 a T1 factory offers its upgrade, and with that queued offers "
              "the T2 tank instead");
}

/// T: every toggle button in the shipped panel, pressed twice.
void check_toggle_buttons(Fixture& f) {
    const auto toggles = lines_of(f.ui_ask(script::gate_all_toggles).text());
    int worked = 0;
    std::string pressed;
    for (const auto& cap : toggles) {
        // Which script bit the toggle is, from the unit itself. A unit whose
        // script puts the bit straight back where it stands (FAF's Salem on
        // land) has no state to switch, so take the next one.
        std::string bp, me;
        osc::u32 id = 0;
        int bit = -1;
        for (const auto& candidate : blueprints_with_cap(f, "ToggleCaps", cap)) {
            bp = candidate;
            id = f.spawn(bp);
            me = "GetEntityById(" + std::to_string(id) + ")";
            bit = f.sim_ask(script::gate_find_toggle_bit, id, cap).whole();
            if (bit >= 0) break;
        }
        auto* u = f.unit(id);
        if (!f.g.check(u && bit >= 0, "T4 a unit carries " + cap + ": " + bp))
            continue;
        bool ok = true;
        for (int press = 0; press < 2; ++press) {
            const bool was = u->get_script_bit(bit);
            const std::string event = std::string(was ? "OnScriptBitClear"
                                                      : "OnScriptBitSet") +
                                      std::to_string(bit) + " ";
            f.sim_eval(me + ".OscCalls = ''");
            select_units(f, {id});
            const bool shown = f.ui_eval(
                "return GetScriptBit({GetUnitById(" + std::to_string(id) +
                ")}, " + std::to_string(bit) + ")") == (was ? "true" : "false");
            const bool clicked = click_order_button(f, cap, 0);
            const bool waited = u->get_script_bit(bit) == was;
            drain(f);
            const std::string calls = f.sim_eval("return " + me + ".OscCalls");
            if (!shown || !clicked || !waited ||
                u->get_script_bit(bit) == was || calls != event) {
                ok = false;
                f.g.check(false, "T4 " + cap + " on " + bp + ", press " +
                          std::to_string(press + 1) + ": bit " +
                          std::to_string(bit) + " was " + (was ? "1" : "0") +
                          (shown ? "" : ", GetScriptBit disagrees") +
                          (clicked ? "" : ", the panel has no such button") +
                          (waited ? "" : ", changed before the sim ran") +
                          ", now " + (u->get_script_bit(bit) ? "1" : "0") +
                          ", script events {" + calls + "}, want {" + event +
                          "}");
            }
        }
        if (ok) { ++worked; pressed += " " + cap + "=" + bp; }
    }
    f.g.check(worked > 0 && worked == static_cast<int>(toggles.size()),
              "T4 " + std::to_string(worked) + " of " +
              std::to_string(toggles.size()) + " toggles in the corpus switch "
              "the unit and run its script event, on a sim tick, both ways:" +
              pressed);

    // A mixed pair: retail toggles only the ones in the state being left.
    const std::string bp = blueprint_with_cap(f, "ToggleCaps",
                                              "RULEUTC_ShieldToggle");
    const osc::u32 a = f.spawn(bp), b = f.spawn(bp);
    if (f.unit(a) && f.unit(b)) {
        f.unit(b)->set_script_bit(0, !f.unit(a)->get_script_bit(0));
        select_units(f, {a, b});
        const bool clicked = click_order_button(f, "RULEUTC_ShieldToggle", 0);
        drain(f);
        f.g.check(clicked && f.unit(a)->get_script_bit(0) ==
                                 f.unit(b)->get_script_bit(0),
                  "T5 one press on the shield button brings a mixed pair into "
                  "one state");
    }
}

/// H: the popup of the retaliation button, and the key that steps through the
/// three states. The panel names a state by a word.
void check_fire_state(Fixture& f) {
    const osc::u32 id = f.spawn("uel0201");
    auto* u = f.unit(id);
    if (!f.g.check(u != nullptr, "H0 a tank (precondition)")) return;
    const auto sim_state = [&] {
        return f.sim_eval("return GetEntityById('" + std::to_string(id) +
                          "'):GetFireState()");
    };
    // Where the middle of the button is, or of the popup's entry `name`.
    const auto place = [&](const std::string& name, double& x, double& y) {
        const Answer at = f.ui_ask(script::gate_find_fire_state_button, name);
        x = at.number(0);
        y = at.number(1);
        return at.values.size() == 2;
    };
    for (const auto& [name, state] :
         {std::pair<const char*, int>{"HoldGround", 2}, {"HoldFire", 1}, {"ReturnFire", 0}}) {
        select_units(f, {id});
        // One mouse for both clicks: the button's tooltip lies over the popup
        // until the pointer has left the button.
        osc::ui::UIDispatch mouse;
        mouse.set_frame_context(1600, 900, &f.cam);
        const auto click = [&](double x, double y) {
            mouse.on_cursor_pos(x, y);
            mouse.dispatch_events(f.ui(), f.ctx.ui_registry);
            for (int down : {1, 0}) {
                mouse.on_mouse_button(0, down, 0);
                mouse.dispatch_events(f.ui(), f.ctx.ui_registry);
            }
        };
        double x = 0, y = 0;
        if (place("", x, y)) click(x, y);
        const int before = u->fire_state();
        const bool found = place(name, x, y);
        if (found) click(x, y);
        const bool waited = u->fire_state() == before;
        drain(f);
        f.g.check(found && before != state && waited &&
                      sim_state() == std::to_string(state),
                  std::string("H1 the popup's ") + name + " makes it " + sim_state() +
                      ", on a sim tick");
    }
    select_units(f, {id});
    f.ui_eval("import('/lua/ui/game/orders.lua').CycleRetaliateStateUp()");
    const bool waited = u->fire_state() == 0;
    drain(f);
    f.g.check(waited && u->fire_state() == 1,
              "H2 the key for it goes one further, on a sim tick");
}

/// T: the missile-build buttons and what the panel reads back.
void check_silo_and_dive(Fixture& f) {
    const std::pair<const char*, bool> builds[] = {
        {"RULEUCC_SiloBuildNuke", true}, {"RULEUCC_SiloBuildTactical", false}};
    for (const auto& [cap, nuke] : builds) {
        const std::string bp = blueprint_with_cap(f, "CommandCaps", cap);
        const osc::u32 id = bp.empty() ? 0 : f.spawn(bp);
        auto* u = f.unit(id);
        if (!f.g.check(u != nullptr, std::string("T6 a unit carries ") + cap +
                       ": " + bp))
            continue;
        const std::string unit = "{GetUnitById(" + std::to_string(id) + ")}";
        select_units(f, {id});
        const bool left = click_order_button(f, cap, 0);
        drain(f);
        const std::string count = nuke ? "nukeSiloBuildCount" : "tacticalSiloBuildCount";
        f.g.check(left && u->command_queue().empty() && u->silo_builds(nuke) == 1 &&
                      f.ui_eval("return (" + unit + ")[1]:GetMissileInfo()." + count) == "1",
                  std::string("T6 the ") + cap + " button has " + bp +
                  " build one missile, which is no order of the unit's");
        const bool was = f.ui_eval("return GetIsAutoMode(" + unit + ")") == "true";
        const bool right = click_order_button(f, cap, 1);
        const bool waited = !u->auto_mode();
        drain(f);
        f.g.check(!was && right && waited && u->auto_mode() &&
                      f.ui_eval("return GetIsAutoMode(" + unit + ")") == "true",
                  std::string("T6 a right-click on it turns automatic building "
                              "on, and GetIsAutoMode reports it"));
    }

    const osc::u32 a = f.spawn("ues0203"), b = f.spawn("ues0203");
    auto state = [&](const char* la, const char* lb) {
        f.unit(a)->set_layer(la);
        f.unit(b)->set_layer(lb);
        return f.ui_eval("return tostring(GetIsSubmerged({GetUnitById(" +
                         std::to_string(a) + "), GetUnitById(" +
                         std::to_string(b) + ")}))");
    };
    if (f.unit(a) && f.unit(b))
        f.g.check(state("Sub", "Sub") == "-1" && state("Water", "Water") == "1" &&
                      state("Sub", "Water") == "0" &&
                      state("Seabed", "Land") == "1",
                  "T7 GetIsSubmerged: both down -1, both up 1, one of each 0, "
                  "the seabed is not down");
}

/// O: every order of the shipped panel is one the click path knows.
void check_order_names(Fixture& f) {
    const auto file = f.ctx.vfs.read_file("/lua/ui/game/orders.lua");
    if (!f.g.check(file.has_value(), "O1 the mounted orders.lua reads")) return;
    const std::string text(file->begin(), file->end());
    const auto from = text.find("local defaultOrdersTable");
    const auto to = text.find("\n}", from);
    if (!f.g.check(from != std::string::npos && to != std::string::npos,
                   "O1 it has a defaultOrdersTable"))
        return;
    std::istringstream rows(text.substr(from, to - from));
    int mapped = 0, refused = 0;
    std::string reasons;
    for (std::string row; std::getline(rows, row);) {
        const auto name_at = row.find_first_not_of(" \t");
        if (name_at == std::string::npos ||
            row.compare(name_at, 8, "RULEUCC_") != 0)
            continue;
        const std::string cap = row.substr(
            name_at, row.find_first_of(" =\t", name_at) - name_at);
        osc::sim::CommandType type{};
        if (osc::ui::order_name_to_command(cap, type)) { ++mapped; continue; }
        const auto* why = osc::sim::find_refused_order(cap);
        if (!f.g.check(why && why->reason[0],
                       "O1 " + cap + " maps, or is refused for a reason"))
            continue;
        ++refused;
        reasons += "; " + cap + ": " + why->reason;
    }
    f.g.check(mapped > 0, "O1 " + std::to_string(mapped) + " of the " +
              std::to_string(mapped + refused) + " orders in the shipped "
              "defaultOrdersTable map to a command, " +
              std::to_string(refused) + " are refused" + reasons);
}

/// O: button, command mode, world click, queue. One order of each kind.
void check_world_orders(Fixture& f) {
    if (!f.g.check(look_at_empty_ground(f, 25), "O2 empty ground to click on")) return;
    const double mx = 800, my = 450;
    osc::f32 wx = 0, wy = 0, wz = 0;
    f.wv->get_mouse_world_pos(static_cast<osc::f32>(mx),
                              static_cast<osc::f32>(my), wx, wy, wz);

    auto queue_of = [&](osc::u32 id) -> const std::deque<osc::sim::UnitCommand>& {
        return f.unit(id)->command_queue();
    };
    auto near_click = [&](const osc::sim::UnitCommand& c) {
        return std::abs(c.target_pos.x - wx) < 1 &&
               std::abs(c.target_pos.z - wz) < 1;
    };
    osc::sim::UnitCommand busy;
    busy.type = osc::sim::CommandType::Move;
    busy.target_pos = {40, 0, 40};

    const std::pair<const char*, osc::sim::CommandType> orders[] = {
        {"RULEUCC_Nuke", osc::sim::CommandType::Nuke},
        {"RULEUCC_Tactical", osc::sim::CommandType::Tactical},
        {"RULEUCC_Teleport", osc::sim::CommandType::Teleport},
        {"RULEUCC_Transport", osc::sim::CommandType::TransportUnload},
        {"RULEUCC_Ferry", osc::sim::CommandType::Ferry}};
    osc::u32 transport = 0;
    for (const auto& [cap, type] : orders) {
        // The unload order's first carrier is an air staging platform; ask for
        // the unit a player unloads, one that can ferry too.
        std::string bp = blueprint_with_cap(
            f, "CommandCaps",
            type == osc::sim::CommandType::TransportUnload ? "RULEUCC_Ferry"
                                                           : cap);
        const bool granted = bp.empty();
        if (granted) bp = "uel0001"; // the teleport upgrade's AddCommandCap
        const osc::u32 id = f.spawn(bp), tank = f.spawn("uel0201");
        if (granted)
            f.sim_eval("GetEntityById(" + std::to_string(id) +
                       "):AddCommandCap('" + cap + "')");
        if (!f.g.check(f.unit(id) && f.unit(tank),
                       std::string("O2 a unit carries ") + cap + ": " + bp))
            continue;
        f.unit(tank)->push_command(busy, true);
        // With a tank along the transport's order is another one, see O7.
        if (type == osc::sim::CommandType::TransportUnload) select_units(f, {id});
        else select_units(f, {id, tank});
        const bool pressed = click_order_button(f, cap, 0);
        const auto cm = osc::ui::query_command_mode(f.ui());
        click_at(f, mx, my, 0);
        drain(f);
        const auto& q = queue_of(id);
        const bool ferry = type == osc::sim::CommandType::Ferry;
        std::string got;
        for (const auto& c : q) got += " " + osc::ui::command_type_name(c.type);
        f.g.check(pressed && cm.is_order() && cm.name == cap &&
                      q.size() == (ferry ? 2u : 1u) && q.back().type == type &&
                      near_click(q.back()) && q.back().target_id == 0,
                  std::string("O2 ") + cap + " on " + bp +
                  ": the button arms it and a click on the ground queues it "
                  "there (queue:" + got + ")");
        if (ferry && q.size() == 2) {
            const auto at = f.unit(id)->position();
            f.g.check(q.front().type == type &&
                          std::abs(q.front().target_pos.x - at.x) < 1 &&
                          std::abs(q.front().target_pos.z - at.z) < 1,
                      "O3 a ferry route starts where the transport is");
        }
        // Retail refuses these three per unit, before touching its queue.
        if (type != osc::sim::CommandType::Nuke &&
            type != osc::sim::CommandType::Tactical)
            f.g.check(queue_of(tank).size() == 1 &&
                          queue_of(tank).front().type == busy.type,
                      std::string("O3 ") + cap +
                      " leaves the tank selected with it on its own order");
        if (type == osc::sim::CommandType::TransportUnload) transport = id;
        osc::ui::end_command_mode(f.ui(), true);
    }

    auto describe = [](const auto& queue) {
        std::string s;
        for (const auto& c : queue)
            s += " " + osc::ui::command_type_name(c.type) + "@" +
                 std::to_string(c.target_id);
        return s;
    };

    // An order that needs a target does nothing without one.
    auto arm = [&](const std::string& cap) {
        f.ui_eval("import('/lua/ui/game/commandmode.lua')"
                  ".StartCommandMode('order', {name = '" + cap + "'})");
    };
    const osc::u32 engineer = f.spawn("uel0105");
    f.unit(engineer)->push_command(busy, true);
    select_units(f, {engineer});
    for (const char* cap : {"RULEUCC_Repair", "RULEUCC_Capture",
                            "RULEUCC_CallTransport"}) {
        arm(cap);
        click_at(f, mx, my, 0);
        drain(f);
        f.g.check(queue_of(engineer).size() == 1 &&
                      queue_of(engineer).front().type == busy.type,
                  std::string("O4 ") + cap +
                  " on empty ground leaves the engineer on its order");
        osc::ui::end_command_mode(f.ui(), true);
    }
    // Reclaim: in FAF too, and in vanilla it goes there.
    arm("RULEUCC_Reclaim");
    click_at(f, mx, my, 0);
    drain(f);
    const auto reclaims = osc::game_profile() == osc::GameProfile::FafExe ? busy.type : osc::sim::CommandType::Reclaim;
    f.g.check(queue_of(engineer).size() == 1 && queue_of(engineer).front().type == reclaims,
              "O4 RULEUCC_Reclaim on empty ground: " +
                  (queue_of(engineer).empty() ? "nothing"
                                              : osc::ui::command_type_name(queue_of(engineer).front().type)));
    osc::ui::end_command_mode(f.ui(), true);

    // ...and binds the one under the cursor.
    auto place = [&](osc::u32 id) {
        auto p = f.unit(id)->position();
        p = {wx, wy, wz};
        f.unit(id)->set_position(p);
    };
    if (f.unit(transport)) {
        place(transport);
        arm("RULEUCC_CallTransport");
        click_at(f, mx, my, 0);
        drain(f);
        const auto& q = queue_of(engineer);
        f.g.check(q.size() == 1 &&
                      q.front().type == osc::sim::CommandType::TransportLoad &&
                      q.front().target_id == transport,
                  "O5 RULEUCC_CallTransport on a transport sends the engineer "
                  "to load (queue:" + describe(q) + ")");
        osc::ui::end_command_mode(f.ui(), true);
        f.unit(transport)->set_position({40, 0, 40});

        // O7: the transport's order on a unit fetches it, on the ground with others selected it
        // takes them along; a plain right click fetches and boards too (Moho 0x103e9c03,
        // 0x103e7f91).
        const auto both = [&](osc::sim::CommandType type, osc::u32 target) {
            for (const osc::u32 id : {transport, engineer}) {
                const auto& orders = queue_of(id);
                if (orders.size() != 1 || orders.front().type != type || orders.front().target_id != target)
                    return false;
            }
            return true;
        };
        const auto said = [&] { return describe(queue_of(transport)) + " /" + describe(queue_of(engineer)); };
        using osc::sim::CommandType;
        const auto there = f.unit(engineer)->position();
        select_units(f, {transport, engineer});
        arm("RULEUCC_Transport");
        click_at(f, mx, my, 0);
        drain(f);
        f.g.check(both(CommandType::AssistMove, 0), "O7 a transport and an engineer sent together help along:" + said());
        osc::ui::end_command_mode(f.ui(), true);
        place(engineer);
        select_units(f, {transport});
        arm("RULEUCC_Transport");
        click_at(f, mx, my, 0);
        drain(f);
        f.g.check(both(CommandType::TransportReverseLoad, engineer), "O7 the transport's order on an engineer fetches it:" + said());
        osc::ui::end_command_mode(f.ui(), true);
        f.unit(transport)->push_command(busy, true);
        f.unit(engineer)->push_command(busy, true);
        click_at(f, mx, my, 1);
        drain(f);
        f.g.check(both(CommandType::TransportReverseLoad, engineer), "O7 so does a right click on it:" + said());
        f.unit(engineer)->set_position(there);
        place(transport);
        select_units(f, {engineer});
        click_at(f, mx, my, 1);
        drain(f);
        f.g.check(both(CommandType::TransportLoad, transport), "O7 a right click on the transport boards it:" + said());
        f.unit(transport)->set_position({40, 0, 40});
    }
    const osc::u32 enemy = f.put("uel0201", 2, wx, wz);
    const std::string silo_bp = blueprint_with_cap(f, "CommandCaps",
                                                   "RULEUCC_Tactical");
    const osc::u32 silo = f.spawn(silo_bp);
    if (f.g.check(f.unit(enemy) && f.unit(silo), "O6 an enemy stands there")) {
        // The shipped hook must hear the same target: FAF decides by it
        // whether an attack is on a unit or on an area.
        f.ui_eval("local cm = import('/lua/ui/game/commandmode.lua')\n"
                  "local shipped = cm.OnCommandIssued\n"
                  "rawset(_G, '__orders_heard', '')\n"
                  "cm.OnCommandIssued = function(c)\n"
                  "  rawset(_G, '__orders_heard', c.CommandType .. ' ' ..\n"
                  "         tostring(c.Target.EntityId))\n"
                  "  return shipped(c)\n"
                  "end");
        // The mouse finds nobody in the fog.
        osc::test::watch_everything(*f.ctx.sim_state, 0, "Vision");
        for (size_t i = 0; i <= f.ctx.sim_state->army_count(); ++i) f.ctx.sim_state->tick();
        select_units(f, {silo});
        click_order_button(f, "RULEUCC_Tactical", 0);
        click_at(f, mx, my, 0);
        drain(f);
        const auto& q = queue_of(silo);
        const std::string heard = f.ui_eval("return __orders_heard");
        f.g.check(q.size() == 1 &&
                      q.front().type == osc::sim::CommandType::Tactical &&
                      q.front().target_id == enemy &&
                      heard == "Tactical " + std::to_string(enemy),
                  "O6 a tactical launch clicked on an enemy is aimed at it, and "
                  "OnCommandIssued hears so (" + heard + "; queue:" +
                  describe(q) + ")");
        osc::ui::end_command_mode(f.ui(), true);
    }
}

/// R: what a click tells a factory. An order to go somewhere is for what it builds, and its own
/// work is never touched.
void check_factory_orders(Fixture& f) {
    using osc::sim::CommandType;
    if (!f.g.check(look_at_empty_ground(f, 40), "R1 empty ground to click on")) return;
    struct Point { double sx, sy; osc::f32 x = 0, z = 0; };
    std::array<Point, 3> at{{{800, 450}, {1000, 450}, {800, 600}}};
    const auto find_points = [&] {
        for (auto& p : at) {
            osc::f32 y = 0;
            f.wv->get_mouse_world_pos(static_cast<osc::f32>(p.sx),
                                      static_cast<osc::f32>(p.sy), p.x, y, p.z);
        }
    };
    find_points();
    const osc::u32 hall = f.spawn("ueb0101"), tank = f.spawn("uel0201");
    auto* factory = f.unit(hall);
    if (!f.g.check(factory && f.unit(tank), "R1 a factory and a tank")) return;
    // Every pair of `n` orders is one unit to build.
    f.sim_eval("IssueBuildFactory({GetEntityById(" + std::to_string(hall) +
               ")}, 'uel0201', 2)");
    const auto text = [&](const auto& orders) {
        std::string s;
        for (const auto& o : orders) {
            s += (s.empty() ? "" : " ") + osc::ui::command_type_name(o.type);
            for (size_t i = 0; i < at.size(); ++i)
                if (std::abs(o.target_pos.x - at[i].x) < 1 &&
                    std::abs(o.target_pos.z - at[i].z) < 1)
                    s += std::to_string(i + 1);
        }
        return s;
    };
    const auto shows = [&](const std::string& row, const std::string& products,
                           const std::string& own) {
        const auto list = text(factory->factory_orders());
        const auto queue = text(f.unit(tank)->command_queue());
        f.g.check(list == products && queue == own && factory->command_queue().size() == 2,
                  row + ": for the products '" + list + "', the tank '" + queue +
                      "', to build " + std::to_string(factory->command_queue().size()));
    };
    // The button, the click, and what the shipped marker shows then: the last of
    // the factory's orders, by a mesh in the world (rallypoint.lua).
    const auto order = [&](const char* cap, const Point& p, int mods) {
        select_units(f, {hall, tank});
        const bool pressed = click_order_button(f, cap, 0);
        click_at(f, p.sx, p.sy, 0, mods);
        drain(f);
        osc::ui::end_command_mode(f.ui(), true);
        f.g.check(pressed, std::string("R2 the panel has a button for ") + cap);
    };
    const auto marker = [&](const std::string& row, const char* mesh, const Point& p) {
        select_units(f, {hall});
        const osc::ui::WorldMesh* shown = nullptr;
        int n = 0;
        for (const auto& c : f.ctx.ui_registry.all())
            if (c && !c->destroyed() && c->world_mesh() && !c->world_mesh()->hidden) {
                shown = c->world_mesh();
                ++n;
            }
        f.g.check(n == 1 && shown->mesh_name.find(mesh) != std::string::npos &&
                      f.ctx.vfs.read_file(shown->mesh_name).has_value() &&
                      std::abs(shown->position[0] - p.x) < 1 &&
                      std::abs(shown->position[2] - p.z) < 1,
                  row + ": " + std::to_string(n) + " mesh(es) in the world" +
                      (shown ? ", " + shown->mesh_name : ""));
    };
    order("RULEUCC_Move", at[0], 0);
    shows("R3 the Move button", "Move1", "Move1");
    marker("R4 the marker stands there", "Rally", at[0]);
    order("RULEUCC_Move", at[1], GLFW_MOD_SHIFT);
    shows("R5 with Shift one more", "Move1 Move2", "Move1 Move2");
    order("RULEUCC_Patrol", at[2], GLFW_MOD_SHIFT);
    shows("R6 a patrol from there", "Move1 Move2 Patrol2 Patrol3",
          "Move1 Move2 Patrol2 Patrol3");
    marker("R7 the marker says so", "Patrol", at[2]);
    select_units(f, {hall});
    click_at(f, at[1].sx, at[1].sy, 1);
    drain(f);
    shows("R8 a right-click begins anew", "Move2", "Move1 Move2 Patrol2 Patrol3");

    // On a friend: a factory helps factories only (Moho 0x102cb5da), and a refused
    // order leaves everything as it is.
    const osc::u32 friendly = f.spawn("uel0105");
    f.unit(friendly)->set_position({at[2].x, f.sim().surface_height(at[2].x, at[2].z),
                                    at[2].z});
    click_at(f, at[2].sx, at[2].sy, 1);
    drain(f);
    shows("R9 a right-click on a friend changes nothing", "Move2",
          "Move1 Move2 Patrol2 Patrol3");

    // And all of it reaches what is built.
    order("RULEUCC_Patrol", at[0], 0);
    const std::string list = text(factory->factory_orders());
    std::set<osc::u32> known;
    for (osc::u32 id : f.own_units()) known.insert(id);
    std::string given;
    for (int t = 0; t < 900 && given.empty(); ++t) {
        if (t % 10 == 0)
            f.sim_eval("GetArmyBrain(1):GiveResource('MASS', 500) "
                       "GetArmyBrain(1):GiveResource('ENERGY', 2000)");
        f.sim().tick();
        for (osc::u32 id : f.own_units()) {
            const auto* u = f.unit(id);
            if (known.contains(id) || u->is_being_built() || u->command_queue().empty())
                continue;
            std::vector<osc::sim::UnitCommand> own;
            for (const auto& o : u->command_queue())
                if (o.type == CommandType::Patrol) own.push_back(o);
            given = text(own);
        }
    }
    f.g.check(!given.empty() && given == list,
              "R10 a tank it builds gets '" + list + "': '" + given + "'");

    // The same order to the same units says nothing new (Moho 0x102ca868).
    select_units(f, {tank});
    click_at(f, at[1].sx, at[1].sy, 1);
    drain(f);
    const osc::u32 first = f.unit(tank)->command_queue().front().command_id;
    click_at(f, at[1].sx, at[1].sy, 1);
    drain(f);
    f.g.check(f.unit(tank)->command_queue().size() == 1 &&
                  f.unit(tank)->command_queue().front().command_id == first,
              "R11 a second click on the same spot is not a new order");

    // What is built is sent to board what the tank boards (exe 0x00826ae9), and factories alone
    // can send it to a ferry only (0x00824de5).
    if (!f.g.check(look_at_empty_ground(f, 25), "R12 empty ground for a transport")) return;
    find_points();
    const auto boards = [&](osc::u32 id, osc::u32 on) {
        const auto& q = f.unit(id)->command_queue();
        return !q.empty() && q.back().type == CommandType::TransportLoad && q.back().target_id == on;
    };
    const auto products = [&](CommandType type, osc::u32 target) {
        const auto& orders = factory->factory_orders();
        return orders.size() == 1 && orders.front().type == type && orders.front().target_id == target;
    };
    const auto told = [&] { return " (for the products '" + text(factory->factory_orders()) + "')"; };
    const osc::u32 transport = f.spawn("uea0107");
    const osc::Vector3 pick_up{at[2].x, f.sim().surface_height(at[2].x, at[2].z), at[2].z};
    f.unit(transport)->set_position(pick_up);
    select_units(f, {hall, tank});
    click_at(f, at[2].sx, at[2].sy, 1);
    drain(f);
    f.g.check(boards(tank, transport) && boards(transport, transport) &&
                  products(CommandType::TransportLoad, transport),
              "R12 a right-click on a transport is for the tank, the transport and the products" + told());
    select_units(f, {hall});
    click_at(f, at[0].sx, at[0].sy, 1);
    click_at(f, at[2].sx, at[2].sy, 1);
    drain(f);
    f.g.check(products(CommandType::Move, 0), "R13 a factory alone sends nobody onto a transport" + told());
    // A ferry marks its first point itself.
    osc::sim::UnitCommand ferry;
    ferry.type = CommandType::Ferry;
    ferry.target_pos = pick_up;
    f.sim().route_command({transport}, ferry, true);
    ferry.target_pos = {at[1].x, f.sim().surface_height(at[1].x, at[1].z), at[1].z};
    f.sim().route_command({transport}, ferry, false);
    osc::u32 beacon = 0;
    for (int t = 0; t < 200 && beacon == 0; ++t) {
        f.sim().tick();
        for (osc::u32 id : f.own_units())
            if (f.unit(id)->has_category("FERRYBEACON")) beacon = id;
    }
    if (!f.g.check(beacon != 0, "R14 the ferry has its beacon")) return;
    f.unit(transport)->set_position({40, 0, 40});
    click_at(f, at[2].sx, at[2].sy, 1);
    drain(f);
    f.g.check(products(CommandType::TransportLoad, beacon),
              "R14 a factory alone sends what it builds to a ferry" + told());
}

/// A: an attack clicked on the ground is an attack-move for those that can go there and return
/// fire; the others shoot at the place (exe 0x008246c0).
void check_ground_attack(Fixture& f) {
    using osc::sim::CommandType;
    if (!f.g.check(look_at_empty_ground(f, 25), "A1 empty ground to click on")) return;
    const std::array<std::pair<double, double>, 2> clicks{{{800, 450}, {1000, 450}}};
    std::array<osc::Vector3, 2> at;
    for (size_t i = 0; i < at.size(); ++i)
        f.wv->get_mouse_world_pos(static_cast<osc::f32>(clicks[i].first),
                                  static_cast<osc::f32>(clicks[i].second), at[i].x, at[i].y, at[i].z);
    struct Row { const char* what; const char* bp; int fire_state; CommandType wanted; osc::u32 id = 0; };
    std::array<Row, 5> rows{{{"a tank that returns fire", "uel0201", 0, CommandType::AggressiveMove},
                             {"another", "uel0201", 0, CommandType::AggressiveMove},
                             {"one that holds its fire", "uel0201", 1, CommandType::Attack},
                             {"one that fires at the ground", "uel0201", 2, CommandType::Attack},
                             {"a tower", "ueb2101", 0, CommandType::Attack}}};
    std::set<osc::u32> all;
    for (auto& row : rows) {
        row.id = f.spawn(row.bp);
        if (!f.g.check(f.unit(row.id) != nullptr, std::string("A1 there is ") + row.what)) return;
        f.unit(row.id)->set_fire_state(row.fire_state);
        all.insert(row.id);
    }
    f.ui_eval("local cm = import('/lua/ui/game/commandmode.lua')\n"
              "local shipped = cm.OnCommandIssued\n"
              "rawset(_G, '__attacks_heard', '')\n"
              "cm.OnCommandIssued = function(c)\n"
              "  rawset(_G, '__attacks_heard', __attacks_heard .. c.CommandType .. ' ' .. table.getn(c.Units) .. ' ')\n"
              "  local ok, why = pcall(shipped, c)\n"
              "  if not ok then rawset(_G, '__attacks_heard', __attacks_heard .. 'RAISED ' .. tostring(why) .. ' ') end\n"
              "end");
    // FAF's drags a wider area out of an attack on the ground; there is no mouse here.
    if (osc::game_profile() == osc::GameProfile::FafExe)
        f.ui_eval("local area = import('/lua/ui/game/hotkeys/area-attack-order.lua')\n"
                  "rawset(_G, '__area_attack', area.AreaAttackOrder)\n"
                  "area.AreaAttackOrder = function()\n"
                  "  rawset(_G, '__attacks_heard', __attacks_heard .. 'area ')\nend");
    select_units(f, all);
    const bool pressed = click_order_button(f, "RULEUCC_Attack", 0);
    click_at(f, clicks[0].first, clicks[0].second, 0, GLFW_MOD_SHIFT);
    click_at(f, clicks[1].first, clicks[1].second, 0, GLFW_MOD_SHIFT);
    drain(f);
    osc::ui::end_command_mode(f.ui(), true);
    f.g.check(pressed, "A1 the panel has an attack button");
    for (const auto& row : rows) {
        const auto& q = f.unit(row.id)->command_queue();
        std::string got;
        bool right = q.size() == at.size();
        for (size_t i = 0; i < q.size(); ++i) {
            got += " " + osc::ui::command_type_name(q[i].type);
            right = right && q[i].type == row.wanted && q[i].target_id == 0 &&
                    std::hypot(q[i].target_pos.x - at[i].x, q[i].target_pos.z - at[i].z) < 1;
        }
        f.g.check(right, std::string("A2 two attacks on the ground, for ") + row.what + ":" + got);
    }
    // The tanks go to places beside each other; those who shoot all aim at the spot.
    const auto& movers = f.unit(rows[0].id)->command_queue();
    f.g.check(!movers.empty() && movers.front().formation && !movers.front().in_formation,
              "A3 those who go there end up side by side");
    const std::string heard = f.ui_eval("return __attacks_heard");
    f.g.check(heard.starts_with("AggressiveMove 2 Attack 3 ") && heard.find("RAISED") == std::string::npos, "A4 the scripts hear of both orders: " + heard);
    // Without Shift they end the mode at the first, and hear of the second as well.
    f.ui_eval("rawset(_G, '__attacks_heard', '')");
    select_units(f, all);
    click_order_button(f, "RULEUCC_Attack", 0);
    click_at(f, clicks[0].first, clicks[0].second, 0);
    drain(f);
    const std::string once = f.ui_eval("return __attacks_heard");
    f.g.check(once == "AggressiveMove 2 Attack 3 " &&
                  f.unit(rows[4].id)->command_queue().size() == 1 && !osc::ui::query_command_mode(f.ui()).active(),
              "A4 and of one click without Shift: " + once);

    // With Alt a move is an attack-move, for whoever is selected (exe 0x0082624a).
    const auto moves = [&](int button, int mods, CommandType wanted) {
        select_units(f, all);
        const bool armed = button == 1 || click_order_button(f, "RULEUCC_Move", 0);
        click_at(f, clicks[0].first, clicks[0].second, button, mods);
        drain(f);
        osc::ui::end_command_mode(f.ui(), true);
        int n = 0;
        for (const auto& row : rows)
            if (const auto& q = f.unit(row.id)->command_queue(); row.bp[2] != 'b' && q.size() == 1)
                n += q.front().type == wanted && q.front().target_id == 0;
        f.g.check(armed && n == 4, std::string(button ? "A6 a right click" : "A6 the Move button") +
                                       (mods ? " with Alt" : "") + " is '" + osc::ui::command_type_name(wanted) +
                                       "' for " + std::to_string(n) + " of 4 tanks");
    };
    moves(1, GLFW_MOD_ALT, CommandType::AggressiveMove);
    moves(1, 0, CommandType::Move);
    moves(0, GLFW_MOD_ALT, CommandType::AggressiveMove);
    moves(0, 0, CommandType::Move);

    // With Ctrl they go in formation, a move not in FAF.
    const auto formed = [&](const char* cap, int button, const char* wanted) {
        select_units(f, all);
        if (button == 0) click_order_button(f, cap, 0);
        click_at(f, clicks[0].first, clicks[0].second, button, GLFW_MOD_CONTROL);
        drain(f);
        osc::ui::end_command_mode(f.ui(), true);
        const auto& q = f.unit(rows[0].id)->command_queue();
        const std::string got = q.empty() ? "nothing" : osc::sim::describe_command(q.front()).command;
        f.g.check(got == wanted, std::string("A7 ") + cap + " with Ctrl is '" + got + "', not '" + wanted + "'");
    };
    const bool faf = osc::faf_no_formation_move_by_key();
    formed("RULEUCC_Move", 0, faf ? "Move" : "FormMove");
    formed("RULEUCC_Move", 1, faf ? "Move" : "FormMove");
    formed("RULEUCC_Attack", 0, "FormAggressiveMove");

    // FAF: pressed on the ground and pulled, the attack of those who shoot becomes one
    // on many places within the circle.
    if (faf) {
        f.ui_eval("import('/lua/ui/game/hotkeys/area-attack-order.lua').AreaAttackOrder = __area_attack");
        select_units(f, {rows[2].id, rows[3].id, rows[4].id});
        click_order_button(f, "RULEUCC_Attack", 0);
        osc::ui::UIDispatch d;
        d.set_frame_context(1600, 900, &f.cam);
        const auto step = [&] { d.dispatch_events(f.ui(), f.ctx.ui_registry); };
        d.on_cursor_pos(clicks[0].first, clicks[0].second), step();
        d.on_mouse_button(0, 1, 0), step();
        d.on_cursor_pos(clicks[1].first, clicks[1].second), step();
        d.on_mouse_button(0, 0, 0), step();
        drain(f);
        osc::ui::end_command_mode(f.ui(), true);
        const auto& q = f.unit(rows[4].id)->command_queue();
        const float radius = std::hypot(at[1].x - at[0].x, at[1].z - at[0].z);
        const bool inside = std::all_of(q.begin(), q.end(), [&](const auto& c) {
            return c.type == CommandType::Attack && !c.target_id &&
                   std::hypot(c.target_pos.x - at[0].x, c.target_pos.z - at[0].z) < radius + 1;
        });
        f.g.check(q.size() > 2 && inside, "A8 an attack that is pulled wider is " + std::to_string(q.size()) +
                                              " attacks within " + std::to_string(radius) + " ogrids");
    }

    // On an enemy it is an attack for all.
    const osc::u32 enemy = f.put("uel0201", 2, at[0].x, at[0].z);
    if (!f.g.check(f.unit(enemy) != nullptr, "A5 an enemy stands there")) return;
    osc::test::watch_everything(*f.ctx.sim_state, 0, "Vision");
    for (size_t i = 0; i <= f.ctx.sim_state->army_count(); ++i) f.ctx.sim_state->tick();
    select_units(f, all);
    click_order_button(f, "RULEUCC_Attack", 0);
    click_at(f, clicks[0].first, clicks[0].second, 0);
    drain(f);
    osc::ui::end_command_mode(f.ui(), true);
    int on_it = 0;
    for (const auto& row : rows)
        if (const auto* u = f.unit(row.id); u && !u->command_queue().empty())
            on_it += u->command_queue().front().type == CommandType::Attack &&
                     u->command_queue().front().target_id == enemy;
    f.g.check(on_it == static_cast<int>(rows.size()), "A5 all " + std::to_string(on_it) + " attack an enemy under the cursor");
    formed("RULEUCC_Attack", 0, "FormAttack");
    formed("RULEUCC_Attack", 1, "FormAttack");
}

/// C: a right click on a thing, for one of three units that are told something else each: the
/// cursor's answer, and the order the click gives (exe 0x008247a0).
void check_right_clicks(Fixture& f) {
    using osc::sim::CommandType;
    if (!f.g.check(look_at_empty_ground(f, 25), "C1 empty ground to click on")) return;
    constexpr osc::f32 sx = 800, sy = 450;
    osc::Vector3 at;
    f.wv->get_mouse_world_pos(sx, sy, at.x, at.y, at.z);
    const osc::u32 tank = f.spawn("uel0201"), flak = f.spawn("uel0104"), engineer = f.spawn("uel0105"),
                   generator = f.spawn("ueb1101");
    if (!f.g.check(f.unit(tank) && f.unit(flak) && f.unit(engineer) && f.unit(generator), "C1 the units")) return;
    // For this part the two with guns stand on the same dry ground, out of reach: from the bed
    // of a lake, where their place in the grid may be, a tank can shoot at nobody.
    const auto put = [&](osc::u32 id, osc::f32 x, osc::f32 z) {
        f.sim_ask(script::gate_warp, id, x, z);
    };
    const osc::Vector3 tank_was = f.unit(tank)->position(), flak_was = f.unit(flak)->position();
    // The empty ground may lie on a shore.
    const auto& map = *f.sim().terrain();
    osc::f32 beside = at.z;
    for (const osc::f32 shift : {0, -8, 8, -16, 16, -24, 24}) {
        const osc::f32 x = at.x - 22, z = at.z + shift;
        if (z < 0 || z + 6 > static_cast<osc::f32>(map.map_height())) continue;
        if (std::min(map.get_terrain_height(x, z), map.get_terrain_height(x, z + 6)) <= map.water_elevation()) continue;
        beside = z;
        break;
    }
    put(tank, at.x - 22, beside);
    put(flak, at.x - 22, beside + 6);
    f.sim().tick();
    if (!f.g.check(f.unit(tank)->layer() == "Land" && f.unit(flak)->layer() == "Land", "C1 a tank and a flak on dry land"))
        return;
    // FAF's has a second weapon that may aim at the ground.
    for (const auto& w : f.unit(flak)->weapons()) w->fire_target_layer_caps = osc::sim::layer_to_bit("Air");
    osc::sim::UnitCommand busy;
    busy.type = CommandType::Move;
    busy.target_pos = {40, 0, 40};
    // A shot in flight and a shield are nothing to an order, and the pointer does not
    // tell of them, in the fog or in sight.
    const auto passes = [&](std::unique_ptr<osc::sim::Entity> thing, int army, const std::string& what) {
        thing->set_army(army);
        thing->set_position(at);
        const osc::u32 id = f.sim().entity_registry().register_entity(std::move(thing));
        f.unit(tank)->clear_commands();
        select_units(f, {tank});
        const auto says = osc::ui::resolve_right_mouse_order(f.sim(), *f.wv, 0, {tank}, sx, sy,
                                                             osc::ui::ui_select_tolerance(f.ui()));
        click_at(f, sx, sy, 1);
        drain(f);
        const auto& q = f.unit(tank)->command_queue();
        f.g.check(says.name == "RULEUCC_Move" && q.size() == 1 && q.front().type == CommandType::Move && !q.front().target_id,
                  "C4 a move click on " + what + ": the cursor says '" + says.name + "', the click gives '" +
                      (q.empty() ? "nothing" : osc::ui::command_type_name(q.front().type)) + "'");
        f.sim().entity_registry().unregister_entity(id);
    };
    const auto shots_and_shields = [&](const std::string& where) {
        for (const int army : {0, 1}) {
            const std::string whose = army ? "an enemy's " : "one's own ";
            passes(std::make_unique<osc::sim::Projectile>(), army, whose + "shot " + where);
            passes(std::make_unique<osc::sim::Shield>(), army, whose + "shield " + where);
        }
    };
    const bool fog = f.sim().fog_presentation_enabled();
    f.sim().set_fog_presentation_enabled(true);
    shots_and_shields("in the fog");
    osc::test::watch_everything(f.sim(), 0, "Vision");
    shots_and_shields("in sight");
    f.sim().set_fog_presentation_enabled(fog);

    struct Row {
        osc::u32 who;
        const char* on;
        int army;
        bool finished;
        const char* order;
        CommandType given; ///< Move: it keeps the order it had
    };
    const Row rows[] = {
        {tank, "uel0201", 2, true, "RULEUCC_Attack", CommandType::Attack},
        {flak, "uel0201", 2, true, "RULEUCC_Invalid", CommandType::Move},
        {engineer, "uel0201", 2, true, "RULEUCC_Capture", CommandType::Capture},
        {engineer, "uel0201", 2, false, "RULEUCC_Reclaim", CommandType::Reclaim},
        {engineer, "ueb1101", 1, false, "RULEUCC_Repair", CommandType::Repair},
        {engineer, "ueb0101", 1, false, "RULEUCC_Guard", CommandType::Guard},
        {engineer, "uel0201", 1, true, "RULEUCC_Guard", CommandType::Guard},
        {tank, "ueb1101", 1, false, "RULEUCC_Guard", CommandType::Guard},
    };
    for (const auto& row : rows) {
        const osc::u32 id = f.put(row.on, row.army, at.x, at.z);
        const std::string what = f.unit(row.who)->blueprint_id() + (row.army == 1 ? " on one's own " : " on an enemy's ") +
                                 (row.finished ? "" : "unfinished ") + row.on;
        if (!f.g.check(f.unit(id) != nullptr, "C2 " + what)) continue;
        for (size_t i = 0; i <= f.sim().army_count(); ++i) f.sim().tick(); // everybody has looked
        f.unit(id)->set_is_being_built(!row.finished);
        f.unit(row.who)->push_command(busy, true);
        select_units(f, {row.who});
        const auto says = osc::ui::resolve_right_mouse_order(f.sim(), *f.wv, 0, {row.who}, sx, sy,
                                                             osc::ui::ui_select_tolerance(f.ui()));
        click_at(f, sx, sy, 1);
        drain(f);
        const auto& q = f.unit(row.who)->command_queue();
        f.g.check(says.name == row.order && says.target_id == id && q.size() == 1 &&
                      q.front().type == row.given && q.front().target_id == (row.given == CommandType::Move ? 0 : id),
                  "C2 " + what + ": the cursor says '" + says.name + "', the click gives '" +
                      (q.empty() ? "nothing" : osc::ui::command_type_name(q.front().type)) + "'");
        f.sim_eval("GetEntityById(" + std::to_string(id) + "):Destroy()");
        f.sim().tick();
    }
    put(tank, tank_was.x, tank_was.z);
    put(flak, flak_was.x, flak_was.z);
    // What the interface knows of a weapon's targets is what its blueprint says.
    int yes = 0, no = 0, wrong = 0;
    const osc::u32 torpedoes = f.spawn("ues0203"), fighter = f.spawn("uea0102"), hover = f.spawn("ual0201");
    for (const osc::u32 who : {tank, flak, torpedoes, fighter}) {
        if (!f.unit(who)) continue;
        for (const auto& w : f.unit(who)->weapons())
            for (const auto& [field, names] : {std::pair{"TargetRestrictOnlyAllow", &w->only_allowed},
                                               std::pair{"TargetRestrictDisallow", &w->disallowed}})
                for (const osc::u32 other : {tank, hover, torpedoes, fighter, generator}) {
                    if (!f.unit(other)) continue;
                    const std::string says = f.sim_ask(script::gate_weapon_may_target, who, w->label, field, other).text();
                    const std::string ours = !*names ? "" : (*names)->match(f.unit(other)->categories()) ? "true" : "false";
                    yes += says == "true";
                    no += says == "false";
                    wrong += says != ours;
                }
    }
    f.g.check(yes > 0 && no > 0 && wrong == 0, "C5 " + std::to_string(yes + no) + " answers about targets, " +
                                           std::to_string(wrong) + " not as the blueprint's");
    select_units(f, {generator});
    click_at(f, sx, sy, 1);
    drain(f);
    f.g.check(f.unit(generator)->command_queue().empty() &&
                  osc::ui::resolve_right_mouse_order(f.sim(), *f.wv, 0, {generator}, sx, sy, 7).name.empty(),
              "C3 there is nothing to tell a generator");
}

/// E: an engineer is clicked on a building of its own, then on ground for another one, then to
/// a place, the last two with Shift. A right click on a finished building is Guard, damaged or
/// not, and that is over when there is nothing to do there (exe 0x006190d0). The order to
/// repair, armed by its button, is over when the thing is whole.
void check_mixed_lists(Fixture& f) {
    using osc::sim::CommandType;
    if (!f.g.check(look_at_empty_ground(f, 25), "E1 empty ground for all of it")) return;
    const osc::f32 cx = f.cam.target_x(), cz = f.cam.target_z();
    // A tree under the last click would be reclaimed.
    f.sim_eval("for _, prop in GetReclaimablesInRect(Rect(" + std::to_string(cx - 15) + ", " + std::to_string(cz - 15) + ", " +
               std::to_string(cx + 15) + ", " + std::to_string(cz + 15) + ")) or {} do if IsProp(prop) then prop:Destroy() end end");
    f.sim().tick();
    const auto before = f.own_units();
    const auto click = [&](osc::f32 dx, osc::f32 dz, int button, int mods) {
        osc::f32 x = 0, y = 0;
        f.wv->project(cx + dx, f.sim().surface_height(cx + dx, cz + dz), cz + dz, x, y);
        click_at(f, x, y, button, mods);
        drain(f);
    };
    struct Row {
        const char* who;
        CommandType first;
        bool damaged;
    };
    for (const auto& row : {Row{"uel0105", CommandType::Guard, true}, Row{"uel0105", CommandType::Guard, false},
                            Row{"uel0001", CommandType::Guard, true}, Row{"uel0105", CommandType::Repair, true},
                            Row{"uel0105", CommandType::Repair, false}}) {
        const bool button = row.first == CommandType::Repair;
        const std::string name = std::string(row.who) + (button ? ", told to repair" : ", clicked on") +
                                 (row.damaged ? " a damaged building" : " an undamaged building");
        const osc::u32 hall = order_path_spawn(*f.ctx.sim_lua_state, "ueb1101", cx - 6.5f, cz - 0.5f);
        const osc::u32 worker = order_path_spawn(*f.ctx.sim_lua_state, row.who, cx - 1, cz + 4);
        if (!f.g.check(f.unit(hall) && f.unit(worker), "E2 " + name)) return;
        for (int i = 0; i < 5; ++i) f.sim().tick();
        f.sim_eval("local u = GetEntityById(" + std::to_string(hall) + ")\nu:SetRegenRate(0)\n" +
                   (row.damaged ? "u:SetHealth(u, u:GetMaxHealth() / 2)\n" : "") +
                   "GetEntityById(" + std::to_string(worker) + "):SetBuildRate(40)");
        select_units(f, {worker});
        if (button) f.ui_eval("import('/lua/ui/game/commandmode.lua').StartCommandMode('order', {name = 'RULEUCC_Repair'})");
        click(-6.5f, -0.5f, button ? 0 : 1, 0);
        f.ui_eval("import('/lua/ui/game/commandmode.lua').StartCommandMode('build', {name = 'ueb1101'})");
        click(6.5f, -0.5f, 0, GLFW_MOD_SHIFT);
        osc::ui::end_command_mode(f.ui(), true);
        click(4, 9, 1, GLFW_MOD_SHIFT);
        const auto said = [&] {
            std::string s;
            if (f.unit(worker))
                for (const auto& c : f.unit(worker)->command_queue()) s += " " + osc::ui::command_type_name(c.type);
            return s;
        };
        const auto& q = f.unit(worker)->command_queue();
        if (!f.g.check(q.size() == 3 && q[0].type == row.first && q[0].target_id == hall &&
                           q[1].type == CommandType::BuildMobile && q[2].type == CommandType::Move,
                       "E3 " + name + ", then two more with Shift:" + said()))
            return;
        int began = 0, mended = 0, over = 0;
        bool early = false;
        for (int t = 1; t < 1500 && over == 0; ++t) {
            if (t % 10 == 0) f.sim_eval("GetArmyBrain(1):GiveResource('MASS', 5000)\nGetArmyBrain(1):GiveResource('ENERGY', 50000)");
            f.sim().tick();
            if (!f.unit(worker) || !f.unit(hall)) break;
            if (mended == 0 && f.unit(hall)->health() >= f.unit(hall)->max_health()) mended = t;
            if (began == 0 && f.unit(worker)->command_queue().size() < 3) {
                began = t;
                early = mended == 0;
            }
            if (f.unit(worker)->command_queue().empty()) over = t;
        }
        int stand = 0;
        for (const osc::u32 id : f.own_units())
            stand += id != hall && f.unit(id)->blueprint_id() == "ueb1101" && !f.unit(id)->is_being_built() &&
                     std::hypot(f.unit(id)->position().x - (cx + 6.5f), f.unit(id)->position().z - (cz - 0.5f)) < 1.5f;
        f.g.check(began != 0 && !early && began <= mended + 2 && (row.damaged ? mended > 5 : began <= 2),
                  "E4 " + name + ": whole after " + std::to_string(mended) + " ticks, on to the next after " +
                      std::to_string(began));
        const auto at = f.unit(worker) ? f.unit(worker)->position() : osc::Vector3{};
        f.g.check(over != 0 && stand == 1 && std::hypot(at.x - (cx + 4), at.z - (cz + 9)) < 2,
                  "E5 " + name + ": the other one is built and it went where it was sent, after " +
                      std::to_string(over) + " ticks, left:" + said());
        for (const osc::u32 id : f.own_units())
            if (std::find(before.begin(), before.end(), id) == before.end())
                f.sim_eval("GetEntityById(" + std::to_string(id) + "):Destroy()");
        f.sim().tick();
    }
    select_units(f, {});
}

/// P: the mouse on what a factory builds is on the factory (exe 0x0087594b), for the
/// land, air and naval factories of all: an engineer told to go there helps it, and
/// does not repair the one unit on the pad and stop.
void check_factory_pads(Fixture& f) {
    if (!f.g.check(look_at_empty_ground(f, 25), "P1 empty ground for a factory")) return;
    const osc::f32 x = f.cam.target_x(), z = f.cam.target_z();
    const osc::u32 engineer = f.spawn("uel0105");
    const std::string army = "GetArmyBrain(1)";
    // The aircraft of the rows before still fly about, and one over the factory is under the mouse.
    f.sim_eval("for _, u in " + army + ":GetListOfUnits(categories.AIR * categories.MOBILE, false) do u:Destroy() end");
    f.sim().tick();
    f.cam.set_terrain(f.sim().terrain()); // so that from nearby it looks at the ground
    int factories = 0, looks = 0;
    std::string missed;
    for (const std::string race : {"ue", "ua", "ur", "xs"})
        for (const auto& [kind, product] : {std::pair{"1", "l0105"}, std::pair{"2", "a0101"}, std::pair{"3", "s0103"}})
            for (const char* tech : {"b01", "b02", "b03"}) {
                const std::string hall = race + tech + "0" + kind;
                const osc::u32 id = order_path_spawn(*f.ctx.sim_lua_state, hall.c_str(), x, z);
                if (!f.unit(id)) {
                    missed += " " + hall + " (not there)";
                    continue;
                }
                const std::string it = "GetEntityById(" + std::to_string(id) + ")";
                f.sim_eval("IssueBuildFactory({" + it + "}, '" + race + product + "', 1)");
                const osc::sim::Unit* made = nullptr;
                for (int i = 0; i < 80 && !(made && made->fraction_complete() > .2f); ++i) {
                    f.sim_eval(army + ":GiveResource('MASS', 500)\n" + army + ":GiveResource('ENERGY', 5000)");
                    f.sim().tick();
                    made = f.unit(f.unit(id)->build_target_id());
                    // The computer's commander dies near here in some of these ticks, and the
                    // factory would have to begin again after its blast.
                    if (made) f.sim_eval("GetEntityById(" + std::to_string(made->entity_id()) + "):SetCanTakeDamage(false)");
                }
                if (!made || !made->is_being_built()) {
                    missed += " " + hall + " (builds nothing)";
                } else {
                    ++factories;
                    for (const osc::f32 zoom : {30.0f, 90.0f}) {
                        f.cam.set_distance(zoom);
                        for (const auto& at : {f.unit(id)->position(), made->position()})
                            for (const osc::f32 up : {0.0f, 0.5f}) {
                                osc::f32 sx = 0, sy = 0;
                                if (!f.wv->project(at.x, at.y + up, at.z, sx, sy)) continue;
                                const auto says = osc::ui::resolve_right_mouse_order(
                                    f.sim(), *f.wv, 0, {engineer}, sx, sy, osc::ui::ui_select_tolerance(f.ui()));
                                ++looks;
                                if (says.target_id != id || says.name != "RULEUCC_Guard")
                                    missed += " " + hall + " (" + says.name + " on " +
                                              (f.unit(says.target_id) ? f.unit(says.target_id)->blueprint_id() : "nothing") +
                                              ", " + std::to_string(made->fraction_complete()) + " built)";
                            }
                    }
                    f.sim_eval("GetEntityById(" + std::to_string(made->entity_id()) + "):Destroy()");
                }
                f.sim_eval(it + ":Destroy()");
                for (int i = 0; i < 3; ++i) f.sim().tick();
            }
    f.cam.set_terrain(nullptr);
    f.g.check(factories == 36 && missed.empty(), "P2 " + std::to_string(factories) + " factories at work, looked at " +
                                                     std::to_string(looks) + " times, an engineer helps the factory:" +
                                                     (missed.empty() ? " always" : missed));
}

/// F: while a factory that is selected works off its list, the panels are built anew
/// when an order is over, not for each unit of it (exe 0x0059f9c2): the player's place
/// in a list and an open menu would be lost each time.
void check_factory_refreshes(Fixture& f) {
    if (!f.g.check(look_at_empty_ground(f, 25), "F1 empty ground for a factory")) return;
    const auto before = f.own_units();
    const osc::u32 hall = order_path_spawn(*f.ctx.sim_lua_state, "ueb0101", f.cam.target_x(), f.cam.target_z());
    if (!f.g.check(f.unit(hall) != nullptr, "F1 a factory")) return;
    const std::string it = "GetEntityById(" + std::to_string(hall) + ")";
    f.sim_eval(it + ":SetBuildRate(100000)");
    for (int i = 0; i < 10; ++i) f.sim().tick(); // its own scripts have had their say
    select_units(f, {hall});
    std::set<osc::u32> told{hall};
    // As the panel gives them: one order for `each` of a kind.
    const auto refreshes = [&](const std::vector<const char*>& kinds, int each, bool repeat) {
        f.unit(hall)->switch_repeat_build_queue(repeat, f.sim_lua());
        for (const char* kind : kinds)
            f.ui_eval("IssueBlueprintCommand('UNITCOMMAND_BuildFactory', '" + std::string(kind) + "', " +
                      std::to_string(each) + ", false)");
        drain(f);
        const size_t wanted = kinds.size() * static_cast<size_t>(each);
        f.ih.take_selection_refresh(f.sim(), told);
        size_t finished = 0;
        int asked = 0;
        const auto front = [&] {
            const auto* u = f.unit(hall);
            return u && !u->command_queue().empty() ? static_cast<osc::i64>(u->command_queue().front().queue_serial) : -1;
        };
        osc::i64 at = front();
        for (int i = 0; i < 6000 && finished < wanted && f.unit(hall); ++i) {
            if (i % 10 == 0)
                f.sim_eval("GetArmyBrain(1):GiveResource('MASS', 5000)\nGetArmyBrain(1):GiveResource('ENERGY', 50000)");
            f.sim().tick();
            asked += f.ih.take_selection_refresh(f.sim(), told);
            if (const auto now = front(); now != at) ++finished, at = now;
        }
        f.sim_eval("IssueClearCommands({" + it + "})");
        f.sim().tick();
        return finished == wanted ? asked : -1;
    };
    const std::vector<const char*> five{"uel0105", "uel0201", "uel0106", "uel0103", "uel0104"};
    const int same = refreshes({"uel0106"}, 5, false), other = refreshes(five, 1, false),
              round = refreshes({"uel0106", "uel0201"}, 1, true);
    for (const osc::u32 id : f.own_units())
        if (std::find(before.begin(), before.end(), id) == before.end())
            f.sim_eval("GetEntityById(" + std::to_string(id) + "):Destroy()");
    f.sim().tick();
    f.g.check(same == 1, "F2 five of a kind give " + std::to_string(same) + " refresh");
    f.g.check(other == 5, "F2 five kinds give " + std::to_string(other));
    f.g.check(round == 0, "F2 two orders that are repeated give " + std::to_string(round));
}

/// F3: nor are they for a unit that another factory takes from the list, or that the
/// helper makes of its own: neither is of the order in front (exe 0x00619532..0x0061958a,
/// 0x0061acb2..0x0061ad7d, 0x006f4971).
void check_helper_refreshes(Fixture& f) {
    if (!f.g.check(look_at_empty_ground(f, 25), "F3 empty ground for two factories")) return;
    const auto before = f.own_units();
    osc::u32 halls[2];
    for (int i = 0; i < 2; ++i) {
        halls[i] = order_path_spawn(*f.ctx.sim_lua_state, "ueb0101", f.cam.target_x() + (i ? 8.0f : -8.0f), f.cam.target_z());
        if (!f.g.check(f.unit(halls[i]) != nullptr, "F3 a factory")) return;
    }
    const auto [one, two] = halls;
    const auto it = [](osc::u32 id) { return "GetEntityById(" + std::to_string(id) + ")"; };
    // The one is still at its first when the other has taken three.
    f.sim_eval(it(one) + ":SetBuildRate(0.01)\n" + it(two) + ":SetBuildRate(100000)");
    for (int i = 0; i < 10; ++i) f.sim().tick();
    // `shown` is selected and is given the list. The refreshes until three of it are gone.
    const auto refreshes = [&](osc::u32 shown, const std::vector<const char*>& kinds, int each, bool repeat) {
        for (const osc::u32 id : halls) f.unit(id)->clear_commands("orders gate");
        for (int i = 0; i < 100 && f.unit(two)->busy(); ++i) f.sim().tick();
        f.unit(one)->switch_repeat_build_queue(repeat, f.sim_lua());
        f.sim_eval("IssueFactoryAssist({" + it(two) + "}, " + it(one) + ")");
        select_units(f, {shown});
        for (const char* kind : kinds)
            f.ui_eval("IssueBlueprintCommand('UNITCOMMAND_BuildFactory', '" + std::string(kind) + "', " +
                      std::to_string(each) + ", false)");
        drain(f);
        std::set<osc::u32> told{shown};
        f.ih.take_selection_refresh(f.sim(), told);
        const auto finished = [&] {
            const auto units = f.own_units();
            return std::count_if(units.begin(), units.end(), [&](osc::u32 id) { return !f.unit(id)->is_being_built(); });
        };
        const auto there = finished();
        int asked = 0;
        for (int i = 0; i < 3000 && (finished() < there + 3 || f.unit(two)->busy()); ++i) {
            if (i % 10 == 0)
                f.sim_eval("GetArmyBrain(1):GiveResource('MASS', 5000)\nGetArmyBrain(1):GiveResource('ENERGY', 50000)");
            f.sim().tick();
            asked += f.ih.take_selection_refresh(f.sim(), told);
        }
        // The one that is slow has made none of them.
        const bool helped = f.unit(f.unit(one)->build_target_id()) != nullptr || shown == two;
        return helped && finished() >= there + 3 ? asked : -1;
    };
    const std::vector<const char*> five{"uel0105", "uel0201", "uel0106", "uel0103", "uel0104"};
    const int same = refreshes(one, {"uel0106"}, 5, false), other = refreshes(one, five, 1, false),
              round = refreshes(one, {"uel0106"}, 1, true), own = refreshes(two, five, 1, false);
    for (const osc::u32 id : f.own_units())
        if (std::find(before.begin(), before.end(), id) == before.end())
            f.sim_eval(it(id) + ":Destroy()");
    f.sim().tick();
    f.g.check(same == 0, "F3 a helper that takes three of five of a kind gives " + std::to_string(same) + " refreshes");
    f.g.check(other == 0, "F3 one that takes three of five kinds gives " + std::to_string(other));
    f.g.check(round == 0, "F3 one that takes the only one, which is repeated, gives " + std::to_string(round));
    f.g.check(own == 0, "F3 and three of its own list give it " + std::to_string(own));
}

/// G: keys of the default map whose work the engine does itself. S and Shift-S: `IssueCommand
/// Stop` in vanilla (exe 0x00839190), orders.lua in FAF.
void check_stop_key(Fixture& f) {
    osc::sim::UnitCommand away;
    away.type = osc::sim::CommandType::Move;
    away.target_pos = {40, 0, 40};
    for (const int mods : {0, GLFW_MOD_SHIFT}) {
        const osc::u32 a = f.spawn("uel0201"), b = f.spawn("uel0106"), other = f.spawn("uel0201");
        for (const osc::u32 id : {a, b, other})
            for (const bool first : {true, false}) f.unit(id)->push_command(away, first);
        select_units(f, {a, b});
        const auto left = [&](osc::u32 id) { return f.unit(id)->command_queue().size(); };
        press_key(f, GLFW_KEY_S, mods | GLFW_MOD_SUPER);
        drain(f);
        f.g.check(left(a) + left(b) == 4, std::string("G1 but not with Cmd held") + (mods ? " and Shift" : ""));
        press_key(f, GLFW_KEY_S, mods);
        const size_t before = left(a) + left(b);
        drain(f);
        f.g.check(before == 4 && left(a) + left(b) == 0 && left(other) == 2,
                  std::string("G1 ") + (mods ? "Shift-S" : "S") + " takes the two units selected their orders at the next "
                  "beat (" + std::to_string(left(a) + left(b)) + " of " + std::to_string(before) +
                  " left) and no other unit its own (" + std::to_string(left(other)) + ")");
    }
    // A silo that has missiles to build: vanilla's stop ends them, FAF's pauses the work.
    std::string bp;
    for (const auto& id : blueprints_with_cap(f, "CommandCaps", "RULEUCC_SiloBuildTactical"))
        if (bp.empty() && f.ui_eval("return __blueprints['" + id + "'].General.CommandCaps.RULEUCC_Pause") == "true")
            bp = id;
    const osc::u32 silo = bp.empty() ? 0 : f.spawn(bp);
    if (!f.g.check(f.unit(silo) != nullptr, "G2 a unit builds tactical missiles and can pause: " + bp)) return;
    osc::sim::UnitCommand missile;
    missile.type = osc::sim::CommandType::BuildSiloTactical;
    f.sim().route_command({silo}, missile, false);
    const int asked = f.unit(silo)->silo_builds(false);
    select_units(f, {silo});
    press_key(f, GLFW_KEY_S);
    drain(f);
    f.sim().tick();
    const bool faf = osc::game_profile() == osc::GameProfile::FafExe;
    const int left = f.unit(silo)->silo_builds(false);
    const bool paused = f.unit(silo)->is_paused();
    f.g.check(asked == 1 && left == (faf ? 1 : 0) && paused == faf,
              "G2 S on a silo at work: " + std::to_string(left) + " of " + std::to_string(asked) +
                  " missiles still to build, " + (paused ? "paused" : "not paused"));
}

/// Ctrl-Z (exe 0x0086bc00) and Ctrl-N (exe 0x0083b3d0): all of a kind, and a name.
void check_selection_keys(Fixture& f) {
    const osc::u32 tank = f.spawn("uel0201"), scout = f.spawn("uel0101"), site = f.spawn("uel0201"),
                   far_off = f.spawn("uel0201"), other = f.spawn("uel0106");
    f.unit(site)->set_is_being_built(true);
    f.unit(far_off)->set_position({40, 0, 40}); // not in view
    select_units(f, {tank, scout});
    press_key(f, GLFW_KEY_Z, GLFW_MOD_CONTROL);
    std::set<osc::u32> want;
    for (const osc::u32 id : f.own_units())
        if (const auto& kind = f.unit(id)->blueprint_id(); (kind == "uel0201" || kind == "uel0101") && osc::ui::unit_selectable(*f.unit(id)))
            want.insert(id);
    f.g.check(f.ih.selected() == want && want.contains(far_off) && !want.contains(site) && !want.contains(other),
              "G3 Ctrl-Z on a tank and a scout selects all " + std::to_string(want.size()) + " of the two kinds: " + id_list(f.ih.selected()));

    // As it is typed: the dialog takes the keyboard, and Enter gives the name.
    const auto type = [&](const char* text) {
        osc::ui::UIDispatch d;
        d.set_frame_context(1600, 900, &f.cam);
        for (const char* c = text; *c; ++c) d.on_char(static_cast<osc::u32>(*c));
        d.on_key(GLFW_KEY_ENTER, 1, 0);
        d.on_key(GLFW_KEY_ENTER, 0, 0);
        d.dispatch_events(f.ui(), f.ctx.ui_registry);
        drain(f);
    };
    const auto ask = [&](const std::set<osc::u32>& ids) {
        select_units(f, ids);
        press_key(f, GLFW_KEY_N, GLFW_MOD_CONTROL);
        pump_ui_frames_with_controls(f.ctx.ui_lua_state, f.ctx.ui_thread_manager, f.ctx.ui_registry, 3, f.ctx.ui_frame_count);
        return f.ctx.ui_registry.keyboard_focus() != nullptr;
    };
    const bool two = ask({tank, other}), one = ask({tank});
    type("Ann");
    const std::string first = f.unit(tank)->custom_name();
    const bool again = ask({tank});
    type("a");
    const std::string second = f.unit(tank)->custom_name();
    f.g.check(!two && one && again && first == "Ann" && second == "Anna" && f.unit(other)->custom_name().empty(),
              std::string("G4 Ctrl-N asks for a name with one unit selected, ") + (two ? "and" : "not") +
                  " with two, and starts from the one it has: '" + first + "', '" + second + "'");
    f.ctx.ui_registry.set_keyboard_focus(nullptr);
    for (const osc::u32 id : {tank, scout, site, far_off, other})
        f.sim_eval("GetEntityById(" + std::to_string(id) + "):Destroy()");
    f.sim().tick();
}

/// T: the camera goes with a unit until it is moved (exe 0x0083a000, 0x007b06a0).
void check_follow_key(Fixture& f) {
    if (!f.g.check(look_at_empty_ground(f, 25), "G8 empty ground")) return;
    const auto before = f.cam;
    f.cam.set_terrain(f.sim().terrain());
    f.ui_eval("local t = import('/lua/ui/game/tracking.lua')\n"
              "local shipped = t.OnTrackUnit\n"
              "rawset(_G, '__tracked', '')\n"
              "rawset(t, 'OnTrackUnit', function(camera, on)\n"
              "  rawset(_G, '__tracked', __tracked .. camera .. ' ' .. tostring(on) .. ' ')\n"
              "  return shipped(camera, on)\n"
              "end)");
    const std::string name = f.wv->camera_name();
    const osc::u32 tank = order_path_spawn(*f.ctx.sim_lua_state, "uel0201", f.cam.target_x() - 15, f.cam.target_z());
    const osc::u32 next = order_path_spawn(*f.ctx.sim_lua_state, "uel0106", f.cam.target_x() - 15, f.cam.target_z() + 10);
    // As the picture is made: the beat, where units are drawn, the cameras.
    osc::renderer::RenderTransformInterpolator drawn;
    osc::picture::PictureMaker pictures;
    const auto frame = [&](int beats) {
        for (int i = 0; i < beats; ++i) {
            f.sim().tick();
            drawn.take(*pictures.make(f.sim(), 0));
        }
        drawn.begin_frame(1);
        osc::ui::follow_units(f.ctx.ui_registry, *pictures.make(f.sim(), 0), drawn);
        osc::ui::frame_world_views(f.ui(), osc::lua::LuaState::get_blueprint_store(f.ui()), f.ctx.ui_registry, 0.1f);
    };
    const auto off = [&](osc::u32 id) {
        const auto* u = f.unit(id);
        return u ? std::hypot(u->position().x - f.cam.target_x(), u->position().z - f.cam.target_z()) : 1000.0f;
    };
    select_units(f, {tank, next});
    press_key(f, GLFW_KEY_T);
    frame(1);
    const auto start = f.unit(tank)->position();
    const auto off_at_once = off(tank);
    osc::sim::UnitCommand there;
    there.type = osc::sim::CommandType::Move;
    there.target_pos = {start.x + 30, start.y, start.z};
    f.unit(tank)->push_command(there, true);
    frame(40);
    const auto went = f.unit(tank)->position().x - start.x;
    f.g.check(off_at_once < 1 && went > 3 && off(tank) < 1,
              "G8 T: the camera is " + std::to_string(off_at_once) + " from the tank at once, and " +
                  std::to_string(off(tank)) + " when that has gone " + std::to_string(went));
    f.sim_eval("GetEntityById(" + std::to_string(tank) + "):Destroy()");
    frame(2);
    f.g.check(f.cam.followed() == next && off(next) < 1, "G8 when it is gone the next one selected");
    select_units(f, {next});
    press_key(f, GLFW_KEY_T);
    frame(1);
    const osc::u32 let_go = f.cam.followed();
    press_key(f, GLFW_KEY_T);
    frame(1);
    const osc::u32 again = f.cam.followed();
    f.cam.pan(40, 0, 1600);
    frame(1);
    const std::string heard = f.ui_eval("return __tracked");
    const std::string on = name + " true ", no = name + " false ";
    f.g.check(let_go == 0 && again == next && f.cam.followed() == 0 && heard == on + no + on + no,
              "G9 a second T lets go, and so does moving the view; the scripts hear '" + heard + "'");
    f.sim_eval("GetEntityById(" + std::to_string(next) + "):Destroy()");
    f.sim().tick();
    f.cam = before;
}

/// Ctrl-E: the icons in the colours of friend and foe, and back. Vanilla's are in GameColors.lua,
/// for oneself, allies, enemies and neutrals; FAF's scripts choose one for each army, and paint
/// the score panel with the same.
void check_team_colours(Fixture& f) {
    const osc::i32 me = f.sim().focus_army();
    if (!f.g.check(me == 0 && f.sim().army_count() > 1 && look_at_empty_ground(f, 25), "G10 two armies and empty ground")) return;
    const osc::f32 x = f.cam.target_x(), z = f.cam.target_z();
    const osc::u32 own = f.put("uel0201", 1, x - 4, z), other = f.put("uel0201", 2, x + 4, z);
    osc::renderer::TextureCache textures;
    osc::renderer::StrategicIconRenderer icons;
    icons.build_catalog(f.ctx.store, f.ui(), &f.ctx.vfs);
    icons.pretend_atlas();
    icons.set_always_icons(true);
    const auto hex = [](osc::u32 rgb) {
        char text[16];
        std::snprintf(text, sizeof(text), "%06x", rgb & 0xFFFFFFu);
        return std::string(text);
    };
    const auto drawn = [&](osc::u32 id) -> std::string {
        icons.set_team_colors(osc::renderer::TeamColors::current(f.ui()));
        icons.update(*osc::picture::picture_of(f.sim(), me), f.sim().terrain(), f.cam, f.cam.view_proj(1600.0f / 900.0f),
                     nullptr, textures, 1600, 900, nullptr, {});
        for (const auto& icon : icons.drawn_icons()) {
            if (icon.entity_id != id) continue;
            osc::u32 rgb = 0;
            for (const osc::f32 channel : icon.color) rgb = rgb << 8 | static_cast<osc::u32>(std::lround(channel * 255));
            return hex(rgb);
        }
        return "none";
    };
    const auto both = [&] { return drawn(own) + " " + drawn(other); };
    const auto scripts_say = [&](const char* relation, int army) {
        const std::string color =
            osc::game_profile() == osc::GameProfile::FafExe
                ? f.ui_ask(script::gate_score_colour, army).text()
                : f.ui_eval(std::string("return import('/lua/GameColors.lua').GameColors.TeamColorMode.") + relation);
        return hex(osc::core::decode_color(color).value_or(0));
    };
    const std::string before = both();
    press_key(f, GLFW_KEY_E, GLFW_MOD_CONTROL);
    const std::string on = both();
    const std::string want = scripts_say("Self", 1) + " " +
        scripts_say(f.sim().is_ally(me, 1) ? "Ally" : f.sim().is_enemy(me, 1) ? "Enemy" : "Neutral", 2);
    press_key(f, GLFW_KEY_E, GLFW_MOD_CONTROL);
    const std::string back = both();
    f.g.check(before != on && on == want && back == before,
              "G10 Ctrl-E: the icons of an own unit and another's go from " + before + " to " + on + " (the scripts say " +
                  want + "), and back to " + back);
    for (const osc::u32 id : {own, other})
        f.sim_eval("GetEntityById(" + std::to_string(id) + "):Destroy()");
    f.sim().tick();
}

/// The name of a unit is under its bar, as long as the game's switch for it is on, which FAF has
/// among its options.
void check_unit_names(Fixture& f) {
    if (!f.g.check(look_at_empty_ground(f, 25), "G11 empty ground")) return;
    const osc::f32 x = f.cam.target_x(), z = f.cam.target_z();
    const osc::u32 own = f.put("uel0201", 1, x - 4, z), other = f.put("uel0201", 2, x + 4, z);
    osc::renderer::TextureCache textures;
    osc::renderer::OverlayRenderer bars;
    bars.build_life_bar_catalog(f.ctx.store, f.sim_lua());
    const auto name = [&](osc::u32 id) -> std::string {
        bars.update(*osc::picture::picture_of(f.sim(), 0), f.cam, f.cam.view_proj(1600.0f / 900.0f), textures, 1600, 900, 0,
                    nullptr, nullptr, {}, osc::renderer::PresentationSwitches::current(), 1, /*under_mouse=*/other);
        for (const auto& bar : bars.life_bar_probes())
            if (bar.entity_id == id) return bar.name.empty() ? "no name" : bar.name;
        return "no bar";
    };
    const auto both = [&] { return name(own) + ", " + name(other); };
    const auto show = [&](const char* on) {
        f.ui_eval(osc::game_profile() == osc::GameProfile::FafExe
                      ? std::string("local key = 'gui_render_custom_names' "
                                    "import('/lua/options/optionslogic.lua').FindOptionItem(key).set(key, ") + on + ", false)"
                      : std::string("ConExecute('ui_RenderCustomNames ") + on + "')");
    };
    show("1");
    const std::string nameless = both();
    f.unit(own)->set_custom_name("Ann");
    f.unit(other)->set_custom_name("Bob");
    const std::string named = both();
    show("0");
    const std::string hidden = both();
    show("1");
    f.g.check(nameless == "no name, no name" && named == "Ann, Bob" && hidden == nameless,
              "G11 under the bars of an own unit and the one the mouse is on: " + named + ", and with the option off: " + hidden);
    for (const osc::u32 id : {own, other})
        f.sim_eval("GetEntityById(" + std::to_string(id) + "):Destroy()");
    f.sim().tick();
}

/// B: the mark on the ground where a click gave an order: the one the shipped commandmeshes.lua
/// names for it, and the flag and cross where it names none.
void check_order_marks(Fixture& f) {
    if (!f.g.check(look_at_empty_ground(f, 25), "B1 empty ground to click on")) return;
    const double mx = 800, my = 450;
    osc::f32 wx = 0, wy = 0, wz = 0;
    f.wv->get_mouse_world_pos(static_cast<osc::f32>(mx), static_cast<osc::f32>(my), wx, wy, wz);
    const osc::u32 tank = f.spawn("uel0201");
    auto& marks = f.ctx.ui_registry.command_marks();
    const struct { const char* order; int key, button, mods; } clicks[] = {
        {"Move", 0, 1, 0}, {"AggressiveMove", 0, 1, GLFW_MOD_ALT}, {"Patrol", GLFW_KEY_P, 0, 0}};
    for (const auto& click : clicks) {
        select_units(f, {tank});
        marks.clear();
        if (click.key) press_key(f, click.key);
        click_at(f, mx, my, click.button, click.mods);
        drain(f);
        osc::ui::end_command_mode(f.ui(), true);
        const std::string want = f.ui_ask(script::gate_order_mark, click.order).text();
        std::string got;
        bool there = !marks.empty();
        for (const auto& mark : marks) {
            // A patrol is two orders, and the first is for where the unit stands.
            if (click.key == GLFW_KEY_P && &mark != &marks.back()) continue;
            got += (got.empty() ? "" : " ") + mark.mesh.mesh_name;
            there &= std::abs(mark.mesh.position[0] - wx) < 1 && std::abs(mark.mesh.position[2] - wz) < 1 &&
                     mark.mesh.lifetime == mark.seconds * 10;
        }
        f.g.check(there && got == want, std::string("B2 ") + click.order + " leaves its mark where it was clicked: '" + got + "'");
    }
    const auto left = [&](osc::f32 seconds) {
        f.ctx.ui_registry.age_command_marks(seconds);
        return marks.size();
    };
    const size_t soon = left(0.6f), late = left(0.2f);
    f.g.check(soon > 0 && late == 0, "B3 which is gone after its time: " + std::to_string(soon) + ", then " + std::to_string(late));
}

/// Alt and the arrows: the next layout of the panels, the next side's skin.
void check_panel_keys(Fixture& f) {
    f.ui_eval("local u = import('/lua/ui/uiutil.lua')\n"
              "local shipped = u.SetCurrentSkin\n"
              "rawset(_G, '__skins', '')\n"
              "rawset(u, 'SetCurrentSkin', function(skin, more)\n"
              "  rawset(_G, '__skins', __skins .. skin .. ' ')\n"
              "  return shipped(skin, more)\n"
              "end)");
    const auto layout = [&] { return f.ui_eval("return import('/lua/ui/uiutil.lua').currentLayout"); };
    const std::string from = layout();
    press_key(f, GLFW_KEY_UP, GLFW_MOD_ALT);
    const std::string up = layout();
    press_key(f, GLFW_KEY_DOWN, GLFW_MOD_ALT);
    const std::string down = layout();
    f.g.check(!from.empty() && up != from && down == from, "G5 Alt-Up, Alt-Down: layouts " + from + ", " + up + ", " + down);
    for (const int key : {GLFW_KEY_RIGHT, GLFW_KEY_RIGHT, GLFW_KEY_LEFT}) press_key(f, key, GLFW_MOD_ALT);
    std::istringstream skins(f.ui_eval("return __skins"));
    std::string a, b, c, more;
    skins >> a >> b >> c >> more;
    f.g.check(!a.empty() && a != b && c == a && more.empty(), "G6 Alt-Right twice, Alt-Left: skins " + a + ", " + b + ", " + c);
    // And no panel raises on the way.
    std::string raised;
    for (const char* command : {"UI_RotateLayout +", "UI_RotateLayout -", "UI_RotateSkin -", "UI_RotateSkin"})
        if (osc::ui::console_execute(f.ui(), command) != osc::ui::ConsoleResult::Ran) raised += std::string(" ") + command;
    f.g.check(raised.empty(), "G7 the scripts do both without a fault:" + (raised.empty() ? " yes" : raised));
}

/// H: every key of the shipped default map, one after another, with the commander, an
/// engineer and a factory selected. What each does the other sections ask; here nothing
/// may be refused, unknown or raise.
void check_default_map(Fixture& f) {
    const std::set<osc::u32> some{f.spawn("uel0001"), f.spawn("uel0105"), f.spawn("ueb0101")};
    const auto keys = lines_of(f.ui_eval(
        "local t = {}\n"
        "for key in import('/lua/keymap/defaultKeyMap.lua').defaultKeyMap do table.insert(t, key) end\n"
        "table.sort(t)\n"
        "return table.concat(t, '\\n')"));
    lua_pushstring(f.ui(), "__osc_keymap_registry");
    lua_rawget(f.ui(), LUA_REGISTRYINDEX);
    const auto* map = static_cast<osc::ui::KeyMapRegistry*>(lua_touserdata(f.ui(), -1));
    lua_pop(f.ui(), 1);
    if (!f.g.check(map && keys.size() > 100, "H3 " + std::to_string(keys.size()) + " keys, and a map")) return;
    int ran = 0;
    std::string not_built, raised;
    for (const auto& key : keys) {
        const auto* bound = map->find(key);
        select_units(f, some);
        const auto result = bound ? osc::ui::console_execute(f.ui(), bound->action_command) : osc::ui::ConsoleResult::Unknown;
        pump_ui_frames_with_controls(f.ctx.ui_lua_state, f.ctx.ui_thread_manager, f.ctx.ui_registry, 2, f.ctx.ui_frame_count);
        if (result == osc::ui::ConsoleResult::Ran) ++ran;
        else if (result == osc::ui::ConsoleResult::LuaError) raised += " " + key;
        else not_built += " " + key;
        osc::ui::end_command_mode(f.ui(), true);
        while (auto* top = f.ctx.ui_registry.input_capture_top()) f.ctx.ui_registry.remove_input_capture(top);
    }
    f.queue.drain();
    f.g.check(raised.empty(), "H3 " + std::to_string(ran) + " of them run; the scripts fail for:" + (raised.empty() ? " none" : raised));
    f.g.check(not_built.empty() || not_built == " Ctrl-F", "H3 and not built are:" + (not_built.empty() ? " none" : not_built));
}

/// J: a factory that is sent to help another works off that one's list, also when the list goes
/// round: an order comes back whole when the last of it is taken, whoever took it (exe
/// 0x006192c0).
void check_factory_help(Fixture& f) {
    if (!f.g.check(look_at_empty_ground(f, 25), "J1 empty ground for two factories")) return;
    const auto before = f.own_units();
    const osc::f32 x = f.cam.target_x(), z = f.cam.target_z();
    osc::u32 halls[2];
    for (int i = 0; i < 2; ++i) {
        halls[i] = order_path_spawn(*f.ctx.sim_lua_state, "ueb0101", x + (i ? 8.0f : -8.0f), z);
        if (!f.g.check(f.unit(halls[i]) != nullptr, "J1 a factory")) return;
        f.sim_eval("GetEntityById(" + std::to_string(halls[i]) + "):SetBuildRate(300)"); // seen for some ticks
    }
    for (int i = 0; i < 10; ++i) f.sim().tick();
    const auto [one, two] = halls;
    select_units(f, {two});
    osc::f32 sx = 0, sy = 0;
    const auto at = f.unit(one)->position();
    f.wv->project(at.x, at.y, at.z, sx, sy);
    click_at(f, sx, sy, 1);
    drain(f);
    const auto helps = [&] {
        const auto& queue = f.unit(two)->command_queue();
        return queue.size() == 1 && queue.front().type == osc::sim::CommandType::Guard && queue.front().target_id == one;
    };
    f.g.check(helps(), "J2 a click sends one factory to help the other");
    select_units(f, {one});
    f.unit(one)->switch_repeat_build_queue(true, f.sim_lua());
    f.ui_eval("IssueBlueprintCommand('UNITCOMMAND_BuildFactory', 'uel0105', 3, false)");
    f.ui_eval("IssueBlueprintCommand('UNITCOMMAND_BuildFactory', 'uel0201', 2, false)");
    drain(f);
    std::map<std::string, int> made[2];
    osc::u32 pad[2] = {0, 0};
    size_t longest = 0;
    bool whole = true, always = true;
    const auto both = [&](int n) { return made[0].size() == 2 && made[1].size() == 2 && made[1]["uel0105"] >= n; };
    for (int i = 0; i < 6000 && !both(4) && f.unit(one) && f.unit(two); ++i) {
        if (i % 10 == 0)
            f.sim_eval("GetArmyBrain(1):GiveResource('MASS', 5000)\nGetArmyBrain(1):GiveResource('ENERGY', 50000)");
        f.sim().tick();
        for (int k = 0; k < 2; ++k)
            if (const osc::u32 now = f.unit(halls[k])->build_target_id(); now != pad[k]) {
                if (const auto* unit = f.unit(now)) ++made[k][unit->unit_id()];
                pad[k] = now;
            }
        std::map<std::string, size_t> left;
        for (const auto& c : f.unit(one)->command_queue()) ++left[c.blueprint_id];
        whole = whole && left["uel0105"] <= 3 && left["uel0201"] <= 2 && left["uel0105"] + left["uel0201"] >= 1;
        longest = std::max(longest, f.unit(one)->command_queue().size());
        always = always && helps();
    }
    const auto count = [&](int k) { return std::to_string(made[k]["uel0105"]) + "+" + std::to_string(made[k]["uel0201"]); };
    f.g.check(both(4), "J3 both build of both kinds, " + count(0) + " and " + count(1));
    f.g.check(whole && longest >= 4, "J3 the list that goes round neither grows nor runs dry, at most " +
                                         std::to_string(longest) + " in it");
    f.g.check(always, "J3 and the order to help stays");

    // The list is changed while a helper works off it: three more of the first kind, and
    // none of the second. It goes round with what is in it now.
    const auto size = [&] {
        std::map<std::string, size_t> n;
        for (const auto& c : f.unit(one)->command_queue()) ++n[c.blueprint_id];
        return n;
    };
    const auto rounds = [&](int ticks) {
        std::map<std::string, size_t> most;
        for (int i = 0; i < ticks; ++i) {
            if (i % 10 == 0)
                f.sim_eval("GetArmyBrain(1):GiveResource('MASS', 5000)\nGetArmyBrain(1):GiveResource('ENERGY', 50000)");
            f.sim().tick();
            for (const auto& [kind, n] : size()) most[kind] = std::max(most[kind], n);
        }
        return most;
    };
    osc::lua::FactoryQueueDisplay display; // main() has one for the panels
    const auto show_queue_in = [&](osc::lua::FactoryQueueDisplay* it) {
        lua_pushstring(f.ui(), "__osc_factory_queue");
        if (it) lua_pushlightuserdata(f.ui(), it);
        else lua_pushnil(f.ui());
        lua_rawset(f.ui(), LUA_REGISTRYINDEX);
    };
    show_queue_in(&display);
    f.unit(two)->clear_commands("orders gate");
    f.unit(one)->clear_commands("orders gate");
    rounds(60);
    f.ui_eval("IssueBlueprintCommand('UNITCOMMAND_BuildFactory', 'uel0105', 1, false)");
    f.ui_eval("IssueBlueprintCommand('UNITCOMMAND_BuildFactory', 'uel0201', 4, false)");
    drain(f);
    select_units(f, {two});
    click_at(f, sx, sy, 1);
    drain(f);
    rounds(150); // some of the four are made
    select_units(f, {one});
    f.ui_eval("SetCurrentFactoryForQueueDisplay(GetSelectedUnits()[1])\n"
              "for i, row in SetCurrentFactoryForQueueDisplay(GetSelectedUnits()[1]) do\n"
              "  if row.id == 'uel0201' then DecreaseBuildCountInQueue(i, 9) break end\n"
              "end");
    drain(f);
    const size_t left = size()["uel0201"];
    const auto most = rounds(600);
    f.g.check(left == 0 && !most.contains("uel0201") && most.contains("uel0105") && most.at("uel0105") == 1,
              "J4 of a list that is changed on the way " + std::to_string(most.contains("uel0105") ? most.at("uel0105") : 0) +
                  "+" + std::to_string(most.contains("uel0201") ? most.at("uel0201") : 0) + " go round, not 1+0");

    // One of the helper's own list is taken back while it is on the pad.
    f.unit(one)->switch_repeat_build_queue(false, f.sim_lua());
    f.unit(one)->clear_commands("orders gate");
    rounds(60);
    f.sim_eval("GetEntityById(" + std::to_string(two) + "):SetBuildRate(1)");
    select_units(f, {two});
    f.ui_eval("IssueBlueprintCommand('UNITCOMMAND_BuildFactory', 'uel0105', 1, false)");
    drain(f);
    for (int i = 0; i < 30; ++i) f.sim().tick();
    const osc::u32 begun = f.unit(two)->build_target_id();
    f.g.check(begun != 0 && f.unit(begun) != nullptr, "J5 the helper builds from its own list");
    f.ui_eval("SetCurrentFactoryForQueueDisplay(GetSelectedUnits()[1])\nDecreaseBuildCountInQueue(1, 1)");
    drain(f);
    for (int i = 0; i < 5; ++i) f.sim().tick();
    f.g.check(f.unit(two)->build_target_id() == 0 && (!f.unit(begun) || f.unit(begun)->destroyed()) && helps(),
              "J5 taken back, it is gone, and the order to help stays");
    show_queue_in(nullptr);

    // S and Shift-S on a helper with one of the other's list on its pad: it stops both,
    // and the other goes on by itself.
    for (const int mods : {0, GLFW_MOD_SHIFT}) {
        for (const osc::u32 id : halls) f.unit(id)->clear_commands("orders gate");
        rounds(60);
        select_units(f, {one});
        f.ui_eval("IssueBlueprintCommand('UNITCOMMAND_BuildFactory', 'uel0105', 12, false)");
        drain(f);
        select_units(f, {two});
        click_at(f, sx, sy, 1);
        drain(f);
        for (int i = 0; i < 100 && f.unit(two)->build_target_id() == 0; ++i) f.sim().tick();
        const osc::u32 on_pad = f.unit(two)->build_target_id();
        const bool took = on_pad != 0 && helps();
        press_key(f, GLFW_KEY_S, mods);
        drain(f);
        for (int i = 0; i < 3; ++i) f.sim().tick();
        const bool gone = !f.unit(on_pad) || f.unit(on_pad)->destroyed();
        const size_t others = f.unit(one)->command_queue().size();
        rounds(100);
        f.g.check(took && gone && f.unit(two)->command_queue().empty() && f.unit(two)->build_target_id() == 0 &&
                      f.unit(one)->command_queue().size() < others,
                  std::string("J6 ") + (mods ? "Shift-S" : "S") + " ends a helper's build and its help, and the other's list goes on: " +
                      std::to_string(others) + ", then " + std::to_string(f.unit(one)->command_queue().size()) + " to build");
    }
    for (const osc::u32 id : f.own_units())
        if (std::find(before.begin(), before.end(), id) == before.end())
            f.sim_eval("GetEntityById(" + std::to_string(id) + "):Destroy()");
    f.sim().tick();
}

/// S: the lines of the orders are there while Shift is held, and the shipped commandgraph.lua
/// hears of it (exe 0x008748e0, 0x0082a323).
void check_order_lines(Fixture& f) {
    f.ui_eval("local cg = import('/lua/ui/game/commandgraph.lua')\n"
              "local shipped = cg.OnCommandGraphShow\n"
              "rawset(_G, '__graph_heard', '')\n"
              "cg.OnCommandGraphShow = function(show)\n"
              "  rawset(_G, '__graph_heard', __graph_heard .. tostring(show) .. ' ')\n"
              "  return shipped(show)\n"
              "end");
    osc::ui::UIDispatch d;
    d.set_frame_context(1600, 900, &f.cam);
    std::string shown;
    const auto key = [&](int code, int action) {
        d.on_key(code, action, 0);
        d.dispatch_events(f.ui(), f.ctx.ui_registry);
        shown += d.command_graph_shown() ? "1" : "0";
    };
    key(GLFW_KEY_LEFT_SHIFT, 1);
    key(GLFW_KEY_RIGHT_SHIFT, 1);
    key(GLFW_KEY_LEFT_SHIFT, 0);
    key(GLFW_KEY_RIGHT_SHIFT, 0);
    key(GLFW_KEY_RIGHT_SHIFT, 1);
    d.on_focus(false);
    d.dispatch_events(f.ui(), f.ctx.ui_registry);
    shown += d.command_graph_shown() ? "1" : "0";
    const std::string heard = f.ui_eval("return __graph_heard");
    f.g.check(shown == "111010" && heard == "true false true false ",
              "S1 shown while a Shift is held, and not after the window loses the keys: " + shown + ", heard " + heard);
}

/// The mouse with Shift held, so that the marks of the orders are there to be taken.
struct MarkMouse {
    Fixture& f;
    osc::ui::UIDispatch d;

    explicit MarkMouse(Fixture& fixture, bool shift = true) : f(fixture) {
        d.set_frame_context(1600, 900, &f.cam);
        if (shift) d.on_key(GLFW_KEY_LEFT_SHIFT, 1, 0);
        step();
    }
    ~MarkMouse() {
        d.on_key(GLFW_KEY_LEFT_SHIFT, 0, 0);
        step();
    }
    void step() { d.dispatch_events(f.ui(), f.ctx.ui_registry); }
    void go(const osc::Vector3& at) {
        osc::f32 x = 0, y = 0;
        f.wv->project(at.x, at.y, at.z, x, y);
        d.on_cursor_pos(x, y);
        step();
        if (d.hover_control() != f.wv)
            f.g.check(false, "W a panel is over the place: " + std::to_string(x) + ", " + std::to_string(y));
    }
    void button(int which, int down, int mods = GLFW_MOD_SHIFT) {
        d.on_mouse_button(which, down, mods);
        step();
    }
    osc::u64 lit() const { return f.ctx.ui_registry.world_cursor().order; }
    void drag(const osc::Vector3& from, const osc::Vector3& to) {
        go(from);
        button(0, 1);
        go(to);
        button(0, 0);
        drain(f);
    }
};

/// W: the mark of an order is dragged, and the order goes there: the same order, for all who
/// have it (exe 0x00829b80, 0x00750b00).
void check_mark_drags(Fixture& f) {
    using osc::sim::CommandType;
    using osc::Vector3;
    if (!f.g.check(look_at_empty_ground(f, 34), "W1 empty ground for all of it")) return;
    f.cam.set_distance(110.0f); // so that none of it is under a panel
    const auto before = f.own_units();
    const osc::f32 cx = f.cam.target_x(), cz = f.cam.target_z();
    const auto ground = [&](osc::f32 dx, osc::f32 dz) {
        return Vector3{cx + dx, f.sim().surface_height(cx + dx, cz + dz), cz + dz};
    };
    const auto away = [](const Vector3& a, const Vector3& b) { return std::hypot(a.x - b.x, a.z - b.z); };
    const auto put = [&](const char* bp, osc::f32 dx, osc::f32 dz) {
        return order_path_spawn(*f.ctx.sim_lua_state, bp, cx + dx, cz + dz);
    };
    const auto place = [](const Vector3& at) {
        char s[48];
        std::snprintf(s, sizeof(s), "(%.1f, %.1f)", at.x, at.z);
        return std::string(s);
    };
    const auto give = [&](std::vector<osc::u32> ids, CommandType type, const Vector3& at, bool clear,
                          osc::u32 target = 0, const char* bp = "") {
        osc::sim::UnitCommand order;
        order.type = type;
        order.target_pos = at;
        order.target_id = target;
        order.blueprint_id = bp;
        order.command_id = f.sim().next_command_id();
        f.sim().route_command(ids, order, clear);
    };
    /// What makes an order the one it is, for each of a queue.
    const auto names = [](const auto& queue) {
        std::string s;
        for (const auto& c : queue)
            s += std::to_string(c.made) + "/" + std::to_string(c.command_id) + "/" + std::to_string(c.queue_serial) + " ";
        return s;
    };
    const auto queue_of = [&](osc::u32 id) -> const auto& { return f.unit(id)->command_queue(); };

    // -- A path of three points, for three tanks in formation, by the player's own clicks --
    const std::vector<osc::u32> tanks{put("uel0201", 6, 13), put("uel0201", 9, 13), put("uel0201", 12, 13)};
    for (const osc::u32 id : tanks)
        if (!f.g.check(f.unit(id) != nullptr, "W2 a tank")) return;
    std::array<Vector3, 3> path{ground(8, 2), ground(-6, -8), ground(-14, 4)};
    const auto send = [&] {
        select_units(f, {tanks.begin(), tanks.end()});
        for (size_t i = 0; i < path.size(); ++i) {
            osc::f32 x = 0, y = 0;
            f.wv->project(path[i].x, path[i].y, path[i].z, x, y);
            click_at(f, x, y, 1, i ? GLFW_MOD_SHIFT : 0);
            MarkMouse(f, false).go(path[i]);
        }
        drain(f);
    };
    send();
    const auto goes = [&](const std::array<Vector3, 3>& there) {
        for (const osc::u32 id : tanks) {
            const auto& q = queue_of(id);
            if (q.size() != there.size()) return false;
            for (size_t i = 0; i < q.size(); ++i)
                if (away(q[i].target_pos, there[i]) > 0.5f || q[i].made != queue_of(tanks[0])[i].made) return false;
        }
        return true;
    };
    const auto said = [&](osc::u32 id) {
        std::string s;
        for (const auto& c : queue_of(id)) s += " " + osc::ui::command_type_name(c.type) + place(c.target_pos);
        return s;
    };
    if (!f.g.check(goes(path) && queue_of(tanks[0])[1].formation,
                   "W2 three orders to three tanks, side by side:" + said(tanks[0]) + " for " + place(path[0]) +
                       place(path[1]) + place(path[2])))
        return;

    lua_rawgeti(f.ui(), LUA_REGISTRYINDEX, f.wv->lua_table_ref());
    lua_pushstring(f.ui(), "__marks_view");
    lua_insert(f.ui(), -2);
    lua_rawset(f.ui(), LUA_GLOBALSINDEX);
    const auto script_says = [&] {
        return f.ui_eval(
            "local UIUtil = import('/lua/ui/uiutil.lua')\n"
            "__marks_view:OnUpdateCursor()\n"
            "local hover = {UIUtil.GetCursor('HOVERCOMMAND')}\n"
            "local cursor = __marks_view.Cursor\n"
            "local said = tostring(__marks_view:HasHighlightCommand()) .. ' ' ..\n"
            "             tostring(cursor and cursor[1] == hover[1] or false)\n"
            "local order = GetHighlightCommand()\n"
            "return said .. (order and ' ' .. order.commandType .. ' ' .. order.commandId or '')");
    };
    {
        MarkMouse plain(f, false);
        plain.go(path[1]);
        f.g.check(plain.lit() == 0 && script_says() == "false false", "W3 without Shift no mark is lit: " + script_says());
        MarkMouse mouse(f);
        mouse.go(path[1]);
        const auto& order = queue_of(tanks[0])[1];
        const std::string want = "true true 2 " + std::to_string(order.made);
        f.g.check(mouse.lit() == order.made && script_says() == want,
                  "W3 with it the scripts know the order under the mouse, and the pointer changes: " + script_says());
        mouse.go(ground(2, -14));
        f.g.check(mouse.lit() == 0 && script_says() == "false false", "W3 and not beside the mark: " + script_says());
    }

    const auto same = [&](const std::vector<std::string>& were) {
        for (size_t i = 0; i < tanks.size(); ++i)
            if (names(queue_of(tanks[i])) != were[i]) return false;
        return true;
    };
    const auto all_names = [&] {
        std::vector<std::string> out;
        for (const osc::u32 id : tanks) out.push_back(names(queue_of(id)));
        return out;
    };
    auto were = all_names();
    {
        // Taken at the press, and with the mouse until the button comes up.
        MarkMouse mouse(f);
        mouse.go(path[1]);
        mouse.button(0, 1);
        const bool taken = mouse.d.mark_drag().order == queue_of(tanks[0])[1].made;
        const Vector3 to = ground(2, -12);
        mouse.go(to);
        const auto* graph = mouse.d.order_graph();
        const bool follows = graph && std::any_of(graph->nodes.begin(), graph->nodes.end(), [&](const auto& n) {
            return n.order == mouse.d.mark_drag().order && std::hypot(n.place[0] - to.x, n.place[2] - to.z) < 0.5f;
        });
        const bool waits = goes(path);
        mouse.button(0, 0);
        drain(f);
        path[1] = to;
        f.g.check(taken && follows && waits, "W4 the mark is taken at once and follows the mouse, and the order waits for the release");
        f.g.check(goes(path) && same(were), "W4 and then all three go to " + place(queue_of(tanks[0])[1].target_pos) +
                                                ", not " + place(to) + ", by the orders they had");
    }
    {
        for (const bool escape : {true, false}) {
            MarkMouse mouse(f);
            mouse.go(path[2]);
            mouse.button(0, 1);
            mouse.go(ground(-4, 8));
            const bool dragged = mouse.d.mark_drag().moved;
            if (escape) {
                mouse.d.on_key(GLFW_KEY_ESCAPE, 1, 0);
                mouse.d.on_key(GLFW_KEY_ESCAPE, 0, 0);
                mouse.step();
            } else {
                mouse.button(1, 1);
                mouse.button(1, 0);
            }
            const bool back = mouse.d.mark_drag().order == 0;
            mouse.button(0, 0);
            drain(f);
            f.g.check(dragged && back && goes(path) && same(were),
                      std::string("W5 ") + (escape ? "Escape" : "the right button") + " puts it back, and nothing is changed");
        }
    }
    {
        // The one that is being carried out. Everybody keeps his place beside the others.
        for (int i = 0; i < 6; ++i) f.sim().tick();
        const auto slots = [&] {
            std::vector<Vector3> out;
            for (const auto& at : queue_of(tanks[0])[0].formation->locations())
                out.push_back({at.authored_position.x - queue_of(tanks[0])[0].target_pos.x, 0,
                               at.authored_position.z - queue_of(tanks[0])[0].target_pos.z});
            return out;
        };
        const auto beside = slots();
        const Vector3 old = path[0];
        path[0] = ground(14, -6);
        MarkMouse(f).drag(old, path[0]);
        const auto now = slots();
        bool kept = beside.size() == tanks.size() && now.size() == beside.size();
        for (size_t i = 0; kept && i < now.size(); ++i) kept = away(now[i], beside[i]) < 0.01f;
        f.sim().tick();
        Vector3 middle{};
        for (const osc::u32 id : tanks) {
            const auto& goal = f.unit(id)->navigator().goal();
            middle.x += goal.x / static_cast<osc::f32>(tanks.size());
            middle.z += goal.z / static_cast<osc::f32>(tanks.size());
        }
        f.g.check(goes(path) && same(were) && kept && away(middle, path[0]) < 3,
                  "W6 the order they carry out: they turn to " + place(middle) + ", for " + place(path[0]) +
                      " and not " + place(old) + ", each to his place");
        std::array<osc::f32, 3> nearest{999, 999, 999};
        osc::f32 stray = 999;
        for (int t = 0; t < 1200 && !queue_of(tanks[0]).empty(); ++t) {
            f.sim().tick();
            const auto& at = f.unit(tanks[0])->position();
            for (size_t i = 0; i < path.size(); ++i) nearest[i] = std::min(nearest[i], away(at, path[i]));
            stray = std::min(stray, away(at, old));
        }
        f.g.check(queue_of(tanks[0]).empty() && nearest[0] < 5 && nearest[1] < 5 && nearest[2] < 5,
                  "W6 one of them came by all three: " + std::to_string(nearest[0]) + ", " + std::to_string(nearest[1]) +
                      ", " + std::to_string(nearest[2]) + " ogrids");
    }

    // -- Taken out --
    const auto take_out = [&](const Vector3& at) {
        MarkMouse mouse(f);
        mouse.go(at);
        mouse.button(1, 1, GLFW_MOD_SHIFT | GLFW_MOD_CONTROL);
        mouse.button(1, 0, GLFW_MOD_SHIFT | GLFW_MOD_CONTROL);
        drain(f);
    };
    {
        send();
        const osc::u64 first = queue_of(tanks[0])[0].made, last = queue_of(tanks[0])[2].made;
        take_out(path[1]);
        bool out = true;
        for (const osc::u32 id : tanks) {
            const auto& q = queue_of(id);
            out = out && q.size() == 2 && q[0].made == first && q[1].made == last;
        }
        f.g.check(out, "W7 Ctrl, Shift and the right button take one out for all three, and give none: " +
                           std::to_string(queue_of(tanks[0]).size()) + " left");
        for (int i = 0; i < 4; ++i) f.sim().tick();
        take_out(path[0]);
        f.sim().tick();
        f.g.check(queue_of(tanks[0]).size() == 1 && away(f.unit(tanks[0])->navigator().goal(), path[2]) < 6,
                  "W7 also the one they carry out: they go on to the next");
        for (const osc::u32 id : tanks) f.unit(id)->clear_commands("orders gate");
    }

    // -- The points of a patrol go round --
    {
        const osc::u32 id = tanks[0];
        std::array<Vector3, 3> round{ground(10, 10), ground(-10, 10), ground(0, -2)};
        for (size_t i = 0; i < round.size(); ++i) give({id}, CommandType::Patrol, round[i], i == 0);
        for (int i = 0; i < 3; ++i) f.sim().tick();
        const Vector3 old = round[1];
        const auto mades = [&] {
            std::set<osc::u64> out;
            for (const auto& c : queue_of(id)) out.insert(c.made);
            return out;
        };
        const auto had = mades();
        round[1] = ground(-12, -12);
        MarkMouse(f).drag(old, round[1]);
        std::array<int, 3> times{};
        int strays = 0;
        Vector3 goal{};
        bool whole = true;
        for (int t = 0; t < 1500 && times[1] < 3; ++t) {
            f.sim().tick();
            const Vector3 to = f.unit(id)->navigator().goal();
            whole = whole && queue_of(id).size() == 3;
            if (away(to, goal) < 0.01f) continue;
            goal = to;
            for (size_t i = 0; i < round.size(); ++i) times[i] += away(to, round[i]) < 3;
            strays += away(to, old) < 3;
        }
        f.g.check(times[0] >= 2 && times[1] >= 3 && times[2] >= 2 && strays == 0 && whole && mades() == had,
                  "W8 a patrol goes round by its new point: " + std::to_string(times[0]) + ", " + std::to_string(times[1]) +
                      ", " + std::to_string(times[2]) + " times to each, " + std::to_string(strays) + " to where it was");
        // Now that the points are in another order in the queue.
        const Vector3 again = round[2];
        round[2] = ground(12, -4);
        {
            MarkMouse mouse(f); // Shift was only needed to take it
            mouse.go(again);
            mouse.button(0, 1);
            mouse.go(round[2]);
            mouse.d.on_key(GLFW_KEY_LEFT_SHIFT, 0, 0);
            mouse.step();
            mouse.button(0, 0, 0);
            drain(f);
        }
        const bool there = std::any_of(queue_of(id).begin(), queue_of(id).end(), [&](const auto& c) { return away(c.target_pos, round[2]) < 0.5f; });
        f.g.check(there && queue_of(id).size() == 3 && mades() == had, "W8 and any of them can be moved on its way round");
        f.unit(id)->clear_commands("orders gate");
    }

    // -- Where a factory sends what it builds --
    const osc::u32 hall = put("ueb0101", 16, 14);
    auto* factory = f.unit(hall);
    if (!f.g.check(factory != nullptr, "W9 a factory")) return;
    const auto rally_of = [&](osc::u32 id) { // as the scripts know it
        const Answer at = f.sim_ask(script::gate_rally_point, id);
        return Vector3{static_cast<osc::f32>(at.number(0, 0)), 0, static_cast<osc::f32>(at.number(1, 0))};
    };
    {
        // The point it is built with: an order of its own for each of two that are there at
        // once (exe 0x005a5c63), and as good as one that the player gave.
        const osc::u32 other = put("ueb0101", 16, -12);
        if (!f.g.check(f.unit(other) != nullptr, "W17 a second factory")) return;
        const auto& told = factory->factory_orders();
        const auto& others = f.unit(other)->factory_orders();
        if (!f.g.check(told.size() == 1 && others.size() == 1, "W17 each is built with a point")) return;
        f.g.check(told[0].made != 0 && others[0].made != 0 && told[0].made != others[0].made,
                  "W17 with a number of its own: " + names(told) + "and " + names(others));
        const std::string was = names(told), theirs = names(others);
        const Vector3 first = told[0].target_pos, next = others[0].target_pos;
        select_units(f, {hall});
        Vector3 to = ground(0, 14);
        MarkMouse(f).drag(first, to);
        f.g.check(told.size() == 1 && names(told) == was && away(told[0].target_pos, to) < 0.5f && away(rally_of(hall), to) < 0.5f,
                  "W17 the first point of a factory is dragged from " + place(first) + " to " + place(rally_of(hall)));
        f.g.check(others.size() == 1 && names(others) == theirs && away(others[0].target_pos, next) < 0.01f,
                  "W17 and that of the other one stays where it is");

        select_units(f, {other});
        to = ground(-4, -14);
        MarkMouse(f).drag(next, to);
        const auto there = f.own_units();
        f.sim_ask(script::gate_quick_builder, other, 3000, "ueb0201");
        osc::u32 better = 0;
        for (int t = 0; t < 600 && (f.unit(other) || better == 0); ++t) {
            if (t % 5 == 0) f.sim_eval("GetArmyBrain(1):GiveResource('MASS', 5000)\nGetArmyBrain(1):GiveResource('ENERGY', 50000)");
            f.sim().tick();
            for (const osc::u32 id : f.own_units())
                if (std::find(there.begin(), there.end(), id) == there.end() && f.unit(id)->blueprint_id() == "ueb0201") better = id;
        }
        if (f.g.check(f.unit(better) && !f.unit(other), "W17 it is upgraded")) {
            const auto& now = f.unit(better)->factory_orders();
            f.g.check(now.size() == 1 && names(now) == theirs && away(rally_of(better), to) < 0.5f,
                      "W17 the new one has its point, by the same order: " + names(now) + "at " + place(rally_of(better)));
            select_units(f, {better});
            const Vector3 last = ground(-8, -8);
            MarkMouse(f).drag(to, last);
            f.g.check(now.size() == 1 && away(rally_of(better), last) < 0.5f && away(rally_of(hall), ground(0, 14)) < 0.5f,
                      "W17 which is dragged to " + place(rally_of(better)));
            take_out(last);
            f.g.check(now.empty() && told.size() == 1, "W17 and taken out");
        }
        for (const osc::u32 id : {other, better})
            if (f.unit(id)) f.sim_eval("GetEntityById(" + std::to_string(id) + "):Destroy()");
        f.sim().tick();
    }
    {
        select_units(f, {hall});
        Vector3 rally = ground(-2, 14);
        osc::f32 x = 0, y = 0;
        f.wv->project(rally.x, rally.y, rally.z, x, y);
        click_at(f, x, y, 1);
        drain(f);
        const auto& told = factory->factory_orders();
        if (!f.g.check(told.size() == 1 && away(told[0].target_pos, rally) < 0.5f, "W9 it has a rally point")) return;
        const std::string was = names(told);
        {
            MarkMouse plain(f, false);
            plain.drag(rally, ground(-10, 12));
            f.g.check(told.size() == 1 && away(told[0].target_pos, rally) < 0.5f, "W9 which stays without Shift, also of a selected factory");
            select_units(f, {hall});
        }
        Vector3 to = ground(-12, 12);
        MarkMouse(f).drag(rally, to);
        const auto script = [&] { return rally_of(hall); };
        f.g.check(told.size() == 1 && names(told) == was && away(told[0].target_pos, to) < 0.5f && away(script(), to) < 0.5f,
                  "W9 dragged, it is at " + place(script()) + " for the scripts too, by the order it was");
        // What it has built is on its way by the same order.
        f.sim_ask(script::gate_quick_builder, hall, 300, false, "uel0201");
        const auto units = f.own_units();
        osc::u32 product = 0;
        for (int t = 0; t < 600 && product == 0; ++t) {
            if (t % 10 == 0) f.sim_eval("GetArmyBrain(1):GiveResource('MASS', 5000)\nGetArmyBrain(1):GiveResource('ENERGY', 50000)");
            f.sim().tick();
            for (const osc::u32 id : f.own_units())
                if (std::find(units.begin(), units.end(), id) == units.end() && f.unit(id)->order_of_number(told[0].made)) product = id;
        }
        if (f.g.check(product != 0, "W9 a tank comes out of it")) {
            rally = to;
            to = ground(-14, -10);
            MarkMouse(f).drag(rally, to);
            const auto* theirs = f.unit(product)->order_of_number(told[0].made);
            f.g.check(theirs && away(theirs->target_pos, to) < 0.5f && away(told[0].target_pos, to) < 0.5f,
                      "W9 and goes where the point is dragged while it is on its way");
        }
        take_out(to);
        f.g.check(factory->factory_orders().empty(), "W9 taken out, the factory has none");
    }

    // -- A building --
    const osc::u32 engineer = put("uel0105", 0, 0);
    if (!f.g.check(f.unit(engineer) != nullptr, "W10 an engineer")) return;
    const char* const kGenerator = "ueb1101";
    const auto foot = osc::ui::build_footprint(f.ui(), kGenerator);
    // The middles of cells: between two of them the original rounds to the even one.
    const auto site = [&](osc::f32 dx, osc::f32 dz) {
        osc::f32 x = std::floor(cx) + dx + 0.5f, z = std::floor(cz) + dz + 0.5f;
        osc::ui::snap_build_site(foot.x, foot.z, x, z);
        return Vector3{x, f.sim().surface_height(x, z), z};
    };
    {
        give({engineer}, CommandType::Move, ground(-16, -14), true);
        Vector3 at = site(-8, 4);
        give({engineer}, CommandType::BuildMobile, at, false, 0, kGenerator);
        const std::string was = names(queue_of(engineer));
        const auto is_at = [&](const Vector3& there) {
            const auto& q = queue_of(engineer);
            return q.size() == 2 && names(q) == was && q[1].target_pos.x == there.x && q[1].target_pos.z == there.z;
        };
        if (!f.g.check(is_at(at), "W10 it is to go somewhere and to build then")) return;
        // Off the grid, and on a part of the ground that it is ordered on now.
        const Vector3 near = site(-7, 4);
        MarkMouse(f).drag(at, {near.x + 0.3f, near.y, near.z - 0.2f});
        f.g.check(is_at(near) && away(near, at) == 1, "W10 the building is ordered one ogrid on, on the grid: " + place(queue_of(engineer)[1].target_pos));
        at = near;
        {
            MarkMouse mouse(f);
            mouse.go(at);
            mouse.button(0, 1);
            mouse.go(ground(2, 6));
            const bool open = mouse.d.mark_drag().allowed;
            mouse.go(factory->position());
            const bool shut = !mouse.d.mark_drag().allowed;
            mouse.button(0, 0);
            drain(f);
            f.g.check(open && shut && is_at(at), "W10 green on open ground, red on the factory, and dropped there it stays where it was");
        }
        f.unit(engineer)->clear_commands("orders gate");
    }
    {
        // While it is at work on it. What it has begun is left, and nobody hears that it has failed.
        const std::string it = "GetEntityById(" + std::to_string(engineer) + ")";
        f.sim_ask(script::gate_watch_builds, engineer);
        const auto stands = f.unit(engineer)->position();
        osc::f32 ox = stands.x + 5, oz = stands.z;
        osc::ui::snap_build_site(foot.x, foot.z, ox, oz);
        const Vector3 at{ox, f.sim().surface_height(ox, oz), oz};
        give({engineer}, CommandType::BuildMobile, at, true, 0, kGenerator);
        const std::string was = names(queue_of(engineer));
        const auto fed = [&](int ticks, auto&& until) {
            for (int t = 0; t < ticks && !until(); ++t) {
                if (t % 10 == 0) f.sim_eval("GetArmyBrain(1):GiveResource('MASS', 500)\nGetArmyBrain(1):GiveResource('ENERGY', 2000)");
                f.sim().tick();
            }
            return until();
        };
        const bool begun = fed(300, [&] { return f.unit(engineer)->is_building(); });
        const osc::u32 half = f.unit(engineer)->build_target_id();
        fed(10, [] { return false; });
        if (f.g.check(begun && f.unit(half), "W11 the engineer has begun")) {
            osc::f32 nx = at.x, nz = at.z + 8;
            osc::ui::snap_build_site(foot.x, foot.z, nx, nz);
            const Vector3 to{nx, f.sim().surface_height(nx, nz), nz};
            MarkMouse(f).drag(at, to);
            f.sim().tick();
            const std::string heard = f.sim_eval("return __marks_heard");
            f.g.check(heard == "OnStartBuild OnStopBuild " && names(queue_of(engineer)) == was && !f.unit(engineer)->is_building(),
                      "W11 dragged away it stops, and has not failed: " + heard);
            const bool there = fed(400, [&] { return f.unit(engineer)->is_building(); });
            const auto* other = f.unit(f.unit(engineer)->build_target_id());
            f.g.check(there && other && away(other->position(), to) < 0.6f && f.unit(half) && names(queue_of(engineer)) == was,
                      "W11 it builds at the new place, and what it began still stands at the old one");
        }
        f.unit(engineer)->clear_commands("orders gate");
        f.sim_eval(it + ":SetBuildRate(10)");
        for (int i = 0; i < 3; ++i) f.sim().tick();
    }

    // -- An order about a unit goes to another, one about a tree or a rock nowhere --
    {
        const osc::u32 guard = put("uel0201", 5, -13), ward = put("uel0105", -14, -4), other = put("uel0105", 4, -16);
        if (!f.g.check(f.unit(guard) && f.unit(ward) && f.unit(other), "W12 one to guard, and two to be guarded")) return;
        give({guard}, CommandType::Guard, f.unit(ward)->position(), true, ward);
        f.sim().tick();
        const std::string was = names(queue_of(guard));
        // Nearer to itself than to anybody: that does not count.
        const auto me = f.unit(guard)->position(), them = f.unit(other)->position();
        const Vector3 to{me.x * 0.7f + them.x * 0.3f, me.y, me.z * 0.7f + them.z * 0.3f};
        MarkMouse(f).drag(f.unit(ward)->position(), to);
        const auto& q = queue_of(guard);
        f.g.check(q.size() == 1 && q[0].target_id == other && names(q) == was,
                  "W12 the guard is for the nearest other unit, #" + std::to_string(q.empty() ? 0 : q[0].target_id) +
                      " of #" + std::to_string(other) + ", and not for itself, #" + std::to_string(guard));
    }
    const osc::sim::Entity* tree = nullptr;
    for (const osc::u32 id : f.sim().entity_registry().ordered_ids()) {
        const auto* e = f.sim().entity_registry().find(id);
        if (!e || e->destroyed() || !e->is_prop() || !e->reclaimable() || !e->has_category("RECLAIMABLE")) continue;
        if (!tree || away(e->position(), ground(0, 0)) < away(tree->position(), ground(0, 0))) tree = e;
    }
    if (f.g.check(tree != nullptr, "W13 the map has a tree or a rock")) {
        const osc::u32 id = tree->entity_id();
        const Vector3 at = tree->position();
        f.cam.set_target(at.x, at.z);
        give({engineer}, CommandType::Reclaim, at, true, id);
        const std::string was = names(queue_of(engineer));
        MarkMouse mouse(f);
        mouse.go(at);
        mouse.button(0, 1);
        const bool taken = mouse.d.mark_drag().order != 0;
        mouse.go({at.x + 8, at.y, at.z});
        mouse.button(0, 0);
        drain(f);
        const auto& q = queue_of(engineer);
        f.g.check(taken && q.size() == 1 && q[0].target_id == id && away(q[0].target_pos, at) < 0.01f && names(q) == was,
                  "W13 an order about one of them stays what it is");
        f.unit(engineer)->clear_commands("orders gate");
        f.cam.set_target(cx, cz);
    }

    // -- Who is at it hears of the new target, but for those who have their own copy --
    {
        const osc::u32 tower = put("ueb2101", -14, -12);
        const Vector3 old = ground(-10, 4), to = ground(4, -10);
        give({tower}, CommandType::Attack, old, true);
        const auto aims_at = [&](const Vector3& at) {
            const auto* gun = f.unit(tower)->get_weapon(0);
            return gun && gun->target_ground && away(gun->target_ground_position, at) < 0.5f;
        };
        const auto within = [&](int ticks, auto&& so) {
            for (int t = 0; t < ticks && !so(); ++t) f.sim().tick();
            return so();
        };
        const bool first = within(60, [&] { return aims_at(old); });
        MarkMouse(f).drag(old, to);
        f.g.check(first && within(60, [&] { return aims_at(to); }), "W14 a gun that shoots at a place shoots at the new one");

        // CUnitFireAtTask does not listen (exe 0x00611e60 reads its own target).
        const osc::u32 silo = put("ueb2108", -16, 10);
        const Vector3 there = ground(14, 8), later = ground(14, -10);
        give({silo}, CommandType::Tactical, there, true);
        const bool waits = within(60, [&] { return f.unit(silo)->task().work == osc::sim::Unit::Work::Launch; });
        MarkMouse(f).drag(there, later);
        const auto& q = queue_of(silo);
        const bool ordered = q.size() == 1 && away(q[0].target_pos, later) < 0.5f;
        f.sim_eval("GetEntityById(" + std::to_string(silo) + "):GiveTacticalSiloAmmo(1)");
        const osc::sim::Weapon* launcher = nullptr;
        const auto aimed = [&] {
            for (const auto& w : f.unit(silo)->weapons())
                if (w->target_ground) launcher = w.get();
            return launcher != nullptr;
        };
        f.g.check(waits && ordered && within(200, aimed) && away(launcher->target_ground_position, there) < 0.5f,
                  "W14 but a missile that is being made ready goes where it was told");

        // To mend something else.
        const osc::u32 one = put("ueb1101", 6, 5), two = put("ueb1101", 6, 9);
        const auto by = f.unit(engineer)->position();
        for (const osc::u32 id : {one, two}) f.sim_eval("local u = GetEntityById(" + std::to_string(id) + ")\nu:SetHealth(u, 60)");
        f.unit(engineer)->set_position({cx + 3, by.y, cz + 7});
        give({engineer}, CommandType::Repair, f.unit(one)->position(), true, one);
        const auto mends = [&](osc::u32 id) {
            return within(100, [&] { return f.unit(engineer)->is_repairing() && f.unit(engineer)->task().target == id; });
        };
        const bool at_it = mends(one);
        MarkMouse(f).drag(f.unit(one)->position(), ground(6, 10));
        f.g.check(at_it && mends(two), "W14 an engineer mends the other building now");
        f.unit(engineer)->clear_commands("orders gate");
    }
    {
        const osc::u32 transport = put("uea0107", 8, -8);
        Vector3 from = ground(8, -4);
        give({transport}, CommandType::Ferry, from, true);
        give({transport}, CommandType::Ferry, ground(-8, 8), false);
        const auto beacon = [&]() -> const osc::sim::Unit* {
            for (const osc::u32 id : f.own_units())
                if (std::find(before.begin(), before.end(), id) == before.end() && f.unit(id)->has_category("FERRYBEACON")) return f.unit(id);
            return nullptr;
        };
        for (int t = 0; t < 200 && !beacon(); ++t) f.sim().tick();
        if (f.g.check(beacon() != nullptr, "W15 a ferry has its beacon")) {
            const Vector3 to = ground(14, 2);
            MarkMouse(f).drag(from, to);
            for (int t = 0; t < 100 && away(beacon()->position(), to) > 1; ++t) f.sim().tick();
            f.g.check(away(beacon()->position(), to) <= 1, "W15 which stands where the point is dragged");
        }
    }

    // -- What a carrier sends its aircraft off with is one order for all of them --
    {
        const osc::u32 ship = put("uas0303", -6, -14);
        const std::vector<osc::u32> planes{put("uaa0102", 8, 12), put("uaa0102", 11, 12), put("uaa0102", 14, 12)};
        for (int i = 0; i < 3; ++i) f.sim().tick();
        for (const osc::u32 id : planes)
            f.sim_eval("GetEntityById(" + std::to_string(ship) + "):AddUnitToStorage(GetEntityById(" + std::to_string(id) + "))");
        for (int i = 0; i < 5; ++i) f.sim().tick();
        const Vector3 from = ground(-12, 8), to = ground(10, -6);
        const auto all_go = [&](const Vector3& at) {
            for (const osc::u32 id : planes) {
                const auto* u = f.unit(id);
                if (!u || u->command_queue().size() != 1) return false;
                const auto& order = u->command_queue()[0];
                if (order.type != CommandType::Guard || order.made == 0 || order.made != queue_of(planes[0])[0].made ||
                    away(order.target_pos, at) > 0.5f)
                    return false;
            }
            return true;
        };
        give({ship}, CommandType::TransportUnload, from, true);
        for (int t = 0; t < 40 && !all_go(from); ++t) f.sim().tick();
        if (f.g.check(all_go(from), "W18 a carrier sends three aircraft off by one order")) {
            const auto was = queue_of(planes[0])[0].made;
            select_units(f, {planes.begin(), planes.end()});
            MarkMouse(f).drag(from, to);
            f.g.check(all_go(to) && queue_of(planes[0])[0].made == was, "W18 which is dragged for all of them");
        }
    }

    // -- Beyond the ground in play --
    if (const auto play = f.sim().ground_in_play(); f.g.check(play.has_value(), "W16 there is a map")) {
        f.sim().set_playable_rect(cx - 12, cz - 12, cx + 12, cz + 12);
        const osc::u32 id = tanks[1];
        give({id}, CommandType::Move, ground(6, 3), true);
        MarkMouse(f).drag(ground(6, 3), ground(17, -4));
        const auto& q = queue_of(id);
        f.g.check(q.size() == 1 && q[0].target_pos.x == cx + 11 && std::abs(q[0].target_pos.z - (cz - 4)) < 0.5f,
                  "W16 a point that is dropped outside is one ogrid within: " + place(q.empty() ? Vector3{} : q[0].target_pos));
        const Vector3 at = site(-6, -4);
        give({engineer}, CommandType::BuildMobile, at, true, 0, kGenerator);
        MarkMouse(f).drag(at, ground(-17, -4));
        const auto& b = queue_of(engineer);
        f.g.check(b.size() == 1 && b[0].target_pos.x == at.x && b[0].target_pos.z == at.z, "W16 and a building stays where it was");
        f.sim().set_playable_rect(play->x0, play->z0, play->x1, play->z1);
    }

    f.ui_eval("rawset(_G, '__marks_view', nil)");
    select_units(f, {});
    for (const osc::u32 id : f.own_units())
        if (std::find(before.begin(), before.end(), id) == before.end())
            f.sim_eval("GetEntityById(" + std::to_string(id) + "):Destroy()");
    f.sim().tick();
}

/// M: the shipped tread thread leaves its marks under the treads of a tank,
/// whatever way that faces.
void check_tread_marks(Fixture& f) {
    // The tank with a mark on each side and two in the middle.
    const osc::u32 id = f.spawn("xsl0303");
    auto* tank = f.unit(id);
    if (!tank) {
        f.g.check(false, "M1 a tank (precondition)");
        return;
    }
    struct Offset { double right = 0, ahead = 0; };
    std::vector<Offset> treads;
    for (const auto& line : lines_of(f.sim_ask(script::gate_tread_offsets, id).text())) {
        Offset o;
        if (std::sscanf(line.c_str(), "%lf %lf", &o.right, &o.ahead) == 2)
            treads.push_back(o);
    }
    f.sim_ask(script::gate_start_treads, id);

    std::set<osc::u32> known;
    int marks = 0, misplaced = 0, turned = 0;
    bool all_treads = !treads.empty();
    for (const float heading : {0.6f, 2.2f, -1.1f}) {
        tank->set_orientation(osc::sim::euler_to_quat(heading, 0, 0));
        for (const auto& fx : f.sim().effect_registry().all())
            if (fx) known.insert(fx->id());
        for (int t = 0; t < 15; ++t) f.sim().tick();
        const auto at = tank->position();
        const auto front = osc::sim::quat_rotate(tank->orientation(), {0, 0, 1});
        const double now = std::atan2(front.x, front.z);
        std::set<size_t> laid; // which of `treads` left a mark
        for (const auto& fx : f.sim().effect_registry().all()) {
            if (!fx || fx->type() != osc::sim::EffectType::SPLAT ||
                fx->entity_id() != id || known.count(fx->id()))
                continue;
            ++marks;
            const double dx = fx->offset_x() - at.x, dz = fx->offset_z() - at.z;
            const double right = dx * std::cos(now) - dz * std::sin(now);
            const double ahead = dx * std::sin(now) + dz * std::cos(now);
            size_t i = 0;
            while (i < treads.size() &&
                   std::hypot(right - treads[i].right,
                              ahead - treads[i].ahead) > 0.05)
                ++i;
            if (i < treads.size()) laid.insert(i);
            else ++misplaced;
            if (std::fabs(std::remainder(fx->get_param("ROTATION") + now,
                                         6.283185307)) > 0.02)
                ++turned;
        }
        all_treads &= laid.size() == treads.size();
    }
    f.sim_eval("for _, t in __orders_treads do KillThread(t) end");
    f.g.check(marks > 0 && misplaced == 0 && all_treads,
              "M1 of " + std::to_string(marks) + " tread marks, laid facing "
                  "three ways, " + std::to_string(misplaced) +
                  " are not where the tank has its " +
                  std::to_string(treads.size()) + " treads");
    f.g.check(marks > 0 && turned == 0,
              "M1 and " + std::to_string(turned) + " do not point the way it "
                  "faces");
}

/// Ctrl-K, which is only sent. True if something was.
bool press_self_destruct(Fixture& f) {
    osc::ui::UIDispatch d;
    d.set_frame_context(1600, 900, &f.cam);
    d.on_key(GLFW_KEY_A + ('K' - 'A'), 1, 2 /* GLFW_MOD_CONTROL */);
    d.on_key(GLFW_KEY_A + ('K' - 'A'), 0, 2);
    d.dispatch_events(f.ui(), f.ctx.ui_registry);
    return !f.queue.empty();
}

/// The tick a unit dies at, 0 if it is still alive after 120.
int dies_at(Fixture& f, osc::u32 id) {
    for (int t = 1; t <= 120; ++t) {
        f.sim().tick();
        const auto* e = f.sim().entity_registry().find(id);
        if (!e || e->destroyed() || e->is_killed()) return t;
    }
    return 0;
}

/// I: a gift, a pause and a self-destruct are sent, and another army comes on the screen before
/// the simulation takes them. They are the sender's all the same. From a machine that only
/// watches, and from a player who has no army here, they come to nothing.
void check_whose_it_is(Fixture& f) {
    // Not by SetFocusArmy, which lets a player look at their own army only.
    const auto put_on_screen = [](Fixture& g, int army) { osc::lua::set_focus_army(g.ctx.ui_lua_state.raw(), army); };
    f.sim_eval("SetAlliance(1, 2, 'Ally')");
    struct Sender { osc::u32 source; int screen; const char* who; bool works; };
    for (const Sender& from : {Sender{0, 1, "I1 the player, with army 2 on the screen", true},
                               Sender{0, -1, "I2 the player, with no army on the screen", true},
                               Sender{osc::sim::kNoSource, 0, "I3 somebody who only watches", false},
                               Sender{1, 0, "I4 a player without an army", false}}) {
        const osc::u32 gift = f.spawn("uel0201"), works = f.spawn("uel0105"), doomed = f.spawn("uel0201");
        select_units(f, {gift});
        f.ui_eval("SimCallback({Func = 'GiveUnitsToPlayer', Args = {From = GetFocusArmy(), To = 2}}, true)");
        select_units(f, {works});
        f.ui_eval("SetPaused(GetSelectedUnits(), true)");
        select_units(f, {doomed});
        press_self_destruct(f);
        // FAF's scripts also report each change of the army on the screen.
        const auto sent = std::count_if(f.queue.pending().begin(), f.queue.pending().end(), [](const auto& input) {
            const auto* call = std::get_if<osc::sim::SimInput::Callback>(&input.what);
            const auto* mode = std::get_if<osc::sim::SimInput::ProcessInfo>(&input.what);
            return call ? call->name != "ModeratorEvent" : mode && mode->key == "SetPaused";
        });

        f.sim().set_local_source(from.source);
        put_on_screen(f, from.screen);
        drain(f);
        put_on_screen(f, 0);
        f.sim().set_local_source(0);

        const auto* kept = f.unit(gift);
        const bool given = !kept || kept->army() != 0;
        const bool paused = f.unit(works) && f.unit(works)->is_paused();
        const int dead = dies_at(f, doomed);
        f.g.check(sent == 3 && given == from.works && paused == from.works && (dead > 0) == from.works,
                  std::string(from.who) + ": " + std::to_string(sent) + " sent; " +
                      (given ? "given, " : "not given, ") + (paused ? "paused, " : "not paused, ") +
                      (dead ? "destroyed" : "not destroyed"));
    }
    // FAF's gift for the end of a unit's orders asks in a tick, when nobody sends anything.
    if (osc::game_profile() == osc::GameProfile::FafExe) {
        const osc::u32 gift = f.spawn("uel0201");
        select_units(f, {gift});
        f.ui_eval("IssueCommand('UNITCOMMAND_Script', {TaskName = 'GiveTask', To = 2}, false)");
        put_on_screen(f, 1);
        drain(f);
        const auto kept = [&] { return f.unit(gift) && f.unit(gift)->army() == 0; };
        for (int t = 0; t < 20 && kept(); ++t) f.sim().tick();
        put_on_screen(f, 0);
        f.g.check(!kept(), "I5 a gift that waits its turn is the player's, with army 2 on the screen");
    }
    f.sim_eval("SetAlliance(1, 2, 'Enemy')");
}

/// D: self-destruct, from the key to the unit's death. The scripts count down five seconds
/// first, so what matters is what becomes of the unit in the next hundred ticks.
void check_self_destruct(Fixture& f) {
    const auto press = [&] {
        const bool sent = press_self_destruct(f);
        drain(f);
        return sent;
    };

    const osc::u32 kept = f.spawn("uel0201");
    select_units(f, {kept});
    press();
    for (int t = 0; t < 10; ++t) f.sim().tick();
    press();
    f.g.check(f.unit(kept) && dies_at(f, kept) == 0,
              "D1 a second Ctrl-K calls it off");

    // Not by its death: it stands among the player's tanks.
    const osc::u32 enemy = f.put("uel0201", 2, f.origin_x, f.origin_z - 14);
    select_units(f, {enemy});
    press();
    f.g.check(f.unit(enemy) && f.sim_eval("return GetEntityById(" +
                                          std::to_string(enemy) +
                                          ").SelfDestructThread") == "",
              "D2 it counts nothing down on an enemy's unit");

    // The commander last: it takes everything near it along.
    for (const char* bp : {"uel0201", "ueb1101", "uel0001"}) {
        const osc::u32 id = f.spawn(bp);
        select_units(f, {id});
        const bool sent = press();
        const int at = dies_at(f, id);
        f.g.check(sent && at > 10,
                  std::string("D3 Ctrl-K destroys ") + bp +
                  (at ? ", " + std::to_string(at) + " ticks after the key"
                      : ": still alive after 120 ticks"));
    }
}

} // namespace

int run_orders_gate(const osc::BootContext& ctx) {
    Fixture f(ctx, "orders");
    if (!f.stand_up()) return 1;
    if (f.supplied_view())
        spdlog::warn("[orders] NOTE: the shipped WorldView never reached "
                     "__osc_world_view, so +nearest and +inview have "
                     "no view in a real session; this gate supplies it");

    check_select_actions(f);
    check_command_mode_actions(f);
    check_command_data(f);
    check_toggle_buttons(f);
    check_fire_state(f);
    check_silo_and_dive(f);
    check_order_names(f);
    check_world_orders(f);
    check_factory_orders(f);
    check_ground_attack(f);
    check_right_clicks(f);
    check_mixed_lists(f);
    check_factory_pads(f);
    check_factory_refreshes(f);
    check_helper_refreshes(f);
    check_stop_key(f);
    check_selection_keys(f);
    check_follow_key(f);
    check_team_colours(f);
    check_unit_names(f);
    check_order_marks(f);
    check_factory_help(f);
    check_order_lines(f);
    check_mark_drags(f);
    check_tread_marks(f);
    check_whose_it_is(f);
    check_self_destruct(f);
    check_panel_keys(f);
    check_default_map(f);

    spdlog::info("[orders] RESULT: {} passed, {} failed", f.g.pass, f.g.fail);
    return f.g.fail == 0 ? 0 : 1;
}

} // namespace osc::diagnostics
