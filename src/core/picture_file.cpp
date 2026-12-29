#include "core/picture_file.hpp"

#include "core/byte_reader.hpp"
#include "core/jpeg_file.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <span>

namespace osc {
namespace {

const u8* bytes_of(const std::vector<char>& file) {
    return reinterpret_cast<const u8*>(file.data());
}

// ---- PNG --------------------------------------------------------------------

constexpr std::array<u8, 8> kPngMark{0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};

u32 big_endian(const u8* p) {
    return u32{p[0]} << 24 | u32{p[1]} << 16 | u32{p[2]} << 8 | p[3];
}

enum PngColour : u8 { Grey = 0, Rgb = 2, Palette = 3, GreyAlpha = 4, Rgba = 6 };

struct PngHeader {
    u32 width = 0, height = 0;
    u8 depth = 0, colour = 0, interlace = 0;

    u32 channels() const {
        switch (colour) {
            case Rgb: return 3;
            case GreyAlpha: return 2;
            case Rgba: return 4;
            default: return 1;
        }
    }
    bool possible() const {
        switch (colour) {
            case Grey: return depth == 1 || depth == 2 || depth == 4 ||
                              depth == 8 || depth == 16;
            case Palette: return depth == 1 || depth == 2 || depth == 4 ||
                                 depth == 8;
            case Rgb: case GreyAlpha: case Rgba:
                return depth == 8 || depth == 16;
            default: return false;
        }
    }
    u64 row_bytes(u32 pixels) const {
        return (u64{pixels} * channels() * depth + 7) / 8;
    }
};

/// One pass over the picture: every dx-th pixel of every dy-th row. A plain
/// picture has one, an interlaced (Adam7) one seven.
struct Pass {
    u32 x, y, dx, dy;
    u32 columns(const PngHeader& h) const {
        return h.width <= x ? 0 : (h.width - x + dx - 1) / dx;
    }
    u32 rows(const PngHeader& h) const {
        return h.height <= y ? 0 : (h.height - y + dy - 1) / dy;
    }
};
constexpr Pass kWhole[] = {{0, 0, 1, 1}};
constexpr Pass kAdam7[] = {{0, 0, 8, 8}, {4, 0, 8, 8}, {0, 4, 4, 8}, {2, 0, 4, 4},
                           {0, 2, 2, 4}, {1, 0, 2, 2}, {0, 1, 1, 2}};

/// The unpacked bytes of consecutive IDAT chunks, a row at a time.
class PngData {
public:
    explicit PngData(std::vector<std::pair<const u8*, u32>> chunks)
        : chunks_(std::move(chunks)), ready_(inflateInit(&stream_) == Z_OK) {}
    ~PngData() { if (ready_) inflateEnd(&stream_); }
    PngData(const PngData&) = delete;
    PngData& operator=(const PngData&) = delete;

