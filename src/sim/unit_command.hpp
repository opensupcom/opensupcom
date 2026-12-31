#pragma once

#include "core/types.hpp"
#include "sim/entity.hpp" // Vector3

#include <string>
#include <memory>
#include <vector>

namespace osc::sim {
class FormationInstance;

enum class CommandType : u8 {
    Stop = 1,
    Move = 2,
    Attack = 10,
    Guard = 15,
    Patrol = 16,
    BuildMobile = 20,  // engineer builds structure/unit at position
    BuildFactory = 21, // factory produces unit at own position
    Reclaim = 25,      // engineer reclaims prop/wreckage/unit
    Repair = 30,       // engineer repairs damaged unit
    Upgrade = 27,      // retail SimGetCommandQueue command type
    Script = 28,       // a task of a script's own (script_params names it)
    AggressiveMove = 35,
    Capture = 40,      // engineer captures enemy unit
    Dive = 45,         // submarine submerge/surface toggle
    Enhance = 50,      // ACU/SACU self-enhancement (same unit)
    TransportLoad = 60,    // ground unit → load into transport (target_id = transport)
    TransportUnload = 61,  // transport → unload all cargo at position
    Nuke = 70,             // fire nuke from silo at target position
    Tactical = 71,         // fire tactical missile from silo at target/entity
    Overcharge = 72,       // overcharge attack (ACU ability)
    Sacrifice = 73,        // sacrifice unit to speed up construction
    Teleport = 74,         // teleport to target position
    Ferry = 75,            // ferry route waypoint (transport loop)
    BuildSiloNuke = 76,    // one nuclear missile more for the silo to build
    BuildSiloTactical = 77,// one tactical missile more
    TransportReverseLoad = 78,    // transports → the best of them fetches target_id
    TransportUnloadSpecific = 79, // the cargo that has the order too gets off
    AssistMove = 80,       // transports carry those who would be there later on foot
    Dock = 81,             // aircraft → staging pad (target_id) for fuel and repair
    /// No order of its own: target_pos.x more builds (or fewer) for the order target_id,
    /// named by its command_id (Sim::IncreaseCommandCount, DLL 0x103186a0). A script's
    /// order has none; there command_id is the queue_serial of one of its builds.
    ChangeBuilds = 82,
    Pause = 83,            // a unit at work pauses, a paused one goes on
    /// No orders of their own, but about one that is there; command_id is its number
    /// (UnitCommand::made). It gets the target of this one, for all who have it
    /// (Sim::SetCommandTarget, exe 0x00750b00) ...
    SetTarget = 84,
    /// ... or these units have it no longer (Sim::RemoveCommandFromUnit, 0x00750d30).
    Withdraw = 85,
    AssistCommander = 86,  // a drone or an engineering station helps of itself (no target)
    KillSelf = 87,         // it dies when the order's turn comes
    DestroySelf = 88,      // it is gone then, without dying
};

/// For orders of transports: one object that all who were given the order hold, as in retail. A
/// transport and its cargo know by it that they belong together.
struct SharedOrder {
    std::vector<u32> units;
    u32 beacon = 0; ///< Ferry: the unit that marks it (CUnitCommand +0x154)
    const char* taken_by = nullptr;  // what took it from the transport that was to load by it; for the log
};

struct UnitCommand {
    CommandType type;
    Vector3 target_pos;
    u32 target_id = 0;          // entity ID for Attack/Guard
    std::string blueprint_id;   // for Build commands (empty for non-build)
    std::string script_params;
    u32 command_id = 0;         // unique ID for IsCommandsActive tracking
    /// For the log: which script function gave it. A literal or null.
    const char* source = nullptr;
    /// Stop only: the queue is emptied and nothing else is (IssueClearCommands).
    /// A real Stop also ends the silo's missiles. Never sent: the sim's scripts
    /// run everywhere.
    bool only_clears = false;
    // Empty for a plain order.
    std::string formation_name;
    f32 formation_heading = 0; // degrees, the IssueForm* Lua contract
    // Never sent; everybody works it out for himself when the order begins.
    std::shared_ptr<FormationInstance> formation;
    /// The members also travel in formation: they follow a leader and keep to
    /// one speed. Retail asks the command's type (FormMove, FormAggressiveMove,
    /// FormPatrol; exe command types 4, 36, 18). A player's move or attack-move
    /// is a plain one with a formation on it: that says where each unit ends,
    /// and each goes there by itself. One that was dragged out, or given with Ctrl
    /// (exe 0x008262e8), travels in formation. Sent.
    bool in_formation = false;
    /// A factory sends off what it has built (IssueMoveOffFactory and the orders it
    /// hands over; command +0x142, exe 0x006f9678, 0x006f805e).
    bool from_factory = false;
    /// Runtime: what those it was given to at once have in common. Only the orders
    /// for transports have it.
    std::shared_ptr<SharedOrder> shared;
    /// Given to a factory for what it builds, not for itself: it goes to the
    /// factory's list (UNIT_IssueFactoryCommand, exe 0x006f7f50). Sent.
    bool for_products = false;
    /// The blip it is at, by the id of its unit; 0 for a place or the unit itself. A
    /// player points at what the army knows of a unit, a script at the unit (the target
    /// of exe 0x005e94e0; FAF's Aim.cxx says so too). Sent as a flag: it is target_id then.
    u32 blip = 0;
    /// Runtime: that blip is gone. The order keeps its place in the queue and ends when
    /// its turn comes; a new blip of the same unit is not what it was for.
    bool blip_lost = false;
    /// Runtime: the army does not know where its unit is now. The blip is there all the
    /// same: all armies share it, and it goes only when the unit has gone and none of them
    /// has it any more (exe 0x005c61c0). Until then it is where the unit is (0x005ca1e0),
    /// and who finds the unit again finds the same blip (0x005c7450).
    bool unseen = false;
    /// Runtime: it was so once, and that is enough for the interface: the order has no line and
    /// no place there any more, also when the unit is found again (exe 0x008b9e93, 0x008c4b7c).
    bool out_of_view = false;
    // Runtime: names this entry of its unit's queue, set when it is queued and
    // never reused. command_id cannot: the AI's orders all carry 0.
    u64 queue_serial = 0;
    /// Runtime: how many orders the sim had given when it gave this one
    /// (CUnitCommand+0x13c). Going to the back of a patrol does not change it.
    u64 made = 0;
    // Runtime: a factory waits here until the product has rolled off (Busy).
    bool factory_finish_pending = false;
};

} // namespace osc::sim
