#pragma once

#include "core/types.hpp"

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace osc {

/// Little-endian reader over bytes that came from a file or another machine.
///
/// A read past the end returns zero and clears ok(), which stays clear, so a
/// caller may read a whole record and check once. Before sizing anything from
/// a count in the data, ask can_hold(): it compares by division against the
/// bytes that are left, so no count can wrap it, and it needs no guess about
/// how large a real file gets.
class ByteReader {
public:
    ByteReader(const void* data, size_t size)
        : data_(static_cast<const u8*>(data)), size_(size) {}
    template <typename Byte>
    explicit ByteReader(const std::vector<Byte>& bytes)
        : ByteReader(bytes.data(), bytes.size()) {
        static_assert(sizeof(Byte) == 1);
    }

    bool ok() const { return ok_; }
    size_t position() const { return pos_; }
    size_t remaining() const { return size_ - pos_; }

    /// Could `count` items of at least `item_bytes` each still follow?
    bool can_hold(u64 count, u64 item_bytes) const {
        return count <= remaining() / item_bytes;
    }

    bool seek(u64 offset) {
        if (offset > size_) return fail();
        pos_ = static_cast<size_t>(offset);
        return ok_;
    }
    bool skip(u64 bytes) {
        if (bytes > remaining()) return fail();
        pos_ += static_cast<size_t>(bytes);
        return ok_;
    }

    u8 read_u8() { return remaining() || fail() ? data_[pos_++] : u8{0}; }
    u16 read_u16() { return static_cast<u16>(little_endian<2>()); }
    u32 read_u32() { return little_endian<4>(); }
    i32 read_i32() { return static_cast<i32>(read_u32()); }
    u64 read_u64() {
        const u64 low = read_u32();
        return low | static_cast<u64>(read_u32()) << 32;
    }
    f32 read_f32() {
        const u32 bits = read_u32();
        f32 value;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    }
    f64 read_f64() {
        const u64 bits = read_u64();
        f64 value;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    }

    /// The next `length` bytes as they are, or "" when they are not there.
    std::string read_text(u64 length) {
        const char* from = reinterpret_cast<const char*>(data_ + pos_);
        if (length > remaining()) {
            fail();
            return {};
        }
        pos_ += static_cast<size_t>(length);
        return std::string(from, static_cast<size_t>(length));
    }

private:
    template <int Bytes>
    u32 little_endian() {
        if (remaining() < Bytes) {
            fail();
            return 0;
        }
        u32 value = 0;
        for (int i = 0; i < Bytes; i++)
            value |= static_cast<u32>(data_[pos_ + i]) << (8 * i);
        pos_ += Bytes;
        return value;
    }
    bool fail() {
        ok_ = false;
        return false;
    }

    const u8* data_;
    size_t size_;
    size_t pos_ = 0;
    bool ok_ = true;
};

/// The null-terminated names packed in `block`, empty ones included so that
/// each keeps its index. Text after the last terminator is dropped, and so is
/// one empty name at the end.
inline std::vector<std::string> split_names(std::string_view block) {
    std::vector<std::string> names;
    size_t start = 0;
    for (size_t end; (end = block.find('\0', start)) != std::string_view::npos;
         start = end + 1)
        names.emplace_back(block.substr(start, end - start));
    if (!names.empty() && names.back().empty()) names.pop_back();
    return names;
}

/// The one line logged for a file that is refused. Returns nullopt, so a
/// reader can `return reject_file(...)`; its caller then treats the file as
/// missing.
template <typename... Args>
std::nullopt_t reject_file(std::string_view kind, std::string_view name,
                           fmt::format_string<Args...> reason, Args&&... args) {
    spdlog::warn("{} '{}' rejected: {}", kind, name,
                 fmt::format(reason, std::forward<Args>(args)...));
    return std::nullopt;
}

} // namespace osc
