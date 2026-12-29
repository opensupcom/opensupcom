#pragma once
/// Bindings against a table of what they have to do. See contract_runner.cpp.
#include <string>
#include <vector>

extern "C" {
#include <lua.h>
}

namespace osc::lua {

/// One row of refs/binding-contracts.tsv.
struct Contract {
    std::string name;        ///< global, or `moho.<table>.<method>`
    std::string direction;   ///< lua->c | c->lua | lua-owned | internal
    std::string vm;          ///< sim | user
    std::string lifetime;    ///< boot | front-end | game | any
    std::string receiver;    ///< global | instance:<class>
    std::string args;        ///< a VALID argument list, or "-" to skip calling
    std::string returns;     ///< expected return shape, e.g. "number" or "none"
    std::string error_args;  ///< arguments that MUST raise, or "-"
    std::string side_effect; ///< pure | reads-state | mutates-state | destructive
    std::string evidence;    ///< what backs this contract
    std::string expect;      ///< self-test only: the verdict this row must produce
};

/// What is registered depends on where the program is.
enum class BootLifetime {
    Replay,    ///< the hand-built surface: self-test only
    FrontEnd,  ///< a real boot with no --map
    Game,      ///< a real boot with a scenario loaded
};

enum class Verdict {
    Pass,
    Missing,     ///< absent from the VM the contract declares
    WrongState,  // not here, but in the other Lua state
    WrongOwner,  ///< the wrong side implements it: C++ for Lua, or Lua for C++
    WrongShape,  ///< callable, wrong return type or arity
    WrongError,  ///< the declared error contract is not honoured
    Skipped,     ///< the contract declined to call it. NOT a pass
    NotInThisBoot, ///< the row's lifetime is not the one this boot provides.
                   ///< Could not be judged here at all.
};

struct ContractResult {
    const Contract* contract = nullptr;
    Verdict verdict = Verdict::Pass;
    std::string detail;
};

const char* verdict_name(Verdict v);

std::vector<Contract> load_contracts(const std::string& path,
                                     std::string* error = nullptr);

/// `other` is the other Lua state, or null.
ContractResult evaluate_contract(const Contract& c, lua_State* declared,
                                 lua_State* other,
                                 BootLifetime boot = BootLifetime::Replay);

/// With `selftest` each row says which answer it must give.
int run_contracts(const std::string& path, lua_State* sim_L, lua_State* user_L,
                  bool selftest, BootLifetime boot = BootLifetime::Replay);

} // namespace osc::lua
