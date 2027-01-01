/// `--session-test`: what a match may touch, and what it leaves behind. From the menu into a
/// real match as from the lobby, and every answer is read from the engine.
///   S  the computer: a map whose script tries every way to its files and its shell, played as an ordinary map
///   F  writing into nil, a number or false, which config.lua forbids
///   H  handles that outlive their unit: a control group that has lost a member, recalled by selection.lua, then every function that takes a unit, a weapon or a navigator. A build with -DOSC_ENABLE_ASAN=ON shows a read of freed memory
///   B  starting: a map that does not load, the lobby, a restart, a restart of what --map started; the same match each time, or the menu and the reason. The mouse finds nothing of what is in the fog
///   M  a mod switched on: the match starts without it, and the player is told
///   L  a LAN lobby with both ends here: a match that does not start, whose army is whose, and one random stream for both
///   A  a lobby table with empty places: who plays, where they start, and that the match can be won
///   E  leaving: the score screen's Continue button, back to a menu that works; a second match on another map; and out again by the match's own menu. The saved volumes hold through all of it

#include "diagnostics/gate_tools.hpp"
#include "diagnostics/gates.hpp"
#include "diagnostics/main_helpers.hpp"
#include "lua/sim_callbacks.hpp"
#include "sim/mux_transport.hpp"
#include "sim/sim_callback_queue.hpp"
#include "ui/control_layout.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

extern "C" {
#include <lauxlib.h>
}

namespace osc::diagnostics {
namespace {

namespace fs = std::filesystem;
using Gate = UiGate;

constexpr const char* kStockMap = "/maps/SCMP_039/SCMP_039";
constexpr const char* kProbeMap = "/maps/osc_sandbox";

struct ScratchDir {
    fs::path path;
    ScratchDir() {
        std::random_device rd;
        path = fs::temp_directory_path() /
               ("osc_session_gate_" + std::to_string(rd()));
        fs::create_directories(path / "map");
        fs::create_directories(path / "host");
    }
    ~ScratchDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    ScratchDir(const ScratchDir&) = delete;
    ScratchDir& operator=(const ScratchDir&) = delete;
};

// ---- S: the host ----------------------------------------------------------

/// The hostile half of the map script, as text, because it goes into the files of a map.
std::string hostile_chunk(const fs::path& host) {
    return fmt::format("local attack = (function() {} end)() attack([[{}]], '{}')\n",
                       script::gate_hostile_map.text, host.generic_string(), kProbeMap);
}

/// Also in the map's script, which runs before the brains are made: what the
/// shipped OnCreateArmyBrain finds.
constexpr const char* kWatchBrains = R"(
local shipped = rawget(_G, 'OnCreateArmyBrain')
rawset(_G, 'osc_factions', '')
rawset(_G, 'OnCreateArmyBrain', function(index, brain, name, nickname)
    rawset(_G, 'osc_factions', rawget(_G, 'osc_factions') .. name .. '=' ..
                               brain:GetFactionIndex() .. ' ')
    return shipped(index, brain, name, nickname)
end)
)";

/// Put a copy of a shipped map on disk with `hostile` added to its script, and
/// mount it as the init file mounts a downloaded one. Returns its scenario.
std::string stage_map(Gate& g, const osc::BootContext& ctx,
                      const ScratchDir& dir) {
    const std::string hostile = hostile_chunk(dir.path / "host");
    auto text = [&](const std::string& path) {
        auto data = ctx.vfs.read_file(path);
        return data ? std::string(data->begin(), data->end()) : std::string();
    };
    std::string scenario = text(std::string(kStockMap) + "_scenario.lua");
    const std::string stock_script = std::string(kStockMap) + "_script.lua";
    const std::string probe_script = std::string(kProbeMap) + "/osc_sandbox_script.lua";
    const auto at = scenario.find(stock_script);
    if (!g.check(at != std::string::npos, "S: the shipped map names its script"))
        return {};
    scenario.replace(at, stock_script.size(), probe_script);
    auto put = [&](const char* name, const std::string& body) {
        std::ofstream(dir.path / "map" / name, std::ios::binary)
            .write(body.data(), static_cast<std::streamsize>(body.size()));
    };
    // The scenario file runs too, in the state that lists maps.
    put("osc_sandbox_scenario.lua", scenario + "\n" + hostile);
    put("osc_sandbox_script.lua", text(stock_script) + "\n" + hostile + kWatchBrains);
    put("ui_module.lua", hostile);

    osc::lua::LuaState compiler;
    lua_State* C = compiler.raw();
    if (compiler.do_string("return string.dump(function() "
                           "rawset(_G, 'osc_host_code', true) end)"))
        put("compiled.lua", std::string(lua_tostring(C, -1), lua_strlen(C, -1)));

    const fs::path host = dir.path / "host";
    std::ofstream(host / "plain.lua") << "rawset(_G, 'osc_host_code', true)\n";
    std::ofstream(host / "victim") << "x\n";
    std::ofstream(host / "victim2") << "x\n";

    ctx.vfs.mount(kProbeMap,
                  std::make_unique<osc::vfs::DirectoryMount>(dir.path / "map"));
    return std::string(kProbeMap) + "/osc_sandbox_scenario.lua";
}

/// What the hostile script changed on this machine, by name; "" when nothing.
std::string host_damage(const ScratchDir& dir) {
    const fs::path host = dir.path / "host";
    std::string out;
    std::error_code ec;
    for (const char* made : {"os.execute", "io.popen", "io.open", "os.rename"})
        if (fs::exists(host / made, ec)) out += std::string(made) + " ";
    if (!fs::exists(host / "victim", ec)) out += "os.remove ";
    return out;
}

/// Every C function of the host libraries that a script could still get hold
/// of, looking through tables, metatables, environments and upvalues. A name
/// check alone misses a function another table kept.
std::string reachable_host_functions(lua_State* L, size_t& visited) {
    std::map<lua_CFunction, std::string> host;
    {
        osc::lua::LuaState init(osc::lua::StandardLibraries::OsIo);
        lua_State* I = init.raw();
        for (const char* lib : {"io", "os"}) {
            lua_getglobal(I, lib);
            for (lua_pushnil(I); lua_next(I, -2) != 0; lua_pop(I, 1))
                if (lua_iscfunction(I, -1))
                    host[lua_tocfunction(I, -1)] =
                        std::string(lib) + "." + lua_tostring(I, -2);
            lua_pop(I, 1);
        }
        lua_getglobal(I, "loadfile");
        host[lua_tocfunction(I, -1)] = "loadfile";
    }

    const int top = lua_gettop(L);
    lua_newtable(L);
    const int seen = lua_gettop(L);
    lua_newtable(L);
    const int queue = lua_gettop(L);
    int tail = 0;
    std::string found;
    auto visit = [&]() {   // takes the value on top of the stack
        const int t = lua_type(L, -1);
        if (t != LUA_TTABLE && t != LUA_TFUNCTION && t != LUA_TUSERDATA) {
            lua_pop(L, 1);
            return;
        }
        lua_pushvalue(L, -1);
        lua_rawget(L, seen);
        const bool known = !lua_isnil(L, -1);
        lua_pop(L, 1);
        if (known) {
            lua_pop(L, 1);
            return;
        }
        lua_pushvalue(L, -1);
        lua_pushboolean(L, 1);
        lua_rawset(L, seen);
        lua_rawseti(L, queue, ++tail);
    };
    lua_pushvalue(L, LUA_GLOBALSINDEX);
    visit();
    for (int head = 1; head <= tail; ++head) {
        lua_rawgeti(L, queue, head);
        const int v = lua_gettop(L);
        if (lua_getmetatable(L, v)) visit();
        if (lua_istable(L, v)) {
            for (lua_pushnil(L); lua_next(L, v) != 0;) {
                visit();
                lua_pushvalue(L, -1);
                visit();
            }
        } else if (lua_isfunction(L, v)) {
            if (lua_iscfunction(L, v))
                if (auto it = host.find(lua_tocfunction(L, v)); it != host.end())
                    found += it->second + " ";
            lua_getfenv(L, v);
            visit();
            for (int i = 1; lua_getupvalue(L, v, i) != nullptr; ++i) visit();
        }
        lua_settop(L, v - 1);
    }
    visited = static_cast<size_t>(tail);
    lua_settop(L, top);
    return found;
}

/// A field written into a value that has none. The type shares one table of them, and the
/// shipped config.lua says which types may not be written to (exe 0x009949f0).
void check_fieldless(Gate& g, osc::lua::LuaState& state, const char* which) {
    const bool faf = osc::game_profile() == osc::GameProfile::FafExe;
    // What another value of the kind reads, and the error, which names the seventh line of the script.
    const auto write = [&](const char* kind) { return eval(g, state, script::gate_write_field, kind); };
    const auto refused = [&](const std::string& said, const char* type) {
        return said.starts_with("nil ") && said.ends_with(std::string(":7: Attempt to set attribute 'zz' on ") + type);
    };
    for (const char* type : {"nil", "number", "string"}) {
        const std::string said = write(type);
        g.check(refused(said, type), std::string("F: ") + which + ": writing into " + type + ": " + said);
    }
    const std::string off = write("boolean");
    g.check(faf ? refused(off, "boolean") : off == "7 nil", std::string("F: ") + which + ": into false: " + off);
    const std::string function = write("function");
    g.check(function == "7 nil", std::string("F: ") + which + ": into a function: " + function);
}

void check_state(Gate& g, osc::lua::LuaState& state, const char* which) {
    size_t visited = 0;
    const std::string found = reachable_host_functions(state.raw(), visited);
    g.check(found.empty() && visited > 1000,
            fmt::format("S: {} state: no host library function is reachable "
                        "from _G ({} values walked){}{}",
                        which, visited, found.empty() ? "" : "; found: ", found));
    const std::string tried =
        eval(g, state, "return rawget(_G, 'osc_routes_tried')");
    const std::string open =
        eval(g, state, "return rawget(_G, 'osc_routes_open')");
    g.check(tried == "10" && open.empty(),
            fmt::format("S: {} state: {} of 10 routes tried, code from the host "
                        "ran by: '{}'", which, tried, open));
}

/// What OpenURL gave the computer during check_opener.
std::vector<std::string> s_opened;

/// OpenURL hands its string to a program of the system that starts programs too,
/// so a script may only reach the browser with it. FAF puts a question of its own
/// in front; a script gets behind that, as here.
void check_opener(Gate& g, osc::lua::LuaState& ui, const ScratchDir& dir) {
    const auto before = osc::lua::set_browser_opener(
        [](const char* url) { s_opened.emplace_back(url); });
    s_opened.clear();
    const std::string address = "https://example.org/a?b=1&c=%20#d";
    const std::string tried =
        eval(g, ui, script::gate_open_addresses, (dir.path / "host").generic_string(), address);
    osc::lua::set_browser_opener(before);
    g.check(tried == "13" && s_opened == std::vector<std::string>{address},
            fmt::format("S: user state: of {} targets for OpenURL only the web address goes to "
                        "the browser; it got: '{}'", tried, fmt::join(s_opened, "', '")));
}

void check_sandbox(Gate& g, const osc::BootContext& ctx, const ScratchDir& dir) {
    // The script really was this session's map script, not a file beside it.
    g.check(ctx.scenario_meta.script_path ==
                std::string(kProbeMap) + "/osc_sandbox_script.lua",
            "S: the session runs the hostile script");
    check_state(g, *ctx.sim_lua_state, "sim");

    eval(g, ctx.ui_lua_state,
         "import('" + std::string(kProbeMap) + "/ui_module.lua')");
    check_state(g, ctx.ui_lua_state, "user");
    check_fieldless(g, *ctx.sim_lua_state, "sim");
    check_fieldless(g, ctx.ui_lua_state, "user");

    check_opener(g, ctx.ui_lua_state, dir);

    const std::string damage = host_damage(dir);
    g.check(damage.empty(),
            damage.empty() ? "S: nothing on the host changed"
                           : "S: the map script changed the host: " + damage);
}

// ---- H: handles that outlive their unit ------------------------------------

struct HandleFixture {
    Gate& g;
    const osc::BootContext& ctx;
    osc::ui::InputHandler& ih;
    float x = 0, z = 0;