    bool read(u8* out, u32 size) {
        if (!ready_) return false;
        stream_.next_out = out;
        stream_.avail_out = size;
        while (stream_.avail_out > 0) {
            if (stream_.avail_in == 0 && next_ < chunks_.size()) {
                stream_.next_in = const_cast<Bytef*>(chunks_[next_].first);
                stream_.avail_in = chunks_[next_].second;
                ++next_;
                continue; // a chunk may be empty
            }
            const uInt in = stream_.avail_in, room = stream_.avail_out;
            const int state = inflate(&stream_, Z_NO_FLUSH);
            if (stream_.avail_out == 0) return true;
            // At the end of the stream, or stuck, with bytes still wanted.
            if (state != Z_OK ||
                (stream_.avail_in == in && stream_.avail_out == room))
                return false;
        }
        return true;
    }

private:
    std::vector<std::pair<const u8*, u32>> chunks_;
    size_t next_ = 0;
    z_stream stream_{};
    bool ready_;
};

u8 paeth(int a, int b, int c) {
    const int p = a + b - c;
    const int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    if (pa <= pb && pa <= pc) return static_cast<u8>(a);
    return static_cast<u8>(pb <= pc ? b : c);
}

/// Undo a row's filter. `above` is the row before it, undone, zeros for the
/// first; `step` the bytes of one pixel, at least one.
bool unfilter(u8 filter, std::vector<u8>& row, const std::vector<u8>& above,
              size_t step) {
    if (filter > 4) return false;
    for (size_t i = 0; i < row.size(); ++i) {
        const int left = i >= step ? row[i - step] : 0;
        const int up = above[i];
        const int corner = i >= step ? above[i - step] : 0;
        int add = 0;
        switch (filter) {
            case 1: add = left; break;
            case 2: add = up; break;
            case 3: add = (left + up) / 2; break;
            case 4: add = paeth(left, up, corner); break;
            default: break;
        }
        row[i] = static_cast<u8>(row[i] + add);
    }
    return true;
}

/// Sample `index` of an unfiltered row, in the file's own depth.
u32 png_sample(const std::vector<u8>& row, size_t index, u8 depth) {
    if (depth == 8) return row[index];
    if (depth == 16) return u32{row[index * 2]} << 8 | row[index * 2 + 1];
    const size_t bit = index * depth;
    const u32 shift = 8 - depth - static_cast<u32>(bit % 8);
    return (row[bit / 8] >> shift) & ((1u << depth) - 1);
}

std::optional<PngHeader> png_header(const std::vector<char>& file) {
    // The first chunk is the header: length, name, 13 bytes.
    if (file.size() < 8 + 8 + 13) return std::nullopt;
    const u8* p = bytes_of(file) + 8;
    if (big_endian(p) != 13 || std::memcmp(p + 4, "IHDR", 4) != 0)
        return std::nullopt;
    return PngHeader{big_endian(p + 8), big_endian(p + 12), p[16], p[17], p[20]};
}

std::optional<Picture> decode_png(const std::vector<char>& file,
                                  std::string_view name, u32 max_side) {
    const auto header = png_header(file);
    if (!header) return reject_file("PNG", name, "it does not begin with a header");
    const PngHeader& h = *header;
    if (!h.possible() || h.interlace > 1)
        return reject_file("PNG", name, "colour type {} at {} bits, interlace {}",
                           h.colour, h.depth, h.interlace);
    if (h.width == 0 || h.height == 0 || std::max(h.width, h.height) > max_side)
        return reject_file("PNG", name, "{}x{} where 1 to {} is possible", h.width,
                           h.height, max_side);

    std::vector<std::pair<const u8*, u32>> data;
    u64 packed = 0;
    std::vector<std::array<u8, 4>> palette;
    std::optional<std::array<u32, 3>> clear; // the one colour that is not there
    const u8* bytes = bytes_of(file);
    for (size_t at = 8; file.size() - at >= 12;) {
        const u32 length = big_endian(bytes + at);
        const std::string_view type(file.data() + at + 4, 4);
        const u8* body = bytes + at + 8;
        if (length > file.size() - at - 12)
            return reject_file("PNG", name, "a chunk of {} bytes in a file of {}",
                               length, file.size());
        if (type == "IDAT") {
            data.emplace_back(body, length);
            packed += length;
        } else if (type == "PLTE") {
            palette.clear();
            for (u32 i = 0; i + 3 <= length && palette.size() < 256; i += 3)
                palette.push_back({body[i], body[i + 1], body[i + 2], 255});
        } else if (type == "tRNS") {
            if (h.colour == Palette) {
                for (u32 i = 0; i < length && i < palette.size(); ++i)
                    palette[i][3] = body[i];
            } else if (h.colour == Grey && length >= 2) {
                const u32 grey = u32{body[0]} << 8 | body[1];
                clear = std::array<u32, 3>{grey, grey, grey};
            } else if (h.colour == Rgb && length >= 6) {
                clear = std::array<u32, 3>{u32{body[0]} << 8 | body[1],
                                           u32{body[2]} << 8 | body[3],
                                           u32{body[4]} << 8 | body[5]};
            }
        } else if (type == "IEND") {
            break;
        }
        at += 12 + size_t{length};
    }

    const auto passes = h.interlace ? std::span<const Pass>(kAdam7)
                                    : std::span<const Pass>(kWhole);
    u64 unpacked = 0;
    for (const Pass& pass : passes)
        if (const u32 columns = pass.columns(h))
            unpacked += u64{pass.rows(h)} * (1 + h.row_bytes(columns));
    // Deflate packs 1032 to one at the very best.
    if (unpacked / 1032 > packed)
        return reject_file("PNG", name, "{}x{} does not fit in {} packed bytes",
                           h.width, h.height, packed);

    Picture out{h.width, h.height, {}};
    out.rgba.reserve(size_t{h.width} * h.height * 4);
    PngData rows(std::move(data));
    const u32 channels = h.channels();
    const size_t step = std::max<size_t>(1, channels * h.depth / 8);
    const u32 full = (1u << h.depth) - 1; // the largest sample
    const auto to_byte = [&](u32 sample) {
        return static_cast<u8>(h.depth == 16 ? sample >> 8
                                             : sample * 255u / full);
    };
    for (const Pass& pass : passes) {
        const u32 columns = pass.columns(h);
        if (columns == 0) continue;
        const size_t length = static_cast<size_t>(h.row_bytes(columns));
        std::vector<u8> row(length), above(length, 0);
        for (u32 r = 0; r < pass.rows(h); ++r) {
            u8 filter = 0;
            if (!rows.read(&filter, 1) ||
                !rows.read(row.data(), static_cast<u32>(length)))
                return reject_file("PNG", name, "its data ends or breaks at row {}",
                                   pass.y + r * pass.dy);
            if (!unfilter(filter, row, above, step))
                return reject_file("PNG", name, "row filter {}", filter);
            const size_t from = size_t{pass.y + r * pass.dy} * h.width * 4;
            if (out.rgba.size() < from + size_t{h.width} * 4)
                out.rgba.resize(from + size_t{h.width} * 4);
            u8* line = out.rgba.data() + from;
            for (u32 c = 0; c < columns; ++c) {
                u8* pixel = line + size_t{pass.x + c * pass.dx} * 4;
                std::array<u32, 4> s{};
                for (u32 i = 0; i < channels; ++i)
                    s[i] = png_sample(row, size_t{c} * channels + i, h.depth);
                if (h.colour == Palette) {
                    const std::array<u8, 4> entry =
                        s[0] < palette.size() ? palette[s[0]]
                                              : std::array<u8, 4>{0, 0, 0, 255};
                    std::copy(entry.begin(), entry.end(), pixel);
                    continue;
                }
                const bool grey = channels < 3;
                const u32 green = grey ? s[0] : s[1], blue = grey ? s[0] : s[2];
                pixel[0] = to_byte(s[0]);
                pixel[1] = to_byte(green);
                pixel[2] = to_byte(blue);
                if (channels == 4) pixel[3] = to_byte(s[3]);
                else if (channels == 2) pixel[3] = to_byte(s[1]);
                else pixel[3] = clear && *clear == std::array<u32, 3>{s[0], green, blue}
                                    ? 0 : 255;
            }
            std::swap(row, above);
        }
    }
    return out;
}

// ---- TGA --------------------------------------------------------------------

struct TgaHeader {
    u8 id_length = 0, has_palette = 0, type = 0;
    u16 palette_first = 0, palette_length = 0;
    u8 palette_bits = 0;
    u16 width = 0, height = 0;
    u8 bits = 0, descriptor = 0;

