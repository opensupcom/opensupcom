#include "sim/army_brain.hpp"
#include "lua/category_utils.hpp"
#include "sim/entity_registry.hpp"
#include "sim/unit.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <sstream>
#include <utility>

extern "C" {
#include <lua.h>
}

namespace osc::sim {

void ArmyBrain::set_stored_resources(f64 mass, f64 energy) {
    economy_.mass.stored = mass;
    economy_.energy.stored = energy;
}

void ArmyBrain::take_back(const UnitEconomy& econ) {
    give_resources(econ.request.credit[1], econ.request.credit[0]);
}

void ArmyBrain::give_resources(f64 mass, f64 energy) {
    economy_.mass.given += mass;
    economy_.energy.given += energy;
}

void ArmyBrain::give_storage(f64 mass, f64 energy) {
    const auto give = [](ResourceState& resource, f64 amount) {
        resource.max_storage += amount - resource.given_storage;
        resource.given_storage = amount;
    };
    give(economy_.mass, mass);
    give(economy_.energy, energy);
}

f64 ArmyBrain::get_economy_income(const std::string& resource_type) const {
    if (resource_type == "MASS") return economy_.mass.income;
    if (resource_type == "ENERGY") return economy_.energy.income;
    return 0.0;
}

f64 ArmyBrain::get_economy_requested(const std::string& resource_type) const {
    if (resource_type == "MASS") return economy_.mass.requested;
    if (resource_type == "ENERGY") return economy_.energy.requested;
    return 0.0;
}

f64 ArmyBrain::get_economy_stored(const std::string& resource_type) const {
    if (resource_type == "MASS") return economy_.mass.stored;
    if (resource_type == "ENERGY") return economy_.energy.stored;
    return 0.0;
}

f64 ArmyBrain::get_economy_stored_ratio(const std::string& resource_type) const {
    if (resource_type == "MASS") {
        return economy_.mass.max_storage > 0
            ? economy_.mass.stored / economy_.mass.max_storage : 0.0;
    }
    if (resource_type == "ENERGY") {
        return economy_.energy.max_storage > 0
            ? economy_.energy.stored / economy_.energy.max_storage : 0.0;
    }
    return 0.0;
}

f64 ArmyBrain::get_economy_usage(const std::string& resource_type) const {
    if (resource_type == "MASS") return economy_.mass.used;
    if (resource_type == "ENERGY") return economy_.energy.used;
    return 0.0;
}

f64 ArmyBrain::get_economy_trend(const std::string& resource_type) const {
    if (resource_type == "MASS")
        return economy_.mass.income - economy_.mass.used;
    if (resource_type == "ENERGY")
        return economy_.energy.income - economy_.energy.used;
    return 0.0;
}

i32 ArmyBrain::live_unit_count(const EntityRegistry& registry) const {
    i32 count = 0;
    for (u32 id : registry.ordered_unit_ids(index_)) {
        const Entity* e = registry.find(id);
        if (e && e->army() == index_ && !e->destroyed()) count++;
    }
    return count;
}

f32 ArmyBrain::army_cap_cost_total(const EntityRegistry& registry) const {
    // In id order: the sum of floats depends on it.
    f32 total = 0.0f;
    for (u32 id : registry.ordered_unit_ids(index_)) {
        const Entity* e = registry.find(id);
        if (!e || e->army() != index_ || e->destroyed()) continue;
        const auto& unit = static_cast<const Unit&>(*e);
        if (!unit.has_unit_state("NoCost")) total += unit.cap_cost();
    }
    return total;
}

bool ArmyBrain::has_room_for(f32 cap_cost, const EntityRegistry& registry) const {
    return ignore_unit_cap_ || army_cap_cost_total(registry) + cap_cost <= unit_cap_;
}

bool ArmyBrain::is_build_restricted(
    lua_State* L,
    const std::unordered_set<std::string>& blueprint_categories) const {
    if (!L || build_restrictions_.empty()) return false;
    return osc::lua::restriction_ops_match(L, build_restrictions_.ops(),
                                           blueprint_categories);
}

std::vector<Entity*> ArmyBrain::get_units(EntityRegistry& registry) const {
    std::vector<Entity*> result;
    const auto ids = registry.ordered_unit_ids(index_);
    result.reserve(ids.size());
    for (u32 id : ids) {
        Entity* entity = registry.find(id);
        // A stale row must not hand a destroyed or foreign unit to Lua.
        if (entity && entity->is_unit() && !entity->destroyed() &&
            entity->army() == index_)
            result.push_back(entity);
    }
    return result;
}

void ArmyBrain::set_alliance(i32 other_army, Alliance alliance) {
    alliances_[other_army] = alliance;
}

Alliance ArmyBrain::get_alliance(i32 other_army) const {
    auto it = alliances_.find(other_army);
    if (it != alliances_.end()) return it->second;
    return other_army == index_ ? Alliance::Ally : Alliance::Neutral;
}

bool ArmyBrain::is_ally(i32 other_army) const {
    return get_alliance(other_army) == Alliance::Ally;
}

bool ArmyBrain::is_enemy(i32 other_army) const {
    return get_alliance(other_army) == Alliance::Enemy;
}

bool ArmyBrain::is_neutral(i32 other_army) const {
    auto it = alliances_.find(other_army);
    return it != alliances_.end() && it->second == Alliance::Neutral;
}

void ArmyBrain::update_economy(const EntityRegistry& registry, f64 dt,
                               std::span<ResourceRequest* const> events) {
    f64 mass_income = std::exchange(economy_.mass.shared, 0.0);
    f64 energy_income = std::exchange(economy_.energy.shared, 0.0);
    // What units make and allies pass on. The rest of the income is no part of the trend
    // (CEconomy +0x10 beside +0x08 in the exe).
    f64 mass_made = mass_income, energy_made = energy_income;
    // An army starts with none: retail's constructor (exe 0x00778ed4) reads
    // ai_InitialMassCurrencyMax and ai_InitialEnergyCurrencyMax, both 0, and
    // nothing shipped sets them.
    f64 total_storage_mass = economy_.mass.given_storage;
    f64 total_storage_energy = economy_.energy.given_storage;
    // All that is asked of this army, and one place that grants it: what economy events,
    // staging repairs, captures and missiles want to be paid in full, and what its units ask
    // for on this beat.
    std::vector<ResourceRequest*> requests;
    std::vector<ResourceRequest> overrides;
    const std::vector<u32> own = registry.ordered_unit_ids(index_);
    requests.reserve(events.size() + own.size());
    requests.assign(events.begin(), events.end());
    for (u32 id : own) {
        auto* entity=registry.find(id);
        if (!entity || !entity->is_unit() || entity->army()!=index_) continue;
        auto* unit=static_cast<Unit*>(entity);
        if (auto* request=unit->staging_repair_request(registry))
            requests.push_back(request);
        // A captor that has been destroyed this tick still pays: what is requested is
        // paid for, whoever asked (0x007790e0, Moho 0x1033cff0).
        if (auto* request=unit->capture_request()) requests.push_back(request);
        if (auto* request=unit->silo_request()) requests.push_back(request);
        unit->economy().silo_spent = {};
    }

    // Plain f64 sums in id order: every machine gets the same, and the values are retail's.
    for (u32 id : own) {
        Entity* ep = registry.find(id);
        if (!ep) continue;
        Entity& e = *ep;
        if (e.army() != index_ || e.destroyed() || !e.is_unit()) continue;
        auto& unit = static_cast<Unit&>(e);
        auto& econ = unit.economy();
        // Nor is a dead one: it pays and makes nothing any more (exe 0x006b15ba,
        // 0x006b166c). What it reclaimed on the tick before is still its army's.
        const bool takes_part = !unit.is_being_built() && !unit.is_killed();
        econ.settle_share(takes_part, dt);
        mass_income += econ.reclaim_mass;
        energy_income += econ.reclaim_energy;

        // A unit under construction takes no part in the economy. The engine has to see to
        // that: the scripts switch production on in OnCreate, and nothing in them waits for the
        // unit to be finished.
        if (!takes_part) continue;

        if (econ.production_active) {
            const f64 mass = econ.made(econ.production_mass), energy = econ.made(econ.production_energy);
            mass_income += mass;
            energy_income += energy;
            mass_made += mass;
            energy_made += energy;
        }

        if (econ.consumption_active) requests.push_back(&econ.request);
        if (econ.maintenance_active && econ.energy_maintenance_override >= 0.0) {
            if (overrides.empty()) overrides.reserve(own.size()); // held by address
            requests.push_back(&overrides.emplace_back(ResourceRequest{rounded({econ.energy_maintenance_override * dt, 0}), {}}));
        }

        total_storage_mass += econ.storage_mass;
        total_storage_energy += econ.storage_energy;
    }

    mass_income += std::exchange(economy_.mass.given, 0.0) / dt;
    energy_income += std::exchange(economy_.energy.given, 0.0) / dt;
    const f64 mass_in = std::max(0.0, mass_income), energy_in = std::max(0.0, energy_income);

    // Lobby handicap reduces what this army has to spend and store. What is said to come in
    // is the whole of it (exe 0x007795b3; the part is taken off a copy, 0x00779250).
    if (handicap_ > 0.0) {
        const f64 factor = 1.0 - handicap_;
        mass_income *= factor;
        energy_income *= factor;
    }

    // FAF patches the exe so that income is never negative. Vanilla does not.
    if (mass_income < 0.0) mass_income = 0.0;
    if (energy_income < 0.0) energy_income = 0.0;

    ResourcePair needed{};
    for (const auto* request : requests) {
        const auto need = request->outstanding();
        for (int r = 0; r < 2; ++r) needed[r] += need[r];
    }
    const ResourcePair available{energy_income * dt + economy_.energy.stored,
                                 mass_income * dt + economy_.mass.stored};
    ResourcePair used{};
    const auto spent = allocate_resource_requests(requests, available, &used);
    energy_efficiency_ = needed[0] > 0 ? spent[0] / needed[0] : 1.0;
    mass_efficiency_ = needed[1] > 0 ? spent[1] / needed[1] : 1.0;
    const auto settle = [&](ResourceState& state, int r, f64 income, f64 room) {
        state.income = income;
        state.requested = dt > 0 ? needed[r] / dt : 0.0;
        state.used = dt > 0 ? used[r] / dt : 0.0;
        state.max_storage = room;
        const f64 left = available[r] - spent[r];
        state.stored = std::clamp(left, 0.0, room);
        state.overflow = std::max(0.0, left - room);
    };
    settle(economy_.energy, 0, energy_in, total_storage_energy);
    settle(economy_.mass, 1, mass_in, total_storage_mass);

    // What the scripts' triggers watch to shed load; the engine never switches a unit off
    // itself. These are all that the original writes in an army's turn (exe 0x00779a2e to
    // 0x0077a243), but for Shared and AccumExcess, which its allies decide: see
    // SimState::share_overflow. Income and Output are of this beat, Trend is per second, and
    // what is produced is counted before the handicap takes its part.
    const auto write = [&](const std::string& kind, const ResourceState& state, f64 in, f64 out,
                           f64 trend) {
        const auto name = [&](const char* what) { return "Economy_" + (what + ("_" + kind)); };
        add_stat(name("TotalProduced"), in);
        add_stat(name("TotalConsumed"), out);
        set_stat(name("Income"), in);
        set_stat(name("Output"), out);
        set_stat(name("Stored"), state.stored);
        set_stat(name("MaxStorage"), state.max_storage);
        set_stat(name("Reclaimed"), state.reclaimed);
        set_stat(name("Trend"), trend);
        set_stat(name("Ratio"), state.max_storage > 0 ? state.stored / state.max_storage : 0.0);
        set_stat(name("PeakStorage"), std::max(get_stat(name("PeakStorage")), state.max_storage));
    };
    write("Mass", economy_.mass, mass_in * dt, spent[1], mass_made - economy_.mass.requested);
    write("Energy", economy_.energy, energy_in * dt, spent[0],
          energy_made - economy_.energy.requested);
    // The scores and AIBehaviors read these (Moho 0x102d9ac7, 0x102d9aec).
    set_stat("UnitCap_Current", army_cap_cost_total(registry));
    set_stat("UnitCap_MaxCap", unit_cap_);
}

std::vector<ArmyBrain::StatsTrigger> ArmyBrain::take_fired_stats_triggers(
    lua_State* L) {
    std::vector<StatsTrigger> fired;
    auto holds = [](const std::string& cmp, f64 stat, f64 want) {
        if (cmp == "LessThanOrEqual")    return stat <= want;
        if (cmp == "GreaterThanOrEqual") return stat >= want;
        if (cmp == "LessThan")           return stat <  want;
        if (cmp == "GreaterThan")        return stat >  want;
        if (cmp == "Equal")              return stat == want;
        return false;
    };
    auto it = stats_triggers_.begin();
    while (it != stats_triggers_.end()) {
        bool has_stat = false;
        f64 stat_value = 0.0;
        if (it->category.empty()) {
            auto s = stats_.find(it->stat);
            if (s != stats_.end()) {
                has_stat = true;
                stat_value = s->second;
            }
        } else if (L) {
            // A trigger with a category sums the per-blueprint stats. The expression is parsed
            // anew each time so that no Lua reference enters the sim's state.
            osc::lua::push_category_expression(L, it->category.c_str());
            const int category = lua_gettop(L);
            for (const auto& [blueprint_id, row] : blueprint_stats_) {
                (void)blueprint_id;
                const f64 value = row.get(it->stat);
                if (osc::lua::unit_matches_category(L, category,
                                                     row.categories)) {
                    stat_value += value;
                    has_stat = true;
                }
            }
            lua_pop(L, 1);
        }
        if (has_stat && holds(it->comparator, stat_value, it->value)) {
            fired.push_back(*it);
            it = stats_triggers_.erase(it);
        } else {
            ++it;
        }
    }
    return fired;
}

Platoon* ArmyBrain::create_platoon(const std::string& name) {
    auto p = std::make_unique<Platoon>();
    p->set_platoon_id(next_platoon_id_++);
    p->set_army_index(index_);
    p->set_name(name);
    auto* raw = p.get();
    platoons_.push_back(std::move(p));
    return raw;
}

Platoon* ArmyBrain::find_platoon_by_name(const std::string& name) {
    for (auto& p : platoons_) {
        if (!p->destroyed() && p->name() == name)
            return p.get();
    }
    return nullptr;
}

Platoon* ArmyBrain::find_platoon(u32 id) const {
    const auto it = std::lower_bound(
        platoons_.begin(), platoons_.end(), id,
        [](const std::unique_ptr<Platoon>& p, u32 want) {
            return p->platoon_id() < want;
        });
    return it != platoons_.end() && (*it)->platoon_id() == id ? it->get()
                                                              : nullptr;
}

Platoon* ArmyBrain::move_unit_to_platoon(Platoon* target, u32 entity_id) {
    if (!target) return nullptr;
    Platoon* emptied = nullptr;
    auto& census = platoon_reassign_census();
    census.moves++;
    bool pulled = false;
    for (auto& p : platoons_) {
        if (!p || p.get() == target) continue;
        // The pool is no exception: it holds the units without a platoon, and new platoons are
        // drawn from it. A busy unit left in it would have its PlatoonHandle pointed at the
        // pool by OnUnitsAddedToPlatoon.
        if (!p->destroyed() && p->name() == "ArmyPool" &&
            p->has_unit(entity_id) && target->name() != "ArmyPool")
            census.target_not_pool_but_pooled++;
        // A platoon that loses its last unit here is freed without PlatoonDisband, so nothing
        // it holds is given back.
        if (!p->destroyed() && p->has_unit(entity_id)) {
            pulled = true;
            // The pool has a name, so it is never freed for being empty.
            const bool was_last =
                p->unit_ids().size() == 1 && !p->uniquely_named();
            p->remove_unit(entity_id);
            if (was_last) {
                census.emptied_source++;
                emptied = p.get();
            }
        } else {
            p->remove_unit(entity_id);
        }
    }
    if (pulled) census.pulled_from_live++;
    target->add_unit(entity_id);
    return emptied;
}

void ArmyBrain::destroy_platoon(Platoon* p) {
    if (p) p->mark_destroyed();
    // compact_platoons frees it: a caller may still be iterating.
}

void ArmyBrain::add_blueprint_stat(const Unit& u, const std::string& stat,
                                   f64 delta, bool army_total) {
    auto& row = blueprint_stats_[u.blueprint_id()];
    // The same for every unit of the blueprint, so copied once.
    if (row.categories.empty()) row.categories = u.categories();
    f64& v = row.values[stat];
    v += delta;
    // Ours: retail does not clamp. A negative count here would be our fault and would upset
    // every builder condition.
    if (v < 0.0) v = 0.0;
    if (army_total) {
        f64& a = stats_[stat];
        a += delta;
        if (a < 0.0) a = 0.0;
    }
}

f64 ArmyBrain::blueprint_stat_total(const std::string& stat) const {
    f64 n = 0;
    for (const auto& [bp, row] : blueprint_stats_) n += row.get(stat);
    return n;
}

void ArmyBrain::on_unit_created_complete(Unit& u) {
    // Moho 0x10285e37. All of it depends on CapCost: a unit without one is counted nowhere.
    if (u.stat_membership() != Unit::StatMembership::None) return;
    if (!u.counts_towards_army_stats()) return;
    add_blueprint_stat(u, "Units_Active", 1.0, /*army_total=*/true);
    add_blueprint_stat(u, "Units_History", 1.0, /*army_total=*/true);
    u.set_stat_membership(Unit::StatMembership::Active);
}

void ArmyBrain::on_unit_created_incomplete(Unit& u) {
    // Moho 0x1028604d. This one does not depend on CapCost, and goes to the blueprint's row
    // only.
    if (u.stat_membership() != Unit::StatMembership::None) return;
    add_blueprint_stat(u, "Units_BeingBuilt", 1.0, /*army_total=*/false);
    u.set_stat_membership(Unit::StatMembership::BeingBuilt);
}

void ArmyBrain::on_unit_materialized(Unit& u) {
    // Moho 0x1028970d.
    if (u.stat_membership() != Unit::StatMembership::BeingBuilt) return;
    if (!u.counts_towards_army_stats()) {
        // Retail leaks here, and so do we: a unit with CapCost 0 that is finished stays in
        // Units_BeingBuilt, because the decrement at 0x10289866 depends on CapCost and the
        // increment does not.
        u.set_stat_membership(Unit::StatMembership::None);
        return;
    }
    add_blueprint_stat(u, "Units_Active", 1.0, /*army_total=*/true);
    add_blueprint_stat(u, "Units_History", 1.0, /*army_total=*/true);
    // Of the army alone, by no blueprint (exe 0x006b0c62, 0x006b0c9c).
    add_stat("Units_MassValue_Built", u.own_build_cost_mass());
    add_stat("Units_EnergyValue_Built", u.own_build_cost_energy());
    add_blueprint_stat(u, "Units_BeingBuilt", -1.0, /*army_total=*/false);
    u.set_stat_membership(Unit::StatMembership::Active);
}

void ArmyBrain::on_unit_released(Unit& u) {
    // Moho 0x102865f6: the flag decides whether Units_BeingBuilt or Units_Active is given back.
    switch (u.stat_membership()) {
        case Unit::StatMembership::BeingBuilt:
            add_blueprint_stat(u, "Units_BeingBuilt", -1.0,
                               /*army_total=*/false);
            break;
        case Unit::StatMembership::Active:
            add_blueprint_stat(u, "Units_Active", -1.0, /*army_total=*/true);
            break;
        case Unit::StatMembership::None:
            break;
    }
    u.set_stat_membership(Unit::StatMembership::None);
}

namespace {
/// What a unit that is killed was worth: its price, or as much as was built of it.
std::array<f64, 2> worth(const Unit& u) {
    const f64 part = u.is_being_built() ? static_cast<f64>(u.fraction_complete()) : 1.0;
    return {u.own_build_cost_mass() * part, u.own_build_cost_energy() * part};
}
} // namespace

void ArmyBrain::on_unit_killed(const Unit& u) {
    const auto [mass, energy] = worth(u);
    add_blueprint_stat(u, "Units_Killed", 1.0, /*army_total=*/true);
    add_stat("Units_MassValue_Lost", mass);
    add_stat("Units_EnergyValue_Lost", energy);
}

void ArmyBrain::on_enemy_killed(const Unit& u) {
    const auto [mass, energy] = worth(u);
    add_blueprint_stat(u, "Enemies_Killed", 1.0, /*army_total=*/true);
    add_stat("Enemies_MassValue_Destroyed", mass);
    add_stat("Enemies_EnergyValue_Destroyed", energy);
    if (u.has_category("COMMAND")) add_stat("Enemies_Commanders_Destroyed", 1.0);
}

u32 ArmyBrain::units_active_total() const {
    return static_cast<u32>(blueprint_stat_total("Units_Active"));
}

void ArmyBrain::compact_platoons() {
    // Only a platoon whose Lua handle has been severed can be freed, as in retail (Moho
    // 0x100b9580). One that still owns a reference stays rather than leave a dangling pointer.
    const size_t before = platoons_.size();
    platoons_.erase(
        std::remove_if(platoons_.begin(), platoons_.end(),
                       [](const std::unique_ptr<Platoon>& p) {
                           return p && p->destroyed() &&
                                  p->lua_table_ref() < 0;
                       }),
        platoons_.end());
    freed_platoons_ += before - platoons_.size();
}

} // namespace osc::sim
