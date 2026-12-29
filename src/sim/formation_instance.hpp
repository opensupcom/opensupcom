#pragma once

#include "sim/formation_layout.hpp"
#include <optional>
#include <string>

struct lua_State;

namespace osc::map {
struct Footprint;
}

namespace osc::sim {
class Unit;
class EntityRegistry;
struct SimContext;

// May this unit end here (Moho 0x102f4ab0)? With `anybody` a unit in motion or of the same
// formation is in the way too. `body` stands there instead of the unit's own footprint.
bool formation_destination_clear(const Unit &unit,
                                 const EntityRegistry &registry,
                                 Vector3 destination, bool anybody = false,
                                 const map::Footprint *body = nullptr);

// One formation for one order. It keeps ids and values only, no pointers.
class FormationInstance {
  public:
    /// With `guarded`, the ring of those who guard that unit: it leads, has no
    /// slot itself, and the middle of the slots is where it is.
    FormationInstance(std::vector<u32> members, std::string name,
                      Vector3 anchor, Quaternion orientation, u32 guarded = 0);
    Vector3 destination(Unit &unit, const SimContext &ctx);
    /// The order goes somewhere else: everybody's place moves along, and is looked for
    /// again among what stands there (exe 0x00570500).
    void move_to(const Vector3& anchor);

    struct Location {
        u32 entity_id;
        Vector3 position;
        float row;
        bool air;
        bool resolved = false;
        float footprint = 0;
        Vector3 authored_position{}; // preserve slot before obstacle relocation
        // Under way, see advance().
        std::optional<Vector3> moving_slot{};
        std::optional<float> turned{};
        float behind = 0;
        bool left = false; // see leave()
    };
    bool initialized() const { return initialized_; }
    const std::vector<u32> &members() const { return members_; }
    const std::vector<Location> &locations() const { return locations_; }
    struct SteeringPriority {
        u32 leader = 0;
        int row = 1;
        float distance = 0;
    };
    SteeringPriority steering_priority(const Unit& unit,
                                       const EntityRegistry& registry) const;

    /// Once a tick (Moho 0x1018b1f0). Each member's slot moves with the leader: the leader's
    /// place, plus how the two slots lie to each other, plus at most 20 of the leader's way to
    /// its next waypoint. Once the leader is within 5 ogrids of its place, the slot is the
    /// member's place at the end.
    void advance(const SimContext& ctx);
    /// The surface unit that finds the way for the others, 0 if there is none.
    u32 leader() const { return leader_; }
    std::optional<Vector3> moving_slot(u32 member) const;
    /// How fast a member goes (Moho 0x1018a990, 0x10288e10): 85 % of what the
    /// slowest can do, times 85 % again. The leader, and who follows it, goes by
    /// how far behind its slot it is against the middle of the group instead:
    /// half of it when far ahead, up to three times when far behind. Never more
    /// than `most`, what the unit itself can do.
    f32 speed_of(const Unit& member, bool follows, f32 most) const;
    /// The order is over for all at once (exe 0x005a2481): when everybody on the ground who has
    /// it stands near his place, or has left to fight. Nothing for one who has no place here.
    std::optional<bool> arrived(u32 member) const;
    /// Is it as near to its place as that?
    bool near_place(Unit& unit, const SimContext& ctx);
    /// Ours: this one goes on without the others, because its way ended somewhere else. On a
    /// patrol's next round it belongs to them again.
    void leave(u32 member);

  private:
    void initialize(const SimContext &ctx);
    const Location* leading(const EntityRegistry& registry, bool air) const;
    /// The unit still has the order this formation was made for.
    bool holds(const Unit& unit) const;
    u32 guarded_ = 0;
    u32 leader_ = 0;
    f32 slowest_ = 0;   // 85 % of the top speed of the slowest surface member
    f32 middle_ = 0;    // halfway between the nearest and the furthest behind
    f32 near_ = 0;      // what counts as in its place
    bool arrived_ = false;
    u32 advanced_on_ = 0;
    std::vector<u32> members_;
    std::string name_;
    Vector3 anchor_;
    Quaternion orientation_;
    bool initialized_ = false;
    std::vector<Location> locations_;
};

// The slots before obstacles are looked at. The members are given in the caller's own Lua
// state.
std::vector<FormationInstance::Location> authored_formation_locations(
    lua_State* L, const std::vector<const Unit*>& members,
    const std::string& name, Vector3 anchor, Quaternion orientation,
    const std::function<void(const Unit&)>& push_member, bool even_one = false);
} // namespace osc::sim
