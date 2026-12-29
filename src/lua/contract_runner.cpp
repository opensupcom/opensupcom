/// Checks bindings against refs/binding-contracts.tsv, and tells five faults apart because each
/// is mended in another way: missing, in the wrong Lua state, ours where the scripts have their
/// own, a wrong result, a wrong error. The self-test feeds it wrong rows and expects these
/// answers.
#include "lua/contract_runner.hpp"
#include "scripts/game.hpp"
#include "lua/deprecated_bindings.hpp"  // unwrap our own instrumentation in owner_of

#include <spdlog/spdlog.h>

#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace osc::lua {

namespace {

std::vector<std::string> split_tab(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    std::istringstream in(line);
    while (std::getline(in, cur, '\t')) out.push_back(cur);
    return out;
}

std::string trim(std::string s) {
    const char* ws = " \t\r\n";
    const auto b = s.find_first_not_of(ws);
    if (b == std::string::npos) return "";
    const auto e = s.find_last_not_of(ws);
    return s.substr(b, e - b + 1);
}

/// Pushes the function named; false if there is none. `moho.<table>.<name>` is looked up in the
/// method table, not in an object.
bool push_target(lua_State* L, const std::string& name) {
    const auto dot = name.rfind('.');
    if (name.rfind("moho.", 0) == 0 && dot != std::string::npos) {
        const std::string table = name.substr(5, dot - 5);
        const std::string method = name.substr(dot + 1);
        lua_pushstring(L, "moho");
        lua_rawget(L, LUA_GLOBALSINDEX);
        if (!lua_istable(L, -1)) { lua_pop(L, 1); return false; }
        lua_pushstring(L, table.c_str());
        lua_rawget(L, -2);
        if (!lua_istable(L, -1)) { lua_pop(L, 2); return false; }
        lua_pushstring(L, method.c_str());
        lua_rawget(L, -2);
        lua_remove(L, -2);   // method table
        lua_remove(L, -2);   // moho
    } else {
        lua_pushstring(L, name.c_str());
        lua_rawget(L, LUA_GLOBALSINDEX);
    }
    if (lua_isnil(L, -1)) { lua_pop(L, 1); return false; }
    return true;
}

/// Leaves a function on the stack that returns the value of an expression; false if it does not compile.
bool push_expression(lua_State* L, const std::string& expression) {
    const std::string text = "return (" + expression + ")";
    if (luaL_loadbuffer(L, text.c_str(), text.size(), "=contract") == 0) return true;
    lua_pop(L, 1);
    return false;
}

/// For `receiver=instance:<expression>`: runs the expression once and pushes the object and its
/// method.
static bool push_instance_method(lua_State* L, const std::string& receiver,
                                 const std::string& name,
                                 std::string* why) {
    const std::string expr = receiver.substr(9);  // after "instance:"
    const auto dot = name.rfind('.');
    const std::string method =
        (dot == std::string::npos) ? name : name.substr(dot + 1);

    if (!push_expression(L, expr)) {
        if (why) *why = "receiver expression did not compile: " + expr;
        return false;
    }
    const int make = lua_gettop(L);
    const auto error = scripts::call(L, scripts::game::contract_receiver, 3, scripts::OnStack{make}, method);
    lua_remove(L, make);
    if (error) {
        if (why) *why = "receiver expression raised: " + *error;
        return false;
    }
    if (!lua_isnil(L, -1)) {
        if (why) {
            const char* e = lua_tostring(L, -1);
            *why = std::string(e ? e : "?");
        }
        lua_pop(L, 3);
        return false;
    }
    lua_pop(L, 1);  // drop the nil error slot
    if (lua_isnil(L, -1)) {
        if (why) *why = method + " is not reachable on " + expr;
        lua_pop(L, 2);
        return false;
    }
    return true;  // stack: instance, method
}

/// "C", "Lua" or empty.
std::string owner_of(lua_State* L) {
    if (!lua_isfunction(L, -1)) return "";
    if (lua_iscfunction(L, -1)) return "C";
    // A deprecation wrapper is a Lua function around a C function: what counts is what is
    // inside.
    if (osc::lua::is_deprecation_wrapper(L, lua_gettop(L))) {
        if (osc::lua::push_deprecation_original(L, lua_gettop(L))) {
            const bool orig_is_c = lua_iscfunction(L, -1) != 0;
            lua_pop(L, 1);
            return orig_is_c ? "C" : "Lua";
        }
    }
    return "Lua";
}

/// Raising an error and returning are both possible answers; the row says which one it expects.
struct CallResult {
    bool raised = false;
    std::string error;
    std::vector<std::string> types;
};

CallResult call_with(lua_State* L, const std::string& name,
                     const std::string& args) {
    CallResult r;
    // The arguments are Lua code and run as they are written.
    std::string chunk = "return " + name + "(" + args + ")";
    if (luaL_loadbuffer(L, chunk.c_str(), chunk.size(), "=contract") != 0) {
        r.raised = true;
        r.error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "load failed";
        lua_pop(L, 1);
        return r;
    }
    const int base = lua_gettop(L) - 1;
    if (lua_pcall(L, 0, LUA_MULTRET, 0) != 0) {
        r.raised = true;
        r.error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "?";
        lua_pop(L, 1);
        return r;
    }
    const int n = lua_gettop(L) - base;
    for (int i = 1; i <= n; ++i)
        r.types.emplace_back(lua_typename(L, lua_type(L, base + i)));
    lua_pop(L, n);
    return r;
}

/// With the object and the method on the stack.
static CallResult call_method_on(lua_State* L, const std::string& args) {
    CallResult r;
    const int base = lua_gettop(L) - 2;
    lua_pushvalue(L, -2);        // instance as `self`
    int nargs = 1;
    if (!args.empty()) {
        const std::string chunk = "return " + args;
        if (luaL_loadbuffer(L, chunk.c_str(), chunk.size(),
                            "=contract-args") != 0 ||
            lua_pcall(L, 0, LUA_MULTRET, 0) != 0) {
            r.raised = true;
            const char* e = lua_tostring(L, -1);
            r.error = std::string("argument list failed: ") + (e ? e : "?");
            lua_settop(L, base);
            return r;
        }
        nargs = lua_gettop(L) - base - 2;  // instance, method already there
    }
    if (lua_pcall(L, nargs, LUA_MULTRET, 0) != 0) {
        r.raised = true;
        const char* e = lua_tostring(L, -1);
        r.error = e ? e : "?";
        lua_settop(L, base);
        return r;
    }
    const int n = lua_gettop(L) - base - 1;  // the instance is still below
    for (int i = 1; i <= n; ++i)
        r.types.emplace_back(lua_typename(L, lua_type(L, base + 1 + i)));
    lua_settop(L, base);
    return r;
}

/// A named set of methods, so that a row need not list them.
std::string protocol_members(const std::string& name) {
    // The names of both games, because one program answers both.
    if (name == "cursor")
        return "Hide,Show,SetTexture,Reset,SetNewTexture,ResetToDefault,"
               "SetDefaultTexture";
    if (name == "cursor-vanilla")  return "Hide,Show,SetTexture,Reset";
    if (name == "cursor-faf")
        return "Hide,Show,SetNewTexture,ResetToDefault,SetDefaultTexture";
    if (name == "frame")           return "Width,Height,Left,Top";
    return "";
}

std::string join(const std::vector<std::string>& v) {
    std::string out;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) out += ",";
        out += v[i];
    }
    return out.empty() ? "none" : out;
}

} // namespace