    bool packed() const { return type >= 9; }
    u8 kind() const { return type & 7; } ///< 1 palette, 2 colour, 3 grey
    static bool colour_bits(u8 bits) {
        return bits == 15 || bits == 16 || bits == 24 || bits == 32;
    }
    bool possible() const {
        if (width == 0 || height == 0 || (descriptor & 0xc0) != 0) return false;
        switch (type) {
            case 1: case 9:
                return has_palette == 1 && bits == 8 && colour_bits(palette_bits);
            case 2: case 10: return has_palette <= 1 && colour_bits(bits);
            case 3: case 11: return has_palette == 0 && bits == 8;
            default: return false;
        }
    }
};

std::optional<TgaHeader> tga_header(ByteReader& in) {
    TgaHeader h;
    h.id_length = in.read_u8();
    h.has_palette = in.read_u8();
    h.type = in.read_u8();
    h.palette_first = in.read_u16();
    h.palette_length = in.read_u16();
    h.palette_bits = in.read_u8();
    in.skip(4); // where on a screen it lies
    h.width = in.read_u16();
    h.height = in.read_u16();
    h.bits = in.read_u8();
    h.descriptor = in.read_u8();
    if (!in.ok() || !h.possible()) return std::nullopt;
    return h;
}

/// One colour of `bits` bits. `alpha` says that the file uses the bits left over.
std::array<u8, 4> tga_colour(ByteReader& in, u8 bits, bool alpha) {
    if (bits <= 16) {
        const u32 value = in.read_u16();
        const auto five = [value](u32 shift) {
            return static_cast<u8>((value >> shift & 31) * 255 / 31);
        };
        const bool there = !alpha || bits == 15 || (value & 0x8000);
        return {five(10), five(5), five(0), static_cast<u8>(there ? 255 : 0)};
    }
    const u8 blue = in.read_u8(), green = in.read_u8(), red = in.read_u8();
    const u8 left = bits == 32 ? in.read_u8() : u8{255};
    return {red, green, blue, alpha ? left : u8{255}};
}

std::optional<Picture> decode_tga(const std::vector<char>& file,
                                  std::string_view name, u32 max_side) {
    ByteReader in(file);
    const auto header = tga_header(in);
    if (!header) return reject_file("TGA", name, "no header that makes sense");
    const TgaHeader& h = *header;
    if (std::max(h.width, h.height) > max_side)
        return reject_file("TGA", name, "{}x{} is over the limit of {}", h.width,
                           h.height, max_side);
    in.skip(h.id_length);
    const bool alpha = (h.descriptor & 15) != 0;

    std::vector<std::array<u8, 4>> palette;
    if (h.has_palette) {
        const u32 entry = (u32{h.palette_bits} + 7) / 8;
        if (entry == 0 || !in.can_hold(h.palette_length, entry))
            return reject_file("TGA", name, "a palette of {} in a file of {} bytes",
                               h.palette_length, file.size());
        if (h.kind() == 1)
            for (u32 i = 0; i < h.palette_length; ++i)
                palette.push_back(tga_colour(in, h.palette_bits,
                                             h.palette_bits == 32));
        else
            in.skip(u64{h.palette_length} * entry);
    }

    const u64 pixels = u64{h.width} * h.height;
    const u32 bytes = (u32{h.bits} + 7) / 8;
    // A packet says at most 128 pixels.
    if (!in.ok() ||
        !(h.packed() ? in.can_hold((pixels + 127) / 128, 1 + bytes)
                     : in.can_hold(pixels, bytes)))
        return reject_file("TGA", name, "{}x{} does not fit in {} bytes", h.width,
                           h.height, file.size());

    const auto read_pixel = [&]() -> std::array<u8, 4> {
        if (h.kind() == 2) return tga_colour(in, h.bits, alpha);
        const u8 value = in.read_u8();
        if (h.kind() == 3) return {value, value, value, 255};
        const u32 index = u32{value} - h.palette_first; // wraps to "not there"
        return index < palette.size() ? palette[index]
                                      : std::array<u8, 4>{0, 0, 0, 255};
    };
    Picture out{h.width, h.height, std::vector<u8>(static_cast<size_t>(pixels) * 4)};
    const bool from_top = (h.descriptor & 0x20) != 0;
    const bool from_right = (h.descriptor & 0x10) != 0;
    const auto put = [&](u64 index, const std::array<u8, 4>& colour) {
        u32 x = static_cast<u32>(index % h.width);
        u32 y = static_cast<u32>(index / h.width);
        if (from_right) x = h.width - 1u - x;
        if (!from_top) y = h.height - 1u - y;
        std::copy(colour.begin(), colour.end(),
                  out.rgba.begin() + (static_cast<std::ptrdiff_t>(y) * h.width + x) * 4);
    };
    for (u64 at = 0; at < pixels && in.ok();) {
        if (!h.packed()) {
            put(at++, read_pixel());
            continue;
        }
        const u8 packet = in.read_u8();
        const u64 end = std::min<u64>(pixels, at + (packet & 127) + 1);
        if (packet & 128) {
            const auto colour = read_pixel();
            while (at < end) put(at++, colour);
        } else {
            while (at < end && in.ok()) put(at++, read_pixel());
        }
    }
    if (!in.ok()) return reject_file("TGA", name, "its data ends too soon");
    return out;
}

// ---- BMP --------------------------------------------------------------------

struct BmpHeader {
    u32 pixels_at = 0;  ///< from the start of the file
    u32 size = 0;       ///< of the second header; the palette is behind it
    i32 width = 0, height = 0; ///< a negative height: the highest row first
    u16 bits = 0;
    u32 packing = 0;
    u32 colours = 0;
    std::array<u32, 4> masks{}; ///< red, green, blue, alpha

