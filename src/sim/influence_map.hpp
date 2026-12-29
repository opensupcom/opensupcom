#pragma once

#include "core/types.hpp"
#include "sim/entity.hpp"

#include <array>
#include <map>
#include <string_view>
#include <vector>

namespace osc::sim {

class SimState;
class Unit;

/// What an AI can ask about (THREATTYPE_*, exe 0x0071c010).
enum class Threat : u8 {
    Overall, OverallNotAssigned, Structures, StructuresNotMex, Naval, Land, Air,
    Experimental, Commander, Artillery, AntiAir, AntiSurface, AntiSub, Economy, Unknown
};
/// Anything it does not know is Overall, as an absent argument is.
Threat threat_named(std::string_view name);

/// What an army's AI believes of the threats on the map (retail's CInfluenceMap).
///
/// It is made of the army's blips, so it knows nothing of what the army has never
/// detected. A unit that gets out of sight counts for another 30 seconds where it
/// was last, and then fades; a building counts until somebody sees that it is
/// gone. What has only been a dot on the radar counts as Unknown, and in Overall.
/// The numbers are worked out every 30 ticks, so they are up to 3 seconds old.
///
/// The map is made of squares, a sixteenth of the longer side of the map each and
/// at least 32 ogrids (exe 0x007055de).
class InfluenceMap {
public:
    static constexpr u32 kTicksBetween = 30; // exe 0x0070686a

    void fit(u32 map_width, u32 map_height);
    i32 size() const { return size_; }

    /// The army has a blip of the unit, or still has it (exe 0x0071c790, 0x0071c9b0).
    /// A decoy counts like the unit it is taken for.
    void see(const Unit& unit, u32 blip, const Vector3& at);
    /// It has seen that a building is no longer there (exe 0x0071c930).
    void forget(u32 entity_id) { sources_.erase(entity_id); }
    /// AssignThreatAtPosition: added to what is there, and gone after 1 / `decay`
    /// updates; below zero means a hundredth (exe 0x0071d580).
    void assign(const Vector3& at, f32 amount, f32 decay, Threat type);
    /// Exe 0x0071cf00.
    void update(const SimState& sim, i32 army);

    // `army` -1 is every army; `restricted` leaves out squares beyond the playable part of the
    // map.

    /// The square the place is in and `rings` more on every side (exe 0x0071ca70).
    f32 around(const SimState& sim, const Vector3& at, i32 rings, bool restricted, Threat type,
               i32 army) const;
    struct Square {
        Vector3 middle;
        f32 threat = 0;
    };
    /// Those squares one by one, without the empty ones, the worst first (exe 0x0071dc50).
    std::vector<Square> squares_around(const SimState& sim, const Vector3& at, i32 rings,
                                       bool restricted, Threat type, i32 army) const;
    /// The sum over the squares on the way (exe 0x0071d8e0).
    f32 between(const SimState& sim, const Vector3& from, const Vector3& to, bool restricted,
                Threat type, i32 army) const;
    /// The worst square with its `rings`, of equals the nearest to `home` (exe 0x0071da40).
    Square highest(const SimState& sim, i32 rings, bool restricted, Threat type, i32 army,
                   const Vector3& home) const;

private:
    static constexpr size_t kKinds = 14; // Overall to Unknown, without OverallNotAssigned
    using Threats = std::array<f32, kKinds>;
    struct Source {
        i32 army = -1;
        Vector3 at;
        f32 air = 0, surface = 0, sub = 0, economy = 0;
        bool mobile = false, flies = false, mex = false, experimental = false, commander = false;
        u8 layer = 0;          // LayerBits
        bool identified = false; // seen once, or in omni range
        f32 strength = 1;
        i32 hold = 10;         // updates until it begins to fade
    };
    struct Cell { i32 x = 0, z = 0; };
    /// The squares of a question that are on the map.
    struct Range { i32 x0, z0, x1, z1; };

    Cell cell_of(const Vector3& at) const;
    size_t index(i32 x, i32 z) const { return static_cast<size_t>(z * columns_ + x); }
    Vector3 middle(i32 x, i32 z) const;
    Range range(const SimState& sim, Cell c, i32 rings, bool restricted) const;
    f32 threat(i32 x, i32 z, Threat type, i32 army) const;
    f32 sum(const SimState& sim, Cell c, i32 rings, bool restricted, Threat type, i32 army) const;

    i32 size_ = 0, columns_ = 0, rows_ = 0;
    std::map<u32, Source> sources_; // by entity id
    std::vector<std::vector<Threats>> by_army_; // [army][square], as of the last update
    std::vector<Threats> assigned_, decay_;     // [square]; [0] is the sum of the others
};

} // namespace osc::sim
