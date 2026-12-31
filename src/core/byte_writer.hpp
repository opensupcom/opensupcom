#pragma once

#include "core/types.hpp"

#include <cstring>
#include <string_view>
#include <vector>

// What a ByteReader reads: little-endian, and a text with its length before it, as a u32.

namespace osc {

inline void put_u8(std::vector<u8>& b, u8 v) { b.push_back(v); }
inline void put_u32(std::vector<u8>& b, u32 v) {
    for (int shift = 0; shift < 32; shift += 8) b.push_back(static_cast<u8>(v >> shift));
}
inline void put_u64(std::vector<u8>& b, u64 v) {
    put_u32(b, static_cast<u32>(v));
    put_u32(b, static_cast<u32>(v >> 32));
}
inline void put_f32(std::vector<u8>& b, f32 v) {
    u32 bits;
    std::memcpy(&bits, &v, sizeof(bits));
    put_u32(b, bits);
}
inline void put_f64(std::vector<u8>& b, f64 v) {
    u64 bits;
    std::memcpy(&bits, &v, sizeof(bits));
    put_u64(b, bits);
}
inline void put_str(std::vector<u8>& b, std::string_view s) {
    put_u32(b, static_cast<u32>(s.size()));
    b.insert(b.end(), s.begin(), s.end());
}

} // namespace osc
