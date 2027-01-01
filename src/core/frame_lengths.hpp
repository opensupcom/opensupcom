#pragma once

#include "core/types.hpp"

#include <array>

namespace osc {

/// How long the frames of a whole match were, counted by their length: a frame costs an
/// addition, and nothing is allocated. FrameMeter knows the last ten seconds, and only while it
/// is shown.
class FrameLengths {
public:
    void add(f64 ms);

    /// ms. A frame longer than one of these is counted for it.
    static constexpr std::array<f64, 3> LIMITS{33, 50, 100};
    struct Figures {
        u64 frames = 0;
        f64 seconds = 0;
        // ms, to within half a percent. Of the slowest their mean, as the performance overlay has it.
        f64 middle = 0, slowest_hundredth = 0, slowest_thousandth = 0;
        f64 longest = 0;
        std::array<u64, LIMITS.size()> over{};
    };
    Figures figures() const;

private:
    // By the first bits of a float, so each place is 1/128 of a doubling wide, from 1/64 ms to a
    // little over a minute. What is outside is counted at the end.
    static constexpr u32 SHIFT = 16, FIRST = 0x3c80, END = 0x4780;
    std::array<u32, END - FIRST> counts_{};
    Figures sum_;

    static f64 length_at(size_t place);
    f64 mean_of_slowest(u64 frames) const;
};

} // namespace osc
