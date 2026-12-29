#include "core/jpeg_file.hpp"

#include "core/byte_reader.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

// ITU-T T.81. The names of what a scan says (Ss, Se, Ah, Al) are the standard's.

namespace osc {
namespace {

/// A progressive file has ten or so. Each is a walk over the whole picture, and
/// a file can ask for one in a few bytes: so there is a limit on the walks, and on
/// the blocks of all of them together. That is twice what the largest picture
/// takes with the scans that jpegtran makes, and well under a second.
constexpr u32 MAX_SCANS = 100;
constexpr u64 MAX_BLOCKS_READ = 8'000'000;

constexpr std::array<u8, 64> kZigZag{
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

using Block = std::span<i16, 64>;

/// The bits of a scan, up to the next marker. A 0xff among them is followed by a
/// zero. Past the end come zeros, and `over` says so.
struct Bits {
    std::span<const u8> bytes;
    size_t at = 0;
    u8 byte = 0;
    int left = 0;
    bool over = false;

    int bit() {
        if (left == 0) {
            if (at >= bytes.size() ||
                (bytes[at] == 0xff && (at + 1 >= bytes.size() || bytes[at + 1] != 0))) {
                over = true;
                return 0;
            }
            byte = bytes[at];
            at += byte == 0xff ? 2 : 1;
            left = 8;
        }
        return byte >> --left & 1;
    }
    i32 number(int bits) {
        i32 value = 0;
        while (bits-- > 0) value = value << 1 | bit();
        return value;
    }
    /// A number of `bits` bits with a sign: the lower half of them is negative.
    i32 signed_number(int bits) {
        if (bits == 0) return 0;
        const i32 value = number(bits);
        return value < 1 << (bits - 1) ? value - (1 << bits) + 1 : value;
    }
};

struct Huffman {
    std::array<i32, 17> largest{}; ///< code of each length, -1 when there is none
    std::array<i32, 17> offset{};  ///< from a code to its value
    std::vector<u8> values;        ///< empty: no table

    bool make(std::span<const u8> counts, std::span<const u8> of) {
        i32 code = 0, index = 0;
        for (size_t length = 1; length <= 16; ++length) {
            const i32 count = counts[length - 1];
            offset[length] = index - code;
            code += count;
            index += count;
            if (code > 1 << length) return false;
            largest[length] = count ? code - 1 : -1;
            code <<= 1;
        }
        values.assign(of.begin(), of.end());
        return true;
    }
    /// The next value, or -1.
    i32 next(Bits& bits) const {
        i32 code = 0;
        for (size_t length = 1; length <= 16; ++length) {
            code = code << 1 | bits.bit();
            if (code <= largest[length])
                return values[static_cast<size_t>(code + offset[length])];
        }
        return -1;
    }
};

struct Component {
    u8 id = 0, h = 1, v = 1, table = 0;
    u32 width = 0, height = 0; ///< in samples
    u32 across = 0, down = 0;  ///< in blocks, up to a whole unit of a scan
    const Huffman* dc = nullptr;
    const Huffman* ac = nullptr;
    i16 last = 0;
    bool seen = false;
    std::vector<i16> frequencies; ///< progressive: kept until the last scan
    std::vector<u8> samples;
};

struct Scan {
    int first = 0, last = 63, high = 0, low = 0; // Ss, Se, Ah, Al
    i32 empty_blocks = 0;                        // EOBRUN
};

i16 shifted(i32 value, int by) {
    return static_cast<i16>(static_cast<u32>(value) << by);
}

// One block of each kind of scan. False for a code that is none.

bool read_first_value(Bits& bits, Component& c, Block block, int low) {
    const i32 size = c.dc->next(bits);
    if (size < 0 || size > 15) return false;
    c.last = static_cast<i16>(c.last + bits.signed_number(size));
    block[0] = shifted(c.last, low);
    return true;
}

bool read_values(Bits& bits, const Component& c, Block block, Scan& scan) {
    if (scan.empty_blocks > 0) {
        --scan.empty_blocks;
        return true;
    }
    for (int k = std::max(scan.first, 1); k <= scan.last; ++k) {
        const i32 code = c.ac->next(bits);
        if (code < 0) return false;
        const int zeros = code >> 4, size = code & 15;
        if (size == 0) {
            if (zeros < 15) { // nothing more, here and in so many that follow
                scan.empty_blocks = (1 << zeros) - 1 + bits.number(zeros);
                return true;
            }
            k += 15;
            continue;
        }
        k += zeros;
        if (k > scan.last) return false;
        block[kZigZag[static_cast<size_t>(k)]] =
            shifted(bits.signed_number(size), scan.low);
    }
    return true;
}

/// One more bit for what is known, and what begins at this bit.
bool refine_values(Bits& bits, const Component& c, Block block, Scan& scan) {
    const i16 one = shifted(1, scan.low);
    const auto refine = [&](i16& value) {
        if (bits.bit() && !(value & one))
            value = static_cast<i16>(value > 0 ? value + one : value - one);
    };
    int k = scan.first;
    if (scan.empty_blocks == 0) {
        for (; k <= scan.last; ++k) {
            const i32 code = c.ac->next(bits);
            if (code < 0 || (code & 15) > 1) return false;
            int zeros = code >> 4;
            i16 fresh = 0;
            if (code & 15) {
                fresh = bits.bit() ? one : static_cast<i16>(-one);
            } else if (zeros < 15) {
                scan.empty_blocks = (1 << zeros) + bits.number(zeros);
                break;
            }
            for (; k <= scan.last; ++k) {
                i16& value = block[kZigZag[static_cast<size_t>(k)]];
                if (value) {
                    refine(value);
                } else if (zeros-- == 0) {
                    value = fresh;
                    break;
                }
            }
        }
    }
    if (scan.empty_blocks > 0) {
        for (; k <= scan.last; ++k)
            if (i16& value = block[kZigZag[static_cast<size_t>(k)]]; value)
                refine(value);
        --scan.empty_blocks;
    }
    return true;
}

/// The eight by eight samples of a block, at `out`, `stride` bytes a row.
void to_samples(std::span<const i16, 64> block, const std::array<u16, 64>& scale,
                u8* out, size_t stride) {
    static const auto wave = [] {
        std::array<std::array<f32, 8>, 8> w{}; // [sample][frequency]
        for (size_t x = 0; x < 8; ++x)
            for (size_t u = 0; u < 8; ++u)
                w[x][u] = static_cast<f32>(
                    (u ? 0.5 : std::sqrt(0.125)) *
                    std::cos(static_cast<f64>((2 * x + 1) * u) * 3.14159265358979 / 16));
        return w;
    }();
    std::array<f32, 64> rows{};
    for (size_t v = 0; v < 8; ++v) {
        std::array<f32, 8> line{};
        bool any = false;
        for (size_t u = 0; u < 8; ++u) {
            line[u] = static_cast<f32>(block[v * 8 + u]) *
                      static_cast<f32>(scale[v * 8 + u]);
            any |= line[u] != 0;
        }
        if (!any) continue;
        for (size_t x = 0; x < 8; ++x)
            for (size_t u = 0; u < 8; ++u) rows[v * 8 + x] += line[u] * wave[x][u];
    }
    for (size_t y = 0; y < 8; ++y)
        for (size_t x = 0; x < 8; ++x) {
            f32 sum = 128.5f;
            for (size_t v = 0; v < 8; ++v) sum += rows[v * 8 + x] * wave[y][v];
            out[y * stride + x] = static_cast<u8>(std::clamp(sum, 0.f, 255.f));
        }
}

/// Where the samples of one axis lie between those of a smaller plane.
struct Between {
    u32 first = 0, second = 0;
    f32 part = 0;
};
std::vector<Between> stretch(u32 length, u32 factor, u32 of, u32 samples) {
    std::vector<Between> out(length);
    for (u32 i = 0; i < length; ++i) {
        const f32 at = std::max(
            0.f, (static_cast<f32>(i) + .5f) * static_cast<f32>(factor) / static_cast<f32>(of) - .5f);
        const u32 first = std::min(static_cast<u32>(at), samples - 1);
        out[i] = {first, std::min(first + 1, samples - 1), at - static_cast<f32>(first)};
    }
    return out;
}

class Reader {
public:
    Reader(std::span<const u8> file, std::string_view name, u32 max_side)
        : file_(file), name_(name), max_side_(max_side) {}

    std::optional<Picture> read();
    /// What the frame header says of the size, and no more.
    std::optional<std::pair<u32, u32>> size();

private:
    template <typename... Args>
    bool refuse(fmt::format_string<Args...> why, Args&&... args) {
        (void)reject_file("JPEG", name_, why, std::forward<Args>(args)...);
        return false;
    }
    u32 word(size_t at) const { return u32{file_[at]} << 8 | file_[at + 1]; }
    /// To the next marker and past it, or 0.
    u8 marker();
    /// What belongs to the marker just read.
    std::optional<std::span<const u8>> segment();

    bool scales(std::span<const u8> body);
    bool codes(std::span<const u8> body);
    bool frame(std::span<const u8> body);
    bool scan(std::span<const u8> body);
    bool one_block(Bits& bits, Component& c, u32 x, u32 y, Scan& scan);
    Picture finish();

    std::span<const u8> file_;
    std::string_view name_;
    u32 max_side_;
    size_t at_ = 2;
    std::array<std::array<u16, 64>, 4> scales_{};
    std::array<bool, 4> has_scales_{};
    std::array<Huffman, 4> dc_, ac_;
    std::vector<Component> parts_;
    u32 width_ = 0, height_ = 0, h_ = 1, v_ = 1;
    u32 restart_ = 0, scans_ = 0;
    u64 blocks_read_ = 0;
    int transform_ = -1; ///< what an Adobe segment says of the colours
    bool progressive_ = false;
};

u8 Reader::marker() {
    while (at_ + 1 < file_.size()) {
        const u8 kind = file_[at_ + 1];
        if (file_[at_] == 0xff && kind != 0 && kind != 0xff) {
            at_ += 2;
            return kind;
        }
        ++at_;
    }
    return 0;
}

std::optional<std::span<const u8>> Reader::segment() {
    if (file_.size() - at_ < 2) return std::nullopt;
    const u32 length = word(at_);
    if (length < 2 || length > file_.size() - at_) return std::nullopt;
    const auto body = file_.subspan(at_ + 2, length - 2);
    at_ += length;
    return body;
}

bool Reader::scales(std::span<const u8> body) {
    while (!body.empty()) {
        const size_t wide = body[0] >> 4 ? 2 : 1, table = body[0] & 15;
        if (table > 3 || body.size() < 1 + 64 * wide)
            return refuse("table {} in a segment of {} bytes", table, body.size());
        for (size_t i = 0; i < 64; ++i)
            scales_[table][kZigZag[i]] = static_cast<u16>(
                wide == 2 ? body[1 + i * 2] << 8 | body[2 + i * 2] : body[1 + i]);
        has_scales_[table] = true;
        body = body.subspan(1 + 64 * wide);
    }
    return true;
}

bool Reader::codes(std::span<const u8> body) {
    while (!body.empty()) {
        const size_t table = body[0] & 15;
        size_t count = 0;
        if (body.size() >= 17)
            for (size_t i = 1; i <= 16; ++i) count += body[i];
        if (table > 3 || body[0] >> 4 > 1 || count == 0 || count > 256 ||
            body.size() < 17 + count ||
            !(body[0] >> 4 ? ac_ : dc_)[table].make(body.subspan(1, 16),
                                                    body.subspan(17, count)))
            return refuse("a code table of {} in a segment of {} bytes", count,
                          body.size());
        body = body.subspan(17 + count);
    }
    return true;
}

bool Reader::frame(std::span<const u8> body) {
    if (!parts_.empty()) return refuse("it holds two pictures");
    if (body.size() < 6 || body.size() < size_t{6} + 3 * body[5])
        return refuse("a frame header of {} bytes", body.size());
    height_ = u32{body[1]} << 8 | body[2];
    width_ = u32{body[3]} << 8 | body[4];
    const u32 count = body[5];
    if (body[0] != 8 || (count != 1 && count != 3))
        return refuse("{} parts of {} bits; 1 or 3 of 8 are read", count, body[0]);
    if (width_ == 0 || height_ == 0 || std::max(width_, height_) > max_side_)
        return refuse("{}x{} where 1 to {} is possible", width_, height_, max_side_);
    std::vector<Component> parts(count);
    for (u32 i = 0; i < count; ++i) {
        const auto of = body.subspan(6 + 3 * i, 3);
        Component& c = parts[i];
        c.id = of[0];
        c.h = of[1] >> 4;
        c.v = of[1] & 15;
        c.table = of[2];
        if (c.h < 1 || c.h > 4 || c.v < 1 || c.v > 4 || c.table > 3)
            return refuse("part {} is {} by {} with table {}", i, c.h, c.v, c.table);
        h_ = std::max<u32>(h_, c.h);
        v_ = std::max<u32>(v_, c.v);
    }
    const auto up = [](u32 value, u32 by) { return (value + by - 1) / by; };
    u64 blocks = 0;
    for (Component& c : parts) {
        c.width = up(width_ * c.h, h_);
        c.height = up(height_ * c.v, v_);
        c.across = up(width_, 8 * h_) * c.h;
        c.down = up(height_, 8 * v_) * c.v;
        blocks += u64{c.across} * c.down;
    }
    // A block is a bit at the very least.
    if (blocks > u64{file_.size()} * 8)
        return refuse("{}x{} does not fit in {} bytes", width_, height_, file_.size());
    for (Component& c : parts) {
        const size_t size = size_t{c.across} * c.down * 64;
        if (progressive_) c.frequencies.assign(size, 0);
        else c.samples.assign(size, 128);
    }
    parts_ = std::move(parts);
    return true;
}

bool Reader::one_block(Bits& bits, Component& c, u32 x, u32 y, Scan& scan) {
    if (progressive_) {
        const Block block(c.frequencies.data() + (size_t{y} * c.across + x) * 64, 64);
        if (scan.first > 0)
            return scan.high ? refine_values(bits, c, block, scan)
                             : read_values(bits, c, block, scan);
        if (!scan.high) return read_first_value(bits, c, block, scan.low);
        if (bits.bit()) block[0] = static_cast<i16>(block[0] | shifted(1, scan.low));
        return true;
    }
    std::array<i16, 64> block{};
    if (!read_first_value(bits, c, block, 0) || !read_values(bits, c, block, scan))
        return false;
    if (scan.empty_blocks > 0) return false; // only a progressive file has those
    const size_t stride = size_t{c.across} * 8;
    to_samples(block, scales_[c.table], c.samples.data() + y * stride * 8 + size_t{x} * 8,
               stride);
    return true;
}

bool Reader::scan(std::span<const u8> body) {
    if (parts_.empty()) return refuse("a scan before the frame header");
    if (++scans_ > MAX_SCANS) return refuse("more than {} scans", MAX_SCANS);
    const size_t count = body.empty() ? 0 : body[0];
    if (count < 1 || count > parts_.size() || body.size() < 4 + 2 * count)
        return refuse("a scan of {} parts", count);
    Scan scan;
    if (progressive_) {
        const auto tail = body.subspan(1 + 2 * count, 3);
        scan = {tail[0], tail[1], tail[2] >> 4, tail[2] & 15, 0};
        const bool sound = scan.low <= 13 && (!scan.high || scan.high == scan.low + 1) &&
                           (scan.first == 0 ? scan.last == 0
                                            : scan.last >= scan.first &&
                                                  scan.last <= 63 && count == 1);
        if (!sound)
            return refuse("a scan of {} to {}, bits {} to {}", scan.first, scan.last,
                          scan.high, scan.low);
    }
    std::vector<Component*> parts;
    for (size_t i = 0; i < count; ++i) {
        const u8 id = body[1 + 2 * i], tables = body[2 + 2 * i];
        const auto it = std::find_if(parts_.begin(), parts_.end(),
                                     [id](const Component& c) { return c.id == id; });
        if (it == parts_.end() || (tables >> 4) > 3 || (tables & 15) > 3 ||
            std::find(parts.begin(), parts.end(), &*it) != parts.end())
            return refuse("a scan of part {} with tables {:#x}", id, tables);
        if (it->seen && !progressive_) return refuse("part {} comes twice", id);
        it->dc = &dc_[tables >> 4];
        it->ac = &ac_[tables & 15];
        it->seen = true;
        if ((scan.first == 0 && !scan.high && it->dc->values.empty()) ||
            (scan.last > 0 && it->ac->values.empty()) || !has_scales_[it->table])
            return refuse("a scan before its tables");
        parts.push_back(&*it);
    }

    // One part is stored without what only fills up the units of all of them.
    const bool alone = parts.size() == 1;
    const auto up = [](u32 value, u32 by) { return (value + by - 1) / by; };
    const u32 across = alone ? up(parts[0]->width, 8) : up(width_, 8 * h_);
    const u32 down = alone ? up(parts[0]->height, 8) : up(height_, 8 * v_);
    u64 in_a_unit = 0;
    for (const Component* c : parts) in_a_unit += alone ? 1 : u64{c->h} * c->v;
    blocks_read_ += u64{across} * down * in_a_unit;
    if (blocks_read_ > MAX_BLOCKS_READ)
        return refuse("{} scans walk over {} blocks", scans_, blocks_read_);
    Bits bits{file_.subspan(at_)};
    const auto begin = [&] {
        for (Component* c : parts) c->last = 0;
        scan.empty_blocks = 0;
    };
    begin();
    for (u64 unit = 0; unit < u64{across} * down; ++unit) {
        const u32 x = static_cast<u32>(unit % across), y = static_cast<u32>(unit / across);
        if (restart_ && unit && unit % restart_ == 0) {
            // The rest of the byte is filling, then 0xff 0xd0 to 0xd7.
            bits.left = 0;
            while (bits.at + 1 < bits.bytes.size() && bits.bytes[bits.at] == 0xff &&
                   bits.bytes[bits.at + 1] == 0xff)
                ++bits.at;
            if (bits.at + 1 >= bits.bytes.size() || bits.bytes[bits.at] != 0xff ||
                (bits.bytes[bits.at + 1] & 0xf8) != 0xd0)
                return refuse("no new start at unit {}", unit);
            bits.at += 2;
            begin();
        }
        bool sound = true;
        if (alone) {
            sound = one_block(bits, *parts[0], x, y, scan);
        } else {
            for (Component* c : parts)
                for (u32 v = 0; v < c->v && sound; ++v)
                    for (u32 h = 0; h < c->h && sound; ++h)
                        sound = one_block(bits, *c, x * c->h + h, y * c->v + v, scan);
        }
        if (!sound || bits.over)
            return refuse("its data {} at unit {} of {} in scan {}",
                          bits.over ? "ends" : "breaks", unit, u64{across} * down, scans_);
    }
    at_ += bits.at;
    return true;
}

Picture Reader::finish() {
    for (Component& c : parts_) {
        if (!progressive_) continue;
        c.samples.resize(c.frequencies.size());
        const size_t stride = size_t{c.across} * 8;
        for (u32 y = 0; y < c.down; ++y)
            for (u32 x = 0; x < c.across; ++x)
                to_samples(std::span<const i16, 64>(
                               c.frequencies.data() + (size_t{y} * c.across + x) * 64, 64),
                           scales_[c.table],
                           c.samples.data() + y * stride * 8 + size_t{x} * 8, stride);
        c.frequencies = {};
    }
    std::vector<std::vector<Between>> xs, ys;
    for (const Component& c : parts_) {
        xs.push_back(stretch(width_, c.h, h_, c.width));
        ys.push_back(stretch(height_, c.v, v_, c.height));
    }
    // Three parts are brightness and two of colour, unless the file says red,
    // green and blue in one of the two ways there are.
    const bool plain = parts_.size() == 3 &&
                       (transform_ == 0 || (transform_ < 0 && parts_[0].id == 'R' &&
                                            parts_[1].id == 'G' && parts_[2].id == 'B'));
    Picture out{width_, height_, std::vector<u8>(size_t{width_} * height_ * 4)};
    u8* pixel = out.rgba.data();
    for (u32 y = 0; y < height_; ++y)
        for (u32 x = 0; x < width_; ++x, pixel += 4) {
            std::array<f32, 3> s{};
            for (size_t i = 0; i < parts_.size(); ++i) {
                const Component& c = parts_[i];
                const Between &a = xs[i][x], &b = ys[i][y];
                const u8* upper = c.samples.data() + size_t{b.first} * c.across * 8;
                const u8* lower = c.samples.data() + size_t{b.second} * c.across * 8;
                const auto mix = [&a](const u8* row) {
                    return static_cast<f32>(row[a.first]) * (1 - a.part) +
                           static_cast<f32>(row[a.second]) * a.part;
                };
                s[i] = mix(upper) * (1 - b.part) + mix(lower) * b.part;
            }
            if (parts_.size() == 1) {
                s[1] = s[2] = s[0];
            } else if (!plain) {
                const f32 blue = s[1] - 128, red = s[2] - 128;
                s = {s[0] + 1.402f * red, s[0] - 0.344136f * blue - 0.714136f * red,
                     s[0] + 1.772f * blue};
            }
            for (size_t i = 0; i < 3; ++i)
                pixel[i] = static_cast<u8>(std::clamp(s[i] + .5f, 0.f, 255.f));
            pixel[3] = 255;
        }
    return out;
}

std::optional<Picture> Reader::read() {
    for (;;) {
        const u8 kind = marker();
        if (kind == 0xd9 || kind == 0) break; // the end, or of the file
        if (kind == 0x01 || (kind >= 0xd0 && kind <= 0xd8)) continue; // no segment
        const auto body = segment();
        if (!body) {
            refuse("segment {:#x} is longer than the file", kind);
            return std::nullopt;
        }
        bool sound = true;
        switch (kind) {
            case 0xc0: case 0xc1: case 0xc2:
                progressive_ = kind == 0xc2;
                sound = frame(*body);
                break;
            case 0xc3: case 0xc5: case 0xc6: case 0xc7: case 0xc9: case 0xca:
            case 0xcb: case 0xcd: case 0xce: case 0xcf:
                sound = refuse("frame {:#x}; baseline and progressive are read", kind);
                break;
            case 0xc4: sound = codes(*body); break;
            case 0xdb: sound = scales(*body); break;
            case 0xda: sound = scan(*body); break;
            case 0xdd:
                if (body->size() >= 2) restart_ = u32{(*body)[0]} << 8 | (*body)[1];
                break;
            case 0xee:
                if (body->size() >= 12 && std::equal(body->begin(), body->begin() + 5, "Adobe"))
                    transform_ = (*body)[11];
                break;
            default: break;
        }
        if (!sound) return std::nullopt;
    }
    if (parts_.empty() ||
        !std::all_of(parts_.begin(), parts_.end(), [](const Component& c) { return c.seen; })) {
        refuse("no picture in it");
        return std::nullopt;
    }
    return finish();
}

std::optional<std::pair<u32, u32>> Reader::size() {
    for (;;) {
        const u8 kind = marker();
        if (kind == 0 || kind == 0xd9 || kind == 0xda) return std::nullopt;
        if (kind == 0x01 || (kind >= 0xd0 && kind <= 0xd8)) continue;
        const auto body = segment();
        if (!body) return std::nullopt;
        if (kind >= 0xc0 && kind <= 0xc2 && body->size() >= 5)
            return std::pair{u32{(*body)[3]} << 8 | (*body)[4],
                             u32{(*body)[1]} << 8 | (*body)[2]};
    }
}

std::span<const u8> bytes_of(const std::vector<char>& file) {
    return {reinterpret_cast<const u8*>(file.data()), file.size()};
}

} // namespace

bool is_jpeg(const std::vector<char>& file) {
    const auto b = bytes_of(file);
    return b.size() >= 4 && b[0] == 0xff && b[1] == 0xd8 && b[2] == 0xff;
}

std::optional<std::pair<u32, u32>> jpeg_size(const std::vector<char>& file) {
    return Reader(bytes_of(file), {}, 0).size();
}

std::optional<Picture> decode_jpeg(const std::vector<char>& file,
                                   std::string_view name, u32 max_side) {
    return Reader(bytes_of(file), name, max_side).read();
}

} // namespace osc