    u32 rows() const { return static_cast<u32>(std::abs(i64{height})); }
};

std::optional<BmpHeader> bmp_header(const std::vector<char>& file) {
    ByteReader in(file);
    if (in.read_u8() != 'B' || in.read_u8() != 'M') return std::nullopt;
    BmpHeader h;
    in.seek(10);
    h.pixels_at = in.read_u32();
    h.size = in.read_u32();
    if (h.size < 40 || h.size > 1024) return std::nullopt; // the oldest kind has 12
    h.width = in.read_i32();
    h.height = in.read_i32();
    in.skip(2);
    h.bits = in.read_u16();
    h.packing = in.read_u32();
    in.skip(12);
    h.colours = in.read_u32();
    in.skip(4);
    if (h.packing == 3) {
        for (size_t i = 0; i < 3; ++i) h.masks[i] = in.read_u32();
        if (h.size >= 56) h.masks[3] = in.read_u32();
    } else if (h.bits == 16) {
        h.masks = {0x7c00, 0x03e0, 0x001f, 0};
    } else {
        h.masks = {0xff0000, 0xff00, 0xff, 0};
    }
    if (!in.ok() || h.width <= 0 || h.height == 0) return std::nullopt;
    return h;
}

/// What the bits of `mask` in `value` say, from 0 to 255.
u8 masked(u32 value, u32 mask) {
    if (mask == 0) return 0;
    const u32 full = mask >> std::countr_zero(mask);
    return static_cast<u8>(u64{(value & mask) >> std::countr_zero(mask)} * 255 / full);
}

std::optional<Picture> decode_bmp(const std::vector<char>& file,
                                  std::string_view name, u32 max_side) {
    const auto header = bmp_header(file);
    if (!header) return reject_file("BMP", name, "no header that makes sense");
    const BmpHeader& h = *header;
    const u32 width = static_cast<u32>(h.width), height = h.rows();
    const bool known = h.packing == 0 ? h.bits == 1 || h.bits == 4 || h.bits == 8 ||
                                            h.bits == 16 || h.bits == 24 || h.bits == 32
                                      : h.packing == 3 && (h.bits == 16 || h.bits == 32);
    if (!known)
        return reject_file("BMP", name, "{} bits, packed in way {}", h.bits, h.packing);
    if (std::max(width, height) > max_side)
        return reject_file("BMP", name, "{}x{} is over the limit of {}", width, height,
                           max_side);
    const u64 stride = (u64{width} * h.bits + 31) / 32 * 4; // a row ends on four bytes
    if (h.pixels_at > file.size() || (file.size() - h.pixels_at) / stride < height)
        return reject_file("BMP", name, "{}x{} does not fit in {} bytes", width, height,
                           file.size());

    std::vector<std::array<u8, 4>> palette;
    if (h.bits <= 8) {
        const u32 most = 1u << h.bits;
        const u32 colours = h.colours == 0 ? most : std::min(h.colours, most);
        ByteReader in(file);
        in.seek(size_t{14} + h.size);
        for (u32 i = 0; i < colours && in.can_hold(1, 4); ++i) {
            const u8 blue = in.read_u8(), green = in.read_u8(), red = in.read_u8();
            in.skip(1);
            palette.push_back({red, green, blue, 255});
        }
    }
    Picture out{width, height, std::vector<u8>(size_t{width} * height * 4)};
    for (u32 row = 0; row < height; ++row) {
        const u8* line = bytes_of(file) + h.pixels_at + row * stride;
        u8* pixel = out.rgba.data() + size_t{h.height < 0 ? row : height - 1 - row} * width * 4;
        for (u32 x = 0; x < width; ++x, pixel += 4) {
            std::array<u8, 4> colour{0, 0, 0, 255};
            if (h.bits <= 8) {
                const u32 at = x * h.bits;
                const u32 index = line[at / 8] >> (8 - h.bits - at % 8) & ((1u << h.bits) - 1);
                if (index < palette.size()) colour = palette[index];
            } else {
                u32 value = 0;
                for (u32 i = 0; i < h.bits / 8u; ++i)
                    value |= u32{line[size_t{x} * (h.bits / 8u) + i]} << (8 * i);
                for (size_t i = 0; i < 3; ++i) colour[i] = masked(value, h.masks[i]);
                if (h.masks[3]) colour[3] = masked(value, h.masks[3]);
            }
            std::copy(colour.begin(), colour.end(), pixel);
        }
    }
    return out;
}

} // namespace

PictureKind picture_kind(const std::vector<char>& file) {
    if (file.size() >= 4 && std::memcmp(file.data(), "DDS ", 4) == 0)
        return PictureKind::Dds;
    if (file.size() >= kPngMark.size() &&
        std::memcmp(file.data(), kPngMark.data(), kPngMark.size()) == 0)
        return PictureKind::Png;
    if (is_jpeg(file)) return PictureKind::Jpeg;
    if (bmp_header(file)) return PictureKind::Bmp;
    ByteReader in(file);
    return tga_header(in) ? PictureKind::Tga : PictureKind::Unknown;
}

std::optional<std::pair<u32, u32>> picture_size(const std::vector<char>& file) {
    std::pair<u32, u32> size{0, 0};
    ByteReader in(file);
    switch (picture_kind(file)) {
        case PictureKind::Dds:
            in.seek(12);
            size.second = in.read_u32();
            size.first = in.read_u32();
            if (file.size() < 128) return std::nullopt;
            break;
        case PictureKind::Png:
            if (const auto h = png_header(file)) size = {h->width, h->height};
            break;
        case PictureKind::Tga:
            if (const auto h = tga_header(in)) size = {h->width, h->height};
            break;
        case PictureKind::Jpeg:
            size = jpeg_size(file).value_or(size);
            break;
        case PictureKind::Bmp:
            if (const auto h = bmp_header(file)) size = {static_cast<u32>(h->width), h->rows()};
            break;
        case PictureKind::Unknown: break;
    }
    if (size.first == 0 || size.second == 0 || size.first > 65536 ||
        size.second > 65536)
        return std::nullopt;
    return size;
}

std::optional<Picture> decode_picture(const std::vector<char>& file,
                                      std::string_view name, u32 max_side) {
    max_side = std::min(max_side, MAX_PICTURE_SIDE);
    switch (picture_kind(file)) {
        case PictureKind::Png: return decode_png(file, name, max_side);
        case PictureKind::Tga: return decode_tga(file, name, max_side);
        case PictureKind::Jpeg: return decode_jpeg(file, name, max_side);
        case PictureKind::Bmp: return decode_bmp(file, name, max_side);
        default: return reject_file("Picture", name, "it is no PNG, TGA, JPEG or BMP");
    }
}

} // namespace osc
