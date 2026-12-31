#pragma once

#include "core/types.hpp"

#include <array>
#include <cstddef>

namespace osc::sim {

/// A small checksum of each part of a match, cheap enough for a recording to take it every few ticks. Two
/// matches that part are told apart by it: which part was the first to differ. SyncDigest is for comparing
/// two runs, sees more, and takes long.
struct SyncParts {
    enum Part : u8 {
        Chance,  ///< the tick, how often chance was asked, the next numbers of entities and orders
        Economy, ///< what the armies have, ask for and get, and the prices that scripts pay in parts
        Units,   ///< of every entity: whose, its place and its health
        Orders,  ///< the lists of all units
        Weapons, ///< what they are after, and when they look and fire again
        Scripts, ///< the threads and when they wake. Some of both games' scripts belong to the watched army
        Count
    };
    std::array<u32, Count> of{};

    bool operator==(const SyncParts&) const = default;
    /// All but the scripts in one number: the same on every computer, whoever watches.
    u32 together() const;
};

} // namespace osc::sim
