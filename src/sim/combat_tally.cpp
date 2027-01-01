#include "sim/combat_tally.hpp"

#include "core/maths.h"
#include "sim/army_brain.hpp"
#include "sim/projectile.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"

extern "C" {
#include <lua.h>
}
#include <spdlog/spdlog.h>

#include <cmath>
#include <cstring>
#include <fstream>

namespace osc::sim {

CombatTally& CombatTally::instance() {
    static CombatTally tally;
    return tally;
}

i32 CombatTally::row(const std::string& blueprint, const std::string& label) {
    const auto [at, fresh] = index_.try_emplace({blueprint, label}, static_cast<i32>(rows_.size()));
    if (fresh) rows_.emplace_back();
    return at->second;
}

CombatTally::Origin CombatTally::of(Weapon& weapon, const Unit& owner) {
    if (weapon.tally_row < 0)
        weapon.tally_row = row(owner.blueprint_id(), weapon.label.empty() ? "?" : weapon.label);
    return {weapon.tally_row, owner.entity_id(), owner.army()};
}

CombatTally::Origin CombatTally::of_projectile(u32 projectile) const {
    const auto at = flying_.find(projectile);
    return at == flying_.end() ? Origin{} : at->second.origin;
}

void CombatTally::got_target(Weapon& weapon, const Unit& owner) {
    ++rows_[static_cast<size_t>(of(weapon, owner).row)].targets;
}

void CombatTally::waited(Weapon& weapon, const Unit& owner) {
    if (!weapon.target()) return;
    auto& r = rows_[static_cast<size_t>(of(weapon, owner).row)];
    ++r.ticks;
    ++r.waits[static_cast<size_t>(weapon.last_refusal)];
}

void CombatTally::shot(u32 projectile, Weapon& weapon, const Unit& owner, const Entity* target) {
    const auto origin = of(weapon, owner);
    auto& r = rows_[static_cast<size_t>(origin.row)];
    ++r.shots;
    const std::string whom = !target              ? "ground"
                             : target->is_unit() ? target->blueprint_id() + ":" + static_cast<const Unit*>(target)->layer()
                                                 : target->blueprint_id();
    ++r.against[whom].first;
    flying_[projectile] = {origin, false, false, whom, target ? target->entity_id() : 0};
    // Somebody who stands and shoots and never hits is worth a look at the place.
    auto& vain = vain_[owner.entity_id()];
    if (!target || vain.target != target->entity_id()) vain = {target ? target->entity_id() : 0, 0};
    if (++vain.shots % 500 == 0 && target) {
        const auto &a = owner.position(), &b = target->position();
        spdlog::info("[tally] tick {}: {} #{} ({}) at {:.1f} {:.1f} {:.1f} has shot {} times in vain with {} at {} #{} "
                     "at {:.1f} {:.1f} {:.1f}, {} away",
                     owner.last_update_tick(), owner.blueprint_id(), owner.entity_id(), owner.layer(), a.x, a.y, a.z,
                     vain.shots, weapon.label, whom, target->entity_id(), b.x, b.y, b.z,
                     static_cast<int>(maths::length(a.x - b.x, a.z - b.z)));
    }
}

void CombatTally::made(u32 projectile, const Entity& by) {
    if (by.is_projectile()) {
        const auto at = flying_.find(by.entity_id());
        if (at == flying_.end()) return;
        const Shot parent = at->second;
        if (!parent.script) ++rows_[static_cast<size_t>(parent.origin.row)].children;
        flying_[projectile] = {parent.origin, false, parent.script};
        return;
    }
    // Most of these are smoke and sparks: what becomes of them is not counted, only what
    // damage they do.
    const bool weapons = current_.row >= 0 && current_.launcher == by.entity_id();
    if (weapons || by.is_unit()) flying_[projectile] = {origin_of(&by), false, true};
}

void CombatTally::ended(u32 projectile, int impact) {
    const auto at = flying_.find(projectile);
    if (at == flying_.end() || at->second.ended) return;
    at->second.ended = true;
    if (at->second.script) return;
    auto& r = rows_[static_cast<size_t>(at->second.origin.row)];
    ++r.ended[static_cast<size_t>(impact)];
    if (impact < static_cast<int>(ImpactType::Shield) || at->second.meant_for.empty()) return;
    ++r.against[at->second.meant_for].second;
    vain_.erase(at->second.origin.launcher);
}

void CombatTally::gone(u32 projectile) {
    ended(projectile, 0);
    flying_.erase(projectile);
}

void CombatTally::cast(const char* impact) {
    if (current_.row < 0) return;
    auto& r = rows_[static_cast<size_t>(current_.row)];
    ++r.casts;
    for (int i = 1; i < static_cast<int>(r.ended.size()); ++i)
        if (!std::strcmp(impact, impact_type_name(static_cast<ImpactType>(i)))) {
            ++r.ended[static_cast<size_t>(i)];
            return;
        }
}

/// The scripts name a unit. It is the present origin's if that unit fired it, and nobody's
/// weapon if another unit did: somebody who blows up in the middle of being hit.
CombatTally::Origin CombatTally::origin_of(const Entity* instigator) {
    if (instigator && instigator->is_projectile())
        if (const auto at = flying_.find(instigator->entity_id()); at != flying_.end()) return at->second.origin;
    if (instigator && instigator->is_unit() &&
        (current_.row < 0 || current_.launcher != instigator->entity_id()))
        return {row(instigator->blueprint_id(), instigator->is_killed() ? "(death)" : "(script)"),
                instigator->entity_id(), instigator->army()};
    return current_.row >= 0 ? current_ : Origin{row("?", "?"), 0, instigator ? instigator->army() : -1};
}

bool CombatTally::friends(const SimState& sim, Origin origin, const Entity& target) {
    return target.army() >= 0 && origin.army >= 0 &&
           (origin.army == target.army() || sim.is_ally(origin.army, target.army()));
}

void CombatTally::arrived(const SimState& sim, const Entity* instigator, const Entity& target, f64 amount) {
    // A ship that sinks still hears of it, and has nothing left to lose.
    if ((!target.is_unit() && !target.is_shield()) || target.is_killed()) return;
    const auto origin = origin_of(instigator);
    if (friends(sim, origin, target)) return;
    auto& r = rows_[static_cast<size_t>(origin.row)];
    (target.is_shield() ? r.arrived_shields : r.arrived) += amount;
}

void CombatTally::lost(const SimState& sim, const Entity* instigator, const Entity& target, f64 amount) {
    const auto origin = origin_of(instigator);
    auto& r = rows_[static_cast<size_t>(origin.row)];
    if (!target.is_unit() && !target.is_shield()) {
        r.to_things += amount;
        return;
    }
    if (friends(sim, origin, target)) {
        r.friendly += amount;
        return;
    }
    if (target.is_shield()) {
        r.to_shields += amount;
        return;
    }
    const auto& unit = static_cast<const Unit&>(target);
    static constexpr std::array<const char*, Layers> names{"Land", "Seabed", "Sub", "Water", "Air"};
    for (size_t i = 0; i < names.size(); ++i)
        if (unit.layer() == names[i]) r.to[i] += amount;
    if (!unit.is_mobile()) r.to_buildings += amount;
}

void CombatTally::killed(const SimState& sim, const Entity* instigator, const Unit& victim) {
    auto& lives = lives_[victim.blueprint_id()];
    const bool nobody = !instigator && current_.row < 0;
    const auto origin = nobody ? Origin{} : origin_of(instigator);
    if (nobody || friends(sim, origin, victim)) {
        ++lives.otherwise;
        return;
    }
    ++(victim.is_being_built() ? lives.unfinished : lives.lost);
    auto& r = rows_[static_cast<size_t>(origin.row)];
    ++r.kills;
    r.kill_mass += victim.own_build_cost_mass() * (victim.is_being_built() ? victim.fraction_complete() : 1.0f);
}

void CombatTally::look(const SimState& sim) {
    const auto far_from = [](const Vector3& a, const Vector3& b) { return maths::length(a.x - b.x, a.z - b.z); };
    sim.entity_registry().for_each_unit([&](const Entity& e) {
        const auto* own = e.army() >= 0 && static_cast<size_t>(e.army()) < sim.army_count()
                              ? sim.army_at(static_cast<size_t>(e.army())) : nullptr;
        const auto& unit = static_cast<const Unit&>(e);
        if (!own || own->is_civilian() || e.destroyed() || e.is_killed() || unit.is_being_built()) return;
        auto& lives = lives_[unit.blueprint_id()];
        ++lives.looks;
        lives.idle += unit.command_queue().empty();
        const f32 home = far_from(unit.position(), own->start_position());
        for (size_t a = 0; a < sim.army_count(); ++a) {
            const auto* other = sim.army_at(a);
            if (!other || other->is_civilian() || !own->is_enemy(static_cast<i32>(a))) continue;
            if (far_from(unit.position(), other->start_position()) >= home) continue;
            ++lives.forward;
            break;
        }
    });
}

namespace {

/// Raw, so that no script's metamethod runs. Leaves the value on the stack.
void raw_field(lua_State* L, int table, const char* key) {
    lua_pushstring(L, key);
    lua_rawget(L, table);
}

std::string raw_text(lua_State* L, int table, const char* key) {
    raw_field(L, table, key);
    std::string text;
    if (lua_type(L, -1) == LUA_TBOOLEAN) text = lua_toboolean(L, -1) ? "1" : "";
    else if (lua_isstring(L, -1)) text = lua_tostring(L, -1);
    lua_pop(L, 1);
    for (char& c : text)
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return text;
}

std::string raw_text(lua_State* L, int table, const char* inner, const char* key) {
    raw_field(L, table, inner);
    const std::string text = lua_istable(L, -1) ? raw_text(L, lua_gettop(L), key) : "";
    lua_pop(L, 1);
    return text;
}

/// The strings of a list, or the keys and values of a table, with a space between them.
std::string raw_list(lua_State* L, int table, const char* key) {
    raw_field(L, table, key);
    std::map<std::string, std::string> sorted;
    std::string text;
    if (lua_istable(L, -1)) {
        const int list = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, list) != 0) {
            const bool named = lua_type(L, -2) == LUA_TSTRING;
            const char* value = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : nullptr;
            if (value) sorted[named ? std::string(lua_tostring(L, -2)) + "=" + value : value];
            lua_pop(L, 1);
        }
        for (const auto& [word, none] : sorted) text += (text.empty() ? "" : " ") + word;
    }
    lua_pop(L, 1);
    return text;
}

} // namespace

