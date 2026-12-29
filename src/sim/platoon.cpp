#include "sim/platoon.hpp"
#include "sim/entity_registry.hpp"

#include <algorithm>

namespace osc::sim {

void Platoon::add_unit(u32 entity_id) {
    had_units_ = true;
    if (!has_unit(entity_id))
        unit_ids_.push_back(entity_id);
}

void Platoon::remove_unit(u32 entity_id) {
    unit_ids_.erase(
        std::remove(unit_ids_.begin(), unit_ids_.end(), entity_id),
        unit_ids_.end());
    squad_map_.erase(entity_id);
}

bool Platoon::has_unit(u32 entity_id) const {
    return std::find(unit_ids_.begin(), unit_ids_.end(), entity_id)
           != unit_ids_.end();
}

Vector3 Platoon::get_position(const EntityRegistry& registry) const {
    f32 sx = 0, sy = 0, sz = 0;
    i32 count = 0;
    for (u32 id : unit_ids_) {
        auto* e = registry.find(id);
        if (e) {
            sx += e->position().x;
            sy += e->position().y;
            sz += e->position().z;
            ++count;
        }
    }
    if (count == 0) return {};
    return {sx / count, sy / count, sz / count};
}

void Platoon::set_unit_squad(u32 entity_id, const std::string& squad) {
    squad_map_[entity_id] = squad;
    ensure_squad(squad, "");
}

static const std::string empty_squad;

static std::string squad_key(std::string squad) {
    for (char& c : squad)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return squad;
}

void Platoon::ensure_squad(const std::string& squad, const std::string& formation) {
    // A squad that exists keeps its formation (exe 0x005949c4).
    squad_formations_.try_emplace(squad_key(squad), formation);
}

const std::string& Platoon::squad_formation(const std::string& squad) const {
    const auto it = squad_formations_.find(squad_key(squad));
    return it == squad_formations_.end() ? empty_squad : it->second;
}

const std::string& Platoon::get_unit_squad(u32 entity_id) const {
    auto it = squad_map_.find(entity_id);
    return (it != squad_map_.end()) ? it->second : empty_squad;
}

int Platoon::priority_targets_ref(const std::string& squad) const {
    auto it = priority_targets_refs_.find(squad);
    return it == priority_targets_refs_.end() ? -2 : it->second;
}

void Platoon::set_priority_targets_ref(const std::string& squad, int ref) {
    priority_targets_refs_[squad] = ref;
}

PlatoonDisbandThrottle& platoon_disband_throttle() {
    static PlatoonDisbandThrottle t;
    return t;
}

PlatoonReassignCensus& platoon_reassign_census() {
    static PlatoonReassignCensus c;
    return c;
}

} // namespace osc::sim
