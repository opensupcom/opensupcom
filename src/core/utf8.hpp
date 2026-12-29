#pragma once

#include "core/types.hpp"

#include <string>
#include <string_view>

/// How the game reads text, for drawing, measuring, typing and Lua. A character is a byte and
/// the continuation bytes (0x80..0xBF) behind it, and positions count characters. In broken
/// text a character can hold several code points, and next() never reads past its end.
namespace osc::utf8 {

inline bool is_continuation(char c) {
    return (static_cast<unsigned char>(c) & 0xC0u) == 0x80u;
}

/// The code point at byte `pos` (< s.size()); moves past it (exe 0x0096e390).
/// Broken text gives what it gives in retail: a byte that cannot begin a sequence comes back as
/// 0xFF00 | byte, and a sequence that stops early gives the bits it had. Unlike retail, code
/// points above U+FFFF stay whole and a 0 does not end the text.
inline u32 next(std::string_view s, size_t& pos) {
    const u32 lead = static_cast<unsigned char>(s[pos++]);
    if (lead < 0x80) return lead;
    int missing = 0;
    if ((lead & 0xE0u) == 0xC0u) missing = 1;
    else if ((lead & 0xF0u) == 0xE0u) missing = 2;
    else if ((lead & 0xF8u) == 0xF0u) missing = 3;
    else return 0xFF00u | lead;

    u32 cp = lead & (0x3Fu >> missing);
    for (; missing > 0 && pos < s.size() && is_continuation(s[pos]); --missing)
        cp = cp << 6 | (static_cast<unsigned char>(s[pos++]) & 0x3Fu);
    return cp << (6 * missing);
}

/// Byte offset of the character after the one at `pos` (exe 0x0096e4e0).
inline size_t after(std::string_view s, size_t pos) {
    do ++pos;
    while (pos < s.size() && is_continuation(s[pos]));
    return pos;
}

/// Number of characters (EXE 0x96e510).
inline i32 length(std::string_view s) {
    i32 n = 0;
    for (size_t pos = 0; pos < s.size(); ++n) pos = after(s, pos);
    return n;
}

/// Byte offset of character `index`; the string's size when past the end
/// (EXE 0x96e540).
inline size_t byte_offset(std::string_view s, i32 index) {
    size_t pos = 0;
    for (; index > 0 && pos < s.size(); --index) pos = after(s, pos);
    return pos;
}

/// `count` characters from `first`.
inline std::string substr(std::string_view s, i32 first, i32 count) {
    const size_t a = byte_offset(s, first);
    const size_t n = byte_offset(s.substr(a), count);
    return std::string(s.substr(a, n));
}

inline void append(std::string& out, u32 cp) {
    const auto put = [&](u32 b) { out.push_back(static_cast<char>(b)); };
    if (cp < 0x80) {
        put(cp);
    } else if (cp < 0x800) {
        put(0xC0 | (cp >> 6));
        put(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        put(0xE0 | (cp >> 12));
        put(0x80 | ((cp >> 6) & 0x3F));
        put(0x80 | (cp & 0x3F));
    } else {
        put(0xF0 | (cp >> 18));
        put(0x80 | ((cp >> 12) & 0x3F));
        put(0x80 | ((cp >> 6) & 0x3F));
        put(0x80 | (cp & 0x3F));
    }
}

} // namespace osc::utf8
