#include "renderer/frame_capture.hpp"

#include "core/picture_file.hpp"

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <algorithm>

#include <spdlog/spdlog.h>
#include <zlib.h>

namespace osc::renderer {

namespace {

void put_u32_be(std::vector<u8>& out, u32 v) {
    out.push_back(u8(v >> 24));
    out.push_back(u8(v >> 16));
    out.push_back(u8(v >> 8));
    out.push_back(u8(v));
}

/// Append one PNG chunk: length, type, data, CRC32 over type+data.
void put_chunk(std::vector<u8>& out, const char type[4],
               const std::vector<u8>& data) {
    put_u32_be(out, u32(data.size()));
    const size_t crc_begin = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    uLong crc = crc32(0L, Z_NULL, 0);
    crc = crc32(crc, out.data() + crc_begin, uInt(4 + data.size()));
    put_u32_be(out, u32(crc));
}

} // namespace

bool write_png(const std::string& path, const std::vector<u8>& rgba,
               u32 width, u32 height) {
    if (rgba.size() < size_t(width) * height * 4) {
        spdlog::error("write_png: buffer is {} bytes, need {} for {}x{}",
                      rgba.size(), size_t(width) * height * 4, width, height);
        return false;
    }

    // A byte for the filter before each line: 0, none. The file gets larger, which does not
    // matter here.
    std::vector<u8> raw;
    raw.reserve(size_t(height) * (1 + size_t(width) * 4));
    for (u32 y = 0; y < height; ++y) {
        raw.push_back(0);
        const u8* row = rgba.data() + size_t(y) * width * 4;
        raw.insert(raw.end(), row, row + size_t(width) * 4);
    }

    uLongf comp_size = compressBound(uLong(raw.size()));
    std::vector<u8> comp(comp_size);
    if (compress2(comp.data(), &comp_size, raw.data(), uLong(raw.size()),
                  Z_BEST_SPEED) != Z_OK) {
        spdlog::error("write_png: zlib compress failed");
        return false;
    }
    comp.resize(comp_size);

    std::vector<u8> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};

    std::vector<u8> ihdr;
    put_u32_be(ihdr, width);
    put_u32_be(ihdr, height);
    ihdr.push_back(8);   // bit depth
    ihdr.push_back(6);   // colour type 6 = RGBA
    ihdr.push_back(0);   // deflate
    ihdr.push_back(0);   // adaptive filtering
    ihdr.push_back(0);   // no interlace
    put_chunk(png, "IHDR", ihdr);
    put_chunk(png, "IDAT", comp);
    put_chunk(png, "IEND", {});

    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        spdlog::error("write_png: cannot open {}", path);
        return false;
    }
    const bool ok = std::fwrite(png.data(), 1, png.size(), f) == png.size();
    std::fclose(f);
    if (!ok) {
        spdlog::error("write_png: short write to {}", path);
        std::remove(path.c_str());
        return false;
    }
    return true;
}

std::string frame_signature(const std::vector<u8>& rgba, u32 width,
                            u32 height) {
    if (width == 0 || height == 0 ||
        rgba.size() < size_t(width) * height * 4) {
        return {};
    }

    static const char* kHex = "0123456789abcdef";
    std::string out;
    out.reserve(size_t(kSignatureGrid) * kSignatureGrid * 2);

    for (int gy = 0; gy < kSignatureGrid; ++gy) {
        // Cells by parts of the picture, so that pictures of two sizes can be compared.
        const u32 y0 = u32(u64(gy) * height / kSignatureGrid);
        const u32 y1 = u32(u64(gy + 1) * height / kSignatureGrid);
        for (int gx = 0; gx < kSignatureGrid; ++gx) {
            const u32 x0 = u32(u64(gx) * width / kSignatureGrid);
            const u32 x1 = u32(u64(gx + 1) * width / kSignatureGrid);

            u64 sum = 0, n = 0;
            for (u32 y = y0; y < y1; ++y) {
                const u8* row = rgba.data() + size_t(y) * width * 4;
                for (u32 x = x0; x < x1; ++x) {
                    const u8* p = row + size_t(x) * 4;
                    // Brightness by Rec. 601; the numbers add up to 256.
                    sum += (77u * p[0] + 150u * p[1] + 29u * p[2]) >> 8;
                    ++n;
                }
            }
            const unsigned v = n ? unsigned(sum / n) : 0u;
            out.push_back(kHex[(v >> 4) & 0xF]);
            out.push_back(kHex[v & 0xF]);
        }
    }
    return out;
}

double black_fraction(const std::vector<u8>& rgba) {
    if (rgba.size() < 4) return 1.0;
    const size_t pixels = rgba.size() / 4;
    size_t black = 0;
    for (size_t i = 0; i < pixels; ++i) {
        const u8* p = rgba.data() + i * 4;
        if (p[0] == 0 && p[1] == 0 && p[2] == 0) ++black;
    }
    return double(black) / double(pixels);
}

bool read_png(const std::string& path, std::vector<u8>& rgba, u32& width,
              u32& height) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        spdlog::warn("read_png: cannot open {}", path);
        return false;
    }
    std::vector<char> file;
    char buf[16384];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
        file.insert(file.end(), buf, buf + n);
    std::fclose(f);

    auto picture = decode_picture(file, path);
    if (!picture) return false;
    rgba = std::move(picture->rgba);
    width = picture->width;
    height = picture->height;
    return true;
}

} // namespace osc::renderer
