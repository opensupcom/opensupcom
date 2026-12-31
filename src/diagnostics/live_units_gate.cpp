/// `--liveunits-test`: the interface on units that are alive.
///
/// The shipped HUD runs over a real session, and every section compares what
/// the interface's scripts see with what the simulation has. Expectations are
/// read from the mounted corpus or from the other side, never written down.
///
///   I  entity ids, as both Lua states hand them out
///   N  what FAF writes into the chat about an upgrade, and shows over the commander
///   E  an upgrade, from the order to the mark on the construction panel
///   Q  GetCommandQueue, which answers each state in its own way
///   T  one table per unit, for as long as the unit lives
///   R  a factory told to repeat its queue
///   S  a silo told to keep its magazines full
///   A  orders a script carries out: abilities, FAF's attack-move
///   C  category strings and blueprint ids mean the same in both Lua states
///   B  what a commander may build before and after its engineering suite
///   X  a Fatboy and a Czar, whose factory is in FAF a unit that hangs on them
///   P  what switching work off and on from the interface does to the army's stores

#include "diagnostics/orders_fixture.hpp"

#include "lua/category_utils.hpp"
#include "lua/factory_queue.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sync_channel.hpp"
#include "sim/command_names.hpp"
#include "ui/selection_events.hpp"

#include <cmath>

