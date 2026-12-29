#pragma once

#include "core/types.hpp"

#include <cstring>
#include <vector>

namespace osc::test {

/// An uncompressed 1x1 B8G8R8A8 .dds file.
inline std::vector<char> dds(u8 r, u8 g, u8 b) {
    std::vector<char> file(128 + 4, 0);
    const auto put = [&](size_t at, u32 value) {
        std::memcpy(file.data() + at, &value, 4);
    };
    put(0, 0x20534444); // "DDS "
    put(4, 124);
    put(8, 0x1007);     // caps, height, width, pixel format
    put(12, 1);
    put(16, 1);
    put(76, 32);
    put(80, 0x41);      // RGB with alpha
    put(88, 32);
    put(92, 0x00ff0000);
    put(96, 0x0000ff00);
    put(100, 0x000000ff);
    put(104, 0xff000000);
    put(108, 0x1000);
    file[128] = static_cast<char>(b);
    file[129] = static_cast<char>(g);
    file[130] = static_cast<char>(r);
    file[131] = static_cast<char>(255);
    return file;
}

} // namespace osc::test