void CombatTally::write(const SimState& sim, lua_State* L) const {
    std::ofstream out(file());
    out << "match\tticks=" << sim.tick_count() << "\twinner=" << (sim.game_ended() ? sim.winners() : "") << '\n';

    struct Made {
        f64 finished = 0, alive = 0;
    };
    std::map<std::string, Made> made;
    for (size_t a = 0; a < sim.army_count(); ++a) {
        const auto* brain = sim.army_at(a);
        if (!brain) continue;
        out << "army\t" << a + 1 << "\tfaction=" << brain->faction() << "\tspent=" << brain->get_stat("Economy_TotalConsumed_Mass")
            << "\tbuilt=" << brain->get_stat("Units_History") << "\tlost=" << brain->get_stat("Units_Killed")
            << "\tkilled=" << brain->get_stat("Enemies_Killed") << '\n';
        if (brain->is_civilian()) continue; // theirs stand on the map from the start
        for (const auto& [id, stats] : brain->blueprint_stats()) {
            made[id].finished += stats.get("Units_History");
            made[id].alive += stats.get("Units_Active");
        }
    }

    out << "#unit\tid\tfinished\talive\tlost\tunfinished\totherwise\tlooks\tidle\tforward\tname\tfaction\tmass\tenergy\ttime\thealth\tmotion\tcategories\n";
    out << "#weapon\tid\tlabel\tcategory\trange_category\tdamage\tradius\tpulses\tinitial\trate\tsalvo\trange\tmin_range\t"
           "manual\ton_death\tdummy\tcounted\tnuke_inner\tnuke_outer\tprojectile\tbeam_life\tcollision_delay\tenabled_by\t"
           "layers\tnot_at\tonly_at\n";
    raw_field(L, LUA_GLOBALSINDEX, "__blueprints");
    const int all = lua_gettop(L);
    if (lua_istable(L, all)) {
        lua_pushnil(L);
        while (lua_next(L, all) != 0) {
            const int bp = lua_gettop(L);
            if (lua_type(L, -2) == LUA_TSTRING && lua_istable(L, bp)) {
                const std::string id = lua_tostring(L, -2);
                const std::string categories = raw_list(L, bp, "Categories");
                if (!categories.empty()) {
                    const auto m = made.find(id);
                    const auto l = lives_.find(id);
                    const Lives lives = l == lives_.end() ? Lives{} : l->second;
                    out << "unit\t" << id << '\t' << (m == made.end() ? 0 : m->second.finished) << '\t'
                        << (m == made.end() ? 0 : m->second.alive);
                    for (const u64 n : {lives.lost, lives.unfinished, lives.otherwise, lives.looks, lives.idle, lives.forward})
                        out << '\t' << n;
                    out << '\t';
                    const std::string name = raw_text(L, bp, "General", "UnitName"), what = raw_text(L, bp, "Description");
                    out << name << " | " << what << '\t' << raw_text(L, bp, "General", "FactionName") << '\t'
                        << raw_text(L, bp, "Economy", "BuildCostMass") << '\t' << raw_text(L, bp, "Economy", "BuildCostEnergy")
                        << '\t' << raw_text(L, bp, "Economy", "BuildTime") << '\t' << raw_text(L, bp, "Defense", "MaxHealth")
                        << '\t' << raw_text(L, bp, "Physics", "MotionType") << '\t' << categories << '\n';
                    raw_field(L, bp, "Weapon");
                    const int list = lua_gettop(L);
                    for (int i = 1; lua_istable(L, list); ++i) {
                        lua_rawgeti(L, list, i);
                        const int w = lua_gettop(L);
                        if (!lua_istable(L, w)) break;
                        out << "weapon\t" << id;
                        for (const char* key : {"Label", "WeaponCategory", "RangeCategory", "Damage", "DamageRadius", "DoTPulses",
                                                "InitialDamage", "RateOfFire", "MuzzleSalvoSize", "MaxRadius", "MinRadius",
                                                "ManualFire", "FireOnDeath", "DummyWeapon", "CountedProjectile",
                                                "NukeInnerRingDamage", "NukeOuterRingDamage", "ProjectileId", "BeamLifetime",
                                                "BeamCollisionDelay", "EnabledByEnhancement"})
                            out << '\t' << raw_text(L, w, key);
                        out << '\t' << raw_list(L, w, "FireTargetLayerCapsTable") << '\t'
                            << raw_text(L, w, "TargetRestrictDisallow") << '\t' << raw_text(L, w, "TargetRestrictOnlyAllow") << '\n';
                        lua_settop(L, list);
                    }
                }
            }
            lua_settop(L, bp - 1);
        }
    }
    lua_settop(L, all - 1);

    out << "#did\tid\tlabel\ttargets\tticks\tshots\tchildren\tcasts\tarrived\tarrived_shields\tkills\tkill_mass\tland\tseabed\t"
           "sub\twater\tair\tbuildings\tshields\tthings\tfriendly\tended\twaits\tagainst\n";
    for (const auto& [key, at] : index_) {
        const Row& r = rows_[static_cast<size_t>(at)];
        // Whoever only made smoke.
        if (!(r.targets || r.shots || r.casts || r.kills || r.arrived + r.arrived_shields + r.to_things + r.friendly > 0))
            continue;
        out << "did\t" << key.first << '\t' << key.second;
        for (const u64 n : {r.targets, r.ticks, r.shots, r.children, r.casts}) out << '\t' << n;
        out << '\t' << r.arrived << '\t' << r.arrived_shields << '\t' << r.kills << '\t' << r.kill_mass;
        for (const f64 n : r.to) out << '\t' << n;
        out << '\t' << r.to_buildings << '\t' << r.to_shields << '\t' << r.to_things << '\t' << r.friendly << '\t';
        for (size_t i = 0; i < r.ended.size(); ++i)
            if (r.ended[i]) out << (i ? impact_type_name(static_cast<ImpactType>(i)) : "Gone") << '=' << r.ended[i] << ' ';
        out << '\t';
        for (size_t i = 0; i < r.waits.size(); ++i)
            if (r.waits[i]) out << Weapon::refusal_name(static_cast<Weapon::FireRefusal>(i)) << '=' << r.waits[i] << ' ';
        out << '\t';
        for (const auto& [whom, n] : r.against) out << whom << '=' << n.first << '/' << n.second << ' ';
        out << '\n';
    }
    if (out.flush()) spdlog::info("Combat tally: {} weapons in {}", index_.size(), file());
    else spdlog::error("Combat tally: {} cannot be written", file());
}

} // namespace osc::sim
