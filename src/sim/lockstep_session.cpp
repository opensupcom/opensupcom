#include "sim/lockstep_session.hpp"

#include "sim/command_codec.hpp"
#include "sim/net_transport.hpp"
#include "sim/sim_state.hpp"

#include <algorithm>

#include <spdlog/spdlog.h>

namespace osc::sim {

namespace {

constexpr u32 kFrameMagic = 0x3343534f; // OSC3

/// Magic, source, frame, checksum flag, tick and value, command count.
constexpr size_t kFrameHeader = 4 + 4 + 4 + 1 + 4 + 4 + 4;
/// What is left for commands once the mux has added its tag byte.
constexpr size_t kFrameRoom = kMaxMessageBytes - 1 - kFrameHeader;

} // namespace

LockstepSession::LockstepSession(SimState& sim, INetTransport& transport,
                                 u32 local_source,
                                 const std::vector<u32>& all_sources)
    : sim_(sim), transport_(transport), local_source_(local_source) {
    sim_.command_scheduler().set_lockstep(true);
    for (u32 s : all_sources) {
        sim_.command_scheduler().add_source(s);
        peer_confirmed_[s] = 0;
    }
    sim_.command_scheduler().add_source(local_source);
}

void LockstepSession::submit_local(const std::vector<u32>& unit_ids,
                                   const UnitCommand& cmd, bool clear_existing, u32 count) {
    ScheduledCommand sc;
    sc.exec_tick = next_frame_;
    sc.source = local_source_;
    sc.command = cmd;
    sc.unit_ids = unit_ids;
    sc.clear_existing = clear_existing;
    sc.count = count;
    // An order the peers would refuse is refused here as well, so that every
    // client drops it.
    std::vector<u8> wire;
    write_command(wire, sc);
    ByteReader r(wire);
    ScheduledCommand echo;
    if (wire.size() > kFrameRoom || !read_command(r, echo)) {
        spdlog::warn("[lockstep] order type {} for {} units cannot be sent; "
                     "dropped", static_cast<int>(cmd.type), unit_ids.size());
        return;
    }
    sim_.command_scheduler().submit(sc); // apply to local sim
    pending_.push_back(std::move(sc));    // and queue for broadcast
}

void LockstepSession::send_frame() {
    const u32 last_tick = sim_.tick_count();
    const auto it = my_checksums_.find(last_tick);
    const bool has_checksum = last_tick > 0 && it != my_checksums_.end();

    u32 count = 0;
    const auto send_part = [&](const std::vector<u8>& commands, u32 frame) {
        std::vector<u8> msg;
        // Another one when the layout changes or what is done with an order, so that an older
        // program is refused.
        put_u32(msg, kFrameMagic);
        put_u32(msg, local_source_);
        put_u32(msg, frame);
        put_u8(msg, has_checksum ? 1 : 0);
        put_u32(msg, has_checksum ? last_tick : 0);
        put_u32(msg, has_checksum ? it->second : 0);
        put_u32(msg, count);
        msg.insert(msg.end(), commands.begin(), commands.end());
        transport_.broadcast(msg);
        count = 0;
    };
    // Usually one message. Orders that do not fit in it go in more of them,
    // and only the last confirms this frame: until it arrives, a peer still
    // waits to run the tick.
    const auto serialize_command = [&](std::vector<u8>& part,
                                       const ScheduledCommand& c) {
        std::vector<u8> bytes;
        write_command(bytes, c);
        if (part.size() + bytes.size() > kFrameRoom) {
            send_part(part, next_frame_ - 1);
            part.clear();
        }
        part.insert(part.end(), bytes.begin(), bytes.end());
        count++;
    };
    std::vector<u8> msg;
    for (const auto& c : pending_) serialize_command(msg, c);
    send_part(msg, next_frame_);

    sim_.command_scheduler().confirm_frame(local_source_, next_frame_);
    pending_.clear();
    ++next_frame_;
}

void LockstepSession::receive_and_advance(
    const std::function<void()>& after_tick) {
    for (const auto& raw : transport_.receive()) {
        ByteReader r(raw);
        if (r.read_u32() != kFrameMagic || !r.ok()) {
            desynced_ = true;
            continue;
        }
        u32 source = r.read_u32();
        // A source that was dropped must not come back, or the others would wait for it again.
        if (has_dropped(source)) continue;
        u32 frame = r.read_u32();
        u8 has_cs = r.read_u8();
        u32 cs_tick = r.read_u32();
        u32 cs_val = r.read_u32();
        const u32 count = r.read_u32();
        std::vector<ScheduledCommand> commands;
        bool good = r.ok() && r.can_hold(count, kSmallestCommand);
        if (good) commands.resize(count);
        // Nobody gives orders in the name of another.
        good = good && source != local_source_;
        for (auto& command : commands) good = good && read_command(r, command) && command.source == source;
        if (!good) { // ignore the frame: this peer will time out
            if (!warned_malformed_)
                spdlog::warn("[lockstep] malformed frame {} from source {}; "
                             "ignored", frame, source);
            warned_malformed_ = true;
            continue;
        }
        for (const auto& command : commands) sim_.command_scheduler().submit(command);
        sim_.command_scheduler().confirm_frame(source, frame);
        u32& pc = peer_confirmed_[source];
        if (frame > pc) pc = frame;
        if (has_cs) note_peer_checksum(cs_tick, cs_val);
    }

    while (sim_.command_scheduler().ready_to_run(sim_.tick_count() + 1)) {
        sim_.tick();
        if (after_tick) after_tick();
        record_local_checksum(sim_.tick_count(), sim_.compute_sync_checksum());
    }

    // A peer that falls too far behind is dropped, so that the others stop waiting. Before its
    // first frame it may still be loading and has longer.
    if (drop_timeout_frames_ > 0) {
        // By ascending id, so that every machine drops them in the same order.
        std::vector<u32> sources;
        sources.reserve(peer_confirmed_.size());
        for (const auto& [src, confirmed] : peer_confirmed_) sources.push_back(src);
        std::sort(sources.begin(), sources.end());
        for (u32 src : sources) {
            const u32 confirmed = peer_confirmed_.at(src);
            if (src == local_source_) continue;
            if (std::find(dropped_.begin(), dropped_.end(), src) != dropped_.end())
                continue;
            u32 behind = next_frame_ > confirmed ? next_frame_ - confirmed : 0;
            if (behind > (confirmed > 0 ? drop_timeout_frames_
                                        : std::max(first_frame_timeout_, drop_timeout_frames_))) {
                dropped_.push_back(src);
                newly_dropped_.push_back(src);
                sim_.command_scheduler().remove_source(src);
                spdlog::warn("[lockstep] peer source {} timed out ({} frames "
                             "behind) — dropped",
                             src, behind);
            }
        }
    }
}

std::vector<u32> LockstepSession::take_dropped() {
    std::vector<u32> out;
    out.swap(newly_dropped_);
    return out;
}

bool LockstepSession::has_dropped(u32 src) const {
    return std::find(dropped_.begin(), dropped_.end(), src) != dropped_.end();
}

void LockstepSession::note_peer_checksum(u32 tick, u32 checksum) {
    peer_checksums_[tick] = checksum;
    auto it = my_checksums_.find(tick);
    if (it != my_checksums_.end() && it->second != checksum) desynced_ = true;
}

void LockstepSession::record_local_checksum(u32 tick, u32 checksum) {
    my_checksums_[tick] = checksum;
    auto it = peer_checksums_.find(tick);
    if (it != peer_checksums_.end() && it->second != checksum) desynced_ = true;
}

} // namespace osc::sim
