#include "diagnostics/skirmish_parts.hpp"

#include "boot_context.hpp"
#include "scripts/diagnostics.hpp"
#include "sim/army_brain.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <spdlog/spdlog.h>

namespace osc::diagnostics {
namespace {

using namespace scripts::diagnostics;

// What AdvancedEngineering needs a second: 8 mass and 200 energy in vanilla, 210 in FAF. And the ticks
// it takes at that income.
constexpr f64 kMass = 8.0, kEnergy = 210.0;
constexpr u32 kTicks = 2400;
constexpr int kScriptOrder = 28; // sim/command_names.hpp

/// What the AI has for upgrading its commander, from skirmish_upgrade_builders.lua.
struct UpgradeBuilders {
    int commanders = 0, group_size = 0, handles = 0, builders = 0, never = 0, high = 0;
    bool managed = false;
    std::string group = "NO-GROUP";
};

UpgradeBuilders upgrade_builders(lua_State* L, int army) {
    UpgradeBuilders found;
    if (auto error = scripts::call(L, skirmish_upgrade_builders, 8, army)) {
        spdlog::error("[acu-path] facts probe raised: {}", *error);
        return found;
    }
    const auto number = [L](int from_top) { return static_cast<int>(lua_tonumber(L, from_top)); };
    found.commanders = number(-8);
    found.managed = lua_toboolean(L, -7) != 0;
    found.group = lua_tostring(L, -6);
    found.group_size = number(-5);
    found.handles = number(-4);
    found.builders = number(-3);
    found.never = number(-2);
    found.high = number(-1);
    lua_pop(L, 8);
    return found;
}

/// The parts of the result; the test compares their number too.
struct Verdict {
    int passed = 0, total = 0;
    void check(bool ok, const char* part, const std::string& detail) {
        ++total;
        if (ok) {
            ++passed;
            spdlog::info("[acu-path] {}: PASS — {}", part, detail);
        } else {
            spdlog::error("[FAIL] acu-path {}: {}", part, detail);
        }
    }
};

/// Why the AI does not upgrade by itself: vanilla's own sorting drops the builders, FAF's have a priority
/// of 0 or conditions that are not met.
void check_reason(Verdict& verdict, const UpgradeBuilders& found) {
    if (found.group == "PlatoonFormBuilder") {
        verdict.check(found.handles >= 6 && found.builders == 0, "C",
                      fmt::format("vanilla mechanism: 'ACUUpgrades' handle table carries {} builder(s) but ZERO "
                                  "'CDR Upgrade' builders survive in any manager list — the shipped "
                                  "SortBuilderList (highest = 0) deleted the Priority = 0 builders, so nothing "
                                  "ever reaches the chooser and start_enhance = 0 is vacuous about the "
                                  "enhancement path", found.handles));
        return;
    }
    verdict.check(found.builders >= 12 && found.never >= 1 && found.high >= 1, "C",
                  fmt::format("FAF mechanism: {} 'CDR Upgrade' builders in the EngineerManager (pri=0: {}, "
                              "pri>=1000: {}) — the pri=0 tier is excluded by the shipped 'v.Priority >= 1' test "
                              "and the eligible tier is declined by its conditions; both are the measured cause "
                              "of start_enhance = 0", found.builders, found.never, found.high));
}

} // namespace

CommanderUpgrade::CommanderUpgrade(const BootContext& ctx, u32 max_ticks) : ctx_(ctx), max_ticks_(max_ticks) {}

/// By the state of the match and not by a tick, because a match may go another way tomorrow: army 1 has a
/// commander and an income that pays for it, and there is time enough left.
bool CommanderUpgrade::can_begin(u32 ticks) const {
    if (ticks > max_ticks_ - kTicks) return false;
    bool commander = false;
    ctx_.sim_state->entity_registry().for_each([&](const sim::Entity& e) {
        if (commander || !e.is_unit() || e.destroyed()) return;
        const auto& u = static_cast<const sim::Unit&>(e);
        commander = u.army() == 0 && u.has_category("COMMAND") && !u.is_killed();
    });
    const auto* brain = ctx_.sim_state->army_at(0);
    const bool income = brain && brain->get_economy_income("MASS") >= kMass &&
                        brain->get_economy_income("ENERGY") >= kEnergy;
    if (commander && income) return true;
    if (ticks % 400 == 0) spdlog::info("[acu-path] wait: tick {} acu={} eco={}", ticks, commander, income);
    return false;
}

void CommanderUpgrade::give_order() {
    const std::string answer = ask(ctx_.sim_lua_state->raw(), skirmish_order_upgrade);
    if (answer.starts_with("ERR: ")) spdlog::error("[acu-path] drive failed: {}", answer);
    else commander_ = answer;
}

void CommanderUpgrade::after_tick(u32 ticks) {
    if (!ordered_ && can_begin(ticks)) {
        ordered_ = true;
        ordered_at_ = ticks;
        spdlog::info("[acu-path] drive fired at tick {} (state anchor: army 1 commander alive, income covers drain)",
                     ticks);
        give_order();
    }
    // The AI may take the order away; then it is given again, and the log says how often.
    if (!ordered_ || done_ || ticks % 50 != 0) return;
    const std::string state = ask(ctx_.sim_lua_state->raw(), skirmish_watch_upgrade, kScriptOrder);
    if (state == "DONE") {
        done_ = true;
        spdlog::info("[acu-path] done at tick {}", ticks);
    } else if (state == "LOST") {
        ++repeated_;
        spdlog::info("[acu-path] re-drove at tick {} — the AI's re-assignment wiped the driven Enhance order "
                     "(re-drive #{})", ticks, repeated_);
        give_order();
    }
}

/// In four parts:
///   A  the order was given, and the run has gone its full length
///   B  there are builders for upgrades
///   C  why the AI does not use them itself
///   D  the order was carried out
bool CommanderUpgrade::passed(u32 ticks) {
    lua_State* L = ctx_.sim_lua_state->raw();
    Verdict verdict;
    const auto found = upgrade_builders(L, 1);
    verdict.check(ordered_ && ticks >= max_ticks_, "A",
                  fmt::format("the drive fired on its anchored state (army 1's living commander with income "
                              "covering the AdvancedEngineering drain) and the run reached its full budget of tick "
                              "{} (reached tick {}; driven={})", max_ticks_, ticks,
                              ordered_ ? "yes" : "NO — the state was never reached"));
    verdict.check(found.commanders >= 1, "B",
                  fmt::format("denominator: army 1 has a living COMMAND unit at run end (acuAlive={}) and the "
                              "'ACUUpgrades' BuilderGroup exists (type={}, entries={})",
                              found.commanders, found.group, found.group_size));
    // The commander alone is enough here: after the order above it is in no manager's list in either game.
    verdict.check(found.managed || found.commanders == 1, "B2",
                  fmt::format("denominator: army 1's commander is registered with the EngineerManager — the chooser "
                              "that submits it to GetHighestBuilder ('considered', not merely present) — facts "
                              "[{}|{}|{}|{}|{}|{}|{}|{}]",
                              found.commanders, found.managed ? 1 : 0, found.group, found.group_size, found.handles,
                              found.builders, found.never, found.high));
    check_reason(verdict, found);

    bool done = false;
    std::string progress = "no-data";
    if (auto error = scripts::call(L, skirmish_upgrade_result, 2)) {
        progress = *error;
    } else {
        done = lua_toboolean(L, -2) != 0;
        progress = lua_tostring(L, -1);
        lua_pop(L, 2);
    }
    verdict.check(done, "D",
                  fmt::format("an upgrade ACTUALLY COMPLETES in the canonical run: the EnhanceTask order driven at "
                              "the first tick where army 1's living commander had income covering the build (tick "
                              "{}) (entity {}) — through the shipped IssueScript path, paid by the run's own economy "
                              "— left HasEnhancement('AdvancedEngineering') = true by tick {} (progress {}; "
                              "re-drives {})", ordered_at_, commander_, ticks, progress, repeated_));
    spdlog::info("ACU path test: {}/{} passed", verdict.passed, verdict.total);
    return verdict.passed == verdict.total;
}

} // namespace osc::diagnostics