std::vector<Contract> load_contracts(const std::string& path,
                                     std::string* error) {
    std::vector<Contract> rows;
    std::ifstream in(path);
    if (!in) {
        if (error) *error = "cannot open " + path;
        return rows;
    }
    static const std::set<std::string> kDirections = {
        "lua->c", "c->lua", "lua-owned", "internal"};
    static const std::set<std::string> kVms = {"sim", "user"};
    static const std::set<std::string> kLifetimes = {
        "boot", "front-end", "game", "any"};
    static const std::set<std::string> kSideEffects = {
        "pure", "reads-state", "mutates-state", "destructive"};

    std::string line;
    int lineno = 0;
    while (std::getline(in, line)) {
        ++lineno;
        if (line.empty() || line[0] == '#') continue;
        auto c = split_tab(line);
        if (c[0] == "name") continue;
        // A row that is too short or names an unknown state is an error, not skipped.
        if (c.size() < 10) {
            if (error)
                *error = path + ":" + std::to_string(lineno) +
                         ": expected at least 10 columns, got " +
                         std::to_string(c.size());
            return {};
        }
        Contract r;
        r.name = trim(c[0]);
        r.direction = trim(c[1]);
        r.vm = trim(c[2]);
        r.lifetime = trim(c[3]);
        r.receiver = trim(c[4]);
        r.args = c[5];
        r.returns = trim(c[6]);
        r.error_args = c[7];
        r.side_effect = trim(c[8]);
        r.evidence = trim(c[9]);
        if (c.size() >= 11) r.expect = trim(c[10]);

        auto bad = [&](const std::string& field, const std::string& value) {
            if (error)
                *error = path + ":" + std::to_string(lineno) + ": " + field +
                         " " + value + " is not a recognised value";
            return true;
        };
        if (!kDirections.count(r.direction) && bad("direction", r.direction))
            return {};
        if (!kVms.count(r.vm) && bad("vm", r.vm)) return {};
        if (!kLifetimes.count(r.lifetime) && bad("lifetime", r.lifetime))
            return {};
        if (!kSideEffects.count(r.side_effect) &&
            bad("side_effect", r.side_effect))
            return {};
        if (r.receiver != "global" && r.receiver.rfind("instance:", 0) != 0 &&
            bad("receiver", r.receiver))
            return {};
        if (r.evidence.empty() && bad("evidence", "(empty)")) return {};
        rows.push_back(std::move(r));
    }
    return rows;
}

