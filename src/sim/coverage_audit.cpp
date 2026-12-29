#include "sim/coverage_audit.hpp"

#include "sim/entity_registry.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}
#include <spdlog/spdlog.h>

#include <algorithm>

namespace osc::sim {

CoverageAudit& CoverageAudit::instance() {
    static CoverageAudit inst;
    return inst;
}

namespace {

std::string str_field(lua_State* L, int tbl, const char* key) {
    lua_pushstring(L, key);
    lua_gettable(L, tbl);
    std::string v;
    if (lua_isstring(L, -1) || lua_isnumber(L, -1)) v = lua_tostring(L, -1);
    lua_pop(L, 1);
    return v;
}

f32 num_field(lua_State* L, int tbl, const char* key) {
    lua_pushstring(L, key);
    lua_gettable(L, tbl);
    f32 v = lua_isnumber(L, -1) ? static_cast<f32>(lua_tonumber(L, -1)) : 0.0f;
    lua_pop(L, 1);
    return v;
}

bool truthy_field(lua_State* L, int tbl, const char* key) {
    lua_pushstring(L, key);
    lua_gettable(L, tbl);
    bool v = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return v;
}

std::string tier_of(lua_State* L, int bp) {
    lua_pushstring(L, "Categories");
    lua_gettable(L, bp);
    std::string tier = "-";
    if (lua_istable(L, -1)) {
        lua_pushnil(L);
        while (lua_next(L, -2) != 0) {
            if (lua_isstring(L, -1)) {
                std::string c = lua_tostring(L, -1);
                if (c == "EXPERIMENTAL") tier = "XP";
                else if (c == "TECH3" && tier != "XP") tier = "T3";
                else if (c == "TECH2" && tier != "XP" && tier != "T3") tier = "T2";
                else if (c == "TECH1" && tier == "-") tier = "T1";
            }
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
    return tier;
}

} // namespace

void CoverageAudit::build_catalogue(lua_State* L) {
    if (!L) return;
    weapons_.clear();
    unit_catalogue_.clear();
    unit_tier_.clear();

    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        spdlog::warn("[audit] __blueprints is not a table — no catalogue built");
        return;
    }
    int blueprints = lua_gettop(L);

    lua_pushnil(L);
    while (lua_next(L, blueprints) != 0) {
        if (!lua_isstring(L, -2) || !lua_istable(L, -1)) {
            lua_pop(L, 1);
            continue;
        }
        std::string bp_id = lua_tostring(L, -2);
        int bp = lua_gettop(L);

        // Projectile and prop blueprints are in the same table; only units have categories.
        lua_pushstring(L, "Categories");
        lua_gettable(L, bp);
        const bool is_unit = lua_istable(L, -1);
        lua_pop(L, 1);

        if (is_unit) {
            unit_catalogue_.insert(bp_id);
            unit_tier_[bp_id] = tier_of(L, bp);

            lua_pushstring(L, "Weapon");
            lua_gettable(L, bp);
            if (lua_istable(L, -1)) {
                int warr = lua_gettop(L);
                int i = 1;
                while (true) {
                    lua_rawgeti(L, warr, i++);
                    if (lua_isnil(L, -1)) { lua_pop(L, 1); break; }
                    if (!lua_istable(L, -1)) { lua_pop(L, 1); continue; }
                    int w = lua_gettop(L);
                    WeaponEntry e;
                    e.unit_bp = bp_id;
                    e.label = str_field(L, w, "Label");
                    if (e.label.empty()) e.label = "<unlabelled>";
                    e.category = str_field(L, w, "WeaponCategory");
                    if (e.category.empty()) e.category = "<none>";
                    e.projectile = str_field(L, w, "ProjectileId");
                    e.nuke = truthy_field(L, w, "NukeWeapon");
                    e.damage = num_field(L, w, "Damage");
                    // Only beam definitions have either of these.
                    e.beam = num_field(L, w, "BeamLifetime") > 0 ||
                             num_field(L, w, "BeamCollisionDelay") > 0 ||
                             !str_field(L, w, "BeamWeapon").empty();
                    weapons_.push_back(std::move(e));
                    lua_pop(L, 1); // weapon table
                }
            }
            lua_pop(L, 1); // Weapon
        }
        lua_pop(L, 1); // value
    }
    lua_pop(L, 1); // __blueprints

    spdlog::info("[audit] catalogue: {} unit blueprints, {} weapon definitions",
                 unit_catalogue_.size(), weapons_.size());
}

void CoverageAudit::sample_living_units(const EntityRegistry& registry) {
    if (!enabled) return;
    registry.for_each([&](const Entity& e) {
        if (e.destroyed() || !e.is_unit()) return;
        const auto& u = static_cast<const Unit&>(e);
        if (!u.blueprint_id().empty()) units_seen_.insert(u.blueprint_id());
    });
}

void CoverageAudit::record_fire(const std::string& unit_bp,
                                 const std::string& label) {
    if (!enabled) return;
    fired_[key(unit_bp, label.empty() ? "<unlabelled>" : label)]++;
}

void CoverageAudit::record_impact(const std::string& proj_bp,
                                  bool has_lua_table, bool has_onimpact,
                                  int damagedata_state) {
    if (!enabled) return;
    impacts_.total++;
    if (has_lua_table) impacts_.with_lua_table++;
    if (has_onimpact) impacts_.with_onimpact++;
    if (has_lua_table && !has_onimpact)
        no_onimpact_by_proj_[proj_bp.empty() ? "<no blueprint>" : proj_bp]++;
    switch (damagedata_state) {
        case DD_TABLE: impacts_.damagedata_table++; break;
        case DD_EMPTY: impacts_.damagedata_empty++; break;
        default:
            impacts_.damagedata_nil++;
            dd_nil_by_proj_[proj_bp.empty() ? "<no blueprint>" : proj_bp]++;
            break;
    }
}

void CoverageAudit::record_damagedata_type(const char* type_name) {
    if (!enabled) return;
    dd_type_[type_name ? type_name : "?"]++;
}

void CoverageAudit::record_impacts_field(int value) {
    if (!enabled) return;
    impacts_field_[value]++;
}

void CoverageAudit::record_impact_source(const std::string& source,
                                         int linedefined) {
    if (!enabled) return;
    onimpact_source_[source + ":" + std::to_string(linedefined)]++;
}

void CoverageAudit::record_impact_outcome(bool onimpact_errored,
                                          bool shot_lost) {
    if (!enabled) return;
    if (onimpact_errored) impacts_.onimpact_error++;
    if (shot_lost) impacts_.shots_lost++;
}

void CoverageAudit::report() const {
    if (weapons_.empty() && unit_catalogue_.empty()) {
        spdlog::info("[audit] no catalogue — nothing to report");
        return;
    }

    spdlog::info("========================================================");
    spdlog::info("COVERAGE AUDIT — UNITS");
    std::map<std::string, std::pair<u32, u32>> by_tier; // tier -> {seen, total}
    for (const auto& bp : unit_catalogue_) {
        auto it = unit_tier_.find(bp);
        const std::string tier = it == unit_tier_.end() ? "-" : it->second;
        auto& slot = by_tier[tier];
        slot.second++;
        if (units_seen_.count(bp)) slot.first++;
    }
    for (const auto& [tier, c] : by_tier)
        spdlog::info("  {:>3}: {:4} of {:4} blueprints ever seen alive", tier,
                     c.first, c.second);
    spdlog::info("  total: {} of {} unit blueprints ever seen alive",
                 units_seen_.size(), unit_catalogue_.size());

    spdlog::info("COVERAGE AUDIT — WEAPONS (by blueprint WeaponCategory)");
    struct Bucket { u32 fired = 0, total = 0; std::vector<std::string> silent; };
    std::map<std::string, Bucket> by_cat;
    for (const auto& w : weapons_) {
        std::string cat = w.category;
        if (w.nuke) cat += " [nuke]";
        else if (w.beam) cat += " [beam]";
        auto& b = by_cat[cat];
        b.total++;
        if (fired_.count(key(w.unit_bp, w.label))) b.fired++;
        else if (b.silent.size() < 6)
            b.silent.push_back(w.unit_bp + ":" + w.label);
    }
    std::vector<std::pair<f32, std::string>> ranked;
    for (const auto& [cat, b] : by_cat)
        ranked.push_back({b.total ? static_cast<f32>(b.fired) / b.total : 0.0f,
                          cat});
    std::sort(ranked.begin(), ranked.end());
    for (const auto& [frac, cat] : ranked) {
        const auto& b = by_cat.at(cat);
        spdlog::info("  {:>28}: {:4}/{:4} fired ({:.0f}%)", cat, b.fired,
                     b.total, frac * 100.0f);
        if (!b.silent.empty()) {
            std::string ex;
            for (const auto& s : b.silent) ex += s + " ";
            spdlog::info("      never fired e.g.: {}", ex);
        }
    }
    u32 total_fired = 0;
    for (const auto& [cat, b] : by_cat) total_fired += b.fired;
    spdlog::info("  total: {} of {} weapon definitions ever fired", total_fired,
                 weapons_.size());
    spdlog::info("  NOTE a never-fired weapon means INVESTIGATE, not proven "
                 "absent: the unit may simply never have been built, or built "
                 "and killed between two census samples.");
    spdlog::info("  NOTE the Death bucket CANNOT be non-zero here, whatever the "
                 "engine does. record_fire hooks Weapon::spawn_projectile, and "
                 "death weapons never reach it: Unit:OnKilled -> DoDeathWeapon "
                 "-> WeaponInstances['DeathWeapon']:Fire() goes through "
                 "unit:CreateProjectile (BareBonesWeapon/DeathNukeWeapon, "
                 "defaultweapons.lua:1188/1671). Read Death 0/N as UNMEASURED, "
                 "not as absent — only 40 unit blueprints even carry the label.");

    if (impacts_.total > 0) {
        const auto& i = impacts_;
        auto pct = [&](u64 n) {
            return 100.0f * static_cast<f32>(n) / static_cast<f32>(i.total);
        };
        spdlog::info("COVERAGE AUDIT — PROJECTILE IMPACTS");
        spdlog::info("  {:6} impacts total", i.total);
        spdlog::info("  {:6} ({:5.1f}%) had a Lua table", i.with_lua_table,
                     pct(i.with_lua_table));
        spdlog::info("  {:6} ({:5.1f}%) had a callable OnImpact",
                     i.with_onimpact, pct(i.with_onimpact));
        spdlog::info("  {:6} ({:5.1f}%) OnImpact raised", i.onimpact_error,
                     pct(i.onimpact_error));
        spdlog::info("  DamageData at impact:  {} table / {} EMPTY / {} NIL",
                     i.damagedata_table, i.damagedata_empty,
                     i.damagedata_nil);
        spdlog::info("  {:6} ({:5.1f}%) LOST — no Lua handled the impact, so "
                     "the shot dealt no damage",
                     i.shots_lost, pct(i.shots_lost));
        spdlog::info("  READ THIS AS: DamageData nil means the weapon-side Lua "
                     "chain (CreateProjectileForWeapon -> PassDamageData) did "
                     "not run, so Lua's DoDamage has nothing to apply however "
                     "well the OnImpact dispatch works.");
        if (!dd_type_.empty()) {
            std::string t;
            for (const auto& [n, c] : dd_type_)
                t += n + "=" + std::to_string(c) + " ";
            spdlog::info("  self.DamageData Lua type at impact: {}", t);
        }
        if (!impacts_field_.empty()) {
            std::string t;
            for (const auto& [v, c] : impacts_field_)
                t += (v < 0 ? std::string("absent") : std::to_string(v)) + "=" +
                     std::to_string(c) + " ";
            spdlog::info("  self.Impacts after a successful OnImpact: {}", t);
        }
        if (!onimpact_source_.empty()) {
            spdlog::info("  the OnImpact actually invoked (source:line):");
            std::vector<std::pair<u64, std::string>> src;
            for (const auto& [s, n] : onimpact_source_) src.push_back({n, s});
            std::sort(src.rbegin(), src.rend());
            for (const auto& [n, s] : src)
                spdlog::info("      {:6}  {}", n, s);
        }
        if (!no_onimpact_by_proj_.empty()) {
            std::vector<std::pair<u64, std::string>> worst;
            for (const auto& [bp, n] : no_onimpact_by_proj_)
                worst.push_back({n, bp});
            std::sort(worst.rbegin(), worst.rend());
            spdlog::info("  LOST SHOTS — impacted with a Lua table but no "
                         "callable OnImpact (all):");
            for (const auto& [n, bp] : worst)
                spdlog::info("      {:6}  {}", n, bp);
        }
        if (!dd_nil_by_proj_.empty()) {
            std::vector<std::pair<u64, std::string>> worst;
            for (const auto& [bp, n] : dd_nil_by_proj_) worst.push_back({n, bp});
            std::sort(worst.rbegin(), worst.rend());
            spdlog::info("  projectiles arriving with no DamageData (top 10):");
            for (size_t k = 0; k < worst.size() && k < 10; k++)
                spdlog::info("      {:6}  {}", worst[k].first, worst[k].second);
        }
    }
    spdlog::info("========================================================");
}

} // namespace osc::sim
