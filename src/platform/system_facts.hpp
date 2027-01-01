#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace osc::platform {

/// The computer in one line, for the head of the log:
/// "macOS 27.3.1 (26C91), MacBookPro18,4, Apple M1 Max, 32 GB".
/// Never the computer's name, a serial number or anything of its owner's. What
/// the system does not tell is left out.
std::string system_facts();

/// The computer as people speak of it, read once. What the system does not tell is
/// empty or 0. Nothing in it is its owner's.
struct Machine {
    std::string model;      ///< "MacBook Air"
    std::string chip;       ///< "Apple M5"
    std::vector<int> cores; ///< of each kind, the fast ones first
    int graphics_cores = 0;
    std::string memory;     ///< "32 GB"
    std::string system;     ///< "macOS 27.3.1"
};
const Machine& machine();

/// What makes the computer slower than it can be. It takes about 0.15 ms.
struct MachineState {
    /// As macOS counts it: from Hot on it slows the computer down.
    enum class Heat { Normal, Warm, Hot, Critical };
    Heat heat = Heat::Normal;
    bool low_power = false, on_battery = false;
};
MachineState machine_state();

/// Is the Option key down at this moment? It works before there is a window. Always no where the
/// keyboard has none.
bool option_key_down();

/// What the system counts against this process, in megabytes; 0 when we do not
/// know how to ask.
std::uint64_t process_megabytes();

/// What its malloc has: handed out, and taken from the system for that. On Windows and Linux, where nobody counts that
/// quickly, the program's own memory: what is in the computer's memory of it, and all. Nothing where we cannot ask.
struct HeapUse {
    std::uint64_t in_use = 0, committed = 0; ///< bytes
};
std::optional<HeapUse> heap_use();

/// How this user's home folder may be spelled, for the log to write `~` instead.
std::vector<std::string> home_folders();

} // namespace osc::platform
