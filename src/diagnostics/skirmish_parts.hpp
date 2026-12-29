#pragma once
/// What skirmish.cpp is made of. The Lua of these is in scripts/skirmish_*.lua.

#include "core/types.hpp"
#include "lua/moho_bindings.hpp"
#include "scripts/embedded_script.hpp"

#include <map>
#include <string>

namespace osc { struct BootContext; }
namespace osc::sim { class ArmyBrain; class SimState; }

namespace osc::diagnostics {

/// What a script answers, as text; an error as "ERR: ...".
template <typename... Args>
std::string ask(lua_State* L, const scripts::EmbeddedScript& script, const Args&... args) {
    if (auto error = scripts::call(L, script, 1, args...)) return "ERR: " + *error;
    std::string answer = lua_isstring(L, -1) ? lua_tostring(L, -1) : "ERR: no text";
    lua_pop(L, 1);
    return answer;
}

/// OSC_AI_PROBES: what the AI's own scripts know and believe. Asking changes a little of it, because
/// some of the AI's functions keep their answers, so the questions stay in this order.
class AiReport {
public:
    explicit AiReport(const BootContext& ctx);
    void log(size_t army);

private:
    void line(size_t army, const char* label, const std::string& answer) const;
    void factories(size_t army) const;
    void unfinished(size_t army);
    void foreign_units(size_t army) const;
    void platoons(size_t army) const;
    void threads(size_t army) const;

    const BootContext& ctx_;
    lua_State* L_;
    bool graphs_done_ = false;
    std::map<u32, u32> first_seen_; ///< unfinished unit -> the tick
};

/// What the log says every hundred ticks: the match as a whole, and each army.
class SkirmishReport {
public:
    SkirmishReport(const BootContext& ctx, bool ask_ai);
    void log(u32 ticks);

private:
    void platoon_life() const;
    void unit_counts() const;
    void unit_count_difference(size_t army) const;
    void engine_counts() const;
    void current_units();
    void ai_counts() const;
    void orders(u32 ticks) const;
    void army(size_t army, sim::ArmyBrain& brain) const;
    void army_orders(size_t army) const;

    const BootContext& ctx_;
    bool ask_ai_;
    AiReport ai_;
    lua::GetCurrentUnitsStats units_before_; ///< as of the last report
};

/// --acu-path-test: the order by which an AI upgrades its commander (IssueScript, EnhanceTask), and
/// whether it is carried out. See tests/check_acu_path_gate.cmake.
class CommanderUpgrade {
public:
    CommanderUpgrade(const BootContext& ctx, u32 max_ticks);
    void after_tick(u32 ticks);
    bool passed(u32 ticks);

private:
    bool can_begin(u32 ticks) const;
    void give_order();

    const BootContext& ctx_;
    u32 max_ticks_;
    bool ordered_ = false, done_ = false;
    u32 ordered_at_ = 0;
    int repeated_ = 0;
    std::string commander_ = "NOT-DRIVEN"; ///< its id
};

} // namespace osc::diagnostics
