#pragma once

#include "core/byte_reader.hpp"
#include "core/types.hpp"
#include "sim/command_scheduler.hpp"

#include <string>
#include <vector>

namespace osc::sim {

// The byte layout of a ScheduledCommand, shared by replay files and lockstep
// messages. Little-endian; a string is a u32 length and its bytes.

void put_u8(std::vector<u8>& b, u8 v);
void put_u32(std::vector<u8>& b, u32 v);
void put_f32(std::vector<u8>& b, f32 v);
void put_str(std::vector<u8>& b, const std::string& s);

/// Replay version 1 predates formation orders and has no fields for them.
enum class CommandLayout { WithoutFormation, WithFormation };

void write_command(std::vector<u8>& b, const ScheduledCommand& c,
                   CommandLayout layout = CommandLayout::WithFormation);

/// No text, no units. A count of commands is checked against it.
inline constexpr size_t kSmallestCommand = 38;

/// More of one thing than anybody orders at a click.
inline constexpr u32 kMostAtOnce = 1000;

/// False when it is cut off, when a count does not fit in what is left or is one that nobody
/// gives, when the type is unknown, or when the position is not a number.
bool read_command(ByteReader& r, ScheduledCommand& c,
                  CommandLayout layout = CommandLayout::WithFormation);

} // namespace osc::sim