namespace osc::diagnostics {
namespace {

/// The selection the scripts heard of last, as main() keeps it.
std::set<osc::u32> announced;

/// One tick and what goes with it in the main loop: the orders the interface
/// queued, the sync table, the selection without its dead, and a tick's worth
/// of frames with their beat.
void beat(Fixture& f) {
    drain(f);
    f.sim().tick();
    osc::lua::sync_beat(f.sim_lua(), f.ui());
    f.ih.prune_hidden_selection(f.sim());
    osc::ui::announce_selection(f.ui(), f.ih.selected(), false, announced);
    pump_ui_frames_with_controls(f.ctx.ui_lua_state, f.ctx.ui_thread_manager,
                                 f.ctx.ui_registry, 6, f.ctx.ui_frame_count);
}

/// The mouse is on this unit, until the next frame looks where it is.
void hover(Fixture& f, osc::u32 id) {
    lua_pushstring(f.ui(), "__osc_hover_entity_id");
    lua_pushnumber(f.ui(), id);
    lua_rawset(f.ui(), LUA_REGISTRYINDEX);
}

std::string sim_unit(osc::u32 id) {
    return "GetEntityById('" + std::to_string(id) + "')";
}
std::string ui_unit(osc::u32 id) {
    return "GetUnitById('" + std::to_string(id) + "')";
}

/// I: an entity id is the same string in both states, a script can look the
/// unit up by it, and a table whose unit is gone raises.
void check_ids(Fixture& f) {
    const osc::u32 id = f.spawn("uel0105");
    const std::string text = std::to_string(id);
    f.g.check(id != 0, "I0 an engineer (precondition)");
    f.g.check(f.sim_ask(script::gate_type_of_id, "GetEntityById", text).text() == "string " + text,
              "I1 the sim's GetEntityId is the string '" + text + "'");
    f.g.check(f.ui_ask(script::gate_type_of_id, "GetUnitById", text).text() == "string " + text,
              "I2 the interface's GetEntityId is the same string");

    // The two tables the engine fills in with an id of its own.
    select_units(f, {id});
    f.g.check(f.ui_eval("return tostring(GetRolloverInfo())") == "nil",
              "I3 GetRolloverInfo is about the mouse, not about the selection");
    hover(f, id);
    f.g.check(f.ui_eval("local info = GetRolloverInfo()\n"
                        "return info.entityId == info.userUnit:GetEntityId()") ==
                  "true",
              "I3 GetRolloverInfo's entityId is what its unit answers");
    f.ui_eval("rawset(_G, '__live_units', {})\n"
              "local cm = import('/lua/ui/game/commandmode.lua')\n"
              "rawset(_G, '__live_issued', cm.OnCommandIssued)\n"
              "cm.OnCommandIssued = function(c)\n"
              "  __live_units.target = c.Target.EntityId\n"
              "  return __live_issued(c)\n"
              "end\n"
              "cm.StartCommandMode('order', {name = 'RULEUCC_Guard'})");
    const osc::u32 other = f.spawn("ueb0101");
    osc::ui::IssuedCommand guard;
    guard.type = "Guard";
    guard.target_entity_id = other;
    guard.unit_ids = {id};
    osc::ui::notify_command_issued(f.ui(), guard, &f.sim());
    f.g.check(f.ui_eval("return __live_units.target == " + ui_unit(other) +
                        ":GetEntityId()") == "true",
              "I4 OnCommandIssued names its target by the same id");
    f.ui_eval("local cm = import('/lua/ui/game/commandmode.lua')\n"
              "cm.OnCommandIssued = __live_issued\n"
              "if cm.GetCommandMode()[1] then cm.EndCommandMode(true) end");

    // Keep both tables, then let the unit go.
    f.sim_eval("rawset(_G, '__live_unit', " + sim_unit(id) + ")");
    f.ui_eval("__live_units.unit = " + ui_unit(id));
    f.sim_eval("__live_unit:Destroy()");
    beat(f);
    f.g.check(f.sim_eval("local u = __live_unit\n"
                         "local ok = pcall(u.GetEntityId, u) return ok") ==
                  "false",
              "I5 a table whose unit is gone raises in the sim");
    f.g.check(f.ui_eval("local u = __live_units.unit\n"
                        "local ok = pcall(u.GetEntityId, u) return ok") ==
                  "false",
              "I6 and in the interface");
}

/// The commander's cheapest upgrade that needs no other, as "name slot".
std::string cheapest_upgrade(Fixture& f, const std::string& bp) {
    const Answer best = f.ui_ask(script::gate_cheapest_upgrade, bp);
    return best.text(0) + " " + best.text(1);
}

/// Plenty of everything for the first army, so that only time counts.
void fill_stores(Fixture& f) {
    f.sim_eval("local b = ArmyBrains[1]\n"
               "b:GiveStorage('MASS', 1e7) b:GiveStorage('ENERGY', 1e7)\n"
               "b:GiveResource('MASS', 1e7) b:GiveResource('ENERGY', 1e7)");
}

/// N: FAF's notify.lua tells one's allies, and oneself, that an upgrade begins, ends or is
/// stopped, and shows over the commander how far it is. The original game does neither. Both go
/// by the chat, and what they say is in the profile from the second match on.
void check_upgrade_notes(Fixture& f) {
    const std::string bp = "uel0001";
    std::string enh, slot;
    std::istringstream(cheapest_upgrade(f, bp)) >> enh >> slot;
    const osc::u32 id = f.spawn(bp);
    const std::string note = f.ui_ask(script::gate_upgrade_note, bp, enh).text();
    if (!f.g.check(!enh.empty() && id != 0,
                   "N0 a commander, and " + enh + (note.empty() ? "" : ", which FAF calls '" + note + "'")))
        return;

    if (!note.empty()) {
        const Answer kept = f.ui_ask(script::gate_upgrade_notes_kept);
        f.g.check(kept.whole() > 0 && kept.text(1).empty(),
                  "N1 the next match finds all " + kept.text() + " notes in the profile: " + kept.text(1));
    }

    struct Chat {
        int texts;
        std::string last;
        int others;
        std::string window;
    };
    const auto chat = [&] {
        const Answer a = f.ui_ask(script::gate_chat_seen);
        return Chat{a.whole(0), a.text(1), a.whole(2), a.text(3)};
    };
    const auto overlay = [&] { return f.ui_ask(script::gate_upgrade_overlay, std::to_string(id)).text(); };
    const auto order = [&] {
        select_units(f, {id});
        f.ui_ask(script::gate_order_upgrade, enh);
    };
    // FAF's threads wait by the clock, so a tick takes as long as in a match.
    const auto beats = [&](int most, const auto& until) {
        int n = 0;
        while (n < most && !until()) {
            beat(f);
            ++n;
            pump_ui_frames_realtime(f.ctx.ui_lua_state, f.ctx.ui_thread_manager, f.ctx.ui_registry,
                                    osc::sim::SimState::SECONDS_PER_TICK, f.ctx.ui_frame_count, nullptr);
        }
        return n;
    };
    const auto says = [&](const Chat& now, const Chat& was, const std::string& what) {
        f.g.check(now.texts == was.texts + 1 && now.last.find(note) != std::string::npos &&
                      now.window != was.window && now.window.find(now.last) != std::string::npos,
                  what + ": '" + now.last + "', and the chat window has it: " + now.window);
    };

    fill_stores(f);
    f.ui_ask(script::gate_chat_watch);
    const Chat before = chat();
    order();

    if (note.empty()) {
        for (int i = 0; i < 20; ++i) beat(f);
        const Chat now = chat();
        const auto* u = f.unit(id);
        f.g.check(u && u->is_enhancing() && now.texts == 0 && now.others == 0 && now.window == before.window,
                  "N2 the original game has begun it and says nothing");
    } else {
        int ticks = beats(20, [&] { return chat().texts > 0; });
        const Chat begun = chat();
        says(begun, before, "N2 it begins");

        ticks += beats(60, [&] { return chat().others >= 5 && !overlay().empty(); });
        const Chat busy = chat();
        f.g.check(busy.others >= 5 && busy.others <= ticks && overlay().find(note) != std::string::npos,
                  "N3 over the commander stands '" + overlay() + "', after " + std::to_string(busy.others) +
                      " messages in " + std::to_string(ticks) + " ticks");
        f.g.check(busy.texts == 1 && busy.window == begun.window, "N3 none of them is in the chat");

        f.ui_eval("IssueCommand('UNITCOMMAND_Stop')");
        beats(20, [&] { return chat().texts > 1 && overlay().empty(); });
        const Chat stopped = chat();
        says(stopped, busy, "N4 it is stopped");
        f.g.check(stopped.last != begun.last && overlay().empty(), "N4 and nothing stands over the commander");

        order();
        beats(20, [&] { return chat().texts > 2; });
        const Chat again = chat();
        says(again, stopped, "N5 it begins again");
        for (int i = 0; i < 6000 && chat().texts < 4; ++i) beat(f);
        const Chat done = chat();
        says(done, again, "N5 it is done");
        f.g.check(done.last != begun.last && done.last != stopped.last && overlay().empty(),
                  "N5 which is another text, and nothing stands over the commander");
    }
    f.ui_eval("rawset(_G, 'SessionSendChatMessage', __chat.send) rawset(_G, '__chat', nil)");
}

/// E: the shipped scripts carry an upgrade to the interface.
void check_enhancement(Fixture& f) {
    const std::string bp = "uel0001";
    std::string enh, slot;
    std::istringstream(cheapest_upgrade(f, bp)) >> enh >> slot;
    const osc::u32 id = f.spawn(bp);
    if (!f.g.check(!enh.empty() && id != 0,
                   "E0 " + bp + " and its cheapest upgrade: " + enh + " on " +
                       slot))
        return;

    // Which script each global comes from. Both games ship these four in
    // SimSync.lua and nowhere else.
    for (const char* name : {"AddUnitEnhancement", "RemoveUnitEnhancement",
                             "RemoveAllUnitEnhancements"}) {
        const std::string from = f.sim_eval(
            std::string("return string.lower(debug.getinfo(") + name +
            ", 'S').source)");
        f.g.check(from.find("simsync.lua") != std::string::npos,
                  std::string("E1 ") + name + " is the shipped one (" + from + ")");
    }

    const auto installed = [&] {
        return f.ui_ask(script::gate_installed_upgrade, std::to_string(id), slot).text();
    };
    f.g.check(installed().empty(),
              "E2 the interface knows of no upgrade before the order");

    fill_stores(f);
    select_units(f, {id});
    f.ui_ask(script::gate_order_upgrade, enh);
    drain(f);
    int ticks = 0;
    auto* u = f.unit(id);
    const auto has_it = [&] {
        return f.sim_eval("return tostring(" + sim_unit(id) + ":HasEnhancement('" + enh + "'))") == "true";
    };
    while (u && ticks < 6000 && !has_it()) {
        f.sim().tick();
        ++ticks;
        u = f.unit(id);
    }
    if (!f.g.check(u && has_it(),
                   "E3 the commander has it after " + std::to_string(ticks) +
                       " ticks"))
        return;
    beat(f);
    beat(f);
    f.g.check(installed() == enh,
              "E4 enhancementcommon.lua in the interface says so: '" +
                  installed() + "'");

    // What the player looks at: the tab of that slot marks one upgrade.
    select_units(f, {id});
    f.ui_eval("import('/lua/ui/game/construction.lua')\n"
              "    .controls.enhancementTab:SetCheck(true)");
    beat(f);
    f.ui_ask(script::gate_press_slot_tab, slot);
    beat(f);
    const std::string marked = f.ui_eval(
        "local out = ''\n"
        "local grid = import('/lua/ui/game/construction.lua').controls.choices\n"
        "for _, item in grid.DisplayData do\n"
        "  if item.type == 'enhancement' and item.Selected then\n"
        "    out = out .. item.id .. ' '\n"
        "  end\n"
        "end\n"
        "return out");
    f.g.check(marked == enh + " ",
              "E5 the panel marks exactly that upgrade: '" + marked + "'");

    // Taking it away again reaches the interface the same way.
    f.sim_eval("RemoveUnitEnhancement(" + sim_unit(id) + ", '" + enh + "')");
    beat(f);
    f.g.check(installed().empty(), "E6 and so does its removal");
}

/// Q: a queue holding one of each order this engine knows.
void check_command_queue(Fixture& f) {
    const osc::u32 id = f.spawn("uel0105");
    const osc::u32 target = f.spawn("ueb0101");
    auto* u = f.unit(id);
    auto* t = f.unit(target);
    if (!f.g.check(u && t, "Q0 an engineer and something to aim at")) return;

    // Straight into the queue and read back before a tick can run them: this
    // is about what an order is called, not about who may be given it.
    struct Expect { std::string name; int number; };
    std::vector<Expect> expect;
    const auto push = [&](osc::sim::CommandType type, const char* formation) {
        osc::sim::UnitCommand cmd;
        cmd.type = type;
        cmd.target_pos = {f.origin_x + static_cast<float>(expect.size()), 17.5f,
                          f.origin_z};
        if (expect.size() % 2) cmd.target_id = target;
        if (type == osc::sim::CommandType::BuildMobile)
            cmd.blueprint_id = "ueb1101";
        cmd.formation_name = formation;
        cmd.in_formation = *formation != 0;
        u->push_command(cmd, false);
        const auto want = osc::sim::describe_command(cmd);
        expect.push_back({want.command, want.number});
    };
    u->clear_commands();
    for (const auto& row : osc::sim::kCommandNames)
        // Stop is not queued: it empties the queue.
        if (row.type != osc::sim::CommandType::Stop) push(row.type, "");
    push(osc::sim::CommandType::Enhance, "");
    for (auto type : {osc::sim::CommandType::Move, osc::sim::CommandType::Attack,
                      osc::sim::CommandType::Patrol,
                      osc::sim::CommandType::AggressiveMove})
        push(type, "AttackFormation");
    const size_t orders = expect.size();
    f.g.check(u->command_queue().size() == orders,
              "Q0 " + std::to_string(orders) + " different orders queued");

    std::string want_sim, want_ui;
    const auto at = [](const osc::sim::Vector3& p) {
        char s[64];
        std::snprintf(s, sizeof s, "%.0f %.0f", p.x, p.z);
        return std::string(s);
    };
    size_t i = 0;
    for (const auto& cmd : u->command_queue()) {
        want_sim += std::to_string(expect[i].number) + " " + at(cmd.target_pos) +
                    " " + (cmd.target_id ? std::to_string(target) : "-") + " " +
                    (cmd.blueprint_id.empty() ? "-" : cmd.blueprint_id) + "\n";
        want_ui += expect[i].name + " " +
                   at(cmd.target_id ? t->position() : cmd.target_pos) + "\n";
        ++i;
    }
    const std::string got_sim = f.sim_ask(script::gate_sim_queue, std::to_string(id)).text();
    f.g.check(got_sim == want_sim,
              "Q1 the sim's queue: number, place, target and blueprint" +
                  (got_sim == want_sim ? "" : "\n" + got_sim + "want\n" + want_sim));
    const std::string got_ui = f.ui_ask(script::gate_ui_queue, std::to_string(id)).text();
    f.g.check(got_ui == want_ui,
              "Q2 the interface's queue: name, and where the target is" +
                  (got_ui == want_ui ? "" : "\n" + got_ui + "want\n" + want_ui));

    // FAF writes the same numbers down, with their names.
    if (f.sim_eval("return rawget(_G, 'UnitQueueDataToCommand') ~= nil or\n"
                   "       DiskGetFileInfo('/lua/sim/commands/shared.lua') and true") ==
        "true") {
        std::string list;
        for (const auto& e : expect)
            list += std::to_string(e.number) + "=" + e.name + ";";
        const std::string wrong = f.sim_ask(script::gate_check_order_names, list).text();
        f.g.check(wrong.empty(), "Q3 FAF's own table has the same number for "
                  "each of the " + std::to_string(orders) + " names " + wrong);
    }
    u->clear_commands();

    // What the player reads: the unit panel says what a unit is doing.
    select_units(f, {id});
    f.sim_eval("IssueMove({" + sim_unit(id) + "}, {" +
               std::to_string(f.origin_x + 60) + ", 0, " +
               std::to_string(f.origin_z + 60) + "})");
    beat(f);
    hover(f, id);
    const std::string panel = f.ui_eval(
        "local view = import('/lua/ui/game/unitview.lua')\n"
        "view.UpdateWindow(GetRolloverInfo())\n"
        "local text = view.controls.actionText\n"
        "return tostring(text:IsHidden()) .. ' ' .. (text:GetText() or '')");
    const std::string moving = f.ui_eval("return LOC('<LOC order_0000>Moving')");
    f.g.check(panel == "false " + moving && !moving.empty(),
              "Q4 the unit panel says '" + moving + "' ('" + panel + "')");

    // A factory answers with the orders it gives to what it builds.
    f.sim_eval("IssueFactoryRallyPoint({" + sim_unit(target) + "}, {" +
               std::to_string(f.origin_x + 33) + ", 0, " +
               std::to_string(f.origin_z + 44) + "})");
    f.sim_eval("IssueBuildFactory({" + sim_unit(target) + "}, 'uel0105', 1)");
    beat(f);
    const std::string rally = f.ui_ask(script::gate_last_order, std::to_string(target)).text();
    char want_rally[64];
    std::snprintf(want_rally, sizeof want_rally, "Move %.0f %.0f",
                  f.origin_x + 33, f.origin_z + 44);
    f.g.check(t->command_queue().size() == 1 && rally == want_rally,
              "Q5 a factory's last order is its rally point, not its production "
              "('" + rally + "')");

    // How far it is: with what it builds, and with what it is becoming.
    const auto works_on = [&](osc::u32 of, const std::string& what) {
        select_units(f, {of});
        for (int i = 0; i < 100; ++i) {
            beat(f);
            hover(f, of);
            if (f.ui_eval("return GetRolloverInfo()." + what + " ~= nil") == "true") break;
        }
        return f.ui_ask(script::gate_rollover_work, what).text();
    };
    const std::string built = works_on(target, "focus");
    f.g.check(built == "uel0105 false true",
              "Q6 the panel of a factory counts the per cents of what it builds ('" + built + "')");
    // One more, with the last one finished and not yet off the pad.
    const auto rolls_out = [&] {
        return !t->command_queue().empty() && t->command_queue().front().factory_finish_pending;
    };
    for (int i = 0; i < 1200 && !rolls_out(); ++i) beat(f);
    f.g.check(rolls_out(), "Q10 it rolls the unit out (precondition)");
    const osc::u32 first = f.sim().entity_registry().next_entity_id();
    osc::lua::FactoryQueueDisplay display; // main() has one for the panels
    const auto show_queue_in = [&](osc::lua::FactoryQueueDisplay* it) {
        lua_pushstring(f.ui(), "__osc_factory_queue");
        if (it) lua_pushlightuserdata(f.ui(), it);
        else lua_pushnil(f.ui());
        lua_rawset(f.ui(), LUA_REGISTRYINDEX);
    };
    show_queue_in(&display);
    f.ui_eval("SetCurrentFactoryForQueueDisplay(" + ui_unit(target) + ")\n"
              "IncreaseBuildCountInQueue(1, 1)");
    show_queue_in(nullptr);
    const auto another = [&] { return t->is_building() && t->build_target_id() >= first; };
    for (int i = 0; i < 200 && !another(); ++i) beat(f);
    f.g.check(another(), "Q10 and a click on '+' just then still gives another one");
    const osc::u32 mine = f.spawn("ueb1103");
    f.sim_eval("IssueUpgrade({" + sim_unit(mine) + "}, 'ueb1202')");
    const std::string becomes = works_on(mine, "focusUpgrade");
    f.g.check(becomes == "ueb1202 false true",
              "Q7 and that of an upgrade says how far it is ('" + becomes + "')");
    const auto* old = static_cast<osc::sim::Unit*>(f.sim().entity_registry().find(mine));
    const auto* next = f.sim().entity_registry().find(old ? old->build_target_id() : 0);
    f.g.check(next && static_cast<const osc::sim::Unit*>(next)->has_unit_state("BeingUpgraded"),
              "Q8 what a building becomes is marked, so that a rectangle leaves it out");
    f.sim_eval(sim_unit(mine) + ":SetStat('KILLS', 7)");
    hover(f, mine);
    f.g.check(f.ui_eval("return GetRolloverInfo().kills") == "7", "Q9 a unit's kills are told");
}

/// T: identity. The shipped scripts look units up in tables and compare them.
void check_one_table(Fixture& f) {
    const osc::u32 a = f.spawn("uel0105"), b = f.spawn("uel0201");
    f.g.check(a && b, "T0 two units (precondition)");
    select_units(f, {a});
    f.ui_eval("rawset(_G, '__live_same', {})\n" + ui_unit(a) + ".mark = 'kept'");
    // Nobody but the engine holds it now.
    lua_setgcthreshold(f.ui(), 0);
    f.g.check(f.ui_eval("return " + ui_unit(a) + ".mark") == "kept",
              "T1 a field a script stores on a unit is there the next time");
    hover(f, a);
    f.g.check(f.ui_ask(script::gate_same_unit_table, std::to_string(a), std::to_string(b)).yes(),
              "T2 the selection, the rollover and the idle list hand out the "
              "same table, and another unit has another");

    // Asking a unit for another gives this state's table of it, not a value
    // from the simulation's.
    f.sim_eval(sim_unit(a) + ":SetFocusEntity(" + sim_unit(b) + ")\n"
               "IssueGuard({" + sim_unit(a) + "}, " + sim_unit(b) + ")");
    beat(f);
    f.g.check(f.ui_ask(script::gate_focus_and_guard, std::to_string(a), std::to_string(b)).yes(),
              "T3 GetFocus and GetGuardedEntity answer with the unit's table, "
              "or nil");

    // The shipped control groups hold units and find them again.
    select_units(f, {a, b});
    f.ui_eval("local s = import('/lua/ui/game/selection.lua')\n"
              "s.AddCurrentSelectionSet('8')");
    select_units(f, {a});
    f.ui_eval("import('/lua/ui/game/selection.lua')\n"
              "    .AddSelectionSet('8', GetSelectedUnits())");
    select_units(f, {});
    f.ui_eval("import('/lua/ui/game/selection.lua').ApplySelectionSet('8')");
    f.g.check(f.ih.selected() == std::set<osc::u32>{a},
              "T4 a control group made again holds what was put in it");
    f.g.check(f.ui_eval("return " + ui_unit(a) + ":HasSelectionSet('8') and not " +
                        ui_unit(b) + ":HasSelectionSet('8')") == "true",
              "T5 and the units know which group they are in");

    // Death: the table is let go, and worth nothing to who kept it.
    const auto held = [&] {
        lua_State* L = f.ui();
        lua_pushstring(L, "__osc_user_units");
        lua_rawget(L, LUA_REGISTRYINDEX);
        int n = 0, dead = 0;
        if (lua_istable(L, -1)) {
            lua_pushnil(L);
            while (lua_next(L, -2) != 0) {
                const auto id = static_cast<osc::u32>(lua_tonumber(L, -2));
                if (id != 0) {
                    ++n;
                    if (!f.sim().entity_registry().find(id)) ++dead;
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
        return std::make_pair(n, dead);
    };
    std::vector<osc::u32> crowd;
    for (int i = 0; i < 20; ++i) crowd.push_back(f.spawn("uel0201"));
    select_units(f, {crowd.begin(), crowd.end()});
    f.ui_eval("__live_same.crowd = GetSelectedUnits()");
    const auto before = held();
    for (osc::u32 id : crowd) f.sim_eval(sim_unit(id) + ":Destroy()");
    beat(f);
    const auto after = held();
    f.g.check(before.first >= 20 && after.first <= before.first - 20 &&
                  after.second == 0,
              "T6 the engine held " + std::to_string(before.first) +
                  " tables, and " + std::to_string(after.first) +
                  " after 20 of the units were gone");
    const std::string answers = f.ui_eval(
        "local dead, raised = 0, 0\n"
        "for _, u in __live_same.crowd do\n"
        "  if u:IsDead() and IsDestroyed(u) then dead = dead + 1 end\n"
        "  if not pcall(u.GetCommandQueue, u) and not pcall(u.GetHealth, u)\n"
        "  then raised = raised + 1 end\n"
        "end\n"
        "return dead .. ' ' .. raised .. ' ' ..\n"
        "       table.getn(ValidateUnitsList(__live_same.crowd))");
    f.g.check(answers == "20 20 0",
              "T7 a script that kept them is told they are dead (" + answers + ")");

    // The one selected unit dies. Every thread of the interface lives on, and
    // the panels are told.
    select_units(f, {a});
    beat(f);
    const size_t threads = f.ctx.ui_thread_manager.active_count();
    f.sim_eval(sim_unit(a) + ":Destroy()");
    beat(f);
    f.g.check(f.ih.selected().empty() &&
                  f.ui_eval("return import('/lua/ui/game/construction.lua')\n"
                            "    .controls.constructionGroup:IsHidden()") ==
                      "true" &&
                  f.ctx.ui_thread_manager.active_count() == threads,
              "T8 the selected unit dies: selection empty, construction panel "
              "away, " + std::to_string(threads) + " interface threads before "
              "and " + std::to_string(f.ctx.ui_thread_manager.active_count()) +
              " after");
}

/// L: the four lists gamemain.lua is given when the selection changes: what was
/// selected, what is, what came and what went. FAF puts an order's mode back
/// after a death by them, and both games leave the panels alone when the first
/// two are the same.
void check_selection_lists(Fixture& f) {
    std::vector<osc::u32> ids;
    for (int i = 0; i < 3; ++i) ids.push_back(f.spawn("uel0201"));
    const osc::u32 a = ids[0], b = ids[1], c = ids[2];
    f.ui_ask(script::gate_note_selection_lists, std::to_string(a), std::to_string(b), std::to_string(c));
    const auto select = [&](const std::set<osc::u32>& units) {
        f.ih.set_selected(units);
        beat(f);
        return f.ui_eval("return __live_lists.text");
    };
    select({});
    const std::string first = select({a, b}), then = select({b, c});
    f.g.check(first == "|ab|ab||" && then == "ab|bc|c|a|",
              "L1 old, new, added and removed: " + first + " and " + then);
    f.sim_eval(sim_unit(b) + ":Destroy()");
    beat(f);
    const std::string died = f.ui_eval("return __live_lists.text");
    f.g.check(died == "bc|c||b|", "L2 one dies: " + died);
    const std::string calls = f.ui_eval("return __live_lists.n");
    beat(f);
    f.g.check(f.ui_eval("return __live_lists.n") == calls,
              "L3 nothing is said when nothing changes");
    osc::ui::announce_selection(f.ui(), f.ih.selected(), true, announced);
    const std::string again = f.ui_eval("return __live_lists.text");
    f.g.check(again == "c|c|||", "L4 a refresh says the same twice: " + again);
    f.ui_eval("import('/lua/ui/game/gamemain.lua').OnSelectionChanged = "
              "__live_lists.shipped");
    for (osc::u32 id : {a, c}) f.sim_eval(sim_unit(id) + ":Destroy()");
    select({});
}

/// Click the button to the left of the build icons (`controls.<name>`) where it
/// is drawn. False if it cannot be clicked.
bool click_construction_button(Fixture& f, const std::string& name) {
    const Answer at = f.ui_ask(script::gate_find_construction_button, name);
    if (at.values.size() != 2) return false;
    click_at(f, at.number(0), at.number(1), 0);
    return true;
}

/// R: the shipped infinity button, and what the factory builds from then on.
void check_repeat_build(Fixture& f) {
    fill_stores(f);
    const osc::u32 id = f.spawn("ueb0101");
    auto* factory = f.unit(id);
    if (!f.g.check(factory != nullptr, "R0 a factory (precondition)")) return;
    f.sim_ask(script::gate_watch_repeat_queue, std::to_string(id));
    const std::string a = "uel0105", b = "uel0101";
    const auto order = [&](const std::string& bp, int count) {
        f.ui_eval("IssueBlueprintCommand('UNITCOMMAND_BuildFactory', '" + bp +
                  "', " + std::to_string(count) + ", false)");
        drain(f);
    };
    const auto rows = [&] {
        std::string s;
        for (const auto& r : factory->display_build_queue())
            s += (s.empty() ? "" : " ") + r.blueprint_id + "x" +
                 std::to_string(r.count);
        return s;
    };
    // What it starts, until `products` were started or nothing happens.
    osc::u32 last_target = 0;
    std::vector<std::string> seen_rows;
    const auto run = [&](size_t products) {
        std::string made;
        size_t n = 0;
        for (int t = 0; t < 4000 && n < products; ++t) {
            beat(f);
            const osc::u32 now = factory->build_target_id();
            if (now != 0 && now != last_target) {
                last_target = now;
                ++n;
                const auto* e = f.sim().entity_registry().find(now);
                made += e && e->blueprint_id() == a ? "a" : "b";
                seen_rows.push_back(rows());
            }
            if (factory->command_queue().empty()) break;
        }
        return made;
    };

    select_units(f, {id});
    const std::string unit = ui_unit(id);
    const bool clicked = click_construction_button(f, "extraBtn1");
    const bool waited = !factory->repeat_build_queue();
    drain(f);
    f.g.check(clicked && waited && factory->repeat_build_queue() &&
                  f.ui_eval("return " + unit + ":IsRepeatQueue()") == "true",
              "R1 a click on the infinity button turns repeating on, on a sim "
              "tick, and the interface reads it back");

    order(a, 2);
    order(b, 1);
    f.g.check(rows() == a + "x2 " + b + "x1", "R2 two orders: " + rows());
    const std::string made = run(8);
    f.g.check(made == "aabaabaa",
              "R3 it builds the queue over and over, in order: " + made);
    // One order for two is shown as one: 2, 1 left, then it is last again.
    const std::vector<std::string> want = {
        a + "x2 " + b + "x1", a + "x1 " + b + "x1", b + "x1 " + a + "x2",
        a + "x2 " + b + "x1"};
    f.g.check(seen_rows.size() >= want.size() &&
                  std::equal(want.begin(), want.end(), seen_rows.begin()),
              "R4 the queue on the panel: " +
                  (seen_rows.size() < 4 ? std::string("too short")
                                        : seen_rows[0] + " / " + seen_rows[1] +
                                              " / " + seen_rows[2] + " / " +
                                              seen_rows[3]));

    // Off again: what is queued is built once more, and then it stops.
    select_units(f, {id});
    const bool again = click_construction_button(f, "extraBtn1");
    drain(f);
    f.g.check(again && !factory->repeat_build_queue(),
              "R5 a second click turns it off");
    run(100);
    f.g.check(factory->command_queue().empty(),
              "R6 and the queue runs out");
    f.g.check(f.sim_eval("return __live_repeat.on .. ' ' .. "
                         "__live_repeat.off") == "1 1",
              "R7 the unit's script heard of both, once each");
}

/// Click the orders panel's button of an order or of a script's order.
bool click_panel_button(Fixture& f, const std::string& order) {
    const Answer at = f.ui_ask(script::gate_find_order_button, order);
    if (!at.yes()) return false;
    click_at(f, at.number(3), at.number(4), 0);
    return true;
}

/// S: automatic missile building, from the flag the panel's button sets
/// (orders_gate, T6) to the magazine.
void check_automatic_silo(Fixture& f) {
    fill_stores(f);
    for (const auto& [cap, nuke] :
         {std::pair<const char*, bool>{"RULEUCC_SiloBuildTactical", false},
          std::pair<const char*, bool>{"RULEUCC_SiloBuildNuke", true}}) {
        const std::string bp = f.ui_ask(script::gate_find_silo, cap).text();
        const osc::u32 id = bp.empty() ? 0 : f.spawn(bp);
        auto* silo = f.unit(id);
        if (!f.g.check(silo != nullptr, "S0 a silo with " + std::string(cap) +
                                            ": " + bp))
            continue;
        const auto ammo = [&] {
            return nuke ? silo->nuke_silo_ammo() : silo->tactical_silo_ammo();
        };
        const int cap_ammo = nuke ? silo->nuke_silo_max()
                                  : silo->tactical_silo_max();
        f.sim_ask(script::gate_quick_silo, std::to_string(id));
        // By hand: the orders panel's button builds one, however much room
        // there is, and the unit has no order from it.
        const int empty = ammo();
        select_units(f, {id});
        beat(f);
        const bool pressed = click_panel_button(f, cap);
        beat(f);
        const bool no_order = silo->command_queue().empty();
        for (int t = 0; t < 40 * (cap_ammo + 1); ++t) beat(f);
        f.g.check(pressed && no_order && ammo() == std::min(empty + 1, cap_ammo),
                  "S4 one press on its button builds one missile: " +
                      std::to_string(empty) + " -> " + std::to_string(ammo()) +
                      " of " + std::to_string(cap_ammo));
        f.sim_eval("__live_silo.start, __live_silo.done = 0, 0");

        const int before = ammo();
        for (int t = 0; t < 20; ++t) beat(f);
        const bool idle = ammo() == before;
        const auto set_auto = [&](const char* on) {
            f.ui_eval("SetAutoMode({" + ui_unit(id) + "}, " + on + ")");
            beat(f);
        };
        set_auto("true");
        for (int t = 0; t < 40 * (cap_ammo + 1); ++t) beat(f);
        f.g.check(idle && before < cap_ammo && ammo() == cap_ammo &&
                      silo->command_queue().empty(),
                  "S1 " + bp + " stays at " + std::to_string(before) +
                      " by itself, and in auto mode fills up to " +
                      std::to_string(ammo()) + " of " +
                      std::to_string(cap_ammo) + " without an order");
        const std::string pairs =
            f.sim_eval("return __live_silo.start .. ' ' .. __live_silo.done");
        const std::string made = std::to_string(cap_ammo - before);
        f.g.check(pairs == made + " " + made,
                  "S2 its script heard of each missile, begin and end (" +
                      pairs + ")");
        const auto use_one = [&] {
            f.sim_eval(sim_unit(id) + (nuke ? ":RemoveNukeSiloAmmo(1)"
                                            : ":RemoveTacticalSiloAmmo(1)"));
        };
        use_one();
        const bool used = ammo() == cap_ammo - 1;
        for (int t = 0; t < 40; ++t) beat(f);
        const bool refilled = ammo() == cap_ammo;
        set_auto("false");
        use_one();
        for (int t = 0; t < 40; ++t) beat(f);
        f.g.check(used && refilled && ammo() == cap_ammo - 1,
                  "S3 it replaces one that is used, and not once auto mode is "
                  "off");
    }
}

/// A: button, command mode, click, the shipped check of it, the task's script.
void check_script_orders(Fixture& f) {
    // Bare ground in the middle of the view.
    osc::f32 gx = 0, gz = 0;
    for (osc::f32 z = 80; z <= 440 && gx == 0; z += 20)
        for (osc::f32 x = 80; x <= 440 && gx == 0; x += 20) {
            bool clear = f.sim().can_build_at("ueb0101", x, z, 0, 0);
            for (osc::u32 id : f.sim().entity_registry().ordered_ids()) {
                const auto* u = f.unit(id);
                clear &= !u || std::abs(u->position().x - x) > 25 ||
                         std::abs(u->position().z - z) > 25;
            }
            if (clear) { gx = x; gz = z; }
        }
    if (!f.g.check(gx != 0, "A0 bare ground (precondition)")) return;
    f.cam.set_target(gx, gz);
    f.cam.set_distance(60.0f);
    osc::f32 wx = 0, wy = 0, wz = 0;
    f.wv->get_mouse_world_pos(800, 450, wx, wy, wz);
    const auto near_click = [&](double x, double z) {
        return std::abs(x - wx) < 1 && std::abs(z - wz) < 1;
    };

    // The one ability both games ship: the Quantum Optics Facility looks at a
    // place. Its task hands the unit's script the place clicked on.
    const osc::u32 eye = f.spawn("xab3301");
    if (f.g.check(f.unit(eye) != nullptr, "A1 a Quantum Optics Facility")) {
        f.sim_ask(script::gate_watch_target_location, std::to_string(eye));
        beat(f); // the unit tells the interface of its ability
        select_units(f, {eye});
        const bool pressed = click_panel_button(f, "TargetLocation");
        const auto mode = osc::ui::query_command_mode(f.ui());
        click_at(f, 800, 450, 0);
        const auto queued = f.unit(eye)->command_queue();
        beat(f);
        double x = 0, z = 0;
        const std::string seen = f.sim_eval("return __live_seen");
        const bool told = std::sscanf(seen.c_str(), "%lf %lf", &x, &z) == 2 &&
                          near_click(x, z);
        f.g.check(pressed && mode.name == "RULEUCC_Script" &&
                      queued.size() == 1 &&
                      queued.front().type == osc::sim::CommandType::Script &&
                      told && f.unit(eye)->command_queue().empty(),
                  "A2 its button, a click on the ground, and its script is told "
                  "to look there ('" + seen + "'); then the order is done");
        beat(f);
        f.g.check(!osc::ui::query_command_mode(f.ui()).active(),
                  "A3 and the command mode is over");
    }

    // FAF's attack-move. Vanilla has no such button.
    const osc::u32 tank = f.spawn("uel0201");
    select_units(f, {tank});
    if (!click_panel_button(f, "AttackMove")) {
        f.g.check(f.ui_eval("return DiskGetFileInfo('/lua/sim/tasks/"
                            "AttackMove.lua') and 'faf' or ''").empty(),
                  "A4 no attack-move button, and no such task in this game");
        return;
    }
    osc::sim::UnitCommand busy;
    busy.type = osc::sim::CommandType::Move;
    busy.target_pos = {40, 0, 40};
    f.unit(tank)->push_command(busy, true);
    const auto mode = osc::ui::query_command_mode(f.ui());
    click_at(f, 800, 450, 0);
    beat(f);
    const auto& q = f.unit(tank)->command_queue();
    f.g.check(mode.name == "RULEUCC_Script" && q.size() == 1 &&
                  q.front().type == osc::sim::CommandType::AggressiveMove &&
                  near_click(q.front().target_pos.x, q.front().target_pos.z),
              "A4 the attack-move button and a click: the tank attack-moves "
              "there instead of what it was doing");

    // The scripts hear of a right-click as well, and of a script order's
    // parameters: that is how FAF knows which upgrades are queued.
    const osc::u32 acu = f.spawn("uel0001");
    std::string enh, slot;
    std::istringstream(cheapest_upgrade(f, "uel0001")) >> enh >> slot;
    select_units(f, {acu});
    f.ui_ask(script::gate_order_upgrade, enh);
    const std::string queued = f.ui_ask(script::gate_queued_upgrade, std::to_string(acu), enh).text();
    f.g.check(queued == "1 true", "A5 FAF's list of queued upgrades has '" +
                                      enh + "' (" + queued + ")");
}

/// C: every category string of the mounted blueprints, read in both states.
void check_categories(Fixture& f) {
    f.sim_ask(script::gate_define_by_hand);
    f.ui_ask(script::gate_define_by_hand);
    const auto check = [&](const char* name, const std::string& got) {
        const auto bar = got.find('|');
        f.g.check(bar != std::string::npos && bar > 0 && got[0] != '0' &&
                      bar + 1 == got.size(),
                  std::string(name) + " (" + got.substr(0, bar) +
                      (bar == std::string::npos || bar + 1 == got.size()
                           ? "" : "; wrong first at " + got.substr(bar + 1)) +
                      ")");
    };
    check("C1 the sim reads category strings as retail does",
          f.sim_ask(script::gate_check_category_strings).text());
    check("C2 and the interface", f.ui_ask(script::gate_check_category_strings).text());
    check("C3 a unit's id is a category of its own in the sim",
          f.sim_ask(script::gate_check_unit_categories).text());
    check("C4 and in the interface", f.ui_ask(script::gate_check_unit_categories).text());

    // A builder with such a string builds what the rest of it names, and
    // nothing else it has does.
    const std::string pair = f.sim_ask(script::gate_find_odd_builder).text();
    std::string builder, product;
    std::istringstream(pair) >> builder >> product;
    if (builder.empty()) {
        f.g.check(true, "C5 no builder of this game has such a string");
        return;
    }
    const osc::u32 id = f.spawn(builder);
    f.g.check(f.unit(id) && f.sim_eval("return tostring(" + sim_unit(id) +
                                       ":CanBuild('" + product + "'))") == "true",
              "C5 " + builder + " builds " + product +
                  ", though its string has a name no blueprint has");
}

/// B: a commander, its Tech 2 engineering suite, and every unit there is.
void check_commander_builds(Fixture& f) {
    const osc::u32 acu = f.spawn("uel0001");
    if (!f.g.check(f.unit(acu) != nullptr, "B0 a commander (precondition)"))
        return;
    // What it can build, by CanBuild and by its strings less those the
    // suites it lacks would add.
    f.sim_ask(script::gate_define_by_hand);
    const auto builds = [&] {
        const Answer a = f.sim_ask(script::gate_commander_builds, std::to_string(acu));
        std::vector<std::string> out;
        for (std::size_t i = 0; i < 5; ++i) out.push_back(a.text(i));
        return out;
    };
    // An army can be denied what its commander's strings name: FAF takes every
    // support factory from it until the tier's headquarters stands.
    const auto denied = [&](const std::string& ids) {
        lua_State* L = f.sim_lua();
        const auto* brain = f.sim().get_army(f.unit(acu)->army());
        std::istringstream in(ids);
        for (std::string id; in >> id;)
            if (!brain->is_build_restricted(L, osc::lua::blueprint_categories(L, id.c_str())))
                return false;
        return true;
    };
    const auto before = builds();
    f.g.check(before[1].empty() && denied(before[2]),
              "B1 a new commander builds what its first tier names: " + before[0] +
                  " units, and is denied what its army is:" + before[2]);
    f.sim_eval(sim_unit(acu) + ":CreateEnhancement('AdvancedEngineering')");
    f.sim().tick();
    const auto after = builds();
    f.g.check(after[1].empty() && denied(after[2]) &&
                  std::atoi(after[0].c_str()) > std::atoi(before[0].c_str()),
              "B2 with the Tech 2 suite also what that tier names: " + after[0] +
                  ", less what its army is denied:" + after[2]);
    f.g.check(after[3] == after[4],
              "B3 and a T2 land factory only where its blueprint says a "
              "commander builds it (" + after[4] + " in this game)");
}

/// V: the shipped tooltip of every unit that any unit can build. It formats the
/// blueprint without asking what is there, and a button whose tooltip raises an
/// error does not take the click that follows (button.lua sets mMouseOver after
/// OnRolloverEvent). "Clicking to build does not work" was that, more than once.
void check_descriptions(Fixture& f) {
    const osc::u32 id = f.spawn("uel0001");
    const std::string got = f.ui_ask(script::gate_check_tooltips, std::to_string(id)).text();
    f.g.check(got == "shown ", "V1 the tooltip of every unit that can be built: " + got);
}

/// X: the units that build under way, as a player has them. In FAF their factory is a
/// second unit that nobody is to notice: the mouse and a box take the ship alone, and the
/// shipped panels send what is for the factory on to it (GetCreator).
void check_carried_factory(Fixture& f) {
    fill_stores(f);
    osc::lua::FactoryQueueDisplay shown;
    const auto keep = [&](osc::lua::FactoryQueueDisplay* display) {
        lua_pushstring(f.ui(), "__osc_factory_queue");
        if (display) lua_pushlightuserdata(f.ui(), display);
        else lua_pushnil(f.ui());
        lua_rawset(f.ui(), LUA_REGISTRYINDEX);
    };
    keep(&shown);
    const auto beats = [&](int n) { while (n-- > 0) beat(f); };
    // Click the button of the first unit the panel offers; which one that is.
    const auto build_button = [&] {
        const std::string at = f.ui_eval(
            "for _, b in import('/lua/ui/game/construction.lua').controls.choices.Items do\n"
            "  if b.Data and b.Data.type == 'item' and not b:IsHidden() then\n"
            "    return b.Data.id .. ' ' .. (b.Left() + b.Width() / 2) .. ' ' .. (b.Top() + b.Height() / 2)\n"
            "  end\nend\nreturn ''");
        char id[64] = "";
        double x = 0, y = 0;
        if (std::sscanf(at.c_str(), "%63s %lf %lf", id, &x, &y) == 3) click_at(f, x, y, 0);
        return std::string(id);
    };
    for (const std::string bp : {"uel0401", "uaa0310"}) {
        const std::string X = "X " + bp + ": ";
        if (!f.g.check(look_at_empty_ground(f, 30), X + "there is room for it")) break;
        f.cam.set_distance(120.0f); // the Czar flies high
        const auto cap = [&] { return std::stod(f.sim_eval("return GetArmyUnitCostTotal(1)")); };
        const double before = cap();
        const osc::u32 ship = order_path_spawn(*f.ctx.sim_lua_state, bp.c_str(), f.cam.target_x(), f.cam.target_z());
        beats(12);
        const std::string it = sim_unit(ship);
        const osc::u32 hall = f.unit(ship) ? static_cast<osc::u32>(std::stoul(f.sim_eval(
            "local u = " + it + " return (u.ExternalFactory or u):GetEntityId()"))) : 0;
        if (!f.g.check(f.unit(hall) != nullptr, X + "it has a factory")) break;
        const bool own = hall != ship;
        f.sim_eval(sim_unit(hall) + ":SetBuildRate(1)"); // it is not to finish in this test
        const std::string cost = f.sim_eval("return " + it + ":GetBlueprint().General.CapCost or 1");
        const std::string counted = f.sim_eval(
            "return ArmyBrains[1]:GetBlueprintStat('Units_History', categories.INSIGNIFICANTUNIT) + "
            "(categories.EXTERNALFACTORYUNIT and ArmyBrains[1]:GetBlueprintStat('Units_History', categories.EXTERNALFACTORYUNIT) or 0)");
        f.g.check(std::abs(cap() - before - std::stod(cost)) < 0.01 && std::stod(counted) == 0,
                  X + "it counts once, " + std::to_string(cap() - before) + " of the unit cap, and " + counted + " helpers in the score");

        // A click on it and on where its factory hangs, and a box round all of it.
        std::string taken;
        const auto bone = [&](int axis) {
            return std::stof(f.sim_eval("local u = " + it + " return u:GetPosition(u.FactoryAttachBone or 0)[" + std::to_string(axis) + "]"));
        };
        for (const osc::sim::Vector3& at : {f.unit(ship)->position(), osc::sim::Vector3{bone(1), bone(2), bone(3)}}) {
            osc::f32 x = 0, y = 0;
            f.wv->project(at.x, at.y, at.z, x, y);
            f.ih.set_selected({});
            click_at(f, x, y, 0);
            taken += id_list(f.ih.selected()) + ", ";
        }
        f.ih.set_selected({});
        {
            osc::ui::UIDispatch d;
            d.set_frame_context(1600, 900, &f.cam);
            const auto step = [&](double x, double y, int press) {
                d.on_cursor_pos(x, y);
                if (press >= 0) d.on_mouse_button(0, press, 0);
                d.dispatch_events(f.ui(), f.ctx.ui_registry);
            };
            const auto at = f.unit(ship)->position();
            osc::f32 x = 0, y = 0;
            f.wv->project(at.x, at.y, at.z, x, y);
            step(x - 250, std::max(y - 200, 20.0f), -1);
            step(x - 250, std::max(y - 200, 20.0f), 1);
            step(x, y, -1);
            step(x + 250, y + 200, -1);
            step(x + 250, y + 200, 0);
        }
        taken += id_list(f.ih.selected());
        const std::string one = id_list({ship});
        f.g.check(taken == one + ", " + one + ", " + one, X + "two clicks and a box take the ship: " + taken);
        beats(2);

        const auto* maker = f.unit(hall);
        const auto* carrier = f.unit(ship);
        const auto left = [&](const osc::sim::Unit* u) { return static_cast<int>(u->command_queue().size()); };
        const std::string what = build_button();
        beats(3);
        build_button();
        build_button();
        beats(3);
        f.g.check(!what.empty() && left(maker) == 3 && maker->command_queue().front().blueprint_id == what &&
                      left(carrier) == (own ? 0 : 3) && shown.current_factory_id() == hall && maker->is_building(),
                  X + "three clicks on " + what + ": " + std::to_string(left(maker)) + " to build, " +
                      std::to_string(left(carrier)) + " orders for the ship, the panel shows the factory's list");
        if (own) {
            const auto done = [&] {
                const auto* job = f.unit(maker->build_target_id());
                return job ? job->fraction_complete() : -1.0f;
            };
            // Told to go, it goes and builds.
            click_at(f, 1050, 300, 1);
            beats(2);
            const auto from = carrier->position();
            const osc::f32 at_first = done();
            beats(10);
            const auto gone = [&] { return std::hypot(carrier->position().x - from.x, carrier->position().z - from.z); };
            f.g.check(left(carrier) == 1 && left(maker) == 3 && gone() > 0.2f && done() > at_first,
                      X + "a right-click sends the ship off, and it builds on the way");
            // The pause is for both, and holds the work alone.
            const bool pressed = click_construction_button(f, "extraBtn2");
            beats(2);
            const osc::f32 held = done(), there = gone();
            beats(30);
            const bool waits = carrier->is_paused() && maker->is_paused() && done() == held && gone() > there + 0.2f;
            const bool again = click_construction_button(f, "extraBtn2");
            beats(5);
            f.g.check(pressed && waits && again && !carrier->is_paused() && !maker->is_paused() && done() > held,
                      X + "the pause button stops the work and not the ship, and lets it go on (from " + std::to_string(there) +
                          " to " + std::to_string(gone()) + " on its way, at " + std::to_string(held) + ")");
            const bool endless = click_construction_button(f, "extraBtn1");
            beats(2);
            const bool repeats = maker->repeat_build_queue();
            click_construction_button(f, "extraBtn1");
            beats(2);
            f.g.check(endless && repeats && !maker->repeat_build_queue(), X + "so does the one that repeats the list");

            press_key(f, GLFW_KEY_S);
            beats(2);
            f.g.check(left(carrier) == 0 && left(maker) == 3, X + "S stops the ship, and the factory goes on");
            // The button that selects the factory, and back.
            const bool there_is = click_order_button(f, "ExFac", 0);
            beats(2);
            const std::string inner = id_list(f.ih.selected());
            click_at(f, 1050, 600, 1);
            beats(2);
            osc::f32 rx = 0, ry = 0, rz = 0;
            f.wv->get_mouse_world_pos(1050, 600, rx, ry, rz);
            const auto& rally = maker->factory_orders();
            f.g.check(there_is && inner == id_list({hall}) && left(carrier) == 0 && left(maker) == 3 && rally.size() == 1 &&
                          std::abs(rally.front().target_pos.x - rx) < 1 && std::abs(rally.front().target_pos.z - rz) < 1,
                      X + "the panel's button takes the factory (" + inner + "), and a right-click is its rally point");
            f.ui_eval("import('/lua/ui/game/orders.lua').SoftStop()"); // no key of the default map has it
            beats(2);
            const int soft = left(maker);
            press_key(f, GLFW_KEY_S);
            beats(3);
            f.g.check(soft == 1 && left(maker) == 0 && !maker->is_building(),
                      X + "a soft stop leaves it the one it is at (" + std::to_string(soft) + "), S nothing (" + std::to_string(left(maker)) + ")");
            const bool back = click_order_button(f, "ExFac", 0);
            beats(2);
            f.g.check(back && id_list(f.ih.selected()) == one, X + "and the button goes back to the ship: " + (back ? "" : "no button ") + id_list(f.ih.selected()));
        }
        f.ih.set_selected({});
        f.sim_eval(it + ":Destroy()");
        beats(3);
    }
    keep(nullptr);
}

/// P: a player pauses, switches off or stops between two beats, when the units have used up
/// what they were granted. So nothing goes back to the army, however often it is done: ours
/// paid a beat's cost back each time.
void check_stores_and_switches(Fixture& f) {
    for (const osc::u32 id : f.own_units())
        if (auto* u = f.unit(id); u && !u->has_category("COMMAND")) f.sim_eval(sim_unit(id) + ":Destroy()");
    f.sim_eval("local b = ArmyBrains[1] b:GiveStorage('MASS', 1e7) b:GiveResource('MASS', 1e5)");
    const auto& army = f.sim().get_army(0)->economy();
    const osc::u32 hall = f.spawn("ueb0101"), radar = f.spawn("ueb3101");
    f.sim_eval(sim_unit(hall) + ":SetBuildRate(5)");
    const auto beats = [&](int n) { while (n-- > 0) beat(f); };
    beats(20);
    const auto* maker = f.unit(hall);
    if (!f.g.check(maker && f.unit(radar) && army.mass.requested == 0 && army.energy.requested > 0,
                   "P0 a factory without work and a radar: they ask for " + std::to_string(army.mass.requested) +
                       " mass and " + std::to_string(army.energy.requested) + " energy a second"))
        return;
    const std::string tank = "uel0201";
    const double cost = std::stod(f.sim_eval("return __blueprints." + tank + ".Economy.BuildCostMass"));
    const auto order = [&] { f.ui_eval("IssueBlueprintCommand('UNITCOMMAND_BuildFactory', '" + tank + "', 1, false)"); };
    const auto pause = [&](bool on) {
        f.ui_eval("SetPaused({" + ui_unit(hall) + "}, " + (on ? "true" : "false") + ")");
        drain(f);
    };
    const auto toggle = [&](bool from) {
        f.ui_eval("ToggleScriptBit({" + ui_unit(radar) + "}, 3, " + (from ? "true" : "false") + ")");
        drain(f);
    };
    // Mass that goes out with this and the beat after it, whatever comes in.
    const auto used = [&](const auto& first) {
        const double had = army.mass.stored;
        first();
        beat(f);
        return had + army.mass.income * osc::sim::SimState::SECONDS_PER_TICK - army.mass.stored;
    };
    const auto done = [&] {
        const auto* job = f.unit(maker->build_target_id());
        return job ? job->fraction_complete() : 0.0f;
    };

    select_units(f, {hall});
    order();
    beats(10);
    const double each = used([] {});
    const auto before = std::pair(army.mass.stored, army.energy.stored);
    bool off = true, on = true;
    for (int i = 0; i < 50; ++i) {
        pause(true);
        off = off && maker->is_paused() && !maker->economy().consumption_active;
        pause(false);
        on = on && !maker->is_paused() && maker->economy().consumption_active;
    }
    f.g.check(each > 0 && off && on && std::pair(army.mass.stored, army.energy.stored) == before,
              "P1 fifty pauses between two beats of a job for " + std::to_string(each) + " mass a beat: the army has " +
                  std::to_string(army.mass.stored - before.first) + " more");

    double paid = 0, least = 0;
    const double from = done();
    for (int i = 0; i < 40; ++i) {
        const double now = used([&] { pause(i % 2 == 0); });
        paid += now;
        least = std::min(least, now);
    }
    const double worth = (done() - from) * cost;
    f.g.check(worth > 5 * each && paid > worth - 1.5 * each && least > -0.01 * each,
              "P2 paused on every other beat: work for " + std::to_string(worth) + " mass, paid " + std::to_string(paid));

    const auto* watch = f.unit(radar);
    const double energy = army.energy.stored;
    off = on = true;
    for (int i = 0; i < 50; ++i) {
        toggle(false);
        off = off && !watch->economy().consumption_active;
        toggle(true);
        on = on && watch->economy().consumption_active;
    }
    f.g.check(off && on && army.energy.stored == energy, "P3 a radar switched off and on fifty times between two beats: " +
                                                             std::to_string(army.energy.stored - energy) + " more energy");

    // Stopped and begun again on every beat.
    paid = least = 0;
    int begun = 0;
    for (int i = 0; i < 20; ++i) {
        const osc::u32 last = maker->build_target_id();
        const double now = used([&] {
            f.ui_eval("IssueCommand('UNITCOMMAND_Stop')");
            order();
        });
        begun += maker->build_target_id() != 0 && maker->build_target_id() != last;
        paid += now;
        least = std::min(least, now);
    }
    f.g.check(begun > 5 && least > -0.01 * each, "P4 stopped and begun again on each beat, " + std::to_string(begun) +
                                                     " times: paid " + std::to_string(paid));
}

} // namespace

int run_live_units_gate(const osc::BootContext& ctx) {
    Fixture f(ctx, "liveunits");
    if (!f.stand_up()) return 1;
    check_ids(f);
    check_upgrade_notes(f);
    check_enhancement(f);
    check_command_queue(f);
    check_descriptions(f);
    check_one_table(f);
    check_script_orders(f); // while there is still bare ground
    check_carried_factory(f);
    check_selection_lists(f);
    check_repeat_build(f);
    check_automatic_silo(f);
    check_categories(f);
    check_commander_builds(f);
    check_stores_and_switches(f);
    spdlog::info("[liveunits] RESULT: {} passed, {} failed", f.g.pass, f.g.fail);
    return f.g.fail == 0 ? 0 : 1;
}

} // namespace osc::diagnostics
