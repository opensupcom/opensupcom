#pragma once

#include "sim/entity.hpp" // Vector3, Quaternion

#include <optional>
#include <vector>

namespace osc::sim {

/// What a transport is about to take aboard (CAiTransportImpl +0xb8..+0x11c).
struct Pickup {
    std::vector<u32> units; ///< those that have a place on it and are not there yet
    Vector3 at{};           ///< where it comes down
    Vector3 facing{};       ///< which way it looks there; nothing: as it flies in
    bool ready = false;     ///< it is there
};

/// A transport takes units aboard (CUnitLoadUnits, exe 0x0062c430).
struct LoadTask {
    enum class Step : u8 { Gather, Fly, There, Wait } step = Step::Gather;
    std::vector<u32> asked; ///< named by the order, without a place on it yet
    std::vector<u32> taken; ///< given one by this order
    i32 waited = 0;         ///< ticks since it came down
    i32 gathering = 0;      ///< ticks it has waited for them to get to its order, for the log
    bool done = false;      ///< it did not give up
};

/// A unit goes aboard (CUnitCallTransport, exe 0x006067xx).
struct BoardTask {
    enum class Step : u8 { Call, Walk, Wait, Lift } step = Step::Call;
    u32 transport = 0;
    i32 tries = 0;
    f32 lift = 10; ///< ticks until it hangs on its bone
    Vector3 from{};
    Quaternion from_turn{};
    bool aboard = false;
    const char* why = "its order was taken away"; ///< it did not get aboard, for the log
};

/// A transport lets its cargo go (CUnitUnloadUnits, exe 0x0062ce50).
/// A carrier launches its aircraft instead, one after the other
/// (CUnitCarrierLaunch, exe 0x0060dad0).
struct UnloadTask {
    enum class Step : u8 { Fly, Surface, Drop, Over, Send, Launch } step = Step::Fly;
    Vector3 at{};
    bool some = false;       ///< only `units`
    std::vector<u32> units;
    i32 launched = 0;
};

/// A transport goes to and fro between the first and the last point of a ferry
/// route (CUnitFerryTask, DLL 0x101fa160).
struct FerryTask {
    enum class Step : u8 { PickUp, Out, Unload, Back, Home } step = Step::Home;
    i32 point = 0; ///< the ferry order of the queue it goes to next
    u32 beacon = 0;
    Vector3 home{};
};

/// A unit waits beside a ferry's beacon to be taken along (CUnitWaitForFerryTask,
/// DLL 0x101fa920). It has not done with the order before it is over there.
struct FerryQueueTask {
    enum class Step : u8 { Go, There, Wait, Aboard } step = Step::Go;
    u32 beacon = 0;
};

/// Transports and others are sent to one place: the transports take along those who
/// would be later on foot (CUnitAssistMoveTask, DLL 0x101ddd00).
struct AssistTask {
    enum class Step : u8 { Begin, PickUp, Unload, Go, Over } step = Step::Go;
};

/// What a unit is doing for an order that has to do with transports. Retail
/// stacks one task on the other; here the innermost that is set runs first: load,
/// unload and board are what the last three make a unit do.
struct TransportOrder {
    u64 order = 0;      ///< the order it belongs to (UnitCommand::queue_serial)
    bool going = false; ///< on its way; what comes next begins when it is there
    i32 rest = 0;       ///< ticks until it goes on
    std::optional<LoadTask> load;
    std::optional<UnloadTask> unload;
    std::optional<BoardTask> board;
    std::optional<FerryTask> ferry;
    std::optional<FerryQueueTask> queue;
    std::optional<AssistTask> assist;
};

} // namespace osc::sim
