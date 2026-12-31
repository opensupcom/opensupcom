#pragma once

#include "core/types.hpp"

#include <array>
#include <cstdlib>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

struct lua_State;

namespace osc::sim {

class Entity;
class SimState;
class Unit;
class Weapon;

/// Whose shot it was. The launcher may be dead by the time it lands.
struct ShotOrigin {
    i32 row = -1; ///< of CombatTally's table; -1 is nobody
    u32 launcher = 0;
    i32 army = -1;
};

/// What every type of unit, and every weapon of it, did in a match. OSC_COMBAT_TALLY names the
/// file that a computer match writes at its end; tools/unit_tally.py makes the tables. It draws
/// no random number and calls no script, so the match is the same with it.
/// The scripts name the unit that did a damage, not its weapon. So everything that comes from a
/// shot carries its Origin: what the projectile splits into, what its script does on impact,
/// and the threads begun there.
class CombatTally {
public:
    static bool on() {
        static const bool asked = file()[0] != 0;
        return asked;
    }
    static const char* file() {
        const char* name = std::getenv("OSC_COMBAT_TALLY");
        return name ? name : "";
    }
    static CombatTally& instance();

    using Origin = ShotOrigin;
    /// Whose doing it is while this lives. Threads take it with them (ThreadManager).
    class Scope {
    public:
        explicit Scope(Origin origin) {
            if (on()) before_ = std::exchange(current_, origin);
        }
        ~Scope() {
            if (on()) current_ = before_;
        }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

    private:
        Origin before_;
    };
    static Origin current() { return current_; }

    // All of these are for a run that has it on; the caller asks.
    Origin of(Weapon& weapon, const Unit& owner);
    Origin of_projectile(u32 projectile) const;
    void got_target(Weapon& weapon, const Unit& owner);
    /// Once a tick for each weapon.
    void waited(Weapon& weapon, const Unit& owner);
    void shot(u32 projectile, Weapon& weapon, const Unit& owner, const Entity* target);
    /// A projectile that a script made, from another one or from a unit.
    void made(u32 projectile, const Entity& by);
    /// `impact` is an ImpactType.
    void ended(u32 projectile, int impact);
    /// Left the world. Without an impact before that it was shot down, or its script took it.
    void gone(u32 projectile);
    /// A beam of the present origin looked for something to hit.
    void cast(const char* impact);
    /// Damage as the target's script is told of it, after the armour.
    void arrived(const SimState& sim, const Entity* instigator, const Entity& target, f64 amount);
    /// What came off its health.
    void lost(const SimState& sim, const Entity* instigator, const Entity& target, f64 amount);
    void killed(const SimState& sim, const Entity* instigator, const Unit& victim);

    /// Every kLookTicks: which types stand about without an order, and which are nearer to
    /// an enemy's start than to their own.
    void look(const SimState& sim);
    static constexpr u32 kLookTicks = 50;

    /// Reads the blueprints, which is why it comes when the match is over.
    void write(const SimState& sim, lua_State* L) const;

private:
    enum Layer { Land, Seabed, Sub, Water, Air, Layers };
    struct Row {
        u64 targets = 0, ticks = 0, shots = 0, children = 0, casts = 0, kills = 0;
        f64 kill_mass = 0, arrived = 0, to_shields = 0, arrived_shields = 0, to_buildings = 0;
        f64 to_things = 0, friendly = 0;
        std::array<f64, Layers> to{};
        std::array<u64, 12> ended{}; ///< by ImpactType; 0 is without one
        std::array<u64, 24> waits{}; ///< by Weapon::FireRefusal, with a target
        /// Shots and hits by whom they were meant for, and on which layer that was.
        std::map<std::string, std::pair<u64, u64>> against;
    };
    struct Shot {
        Origin origin;
        bool ended = false, script = false;
        std::string meant_for{};
        u32 target = 0;
    };
    /// Whom the enemy killed, before it was finished or after, and who died otherwise: with
    /// its commander, in a transport, by its own army or its own script.
    struct Lives {
        u64 lost = 0, unfinished = 0, otherwise = 0;
        u64 looks = 0, idle = 0, forward = 0; ///< see look()
    };
    i32 row(const std::string& blueprint, const std::string& label);
    Origin origin_of(const Entity* instigator);
    static bool friends(const SimState& sim, Origin origin, const Entity& target);

    static inline thread_local Origin current_{};
    std::vector<Row> rows_;
    std::map<std::pair<std::string, std::string>, i32> index_;
    std::unordered_map<u32, Shot> flying_;
    struct Vain {
        u32 target = 0, shots = 0;
    };
    std::unordered_map<u32, Vain> vain_; ///< by who shoots: at whom, and how often since the last hit
    std::map<std::string, Lives> lives_;
};

} // namespace osc::sim