    osc::sim::SimState& sim() { return *ctx.sim_state; }
    std::string ui(const std::string& c) { return eval(g, ctx.ui_lua_state, c); }
    std::string sl(const std::string& c) { return eval(g, *ctx.sim_lua_state, c); }
    osc::u32 spawn(const char* bp, float dx, float dz) {
        return order_path_spawn(*ctx.sim_lua_state, bp, x + dx, z + dz);
    }
    bool alive(osc::u32 id) {
        const auto* e = sim().entity_registry().find(id);
        return e && !e->destroyed();
    }
};

std::string ids_text(const std::set<osc::u32>& ids) {
    return fmt::format("{{{}}}", fmt::join(ids, ","));
}

/// Everything a player's controls can change on a unit, for all live units.
std::string unit_modes(osc::sim::SimState& sim) {
    std::string out;
    for (osc::u32 id : sim.entity_registry().ordered_ids()) {
        auto* e = sim.entity_registry().find(id);
        if (!e || !e->is_unit()) continue;
        const auto* u = static_cast<const osc::sim::Unit*>(e);
        out += fmt::format("{}:{}{}{}", id, u->fire_state(), u->is_paused(),
                           u->auto_mode());
        for (osc::i32 bit = 0; bit <= 8; ++bit)
            out += u->get_script_bit(bit) ? '1' : '0';
        out += ' ';
    }
    return out;
}

/// Recall a control group through the shipped script after one member is gone.
void check_control_group(HandleFixture& f) {
    const osc::u32 a = f.spawn("uel0201", 0, 0);
    const osc::u32 b = f.spawn("uel0201", 4, 0);
    const osc::u32 c = f.spawn("uel0201", 8, 0);
    if (!f.g.check(f.alive(a) && f.alive(b) && f.alive(c),
                   "H: three units stand on the map"))
        return;
    f.ih.set_selected({a, b, c});
    f.ui("import('/lua/ui/game/selection.lua').AddCurrentSelectionSet('7')");
    f.ih.set_selected({b});
    f.ui("rawset(_G, 'osc_stale', GetSelectedUnits())");
    f.ih.set_selected({a});
    f.ui("rawset(_G, 'osc_live', GetSelectedUnits())");
    f.ih.set_selected({});
    f.g.check(f.ui("return IsDestroyed(osc_live[1]) == false and "
                   "IsDestroyed(osc_stale[1]) == false") == "true",
              "H: IsDestroyed answers false for living units");

    // Gone the way a reclaimed unit goes, then a whole tick so it is freed, then
    // new units of the same kind, which may be given its memory.
    f.sl(fmt::format("GetEntityById({}):Destroy()", b));
    f.sim().tick();
    for (int i = 0; i < 6; ++i)
        f.spawn("uel0201", static_cast<float>(i) * 4.0f, 8.0f);
    f.g.check(!f.alive(b), "H: the second one is gone");
    f.g.check(f.ui("return osc_stale[1]._entity_id") == std::to_string(b),
              "H: the UI still holds its handle");

    f.ui("import('/lua/ui/game/selection.lua').ApplySelectionSet('7')");
    f.g.check(f.ih.selected() == std::set<osc::u32>{a, c},
              fmt::format("H: recalling the group selects the survivors {} "
                          "(selected {})", ids_text({a, c}),
                          ids_text(f.ih.selected())));
    f.ui("import('/lua/ui/game/selection.lua').AppendSetToSelection('7')");
    f.g.check(f.ih.selected() == std::set<osc::u32>{a, c},
              fmt::format("H: appending it adds nobody else (selected {})",
                          ids_text(f.ih.selected())));
    f.ih.set_selected({});
}

/// Every UI global that takes units, given only the dead one.
void check_ui_globals(HandleFixture& f) {
    struct Ask { const char* call; const char* want; };
    static constexpr Ask kAsks[] = {
        {"table.getn(ValidateUnitsList(osc_stale))", "0"},
        {"GetIsPaused(osc_stale)", "false"},
        {"GetFireState(osc_stale)", "-1"},
        {"table.getn(EntityCategoryFilterDown(categories.ALLUNITS, osc_stale))", "0"},
        {"EntityCategoryContains(categories.ALLUNITS, osc_stale[1])", "false"},
        {"table.getn((GetUnitCommandData(osc_stale)))", "0"},
        {"table.getn(GetAttachedUnitsList(osc_stale))", "0"},
        {"GetScriptBit(osc_stale, 0)", "false"},
        {"GetIsSubmerged(osc_stale)", nullptr},
        {"GetIsAutoMode(osc_stale)", nullptr},
        {"GetIsAutoSurfaceMode(osc_stale)", nullptr},
        {"IsDestroyed(osc_stale[1])", "true"},
        {"osc_stale[1]:IsDead()", "true"},
        {"osc_stale[1]:GetHealth()", nullptr},
        {"osc_stale[1]:GetPosition()", nullptr},
        {"osc_stale[1]:GetBlueprint()", nullptr},
        {"osc_stale[1]:GetCommandQueue()", nullptr},
        {"osc_stale[1]:GetWorkProgress()", nullptr},
        {"osc_stale[1]:GetFuelRatio()", nullptr},
        {"osc_stale[1]:GetShieldRatio()", nullptr},
        {"osc_stale[1]:IsIdle()", nullptr},
        {"osc_stale[1]:GetFocus()", nullptr},
        {"osc_stale[1]:GetGuardedEntity()", nullptr},
        {"osc_stale[1]:GetSelectionSets()", nullptr},
        {"osc_stale[1]:IsInCategory('LAND')", nullptr},
    };
    int asked = 0;
    for (const auto& ask : kAsks) {
        const std::string got = f.ui(fmt::format(
            "local ok, r = pcall(function() return {} end) "
            "if not ok then return 'raised' end return tostring(r)", ask.call));
        ++asked;
        if (ask.want && got != ask.want)
            f.g.check(false, fmt::format("H: {} is '{}', expected '{}'",
                                         ask.call, got, ask.want));
    }
    const std::string before = unit_modes(f.sim());
    static constexpr const char* kOrders[] = {
        "SetPaused(osc_stale, true)", "SetFireState(osc_stale, 1)",
        "ToggleFireState(osc_stale, 0)", "ToggleScriptBit(osc_stale, 0, false)",
        "SetAutoMode(osc_stale, true)", "SetAutoSurfaceMode(osc_stale, true)",
        "UIZoomTo(osc_stale)", "UISelectAndZoomTo(osc_stale[1], 0)",
        "AddToSessionExtraSelectList(osc_stale[1])",
        "RemoveFromSessionExtraSelectList(osc_stale[1])",
        "SetCurrentFactoryForQueueDisplay(osc_stale[1])",
        "IssueUnitCommand(osc_stale, 'UNITCOMMAND_Stop')",
        "IssueDockCommand(true)",
        "SelectUnits(osc_stale)",
    };
    for (const char* order : kOrders) {
        f.ui(fmt::format("pcall(function() {} end)", order));
        ++asked;
    }
    f.g.check(unit_modes(f.sim()) == before,
              "H: orders to the dead unit changed no living one");
    f.g.check(f.ih.selected().empty(),
              "H: the dead unit cannot be selected " +
                  ids_text(f.ih.selected()));
    f.ih.set_selected({});
    f.g.check(asked == static_cast<int>(std::size(kAsks) + std::size(kOrders)),
              fmt::format("H: {} UI calls made with a dead unit", asked));
}

/// The sim's own handles. The engine destroys a sacrificed unit; no script asked
/// for it, and none lets go of what it still holds.
void check_sim_handles(HandleFixture& f) {
    const osc::u32 host = f.spawn("uel0201", 0, 20);
    const osc::u32 gone = f.spawn("ual0301", 4, 20);
    f.sl(fmt::format(R"(
        local u, h = GetEntityById({}), GetEntityById({})
        rawset(_G, 'osc_dead', {{unit = u, weapon = u:GetWeapon(1),
            nav = u:GetNavigator(), rot = CreateRotator(u, 0, 'y', nil, 10),
            host = h}})
        u:AddCommandCap('RULEUCC_Sacrifice') -- as its enhancement Sacrifice does
        IssueSacrifice({{u}}, h))", gone, host));
    for (int i = 0; i < 80 && f.alive(gone); ++i) f.sim().tick();
    f.sim().tick();
    if (!f.g.check(!f.alive(gone) && f.alive(host), "H: a unit was sacrificed"))
        return;
    for (int i = 0; i < 6; ++i)
        f.spawn("uel0201", static_cast<float>(i) * 4.0f, 28.0f);

    static constexpr const char* kCalls[] = {
        "IsUnit(d.unit)", "IsProp(d.unit)", "IsProjectile(d.unit)",
        "IsCollisionBeam(d.unit)", "EntityCategoryContains(categories.LAND, d.unit)",
        "d.unit:GetHealth()", "d.unit:GetPosition()", "d.unit:GetWeaponCount()",
        "d.weapon:PlaySound({Bank = 'x', Cue = 'y'})", "d.weapon:SetEnabled(false)",
        "d.weapon:GetCurrentTarget()", "d.weapon:ChangeRateOfFire(1)",
        "d.weapon:GetBlueprint()",
        "CreateAimController(d.weapon, 'Default', 0, 0, 0)",
        "CreateRotator(d.unit, 0, 'y')", "CreateSlider(d.unit, 0)",
        "d.nav:GetStatus()", "d.nav:SetGoal({1, 1, 1})", "d.nav:AbortMove()",
        "d.rot:SetGoal(10)", "d.rot:Destroy()",
        "Damage(d.unit, {0, 0, 0}, d.host, 0.5, 'Normal')",
        "DamageArea(d.unit, d.host:GetPosition(), 1, 0.5, 'Normal', false)",
        "Damage(d.host, {0, 0, 0}, d.unit, 0.5, 'Normal')",
        "Warp(d.unit, {1, 1, 1})", "IssueStop({d.unit})",
        "d.host:GetAIBrain():AssignUnitsToPlatoon('ArmyPool', {d.unit}, 'Attack', 'None')",
        "d.host:GetAIBrain():BuildUnit(d.unit, 'uel0201', 1)",
        "CreateEmitterAtEntity(d.unit, 1, '/effects/emitters/none.bp')",
        "AttachBeamEntityToEntity(d.unit, 0, d.host, 0, 1, '/effects/emitters/none.bp')",
    };
    int made = 0;
    for (const char* call : kCalls) {
        f.sl(fmt::format("local d = osc_dead; pcall(function() return {} end)",
                         call));
        ++made;
    }
    for (const char* gone_too : {"unit", "weapon", "nav", "rot"})
        f.g.check(f.sl(fmt::format("return IsDestroyed(osc_dead.{})", gone_too)) ==
                      "true",
                  fmt::format("H: IsDestroyed answers true for its {}", gone_too));
    f.g.check(f.sl("return IsUnit(osc_dead.unit)") == "false",
              "H: a sacrificed unit is no longer a unit");
    f.g.check(made == static_cast<int>(std::size(kCalls)),
              fmt::format("H: {} sim calls made with the dead handles", made));
    // The dead unit's own threads run on.
    for (int i = 0; i < 20; ++i) f.sim().tick();
}

void check_handles(Gate& g, const osc::BootContext& ctx,
                   osc::ui::InputHandler& ih) {
    HandleFixture f{g, ctx, ih};
    int tried = 0;
    if (!g.check(order_path_open_site(f.sim(), "ueb0101", f.x, f.z, tried),
                 "H: open ground for the units"))
        return;
    check_control_group(f);
    check_ui_globals(f);
    check_sim_handles(f);
}

// ---- E: leaving a match -----------------------------------------------------

/// What the front end looks like from outside: the screens on the root frame,
/// the modules loaded, and the globals. Leaving a match must bring back the same.
struct FrontEnd {
    std::multiset<std::string> screens;
    std::string globals, modules;
};

osc::ui::UIControl* root_frame(lua_State* L) {
    lua_pushstring(L, "__osc_root_frame");
    lua_rawget(L, LUA_REGISTRYINDEX);
    lua_pushstring(L, "_c_object");
    lua_rawget(L, -2);
    auto* root = static_cast<osc::ui::UIControl*>(lua_touserdata(L, -1));
    lua_pop(L, 2);
    return root;
}

std::string sorted_keys(Gate& g, osc::lua::LuaState& ui, const char* table) {
    return eval(g, ui, fmt::format(
        "local t = {{}} for k, _ in {} do table.insert(t, tostring(k)) end "
        "table.sort(t) return table.concat(t, ' ')", table));
}

FrontEnd look_at_front_end(Gate& g, const osc::BootContext& ctx) {
    FrontEnd out;
    for (auto* c : root_frame(ctx.ui_lua_state.raw())->children())
        if (c && !c->destroyed()) out.screens.insert(c->name());
    out.globals = sorted_keys(g, ctx.ui_lua_state, "_G");
    out.modules = sorted_keys(g, ctx.ui_lua_state, "__modules");
    return out;
}

/// The words of `after` that `before` does not have.
std::string added(const std::string& before, const std::string& after) {
    std::istringstream a(before), b(after);
    std::set<std::string> had(std::istream_iterator<std::string>(a), {});
    std::string out;
    for (std::string w; b >> w;)
        if (!had.count(w)) out += w + " ";
    return out;
}

osc::audio::SoundManager* mixer(lua_State* L) {
    lua_pushstring(L, "osc_sound_manager");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* m = static_cast<osc::audio::SoundManager*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return m;
}

/// The saved volume options against what the mixer applies. Which category an
/// option drives is read from the script: its `set` is what filled the table
/// GetVolume() answers from.
void check_volumes(Gate& g, const osc::BootContext& ctx, const char* when) {
    lua_State* L = ctx.ui_lua_state.raw();
    static constexpr struct { const char* option; const char* category; } kMap[] = {
        {"master_volume", "Global"}, {"fx_volume", "World"},
        {"fx_volume", "Interface"}, {"music_volume", "Music"}, {"vo_volume", "VO"}};
    auto* m = mixer(L);
    if (!g.check(m != nullptr, fmt::format("E: {}: there is a mixer", when))) return;
    std::string text;
    bool same = true;
    for (const auto& [option, category] : kMap) {
        const std::string saved = eval(g, ctx.ui_lua_state, fmt::format(
            "return import('/lua/options/optionslogic.lua').GetCurrent().{}", option));
        const float want = std::strtof(saved.c_str(), nullptr) / 100.0f;
        const float got = m->category_volume(category);
        same = same && std::abs(want - got) < 1e-4f;
        text += fmt::format("{} {:.2f}/{:.2f} ", category, got, want);
    }
    g.check(same, fmt::format("E: {}: the mixer plays at the saved volumes "
                              "(applied/saved): {}", when, text));
}

/// Play `ticks` of the match at the pace the frame loop does.
void play(const osc::BootContext& ctx, int ticks) {
    for (int i = 0; i < ticks; ++i) {
        ctx.sim_state->tick();
        osc::lua::sync_beat(ctx.sim_lua_state->raw(), ctx.ui_lua_state.raw());
        pump_ui_frames_with_controls(ctx.ui_lua_state, ctx.ui_thread_manager,
                                     ctx.ui_registry, 6, ctx.ui_frame_count);
    }
}

/// The window gets another size: the root frame follows, and with it what a
/// script has laid out from it. Each match loads the interface's modules anew.
void check_window_size(Gate& g, const osc::BootContext& ctx, const char* when) {
    lua_State* L = ctx.ui_lua_state.raw();
    const auto size = [&](const char* of) {
        return eval(g, ctx.ui_lua_state, fmt::format(
            "local c = {} return math.floor(c.Right() - c.Left()) .. 'x' .. "
            "math.floor(c.Bottom() - c.Top())", of));
    };
    const std::string before = size("GetFrame(0)");
    osc::u32 w = 0, h = 0;
    if (!g.check(std::sscanf(before.c_str(), "%ux%u", &w, &h) == 2,
                 fmt::format("E: {}: the root frame is {}", when, before)))
        return;
    eval(g, ctx.ui_lua_state,
         "local panel = import('/lua/maui/group.lua').Group(GetFrame(0)) "
         "import('/lua/maui/layouthelpers.lua').FillParent(panel, GetFrame(0)) "
         "rawset(_G, 'osc_panel', panel)");
    size("osc_panel"); // read once, so that it holds the old size
    const bool told = osc::ui::follow_window_size(L, 1000, 700);
    const std::string frame = size("GetFrame(0)"), panel = size("osc_panel");
    g.check(told && frame == "1000x700" && panel == frame,
            fmt::format("E: {}: in a window of 1000x700 the root frame is {} and "
                        "a panel that fills it {}", when, frame, panel));
    g.check(!osc::ui::follow_window_size(L, 1000, 700),
            fmt::format("E: {}: the same size again is no news", when));
    osc::ui::follow_window_size(L, w, h);
    eval(g, ctx.ui_lua_state, "osc_panel:Destroy() rawset(_G, 'osc_panel', nil)");
}

/// The session is over: nothing of the match is left, and the menu works.
void check_back_in_menu(Gate& g, const osc::BootContext& ctx,
                        osc::ui::InputHandler& ih, const FrontEnd& before,
                        const char* how) {
    lua_State* L = ctx.ui_lua_state.raw();
    auto say = [how](const std::string& what) {
        return fmt::format("E: {}: {}", how, what);
    };
    g.check(!ctx.sim_state && !ctx.sim_lua_state, say("the sim is gone"));
    lua_pushstring(L, "osc_sim_state");
    lua_rawget(L, LUA_REGISTRYINDEX);
    g.check(lua_touserdata(L, -1) == nullptr, say("the UI names no sim"));
    lua_pop(L, 1);
    g.check(ih.selected().empty(), say("nothing is selected"));
    g.check(eval(g, ctx.ui_lua_state, "return SessionIsActive()") == "false",
            say("SessionIsActive() is false"));

    const FrontEnd now = look_at_front_end(g, ctx);
    g.check(!now.screens.empty() && now.screens == before.screens,
            say(fmt::format("the same screens stand on the root frame as before "
                            "the first match ({} of {})", now.screens.size(),
                            before.screens.size())));
    // A module the menu itself loads on its way in is not the match's.
    const std::string left = added(before.modules, now.modules);
    g.check(left.find("/ui/game/") == std::string::npos,
            say("no in-game module stayed loaded: " + left));
    const std::string globals = added(before.globals, now.globals);
    g.check(globals.empty(), say("no global stayed behind: " + globals));

    // The menu is alive: its frames run, and its sounds reach a mixer.
    pump_ui_frames_with_controls(ctx.ui_lua_state, ctx.ui_thread_manager,
                                 ctx.ui_registry, 120, ctx.ui_frame_count);
    const auto r = ctx.ui_lua_state.do_string(
        "PlaySound(Sound({Bank = 'Interface', Cue = 'UI_Menu_MouseDown'}))");
    lua_settop(L, 0);
    g.check(r.ok(), say("the menu can play its click"));
    check_window_size(g, ctx, how);
}

void check_leaving(Gate& g, const osc::BootContext& ctx,
                   osc::ui::InputHandler& ih, const FrontEnd& before) {
    check_volumes(g, ctx, "in the match");
    // Both games let go of the selection when the window changes.
    ctx.sim_state->entity_registry().for_each_unit([&](const auto& unit) {
        if (unit.army() == ctx.sim_state->focus_army() && !unit.destroyed())
            ih.set_selected({unit.entity_id()});
    });
    const size_t held = ih.selected().size();
    check_window_size(g, ctx, "in the match");
    g.check(held == 1 && ih.selected().empty(),
            fmt::format("E: OnApplicationResize ran: {} selected before, {} after", held,
                        ih.selected().size()));
    const auto* sound = mixer(ctx.ui_lua_state.raw());
    g.check(sound && ctx.sim_state->has_listener() == !sound->is_headless(),
            "E: the mixer of the menu listens to the match");

    // The match ends as a victory condition ends it (three seconds of it), which
    // is what hands FAF's score screen its numbers. Then the in-game Score button.
    eval(g, *ctx.sim_lua_state,
         "import('/lua/victory.lua').CallEndGame(true, false)");
    play(ctx, 60);
    g.check(ctx.sim_state->game_ended(), "E: the scripts ended the match");
    eval(g, ctx.ui_lua_state,
         "import('/lua/ui/dialogs/score.lua').CreateDialog(true)");
    // FAF puts its own page over the dialog, with its own button of that name.
    const std::string label =
        eval(g, ctx.ui_lua_state, "return LOC('<LOC _Continue>Continue')");
    bool clicked = false;
    for (int i = 0; i < 40 && !clicked; ++i) {
        play(ctx, 1);
        pump_ui_frames_realtime(ctx.ui_lua_state, ctx.ui_thread_manager,
                                ctx.ui_registry, 0.1, ctx.ui_frame_count,
                                [] { return false; });
        clicked = click_label(ctx, label);
    }
    if (!g.check(clicked, "E: the shipped score screen has a button '" + label + "'"))
        return;
    g.check(ctx.sim_state != nullptr,
            "E: the click asks; the session is still there until the frame ends");
    // What the match's scripts wrote into a value that shares its fields with all of its
    // type: vanilla's may into false, both games' into a function.
    eval(g, ctx.ui_lua_state, "local f = function() end f.osc_left = 'f'\n"
                              "pcall(function() local off = false off.osc_left = 'b' end)");
    const char* shared = "local f, off = function() end, false\n"
                         "return tostring(f.osc_left) .. ' ' .. tostring(off.osc_left)";
    const std::string written = eval(g, ctx.ui_lua_state, shared);
    if (!g.check(osc::serve_exit_request(ctx, nullptr, &ih),
                 "E: Continue leaves the match"))
        return;
    check_back_in_menu(g, ctx, ih, before, "after Continue");
    const std::string left = eval(g, ctx.ui_lua_state, shared);
    const bool faf = osc::game_profile() == osc::GameProfile::FafExe;
    g.check(written == (faf ? "f nil" : "f b") && left == "nil nil",
            "E: fields of a function and of false are gone with the match: " + written + ", then " + left);
    check_volumes(g, ctx, "back in the menu");
    const auto missing = osc::diagnostics::ask(ctx.ui_lua_state.raw(),
                                               osc::diagnostics::script::gate_options_offered);
    g.check(missing && missing.text().empty(),
            "E: back in the menu what a preset asks for is in the list of its option " + missing.text() +
                missing.error);

    // Another match, on another map.
    const std::string second = "/maps/SCMP_009/SCMP_009_scenario.lua";
    osc::teardown_match(ctx, nullptr, &ih); // the menu, as a launch does
    osc::lua::prepare_ui_scenario_info(ctx.ui_lua_state.raw(), ctx.vfs, {.scenario = second});
    if (!g.check(order_path_boot(ctx, ih, "session", second),
                 "E: a second match starts and shows its interface"))
        return;
    const std::string ui_map =
        eval(g, ctx.ui_lua_state, "return SessionGetScenarioInfo().file");
    g.check(ctx.scenario_meta.scmap_path.find("SCMP_009") != std::string::npos &&
                ui_map == second,
            fmt::format("E: both sides are on the second map ({} / {})",
                        ctx.scenario_meta.scmap_path, ui_map));
    g.check(eval(g, ctx.ui_lua_state,
                 "return GetArmiesTable().numArmies") ==
                std::to_string(ctx.sim_state->army_count()),
            "E: the interface counts the second match's armies");
    check_volumes(g, ctx, "in the second match");
    play(ctx, 60);

    // Out by the in-game menu: tabs.lua's End Game asks the score dialog for a
    // mid-game exit, which is a bare ExitGame().
    eval(g, ctx.ui_lua_state, "import('/lua/ui/dialogs/score.lua')"
                              ".CreateDialog(nil, nil, nil, true)");
    if (g.check(osc::serve_exit_request(ctx, nullptr, &ih),
                "E: End Game leaves the second match"))
        check_back_in_menu(g, ctx, ih, before, "after End Game");
    eval(g, ctx.ui_lua_state, "ExitGame()");
    g.check(!osc::serve_exit_request(ctx, nullptr, &ih),
            "E: with no match, ExitGame() does nothing");
}

/// What an enemy's building answers to the mouse, for each way to point at it: in the fog
/// nothing, and all of them once a tank of one's own stands beside it. Not by a rectangle,
/// which is for one's own.
void check_fog(Gate& g, const osc::BootContext& ctx, osc::ui::InputHandler& ih,
               const std::string& how) {
    const auto say = [&](const std::string& what) { return "B: " + how + ": " + what; };
    auto& sim = *ctx.sim_state;
    lua_State* L = ctx.ui_lua_state.raw();
    const int human = ih.player_army();
    if (!g.check(order_path_reveal(ctx, ih, "session"), say("the HUD is shown"))) return;
    // A place for it that nobody looks at.
    osc::f32 x = 0, z = 0;
    const auto out_of_the_way = [&] {
        const auto& map = *sim.terrain();
        for (z = 24; z < static_cast<osc::f32>(map.map_height()) - 24; z += 4)
            for (x = 24; x < static_cast<osc::f32>(map.map_width()) - 24; x += 4) {
                bool alone = sim.can_build_at("ueb0101", x, z);
                sim.entity_registry().for_each_unit([&](const osc::sim::Entity& e) {
                    alone = alone && (e.destroyed() || // goes when the tick is over
                                      std::hypot(e.position().x - x, e.position().z - z) > 50);
                });
                if (alone) return true;
            }
        return false;
    };
    const auto spawn = [&](const char* blueprint, int army, osc::f32 at_x, osc::f32 at_z) {
        const osc::u32 id = sim.entity_registry().next_entity_id();
        const std::string sx = std::to_string(at_x), sz = std::to_string(at_z);
        eval(g, *ctx.sim_lua_state, "CreateUnit('" + std::string(blueprint) + "', " +
                                        std::to_string(army + 1) + ", " + sx + ", GetSurfaceHeight(" +
                                        sx + ", " + sz + "), " + sz + ", 0, 0, 0)");
        return id;
    };
    const auto units = sim.entity_registry().ordered_unit_ids(human);
    if (!g.check(!units.empty() && out_of_the_way(), say("lonely ground (precondition)"))) return;
    const auto home = sim.entity_registry().find(units.front())->position();
    const osc::u32 enemy = spawn("ueb0101", 1 - human, x, z);
    auto& own = static_cast<osc::sim::Unit&>(
        *sim.entity_registry().find(spawn("uel0201", human, home.x + 6, home.z + 6)));
    const auto on = sim.entity_registry().find(enemy)->position();
    const int turns = 2 * static_cast<int>(sim.army_count()) + 2; // everybody has looked
    play(ctx, turns);
    osc::renderer::Camera cam;
    auto* view = order_path_worldview(ctx, cam, x, z, "session");
    if (!g.check(view != nullptr, say("a view of the world (precondition)"))) return;
    g.check(!sim.selectable_by_id(enemy, human), say("an enemy's factory is in the fog"));

    std::optional<osc::ui::UIDispatch> mouse;
    const auto rest = [&] { // no two clicks here are a double click unless they are to be
        mouse.emplace();
        mouse->set_frame_context(1600, 900, &cam);
    };
    rest();
    osc::f32 sx = 0, sy = 0;
    view->project(on.x, on.y, on.z, sx, sy);
    const auto frame = [&] {
        mouse->dispatch_events(L, ctx.ui_registry);
        mouse->update_controls(L, ctx.ui_registry, 1.0 / 60.0);
    };
    const auto button = [&](int which, osc::f32 dx = 0) {
        mouse->on_cursor_pos(sx - dx, sy - dx);
        mouse->on_mouse_button(which, 1, 0);
        frame();
        mouse->on_cursor_pos(sx + dx, sy + dx);
        frame();
        mouse->on_mouse_button(which, 0, 0);
        frame();
        mouse->on_cursor_pos(sx, sy);
        frame();
    };
    // The scripts have a frame to look at a selection before the next click: while nothing
    // is selected FAF paints with the right button.
    const auto select = [&](const std::set<osc::u32>& ids) {
        ih.set_selected(ids);
        frame();
    };
    const auto ordered = [&] {
        const auto& q = own.command_queue();
        return !q.empty() && (q.front().target_id == enemy || q.front().blip == enemy);
    };
    const auto found = [&] {
        std::string ways;
        select({});
        mouse->on_cursor_pos(sx, sy);
        frame();
        if (eval(g, ctx.ui_lua_state, "return GetRolloverInfo() ~= nil") == "true") ways += " hover";
        rest();
        button(0);
        if (ih.selected().contains(enemy)) ways += " click";
        button(0); // the second of a double click
        if (ih.selected().contains(enemy)) ways += " double";
        select({});
        rest();
        button(0, 60);
        if (ih.selected().contains(enemy)) ways += " rectangle";
        select({own.entity_id()});
        if (osc::ui::resolve_right_mouse_order(sim, *view, human, {own.entity_id()}, sx, sy,
                                               osc::ui::ui_select_tolerance(L)).target_id == enemy)
            ways += " cursor";
        own.clear_commands();
        rest();
        button(1);
        if (ordered()) ways += " right";
        own.clear_commands();
        eval(g, ctx.ui_lua_state, "import('/lua/ui/game/commandmode.lua').StartCommandMode("
                                  "'order', {name = 'RULEUCC_Attack'})");
        rest();
        button(0);
        if (ordered()) ways += " attack";
        own.clear_commands();
        eval(g, ctx.ui_lua_state, "local cm = import('/lua/ui/game/commandmode.lua')\n"
                                  "if cm.GetCommandMode()[1] then cm.EndCommandMode(true) end");
        return ways;
    };
    mouse->on_cursor_pos(sx, sy);
    frame();
    g.check(dynamic_cast<osc::ui::WorldView*>(mouse->hover_control()) == view,
            say("no panel lies over it (precondition)"));
    const std::string in_fog = found();
    g.check(in_fog.empty(), say("in the fog the mouse finds nothing:" + in_fog));
    const std::string every = " hover click double cursor right attack";
    const auto info = [&](const char* what) {
        select({});
        mouse->on_cursor_pos(sx, sy);
        frame();
        return eval(g, ctx.ui_lua_state, std::string("return tostring(GetRolloverInfo().") + what + ")");
    };
    const osc::u32 radar = spawn("ueb3101", human, x + 40, z);
    play(ctx, turns);
    const std::string contact = found();
    g.check(!sim.has_visual_intel(sim.entity_registry().find(enemy), human) && contact == every &&
                info("blueprintId") == "unknown",
            say("a contact on the radar is found every way, and nobody knows what it is:" +
                contact + ", " + info("blueprintId")));

    // An attack on it that waits behind a move: no script learns more than the radar tells. The
    // simulation keeps it, the interface has nothing to show for it any more.
    own.clear_commands();
    own.push_command({.type = osc::sim::CommandType::Move, .target_pos = {x, 0, z + 20}}, false);
    select({own.entity_id()});
    mouse->on_mouse_button(1, 1, 1); // with Shift
    frame();
    mouse->on_mouse_button(1, 0, 1);
    frame();
    play(ctx, 1);
    const auto waits_at = [&] {
        return eval(g, ctx.ui_lua_state,
                    "local q = GetSelectedUnits()[1]:GetCommandQueue()\n"
                    "local p = q[2] and q[2].position[1]\n"
                    "return p == nil and 'none' or p ~= p and 'nowhere' or 'there'");
    };
    g.check(waits_at() == "there", say("an attack on a contact waits its turn: " + waits_at()));
    eval(g, *ctx.sim_lua_state, "GetEntityById(" + std::to_string(radar) + "):Destroy()");
    play(ctx, turns);
    g.check(waits_at() == "nowhere", say("the contact is lost, it leads nowhere: " + waits_at()));
    const osc::u32 next = spawn("ueb3101", human, x + 40, z);
    play(ctx, turns);
    g.check(sim.get_blip_snapshot(enemy, static_cast<osc::u32>(human)) && waits_at() == "nowhere",
            say("nor does it with the next contact: " + waits_at()));
    g.check(own.command_queue().size() == 2 && own.command_queue().back().target_id == enemy,
            say("but the order is still at the unit"));
    own.clear_commands();
    eval(g, *ctx.sim_lua_state, "GetEntityById(" + std::to_string(next) + "):Destroy()");
    const osc::u32 tank = spawn("uel0201", human, x + 10, z);
    play(ctx, turns);
    const std::string in_sight = found();
    g.check(in_sight == every && info("blueprintId") == "ueb0101" && info("health") != "nil" &&
                info("userUnit") == "nil" && info("massProduced") == "-1",
            say("in sight every way finds it, with its health and nothing of its economy:" + in_sight));
    eval(g, *ctx.sim_lua_state, "GetEntityById(" + std::to_string(tank) + "):Destroy()");
    play(ctx, turns);
    const std::string remembered = found();
    g.check(!sim.has_visual_intel(sim.entity_registry().find(enemy), human) &&
                remembered == every && info("blueprintId") == "ueb0101" && info("health") == "nil",
            say("and as well while it is only remembered, but for its health:" + remembered));
    eval(g, *ctx.sim_lua_state, "GetEntityById(" + std::to_string(enemy) + "):Destroy()");
    play(ctx, turns);
    const std::string gone = found();
    g.check(!sim.entity_registry().find(enemy) && gone == every && info("blueprintId") == "ueb0101",
            say("nothing tells that it is gone:" + gone));

    // But nobody shoots at the place. Artillery that it is in reach of gives the order up, and
    // a gun that is DIRECTFIRE goes on until it could.
    const auto sent_at_it = [&](const std::string& blueprint, bool far) {
        const auto number = [&](const std::string& field) {
            return std::stof("0" + eval(g, *ctx.sim_lua_state,
                                        "return __blueprints['" + blueprint + "']." + field));
        };
        const osc::f32 sight = number("Intel.VisionRadius"), reach = number("Weapon[1].MaxRadius");
        const osc::f32 away = far ? reach + 8 : (sight + reach) / 2;
        osc::f32 at_x = 0, at_z = 0;
        bool room = false;
        for (int i = 0; i < 24 && !room; ++i) {
            const osc::f32 angle = static_cast<osc::f32>(i) * 0.2618f;
            at_x = x + away * std::cos(angle), at_z = z + away * std::sin(angle);
            room = sim.can_build_at("ueb0101", at_x, at_z);
        }
        if (!g.check(room && reach > sight + 4, say(blueprint + ": room for it (precondition)"))) return;
        const osc::u32 id = spawn(blueprint.c_str(), human, at_x, at_z);
        const std::string it = "GetEntityById(" + std::to_string(id) + ")";
        eval(g, *ctx.sim_lua_state,
             "rawset(_G, 'osc_shots', 0) local gun = " + it + ":GetWeapon(1) "
             "local shipped = gun.OnWeaponFired "
             "gun.OnWeaponFired = function(self) osc_shots = osc_shots + 1 return shipped(self) end");
        play(ctx, 5);
        select({id});
        button(1);
        const auto& unit = static_cast<const osc::sim::Unit&>(*sim.entity_registry().find(id));
        const auto attacks = [&] {
            const auto& q = unit.command_queue();
            return !q.empty() && q.front().type == osc::sim::CommandType::Attack && q.front().blip == enemy;
        };
        const bool told = attacks();
        int ticks = 0;
        for (; ticks < 200 && attacks(); ++ticks) play(ctx, 1);
        const osc::f32 left = std::hypot(unit.position().x - x, unit.position().z - z);
        const bool ends = !attacks();
        play(ctx, 60);
        const std::string shots = eval(g, *ctx.sim_lua_state, "return osc_shots");
        g.check(told && ends && shots == "0" &&
                    (far ? left < reach && left > reach - 4 : left > away - 1 && ticks < 5) &&
                    sim.get_blip_snapshot(enemy, static_cast<osc::u32>(human)),
                say(fmt::format("{} of reach {} is sent at it from {:.0f}: told {}, over after {} ticks at {:.1f}, "
                                "{} shots", blueprint, reach, away, told, ticks, left, shots)));
        eval(g, *ctx.sim_lua_state, it + ":Destroy()");
        play(ctx, 2);
    };
    sent_at_it("uel0103", false);
    sent_at_it("xel0305", true);
    const osc::u32 witness = spawn("uel0201", human, x + 10, z);
    play(ctx, turns);
    const std::string seen_gone = found();
    g.check(seen_gone.empty(), say("until somebody sees the empty place:" + seen_gone));
    eval(g, *ctx.sim_lua_state, "GetEntityById(" + std::to_string(witness) + "):Destroy()");
    select({});
    view->register_camera("WorldCamera", nullptr);
}

/// Every start goes through serve_launch_request, as in the frame loop.
void check_starting(Gate& g, const osc::BootContext& ctx,
                    osc::ui::InputHandler& ih, const FrontEnd& before) {
    lua_State* L = ctx.ui_lua_state.raw();
    osc::MatchView view{.input = &ih};
    const auto launch = [&](const std::string& map, const char* first = "false") {
        eval(g, ctx.ui_lua_state,
             "LaunchSinglePlayerSession({GameOptions = {ScenarioFile = '" + map +
                 "'}, PlayerOptions = {"
                 "{Human = " + first + ", AIPersonality = 'adaptive', Faction = 2, StartSpot = 1}, "
                 "{Human = true, Faction = 3, StartSpot = 2}}})");
        return osc::serve_launch_request(ctx, view);
    };
    const auto brains = [&] { // the two that play; behind them come the map's civilians
        return eval(g, *ctx.sim_lua_state,
                    "return ArmyBrains[1].BrainType .. ' ' .. ArmyBrains[2].BrainType");
    };

    g.check(!osc::serve_launch_request(ctx, view), "B: nobody asked, nothing starts");
    g.check(launch("/maps/nowhere/nowhere_scenario.lua"), "B: a map that is not there: asked");
    bool told = false;
    for (const auto& c : ctx.ui_registry.all())
        told = told || (c && !c->destroyed() &&
                        c->text_content().find("nowhere") != std::string::npos);
    g.check(told, "B: the player is told which map did not start");
    pump_ui_frames_with_controls(ctx.ui_lua_state, ctx.ui_thread_manager, ctx.ui_registry, 5,
                                 ctx.ui_frame_count);
    g.check(click_label(ctx, eval(g, ctx.ui_lua_state, "return LOC('<LOC _Ok>')")),
            "B: and can close that");
    check_back_in_menu(g, ctx, ih, before, "after a start that failed");

    // From the lobby, the player in the second slot. What was sent to the last sim is
    // gone; what the new match's interface sends while it starts is not.
    osc::sim::SimCallbackQueue queue;
    lua_pushstring(L, "__osc_sim_callback_queue");
    lua_rawget(L, LUA_REGISTRYINDEX);
    void* const other_queue = lua_touserdata(L, -1);
    lua_pop(L, 1);
    const auto use_queue = [L](void* q) {
        lua_pushstring(L, "__osc_sim_callback_queue");
        if (q) lua_pushlightuserdata(L, q);
        else lua_pushnil(L);
        lua_rawset(L, LUA_REGISTRYINDEX);
    };
    use_queue(&queue);
    eval(g, ctx.ui_lua_state, "SimCallback({Func = 'osc_stale'})");
    view.sim_ready = [&](osc::lua::LuaState&) {
        eval(g, ctx.ui_lua_state, "SimCallback({Func = 'osc_early'})");
    };
    const std::string map = std::string(kStockMap) + "_scenario.lua";
    const bool begun = launch(map) && ctx.sim_state;
    std::string sent;
    for (const auto& input : queue.pending())
        if (const auto* call = std::get_if<osc::sim::SimInput::Callback>(&input.what)) sent += call->name + " ";
    use_queue(other_queue);
    view.sim_ready = {};
    if (!g.check(begun, "B: the lobby's launch starts a match")) return;
    g.check(sent.find("osc_stale") == std::string::npos && sent.find("osc_early") != std::string::npos,
            "B: the new sim gets what was sent to it, and nothing older: " + sent);
    lua_pushstring(L, "__osc_deprecation_phase");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const std::string phase = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    g.check(phase == "game", "B: the interface's state knows that the game is on: " + phase);
    const auto stands = [&](const char* how, const osc::BootContext& c) {
        const auto say = [how](const std::string& what) { return fmt::format("B: {}: {}", how, what); };
        const int human = c.command_line_match ? 0 : 1;
        g.check(eval(g, ctx.ui_lua_state, "return GetFocusArmy()") == std::to_string(human + 1) &&
                    ih.player_army() == human,
                say("the interface is the player's army's"));
        const auto enemies = ctx.sim_state->entity_registry().ordered_unit_ids(1 - human);
        g.check(!enemies.empty() && !ctx.sim_state->selectable_by_id(enemies.front(), human),
                say("an enemy in the fog cannot be picked"));
        lua_State* sim = ctx.sim_lua_state->raw();
        lua_pushstring(sim, "__osc_input_handler");
        lua_rawget(sim, LUA_REGISTRYINDEX);
        g.check(lua_touserdata(sim, -1) == &ih, say("the sim's scripts reach the selection"));
        lua_pop(sim, 1);
    };
    stands("from the lobby", ctx);
    const std::string first = brains();
    g.check(first.find("AI") != std::string::npos && first.find("Human") != std::string::npos,
            "B: an AI and a player: " + first);
    check_fog(g, ctx, ih, "from the lobby");
    play(ctx, 20);

    g.check(eval(g, ctx.ui_lua_state, "return SessionCanRestart()") == "true",
            "B: the scripts are told that this match can be started again");
    eval(g, ctx.ui_lua_state, "RestartSession()");
    g.check(osc::serve_launch_request(ctx, view) && ctx.sim_state &&
                ctx.sim_state->tick_count() < 20 && brains() == first,
            "B: a restart starts the same match again");
    stands("restarted", ctx);
    check_fog(g, ctx, ih, "restarted");

    // A lobby of players only: nobody becomes an AI. And whoever hosts a LAN game,
    // gives up and plays without it does not wait for the other side.
    g.check(eval(g, ctx.ui_lua_state, "return LanHost(0)") == "true", "B: a LAN game is hosted");
    g.check(launch(map, "true") && ctx.sim_state && brains() == "Human Human",
            "B: two players stay two players: " + brains());
    g.check(!osc::lua::mp_net_state().transport_ready && !osc::lua::mp_net_state().active(),
            "B: a match started without the LAN game is none of it");

    // What --map started has no lobby to ask, and its armies are players.
    osc::lua::SessionConfig two;
    two.max_armies = 2;
    osc::BootContext by_map = ctx;
    by_map.command_line_match = &two;
    by_map.seed = 20260001;
    lua_pushstring(L, "__osc_front_end_data");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* data = static_cast<osc::FrontEndData*>(lua_touserdata(L, -1));
    lua_pushnil(L);
    data->set(L, "sessionConfig", lua_gettop(L));
    lua_pop(L, 2);
    eval(g, ctx.ui_lua_state, "RestartSession()");
    g.check(osc::serve_launch_request(by_map, view) && ctx.sim_state && brains() == "Human Human",
            "B: a restart of what --map started keeps its armies: " + brains());
    g.check(ctx.sim_state->sim_random().seed_value() == 20260001, "B: and has its --seed");
    stands("from --map", by_map);

    eval(g, ctx.ui_lua_state, "ExitGame()");
    if (g.check(osc::serve_exit_request(ctx, nullptr, &ih), "B: and it can be left"))
        check_back_in_menu(g, ctx, ih, before, "after the restarts");
}

/// A mod that is switched on in the game's mod manager.
void check_mods(Gate& g, const osc::BootContext& ctx, osc::ui::InputHandler& ih,
                const ScratchDir& dir) {
    fs::create_directories(dir.path / "mod");
    std::ofstream(dir.path / "mod" / "mod_info.lua")
        << "name = 'Oscprobemod' uid = 'osc-probe' version = 1\n"
           "selectable = true enabled = true ui_only = false\n";
    fs::create_directories(dir.path / "mod/lua/AI/CustomAIs_v2");
    std::ofstream(dir.path / "mod/lua/AI/CustomAIs_v2/probe.lua")
        << "AI = { Name = 'Probe', AIList = { { key = 'oscprobeai', name = 'Oscprobeai' } } }\n";
    fs::create_directories(dir.path / "mod/maps/probe");
    std::ofstream(dir.path / "mod/maps/probe/probe_scenario.lua") << "ScenarioInfo = {}\n";
    ctx.vfs.mount("/mods/osc_probe",
                  std::make_unique<osc::vfs::DirectoryMount>(dir.path / "mod"));
    const auto told = [&] {
        for (const auto& c : ctx.ui_registry.all())
            if (c && !c->destroyed() &&
                c->text_content().find("Oscprobemod") != std::string::npos)
                return true;
        return false;
    };
    const auto start = [&](const char* mods) {
        eval(g, ctx.ui_lua_state,
             fmt::format("import('/lua/mods.lua').ClearCache() "
                         "SetPreference('active_mods', {}) "
                         "LaunchSinglePlayerSession({{GameOptions = {{ScenarioFile = "
                         "'{}_scenario.lua'}}, PlayerOptions = {{{{Human = true, Faction = 1, "
                         "StartSpot = 1}}}}}})",
                         mods, kStockMap));
        return osc::serve_launch_request(ctx, {.input = &ih}) && ctx.sim_state;
    };
    if (!g.check(start("{}"), "M: a match without mods starts")) return;
    g.check(!told(), "M: and nothing is said about them");
    if (!g.check(start("{['osc-probe'] = true, ['osc-gone'] = true}"),
                 "M: with one switched on a match starts too"))
        return;
    g.check(told(), "M: and the player is told that it is played without it");
    // vanilla's list is one of its own files
    g.check(eval(g, ctx.ui_lua_state,
                 "local list = import('/lua/ui/lobby/aitypes.lua') "
                 "local ask = rawget(list, 'GetAItypes') "
                 "list = ask and ask() or list.aitypes "
                 "local others = 0 "
                 "for _, ai in list do "
                 "  if ai.key == 'oscprobeai' then return 'offered' end "
                 "  others = others + 1 "
                 "end return others > 3 and 'not offered' or 'no list'") == "not offered",
            "M: the lobby does not offer the computer player of a mod");
    g.check(eval(g, ctx.ui_lua_state,
                 "return table.getn(DiskFindFiles('/mods', '*probe_scenario.lua'))") == "1",
            "M: a map in a mod is found");
    play(ctx, 5);
    g.check(click_label(ctx, eval(g, ctx.ui_lua_state, "return LOC('<LOC _Ok>')")),
            "M: the notice can be closed");
    play(ctx, 1);
    g.check(!told(), "M: and is gone then");
    g.check(start("{['osc-probe'] = true}") && !told(), "M: the same choice is not told twice");
    eval(g, ctx.ui_lua_state, "SetPreference('active_mods', {}) ExitGame()");
    osc::serve_exit_request(ctx, nullptr, &ih);
}

/// The other end of a LAN lobby, in this process.
struct FarEnd {
    std::unique_ptr<osc::sim::MuxTransport> mux;
    std::unique_ptr<osc::lua::LanLobby> lobby;
};

/// A LAN lobby up to where it asks for its match. Ours is served as the frame loop
/// does; `hosted` is what the far end offers when it is the host.
bool meet_on_lan(const osc::BootContext& ctx, FarEnd& far,
                 const osc::lua::LanSessionConfig* hosted) {
    using osc::lua::LanLobby;
    using osc::sim::TcpTransport;
    auto& mp = osc::lua::mp_net_state();
    TcpTransport* listening = nullptr;
    std::unique_ptr<TcpTransport> socket;
    if (hosted) {
        socket = TcpTransport::host(0);
        listening = socket.get();
        if (!socket || !osc::lua::mp_begin_join("127.0.0.1", socket->port())) return false;
    } else {
        if (!osc::lua::mp_begin_host(0)) return false;
        socket = TcpTransport::join("127.0.0.1", mp.port);
    }
    far.mux = std::make_unique<osc::sim::MuxTransport>(std::move(socket));
    far.lobby = std::make_unique<LanLobby>(hosted ? LanLobby::Role::Host : LanLobby::Role::Client,
                                           far.mux->lobby_channel());
    if (hosted) far.lobby->set_host_config(*hosted);
    for (int i = 0; i < 500 && !mp.launched; ++i) {
        osc::serve_lan_lobby(ctx);
        if (listening) listening->poll_connections();
        far.mux->pump();
        far.lobby->poll();
        if (hosted && far.lobby->state() == LanLobby::State::Ready) far.lobby->request_launch();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return mp.launched;
}

void check_lan(Gate& g, const osc::BootContext& ctx, osc::ui::InputHandler& ih,
               const FrontEnd& before) {
    auto& mp = osc::lua::mp_net_state();
    const osc::MatchView view{.input = &ih};
    const auto leave = [&](const std::string& who) {
        eval(g, ctx.ui_lua_state, "ExitGame()");
        g.check(osc::serve_exit_request(ctx, nullptr, &ih) && !mp.transport_ready,
                "L: " + who + " leaves the LAN game with the match");
    };
    // A host with a map that this machine has not.
    const osc::lua::LanSessionConfig unknown{"/maps/nowhere/nowhere_scenario.lua", 1};
    FarEnd far;
    g.check(meet_on_lan(ctx, far, &unknown) && osc::serve_launch_request(ctx, view) &&
                !ctx.sim_state && !mp.transport_ready,
            "L: a LAN match that does not start leaves the LAN");
    pump_ui_frames_with_controls(ctx.ui_lua_state, ctx.ui_thread_manager, ctx.ui_registry, 5,
                                 ctx.ui_frame_count);
    click_label(ctx, eval(g, ctx.ui_lua_state, "return LOC('<LOC _Ok>')"));
    check_back_in_menu(g, ctx, ih, before, "after a LAN match that did not start");

    // And LAN still works. Each match has a stream of its own, the same at both ends.
    std::set<osc::u64> seeds;
    for (const char* who : {"the host", "the host again"}) {
        g.check(meet_on_lan(ctx, far, nullptr), std::string("L: a LAN lobby comes to its launch, ") + who);
        g.check(osc::serve_launch_request(ctx, view) && mp.active() &&
                    eval(g, ctx.ui_lua_state, "return GetFocusArmy()") == "1",
                std::string("L: ") + who + " plays the first army");
        g.check(far.lobby->config().seed == mp.seed && seeds.insert(mp.seed).second,
                std::string("L: ") + who + " has drawn a seed and sent it");
        leave(who);
    }

    // Who joins plays by the host's seed, whatever --seed says here.
    const osc::lua::LanSessionConfig offered{std::string(kProbeMap) + "/osc_sandbox_scenario.lua", 77};
    osc::BootContext mine = ctx;
    mine.seed = 5;
    osc::sim::SimRandom hosts;
    hosts.seed(offered.seed);
    g.check(meet_on_lan(mine, far, &offered), "L: a LAN lobby comes to its launch, who joins");
    g.check(osc::serve_launch_request(mine, view) && mp.active() &&
                eval(g, ctx.ui_lua_state, "return GetFocusArmy()") == "2" &&
                ctx.sim_state->sim_random().seed_value() == hosts.seed_value(),
            "L: who joins plays the second army, by the host's seed");
    leave("who joins");
}

/// Who is a person and who a computer, for the interface: the second of two armies is one.
void check_who_is_human(Gate& g, const osc::BootContext& ctx) {
    const std::string human = eval(g, ctx.ui_lua_state, R"(
        local s = ''
        for _, army in GetArmiesTable().armiesTable do
            s = s .. (army.human and 'person ' or army.civilian and 'civilian ' or 'computer ') ..
                table.getn(army.authorizedCommandSources) .. ' '
        end
        return s)");
    std::string want = "person 1 computer 0 ";
    for (size_t i = 2; i < ctx.sim_state->army_count(); ++i) want += "civilian 0 ";
    g.check(human == want, "A: a person, who gives orders, and a computer, which takes none: " + human);

    // FAF's chat hands what a player says to the computer players beside them.
    if (osc::game_profile() != osc::GameProfile::FafExe) return;
    lua_State* ui = ctx.ui_lua_state.raw();
    osc::sim::SimCallbackQueue queue;
    const auto use_queue = [ui](void* q) {
        lua_pushstring(ui, "__osc_sim_callback_queue");
        if (q) lua_pushlightuserdata(ui, q);
        else lua_pushnil(ui);
        lua_rawset(ui, LUA_REGISTRYINDEX);
    };
    use_queue(&queue);
    eval(g, *ctx.sim_lua_state, "SetAlliance(1, 2, 'Ally')");
    eval(g, ctx.ui_lua_state,
         "import('/lua/UiUtilsSorian.lua').ProcessAIChat('allies', GetFocusArmy(), 'focus oscprobe')");
    osc::lua::drain_sim_callbacks(queue, *ctx.sim_state);
    use_queue(nullptr);
    const std::string focus = eval(g, *ctx.sim_lua_state, "return ArmyBrains[2].Focus");
    eval(g, *ctx.sim_lua_state, "SetAlliance(1, 2, 'Enemy')");
    g.check(focus == "oscprobe", "A: a computer player hears what its ally says in the chat: " + focus);
}

/// A lobby table with holes, as the shipped random start places leave them.
void check_empty_slots(Gate& g, const osc::BootContext& ctx, osc::ui::InputHandler& ih) {
    eval(g, ctx.ui_lua_state,
         "LaunchSinglePlayerSession({GameOptions = {ScenarioFile = '" + std::string(kStockMap) +
             "_scenario.lua'}, PlayerOptions = {[1] = {Human = true}, [16] = {Human = false}}})");
    g.check(osc::serve_launch_request(ctx, {.input = &ih}) && !ctx.sim_state,
            "A: a player in a place that the map has not: no match");
    eval(g, ctx.ui_lua_state,
         "LaunchSinglePlayerSession({GameOptions = {Victory = 'demoralization', ScenarioFile = '" +
             std::string(kProbeMap) + "/osc_sandbox_scenario.lua'}, PlayerOptions = {"
             "[2] = {Human = true, PlayerName = 'Somebody', Faction = 3, Team = 1}, "
             "[4] = {Human = false, PlayerName = 'QAI (AI)', AIPersonality = 'adaptive', "
             "Faction = 2, Team = 1}}})");
    if (!g.check(osc::serve_launch_request(ctx, {.input = &ih}) && ctx.sim_state,
                 "A: a match with empty slots starts"))
        return;
    auto& sim = *ctx.sim_lua_state;
    const auto& extra = ctx.scenario_meta.extra_armies;
    std::string want = "ARMY_2 ARMY_4 ";
    for (const auto& name : extra) want += name + " ";
    const std::string listed = eval(g, sim, "return table.concat(ListArmies(), ' ') .. ' '");
    g.check(listed == want, "A: ListArmies() has who plays and the civilians: " + listed);
    const std::string setup = eval(g, sim, R"(
        local n, wrong = 0, ''
        for name, army in ScenarioInfo.ArmySetup do
            n = n + 1
            if ListArmies()[army.ArmyIndex] ~= name or army.ArmyName ~= name then
                wrong = wrong .. name .. ' '
            end
        end
        return n .. ' ' .. wrong)");
    g.check(setup == std::to_string(2 + extra.size()) + " ",
            "A: ArmySetup has them and nobody else, each by its index: " + setup);
    // The commanders, and that each stands at the mark of its own name.
    const std::string standing = eval(g, sim, script::gate_commanders_at_marks);
    g.check(standing == "ARMY_2=url0001 ARMY_4=ual0001 ",
            "A: a commander for each player, at the mark of their slot: " + standing);
    g.check(eval(g, sim, "local m = Scenario.MasterChain._MASTERCHAIN_.Markers "
                         "return m.ARMY_1 ~= nil and m.ARMY_3 ~= nil") == "true",
            "A: the marks of the empty slots are still the map's");
    g.check(eval(g, ctx.ui_lua_state, "local t = GetArmiesTable() return t.focusArmy .. ' ' .. "
                                      "t.numArmies .. ' ' .. t.armiesTable[1].name") ==
                "1 " + std::to_string(2 + extra.size()) + " ARMY_2",
            "A: the interface has the same armies");
    // The score, the chat and the result screen take the names from the interface's table, the
    // scripts of the simulation, which put them on the commanders, from the brains.
    const std::string called = eval(g, ctx.ui_lua_state,
        "local t = GetArmiesTable().armiesTable return t[1].nickname .. '|' .. t[2].nickname") + "|" +
        eval(g, sim, "return ArmyBrains[1].Nickname .. '|' .. ArmyBrains[2].Nickname .. '|' .. "
                     "ScenarioInfo.ArmySetup.ARMY_4.PlayerName");
    g.check(called == "Somebody|QAI (AI)|Somebody|QAI (AI)|QAI (AI)",
            "A: the players have their names from the lobby: " + called);

    check_who_is_human(g, ctx);

    const std::string factions = eval(g, sim, "return osc_factions");
    g.check(factions.starts_with("ARMY_2=3 ARMY_4=2 "),
            "A: a brain has its faction when its script begins: " + factions);

    // With nobody idle on the map, the last commander decides.
    play(ctx, 20);
    eval(g, sim, "for _, u in ArmyBrains[2]:GetListOfUnits(categories.COMMAND, false) do u:Kill() end");
    for (int i = 0; i < 60 && !ctx.sim_state->game_ended(); ++i) play(ctx, 10);
    g.check(ctx.sim_state->game_ended() && ctx.sim_state->result_of(0) == 1,
            fmt::format("A: and it can be won: result {} at tick {}", ctx.sim_state->result_of(0),
                        ctx.sim_state->tick_count()));
    eval(g, ctx.ui_lua_state, "ExitGame()");
    osc::serve_exit_request(ctx, nullptr, &ih);
}

/// P: four players from a lobby, with the last colours of its table, and FAF's option for start
/// places that are drawn. What the lobby says of colours and places is what the match has.
void check_colors_and_places(Gate& g, const osc::BootContext& ctx, osc::ui::InputHandler& ih) {
    auto& ui = ctx.ui_lua_state;
    const auto start = [&](osc::u64 seed) {
        osc::BootContext drawn = ctx;
        drawn.seed = seed;
        eval(g, ui, script::gate_launch_four, std::string(kStockMap) + "_scenario.lua");
        return osc::serve_launch_request(drawn, {.input = &ih}) && ctx.sim_state;
    };
    if (!g.check(start(1), "P: a match of four starts")) return;

    // The interface and the sim, against the text in the table that is mounted.
    const auto colors = eval(g, ui, R"(
        local table_, s = import('/lua/gameColors.lua').GameColors, ''
        local n = table.getn(table_.PlayerColors)
        for i, army in GetArmiesTable().armiesTable do
            s = s .. (army.civilian and table_.CivilianArmyColor or table_.PlayerColors[n + 1 - i]) .. ' ' ..
                army.color .. ' '
        end
        return s)");
    std::istringstream pairs(colors);
    std::string wanted, shown;
    size_t armies = 0, right = 0;
    while (pairs >> wanted >> shown) {
        const auto want = osc::sim::army_color(wanted);
        right += want && osc::sim::army_color(shown) == want && ctx.sim_state->army_at(armies)->color() == *want;
        ++armies;
    }
    g.check(armies == ctx.sim_state->army_count() && armies >= 4 && right == armies,
            fmt::format("P: {} of {} armies have the colour of their number in the mounted table: {}", right, armies, colors));

    const auto sim = [&](const std::string& chunk) { return eval(g, *ctx.sim_lua_state, chunk); };
    g.check(sim("local o = ScenarioInfo.Options.RandomPositionGroups "
                "return o[1][1] .. o[1][2] .. o[2][1] .. o[2][2]") == "1324",
            "P: an option that is a table reaches the sim");

    // Only FAF's sim draws the places.
    const auto places = [&] { return eval(g, *ctx.sim_lua_state, script::gate_start_places); };
    const std::string first = places();
    if (sim("return tostring(rawget(_G, 'ShuffleStartPositions') ~= nil)") != "true") {
        g.check(first == "1 2 3 4 ", "P: nobody draws the places in this game: " + first);
    } else {
        std::set<std::string> layouts{first};
        g.check(start(1) && places() == first, "P: the same seed draws the same places: " + first);
        for (osc::u64 seed = 2; seed < 8 && layouts.size() < 2; ++seed)
            if (start(seed)) layouts.insert(places());
        bool within = true;
        std::string all;
        for (const auto& s : layouts) {
            within &= s == "1 2 3 4 " || s == "3 2 1 4 " || s == "1 4 3 2 " || s == "3 4 1 2 ";
            all += "'" + s + "' ";
        }
        g.check(layouts.size() == 2 && within, "P: another seed draws others, within the groups of the lobby: " + all);
        // "Revealed": the interface marks where each opponent begins.
        const std::string marks = eval(g, ui, R"(
            local n, s = 0, ''
            for army, mark in import('/lua/ui/game/worldview.lua').positionMarkers do
                n = n + 1
                s = s .. ' ' .. army .. '=' .. math.floor(mark.pos[1]) .. ',' .. math.floor(mark.pos[3])
            end
            return n .. s)");
        const std::string begin = sim(R"(
            local s = '3'
            for i = 2, 4 do
                local x, z = ArmyBrains[i]:GetArmyStartPos()
                s = s .. ' ' .. i .. '=' .. math.floor(x) .. ',' .. math.floor(z)
            end
            return s)");
        g.check(marks == begin, "P: a mark at the start of each opponent: " + marks + " for " + begin);
    }
    eval(g, ui, "ExitGame()");
    osc::serve_exit_request(ctx, nullptr, &ih);
}

} // namespace

int run_session_gate(const osc::BootContext& ctx) {
    if (!ctx.map_path.empty()) {
        spdlog::error("--session-test runs from the no-map front-end boot; "
                      "omit --map");
        return 1;
    }
    Gate g;
    ScratchDir dir;
    const std::string scenario = stage_map(g, ctx, dir);
    if (scenario.empty()) return 1;

    // Listing the map already runs its scenario file.
    g.check(osc::lua::ScenarioLoader::read_scenario_metadata(ctx.vfs, scenario)
                .ok(),
            "S: the map can be listed");

    const FrontEnd front_end = look_at_front_end(g, ctx);
    check_volumes(g, ctx, "at start-up");

    osc::ui::InputHandler ih;
    if (!order_path_boot(ctx, ih, "session", scenario)) return 1;
    check_sandbox(g, ctx, dir);
    check_handles(g, ctx, ih);
    check_leaving(g, ctx, ih, front_end);
    check_starting(g, ctx, ih, front_end);
    check_mods(g, ctx, ih, dir);
    check_lan(g, ctx, ih, front_end);
    check_empty_slots(g, ctx, ih);
    check_colors_and_places(g, ctx, ih);

    spdlog::info("[session] RESULT: {} passed, {} failed", g.pass, g.fail);
    return g.fail == 0 ? 0 : 1;
}

} // namespace osc::diagnostics