const char* verdict_name(Verdict v) {
    switch (v) {
    case Verdict::Pass:       return "pass";
    case Verdict::Missing:    return "missing";
    case Verdict::WrongState: return "wrong-state";
    case Verdict::WrongOwner: return "wrong-owner";
    case Verdict::WrongShape: return "wrong-shape";
    case Verdict::WrongError: return "wrong-error";
    case Verdict::Skipped:    return "skipped";
    case Verdict::NotInThisBoot: return "not-in-this-boot";
    }
    return "?";
}

/// A binding of a match cannot be judged in the menu, where it is not registered.
static bool evaluable_in(const Contract& c, BootLifetime boot) {
    if (c.lifetime == "any") return true;
    switch (boot) {
    case BootLifetime::Replay:
        return c.lifetime == "boot";
    case BootLifetime::FrontEnd:
        return c.lifetime == "boot" || c.lifetime == "front-end";
    case BootLifetime::Game:
        return c.lifetime == "boot" || c.lifetime == "game";
    }
    return false;
}

ContractResult evaluate_contract(const Contract& c, lua_State* declared,
                                 lua_State* other, BootLifetime boot) {
    ContractResult res;
    res.contract = &c;

    if (!evaluable_in(c, boot)) {
        res.verdict = Verdict::NotInThisBoot;
        res.detail = "lifetime=" + c.lifetime + " is not this boot";
        return res;
    }

    // Through the object, as a script would reach it.
    const bool via_instance = c.receiver.rfind("instance:", 0) == 0;
    if (via_instance) {
        std::string why;
        if (!push_instance_method(declared, c.receiver, c.name, &why)) {
            // required-on-instance: we have none because the scripts have their own. Then a
            // missing method is a fault and not something to skip.
            const bool required = (c.returns == "required-on-instance");
            res.verdict = required ? Verdict::Missing : Verdict::Skipped;
            res.detail = (required
                          ? "REQUIRED on a real instance and not reachable — "
                          : "receiver unavailable — ") + why;
            return res;
        }
        const std::string iowner = owner_of(declared);
        auto done = [&](Verdict v, const std::string& d) {
            lua_pop(declared, 2);
            res.verdict = v;
            res.detail = d;
            return res;
        };
        if (c.direction == "lua->c" && iowner == "Lua")
            return done(Verdict::WrongOwner,
                        "on a real receiver, a Lua function answers where the "
                        "contract declares an engine binding");
        if ((c.direction == "lua-owned" || c.direction == "c->lua") &&
            iowner == "C")
            return done(Verdict::WrongOwner,
                        "on a real receiver, a C function answers where the "
                        "contract declares the shipped Lua owns it");
        if (c.side_effect == "destructive")
            return done(Verdict::Skipped,
                        "side_effect=destructive; the runner refuses to call it");
        if (c.returns == "presence-only" ||
            c.returns == "required-on-instance")
            return done(Verdict::Pass,
                        "reachable on a real receiver and correctly owned; not "
                        "called by contract");
        if (c.args == "-")
            return done(Verdict::Skipped,
                        "reachable on a real receiver; the contract declines to "
                        "call it");

        const CallResult mcall = call_method_on(declared, c.args);
        const std::string expr = c.receiver.substr(9);
        if (mcall.raised) {
            res.verdict = Verdict::WrongError;
            res.detail = "raised on a real receiver with arguments the contract "
                         "declares valid: " + mcall.error;
            return res;
        }
        const std::string mgot = join(mcall.types);
        if (mgot != c.returns) {
            res.verdict = Verdict::WrongShape;
            res.detail = "on a real receiver returns " + mgot +
                         ", contract says " + c.returns;
            return res;
        }
        res.verdict = Verdict::Pass;
        res.detail = "checked on a real receiver (" + expr + ")";
        return res;
    }

    if (!push_target(declared, c.name)) {
        // There, but in the other state: it has to be moved.
        if (other && push_target(other, c.name)) {
            lua_pop(other, 1);
            res.verdict = Verdict::WrongState;
            res.detail = "absent in " + c.vm + " but present in the other VM";
        } else {
            res.verdict = Verdict::Missing;
            res.detail = "not present in " + c.vm;
        }
        return res;
    }

    const std::string owner = owner_of(declared);
    lua_pop(declared, 1);

    if (c.direction == "lua-owned" && owner == "C") {
        res.verdict = Verdict::WrongOwner;
        res.detail = "contract says the shipped Lua owns this, but a C function "
                     "answers";
        return res;
    }
    if (c.direction == "lua->c" && owner == "Lua") {
        res.verdict = Verdict::WrongOwner;
        res.detail = "contract says this is an engine binding, but a Lua "
                     "function answers";
        return res;
    }
    // c->lua: the engine calls it and a script defines it, so ours answering is a fault.
    if (c.direction == "c->lua" && owner == "C") {
        res.verdict = Verdict::WrongOwner;
        res.detail = "engine callback answered by a C function: the engine "
                     "would be calling itself and the shipped script's "
                     "definition never runs";
        return res;
    }
    if (c.direction == "internal" && owner == "Lua") {
        res.verdict = Verdict::WrongOwner;
        res.detail = "an internal binding is answered by Lua: a script has "
                     "shadowed it and our implementation no longer runs";
        return res;
    }

    // A row that would end the session is never run.
    if (c.side_effect == "destructive") {
        res.verdict = Verdict::Skipped;
        res.detail = "side_effect=destructive; the runner refuses to call it";
        return res;
    }

    // presence-only: the name is there and on the right side; nothing else was checked.
    if (c.returns == "presence-only") {
        res.verdict = Verdict::Pass;
        res.detail = "present and correctly owned; not called by contract";
        return res;
    }

    if (c.args == "-") {
        // Says which of the reasons it was.
        res.verdict = Verdict::Skipped;
        res.detail = "present and correctly owned; the contract supplies no "
                     "argument list, so it was not called";
        return res;
    }

    // protocol:<name> or responds-to:<method>,...: the result has to have these functions.
    // Before the ordinary call, so that the producer runs only once.
    if (c.returns.rfind("protocol:", 0) == 0 ||
        c.returns.rfind("responds-to:", 0) == 0) {
        std::string members;
        if (c.returns.rfind("protocol:", 0) == 0) {
            const std::string proto = c.returns.substr(9);
            members = protocol_members(proto);
            if (members.empty()) {
                res.verdict = Verdict::WrongShape;
                res.detail = "unknown protocol '" + proto + "'";
                return res;
            }
        } else {
            members = c.returns.substr(12);
        }
        // One call, and every test on what it returned.
        std::string answer = "?";
        const int top = lua_gettop(declared);
        if (push_expression(declared, c.name + "(" + c.args + ")") &&
            !scripts::call(declared, scripts::game::contract_members, 1, scripts::OnStack{top + 1}, members))
            if (const char* a = lua_tostring(declared, -1)) answer = a;
        lua_settop(declared, top);
        if (answer != "ok") {
            res.verdict = Verdict::WrongShape;
            res.detail = "does not satisfy " + c.returns + " — " + answer;
            return res;
        }
        res.verdict = Verdict::Pass;
        return res;
    }

    const CallResult call = call_with(declared, c.name, c.args);
    if (call.raised) {
        res.verdict = Verdict::WrongError;
        res.detail = "raised on arguments the contract declares valid: "
                     + call.error;
        return res;
    }
    const std::string got = join(call.types);
    if (got != c.returns) {
        res.verdict = Verdict::WrongShape;
        res.detail = "returns " + got + ", contract says " + c.returns;
        return res;
    }

    if (c.error_args != "-" && !c.error_args.empty()) {
        const CallResult bad = call_with(declared, c.name, c.error_args);
        if (!bad.raised) {
            res.verdict = Verdict::WrongError;
            res.detail = "accepted arguments the contract requires it to reject";
            return res;
        }
    }

    res.verdict = Verdict::Pass;
    return res;
}

