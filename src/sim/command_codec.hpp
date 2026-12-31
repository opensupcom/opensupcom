#pragma once

#include "core/byte_reader.hpp"
#include "core/byte_writer.hpp"
#include "core/types.hpp"
#include "sim/command_scheduler.hpp"
#include "sim/sim_input.hpp"

#include <vector>

namespace osc::sim {

// What players send, as bytes: in lockstep messages, which carry orders only, and in replays.
// Another layout needs another number there (kFrameMagic, kReplayFormat).

void write_command(std::vector<u8>& b, const ScheduledCommand& c);

/// No text, no units. A count of commands is checked against it.
inline constexpr size_t kSmallestCommand = 46;

/// More of one thing than anybody orders at a click.
inline constexpr u32 kMostAtOnce = 1000;

/// False when it is cut off, when a count does not fit in what is left or is one that nobody
/// gives, when the type is unknown, or when the position is not a number.
bool read_command(ByteReader& r, ScheduledCommand& c);

/// With whose it is, but not when it was sent.
void write_input(std::vector<u8>& b, const SimInput& input);
/// False for the same reasons as read_command, and for an unknown kind.
bool read_input(ByteReader& r, SimInput& input);

} // namespace osc::sim
