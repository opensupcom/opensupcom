#include "core/frame_lengths.hpp"

#include <algorithm>
#include <bit>

namespace osc {

void FrameLengths::add(f64 ms) {
    ++sum_.frames;
    sum_.seconds += ms / 1000;
    sum_.longest = std::max(sum_.longest, ms);
    for (size_t i = 0; i < LIMITS.size(); ++i) sum_.over[i] += ms > LIMITS[i];
    const u32 place = std::bit_cast<u32>(static_cast<f32>(std::max(ms, 0.0))) >> SHIFT;
    ++counts_[std::clamp(place, FIRST, END - 1) - FIRST];
}

/// The middle of what is counted there.
f64 FrameLengths::length_at(size_t place) {
    return std::bit_cast<f32>((static_cast<u32>(place) + FIRST) << SHIFT | 1u << (SHIFT - 1));
}

f64 FrameLengths::mean_of_slowest(u64 frames) const {
    f64 ms = 0;
    u64 left = frames;
    for (size_t place = counts_.size(); left > 0 && place-- > 0;) {
        const u64 here = std::min<u64>(counts_[place], left);
        ms += static_cast<f64>(here) * std::min(length_at(place), sum_.longest);
        left -= here;
    }
    return ms / static_cast<f64>(frames);
}

FrameLengths::Figures FrameLengths::figures() const {
    Figures out = sum_;
    if (out.frames == 0) return out;
    u64 shorter = 0;
    size_t place = 0;
    while ((shorter += counts_[place]) * 2 < out.frames) ++place;
    out.middle = std::min(length_at(place), out.longest);
    out.slowest_hundredth = mean_of_slowest(std::max<u64>(out.frames / 100, 1));
    out.slowest_thousandth = mean_of_slowest(std::max<u64>(out.frames / 1000, 1));
    return out;
}

} // namespace osc