/// Raises on the second call, which proves that there was only one. The other test has a
/// counter of its own.
static int probe_receiver_once(lua_State* L) {
    lua_pushstring(L, "__osc_probe_receiver_count");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const int n = static_cast<int>(lua_tonumber(L, -1)) + 1;
    lua_pop(L, 1);
    lua_pushstring(L, "__osc_probe_receiver_count");
    lua_pushnumber(L, n);
    lua_rawset(L, LUA_REGISTRYINDEX);
    if (n > 1)
        return luaL_error(L, "receiver expression evaluated %d times; the "
                             "contract runner must produce the receiver "
                             "exactly once per row", n);
    lua_newtable(L);
    lua_pushstring(L, "Width");
    lua_pushcfunction(L, [](lua_State* S) -> int {
        lua_pushnumber(S, 42);
        return 1;
    });
    lua_rawset(L, -3);
    return 1;
}

static int probe_once(lua_State* L) {
    lua_pushstring(L, "__osc_probe_once_count");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const int n = static_cast<int>(lua_tonumber(L, -1)) + 1;
    lua_pop(L, 1);
    lua_pushstring(L, "__osc_probe_once_count");
    lua_pushnumber(L, n);
    lua_rawset(L, LUA_REGISTRYINDEX);
    if (n > 1)
        return luaL_error(L, "producer invoked %d times; the contract runner "
                             "must call it exactly once", n);
    lua_newtable(L);
    for (const char* m : {"Width", "Height", "Left", "Top"}) {
        lua_pushstring(L, m);
        lua_pushcfunction(L, [](lua_State* S) -> int {
            lua_pushnumber(S, 0);
            return 1;
        });
        lua_rawset(L, -3);
    }
    return 1;
}

