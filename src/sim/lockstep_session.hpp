#pragma once

#include "core/types.hpp"
#include "sim/command_scheduler.hpp"

#include <functional>
#include <unordered_map>
#include <vector>

namespace osc::sim {

class SimState;
class INetTransport;

/// Runs a SimState in step with others: a tick runs only when everybody has confirmed it. Each
/// round first sends this peer's frame and then takes in the others'. A frame carries the
/// checksum of the sender's last tick, which shows a divergence.
class LockstepSession {
public:
    LockstepSession(SimState& sim, INetTransport& transport, u32 local_source,
                    const std::vector<u32>& all_sources);

    /// For the frame that comes next; the peers get it with send_frame().
    void submit_local(const std::vector<u32>& unit_ids, const UnitCommand& cmd,
                      bool clear_existing, u32 count = 1);

    /// Sends this peer's orders and its confirmation.
    void send_frame();

    /// Takes in the peers' frames and runs every tick that all have confirmed.
    void receive_and_advance(const std::function<void()>& after_tick = {});

    u32 local_source() const { return local_source_; }
    u32 current_frame() const { return next_frame_; }
    bool desynced() const { return desynced_; }

    // A peer is dropped when it is this many frames behind (30 is 3 seconds); 0 switches that
    // off.
    void set_drop_timeout(u32 frames) { drop_timeout_frames_ = frames; }
    /// The same until a peer's first frame, while it may be loading the map
    /// (default 600, a minute).
    void set_first_frame_timeout(u32 frames) { first_frame_timeout_ = frames; }
    /// Sources newly declared dropped since the last call (drained on return).
    std::vector<u32> take_dropped();
    bool has_dropped(u32 src) const;

private:
    SimState& sim_;
    INetTransport& transport_;
    u32 local_source_;
    u32 next_frame_ = 1;                       // frame currently accepting input
    std::vector<ScheduledCommand> pending_;      // local commands for next_frame_
    std::unordered_map<u32, u32> my_checksums_;   // tick -> local checksum
    std::unordered_map<u32, u32> peer_checksums_; // tick -> a peer's reported checksum
    bool desynced_ = false;
    bool warned_malformed_ = false; // logged once: a peer can send them forever
    u32 drop_timeout_frames_ = 30;
    u32 first_frame_timeout_ = 600;
    std::unordered_map<u32, u32> peer_confirmed_; // source -> last confirmed frame; 0: none yet
    std::vector<u32> dropped_;                    // sources already declared dropped
    std::vector<u32> newly_dropped_;              // drained by take_dropped()

    void note_peer_checksum(u32 tick, u32 checksum);
    void record_local_checksum(u32 tick, u32 checksum);
};

} // namespace osc::sim
