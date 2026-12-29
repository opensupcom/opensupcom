#pragma once

#include <cstddef>

namespace osc::test {

/// The largest single request for memory of this thread since the probe was made. Finds a
/// reader that believes a count in a file before it has checked it. One probe at a time.
class AllocProbe {
public:
    /// A larger request fails with std::bad_alloc while a probe is active. A sanitizer build
    /// needs ASAN_OPTIONS=max_allocation_size_mb for that.
    static constexpr std::size_t kRefused = std::size_t{1} << 28;

    AllocProbe();
    ~AllocProbe();
    AllocProbe(const AllocProbe&) = delete;
    AllocProbe& operator=(const AllocProbe&) = delete;

    std::size_t largest() const;
};

} // namespace osc::test