int run_contracts(const std::string& path, lua_State* sim_L, lua_State* user_L,
                  bool selftest, BootLifetime boot) {
    std::string err;
    const auto rows = load_contracts(path, &err);
    if (!err.empty()) {
        std::printf("contract runner: %s\n", err.c_str());
        return 2;
    }
    if (rows.empty()) {
        std::printf("contract runner: no contract rows in %s\n", path.c_str());
        return 2;
    }

    if (selftest && sim_L) {
        lua_pushstring(sim_L, "__osc_probe_once");
        lua_pushcfunction(sim_L, probe_once);
        lua_rawset(sim_L, LUA_GLOBALSINDEX);
        lua_pushstring(sim_L, "__osc_probe_receiver_once");
        lua_pushcfunction(sim_L, probe_receiver_once);
        lua_rawset(sim_L, LUA_GLOBALSINDEX);
        // In Lua, to show both directions with one name.
        static const char kShadow[] =
            "function __osc_selftest_lua_shadow() return 1 end";
        if (luaL_loadbuffer(sim_L, kShadow, sizeof(kShadow) - 1,
                            "=contract-selftest") == 0)
            lua_pcall(sim_L, 0, 0, 0);
    }

    const char* boot_name = boot == BootLifetime::Game ? "game"
                          : boot == BootLifetime::FrontEnd ? "front-end"
                          : "replayed-surface";
    std::printf("# contract run (boot=%s) — name\tvm\tverdict\tdetail\n",
                boot_name);
    int failures = 0, passes = 0, skipped = 0, not_here = 0;
    for (const auto& c : rows) {
        lua_State* declared = (c.vm == "sim") ? sim_L : user_L;
        lua_State* other = (c.vm == "sim") ? user_L : sim_L;
        if (!declared) continue;

        const ContractResult r = evaluate_contract(c, declared, other, boot);
        const char* v = verdict_name(r.verdict);

        if (selftest) {
            const bool ok = (c.expect == v);
            std::printf("%s\t%s\t%s\texpected=%s\t%s\n", c.name.c_str(),
                        c.vm.c_str(), v, c.expect.c_str(),
                        ok ? "OK" : "MISDIAGNOSED");
            if (!ok) failures++;
            else passes++;
            continue;
        }

        std::printf("%s\t%s\t%s\t%s\n", c.name.c_str(), c.vm.c_str(), v,
                    r.detail.c_str());
        if (r.verdict == Verdict::Pass) passes++;
        else if (r.verdict == Verdict::Skipped) skipped++;
        else if (r.verdict == Verdict::NotInThisBoot) not_here++;
        else failures++;
    }

    std::printf("# %d pass, %d skipped, %d not-in-this-boot, %d %s\n",
                passes, skipped, not_here, failures,
                selftest ? "MISDIAGNOSED" : "failing");
    if (!selftest && skipped)
        std::printf("# NOTE a skipped row is NOT a passing row: the contract "
                    "declined to call it, so nothing about its behaviour was "
                    "checked.\n");
    if (!selftest && not_here)
        std::printf("# NOTE %d row(s) were NOT EVALUABLE in a %s boot. They are "
                    "neither passing nor failing here; run the other boot to "
                    "cover them. A green run that silently drops them is "
                    "claiming coverage it does not have.\n",
                    not_here, boot_name);
    return failures > 0 ? 1 : 0;
}

} // namespace osc::lua
