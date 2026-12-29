#include "sim/influence_map.hpp"

#include "map/footprint.hpp"
#include "map/terrain.hpp"
#include "sim/decoy.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <algorithm>
#include <cmath>

namespace osc::sim {

namespace {
/// Where a threat is kept: OverallNotAssigned is Overall without the rest.
constexpr size_t kind(Threat type) {
    const auto t = static_cast<size_t>(type);
    return t == 0 ? 0 : t - 1;
}
u8 layer_bit(const std::string& name) {
    if (name == "Land") return map::kLayerLand;
    if (name == "Seabed") return map::kLayerSeabed;
    if (name == "Sub") return map::kLayerSub;
    return name == "Water" ? map::kLayerWater : 0;
}
} // namespace

Threat threat_named(std::string_view name) {
    static constexpr std::string_view kNames[] = {
        "Overall", "OverallNotAssigned", "Structures", "StructuresNotMex", "Naval", "Land", "Air",
        "Experimental", "Commander", "Artillery", "AntiAir", "AntiSurface", "AntiSub", "Economy",
        "Unknown"};
    const auto it = std::find(std::begin(kNames), std::end(kNames), name);
    return it == std::end(kNames) ? Threat::Overall
                                  : static_cast<Threat>(it - std::begin(kNames));
}

void InfluenceMap::fit(u32 map_width, u32 map_height) {
    const i32 w = static_cast<i32>(map_width), h = static_cast<i32>(map_height);
    size_ = std::max(32, std::max(w, h) / 16);
    columns_ = std::max(1, w / size_);
    rows_ = std::max(1, h / size_);
    assigned_.assign(static_cast<size_t>(columns_ * rows_), {});
    decay_ = assigned_;
    by_army_.clear();
}

InfluenceMap::Cell InfluenceMap::cell_of(const Vector3& at) const {
    return {std::clamp(static_cast<i32>(at.x) / size_, 0, columns_ - 1),
            std::clamp(static_cast<i32>(at.z) / size_, 0, rows_ - 1)};
}

Vector3 InfluenceMap::middle(i32 x, i32 z) const {
    return {static_cast<f32>(x * size_ + size_ / 2), 0, static_cast<f32>(z * size_ + size_ / 2)};
}

void InfluenceMap::see(const Unit& unit, u32 blip, const Vector3& at) {
    const auto [it, is_new] = sources_.try_emplace(blip);
    Source& s = it->second;
    if (is_new) {
        s.army = unit.army();
        s.air = unit.air_threat();
        s.surface = unit.surface_threat();
        s.sub = unit.sub_threat();
        s.economy = unit.economy_threat();
        s.mobile = unit.is_mobile();
        s.flies = unit.is_air_unit();
        s.mex = unit.has_category("MASSEXTRACTION");
        s.experimental = unit.has_category("EXPERIMENTAL");
        s.commander = unit.has_category("COMMAND");
    }
    s.at = at;
    s.strength = 1;
    s.hold = 10;
}

void InfluenceMap::assign(const Vector3& at, f32 amount, f32 decay, Threat type) {
    if (!size_ || type == Threat::OverallNotAssigned) return;
    const Cell c = cell_of(at);
    const size_t k = kind(type == Threat::Overall ? Threat::Unknown : type);
    f32& value = assigned_[index(c.x, c.z)][k];
    value += amount;
    decay_[index(c.x, c.z)][k] = value * (decay < 0 ? 0.01f : decay);
}

void InfluenceMap::update(const SimState& sim, i32 army) {
    if (!size_) return;
    for (size_t i = 0; i < assigned_.size(); ++i) {
        f32 total = 0;
        for (size_t k = 1; k < kKinds; ++k) {
            f32& value = assigned_[i][k];
            if (value > 0) value = std::max(value - decay_[i][k], 0.0f);
            total += value;
        }
        assigned_[i][0] = total;
    }
    by_army_.assign(sim.army_count(), std::vector<Threats>(assigned_.size()));
    for (auto it = sources_.begin(); it != sources_.end();) {
        Source& s = it->second;
        s.hold = std::max(0, s.hold - 1);
        if (s.hold == 0 && s.mobile) s.strength = std::max(0.0f, s.strength - 0.02f);
        if (s.strength <= 0) { it = sources_.erase(it); continue; }
        const u32 id = it->first;
        ++it;
        if (s.army < 0 || s.army >= static_cast<i32>(by_army_.size()) || s.army == army ||
            sim.is_ally(army, s.army))
            continue;
        const auto* e = sim.entity_registry().find(id);
        if (const Unit* unit = e && !e->destroyed() ? taken_for(*e) : nullptr) {
            const u8 known = e->is_decoy() ? static_cast<const Decoy*>(e)->recon(static_cast<u32>(army))
                                           : unit->recon(static_cast<u32>(army));
            s.layer = layer_bit(unit->layer());
            if (known & kReconKnownFake) s.strength = 0;
            else if (known & (kReconOmni | kReconLosEver)) s.identified = true;
        }
        const Cell c = cell_of(s.at);
        Threats& at = by_army_[static_cast<size_t>(s.army)][index(c.x, c.z)];
        const auto add = [&](Threat type, f32 value) { at[kind(type)] += value * s.strength; };
        const f32 all = s.economy + s.sub + s.surface + s.air;
        add(Threat::Overall, all);
        if (!s.mobile) {
            add(Threat::Structures, all);
            if (!s.mex) add(Threat::StructuresNotMex, all);
        } else if (s.flies) {
            add(Threat::Air, all);
        } else if (s.layer == map::kLayerLand) {
            add(Threat::Land, all);
        } else if (s.layer) {
            add(Threat::Naval, all);
        }
        if (!s.identified) {
            add(Threat::Unknown, all);
            continue;
        }
        if (s.experimental) add(Threat::Experimental, all);
        if (s.commander) add(Threat::Commander, all);
        // Artillery is always 0: retail looks for one category by the name of
        // "ARTILLERY, STRATEGIC" (exe 0x0071cf78), and there is none.
        add(Threat::AntiAir, s.air);
        add(Threat::AntiSurface, s.surface);
        add(Threat::AntiSub, s.sub);
        add(Threat::Economy, s.economy);
    }
}

// Exe 0x0071c1d0.
f32 InfluenceMap::threat(i32 x, i32 z, Threat type, i32 army) const {
    const size_t i = index(x, z), k = kind(type);
    f32 total = type == Threat::OverallNotAssigned ? 0 : assigned_[i][k];
    for (size_t a = 0; a < by_army_.size(); ++a)
        if (army < 0 || static_cast<size_t>(army) == a) total += by_army_[a][i][k];
    return total;
}

InfluenceMap::Range InfluenceMap::range(const SimState& sim, Cell c, i32 rings,
                                        bool restricted) const {
    Range r{std::max(0, c.x - rings), std::max(0, c.z - rings), std::min(columns_ - 1, c.x + rings),
            std::min(rows_ - 1, c.z + rings)};
    if (restricted && sim.has_playable_rect()) {
        r.x0 = std::max(r.x0, static_cast<i32>(sim.playable_x0()) / size_);
        r.z0 = std::max(r.z0, static_cast<i32>(sim.playable_z0()) / size_);
        r.x1 = std::min(r.x1, static_cast<i32>(sim.playable_x1()) / size_);
        r.z1 = std::min(r.z1, static_cast<i32>(sim.playable_z1()) / size_);
    }
    return r;
}

f32 InfluenceMap::sum(const SimState& sim, Cell c, i32 rings, bool restricted, Threat type,
                      i32 army) const {
    const Range r = range(sim, c, rings, restricted);
    f32 total = 0;
    for (i32 z = r.z0; z <= r.z1; ++z)
        for (i32 x = r.x0; x <= r.x1; ++x) total += threat(x, z, type, army);
    return total;
}

f32 InfluenceMap::around(const SimState& sim, const Vector3& at, i32 rings, bool restricted,
                         Threat type, i32 army) const {
    return size_ ? sum(sim, cell_of(at), rings, restricted, type, army) : 0;
}

std::vector<InfluenceMap::Square> InfluenceMap::squares_around(const SimState& sim,
                                                               const Vector3& at, i32 rings,
                                                               bool restricted, Threat type,
                                                               i32 army) const {
    std::vector<Square> out;
    if (!size_) return out;
    const Range r = range(sim, cell_of(at), rings, restricted);
    for (i32 z = r.z0; z <= r.z1; ++z)
        for (i32 x = r.x0; x <= r.x1; ++x)
            if (const f32 t = threat(x, z, type, army); t > 0) out.push_back({middle(x, z), t});
    // Retail's sort (0x00724c80) leaves equals as they were up to 32 squares.
    std::stable_sort(out.begin(), out.end(),
                     [](const Square& a, const Square& b) { return a.threat > b.threat; });
    return out;
}

f32 InfluenceMap::between(const SimState& sim, const Vector3& from, const Vector3& to,
                          bool restricted, Threat type, i32 army) const {
    if (!size_) return 0;
    const Cell a = cell_of(from), b = cell_of(to);
    const i32 step_x = b.x < a.x ? -1 : 1, step_z = b.z < a.z ? -1 : 1;
    const i32 far_x = std::abs(b.x - a.x), far_z = std::abs(b.z - a.z);
    // From middle to middle, across one side of a square at a time; through a
    // corner it goes by way of the square beyond the z side.
    f32 total = 0;
    for (i32 x = 0, z = 0; x <= far_x && z <= far_z;) {
        total += sum(sim, {a.x + x * step_x, a.z + z * step_z}, 0, restricted, type, army);
        const f32 to_x = (static_cast<f32>(x + 1 - far_x) - 0.5f) * static_cast<f32>(far_z);
        const f32 to_z = (static_cast<f32>(z + 1 - far_z) - 0.5f) * static_cast<f32>(far_x);
        if (to_z > to_x) ++x;
        else ++z;
    }
    return total;
}

InfluenceMap::Square InfluenceMap::highest(const SimState& sim, i32 rings, bool restricted,
                                           Threat type, i32 army, const Vector3& home) const {
    Square best;
    f32 best_far = 0;
    for (i32 z = 0; z < rows_; ++z)
        for (i32 x = 0; x < columns_; ++x) {
            // Without rings the square itself, inside the playable part or not.
            const f32 t = rings ? sum(sim, {x, z}, rings, restricted, type, army)
                                : threat(x, z, type, army);
            const Vector3 at = middle(x, z);
            const f32 dx = home.x - at.x, dz = home.z - at.z, far = dx * dx + dz * dz;
            const bool first = x == 0 && z == 0;
            if (first || t > best.threat || (t == best.threat && far < best_far)) {
                best = {at, t};
                best_far = far;
            }
        }
    return best;
}

} // namespace osc::sim
