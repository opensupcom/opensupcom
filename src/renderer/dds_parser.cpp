#include "renderer/dds_parser.hpp"

#include "core/byte_reader.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <bit>
#include <cstring>

namespace osc::renderer {

static constexpr u32 DDS_MAGIC = 0x20534444;

static constexpr u32 FOURCC_DXT1 = 0x31545844; // 'DXT1'
static constexpr u32 FOURCC_DXT3 = 0x33545844; // 'DXT3'
static constexpr u32 FOURCC_DXT5 = 0x35545844; // 'DXT5'

// The head of a DDS file, 128 bytes with the four of "DDS ". Each entry has 4 bytes:
//   size, flags, height, width, pitch or size, depth, number of levels, 11 reserved,
//   then the pixel format: size, flags, FourCC, bits a pixel, masks for R, G, B and A

static constexpr size_t HEADER_SIZE = 128; // magic + DDS_HEADER

// Places from the beginning of the file.
static constexpr size_t OFF_HEIGHT    = 4 + 8;    // byte 12
static constexpr size_t OFF_WIDTH     = 4 + 12;   // byte 16
static constexpr size_t OFF_MIPCOUNT  = 4 + 24;   // byte 28
static constexpr size_t OFF_PF_FLAGS  = 4 + 72 + 4; // byte 80 (ddspf.dwFlags)
static constexpr size_t OFF_FOURCC    = 4 + 72 + 8; // byte 84 (ddspf.dwFourCC)
static constexpr size_t OFF_RGBBITCNT = 4 + 72 + 12; // byte 88 (ddspf.dwRGBBitCount)
static constexpr size_t OFF_RBITMASK  = 4 + 72 + 16; // byte 92 (ddspf.dwRBitMask)
static constexpr size_t OFF_GBITMASK  = 4 + 72 + 20; // byte 96 (ddspf.dwGBitMask)
static constexpr size_t OFF_BBITMASK  = 4 + 72 + 24; // byte 100 (ddspf.dwBBitMask)
static constexpr size_t OFF_ABITMASK  = 4 + 72 + 28; // byte 104 (ddspf.dwABitMask)

static constexpr u32 DDPF_FOURCC = 0x4;
static constexpr u32 DDPF_RGB    = 0x40;
static constexpr u32 DDPF_ALPHA  = 0x2;

static u32 read_u32(const char* data, size_t offset) {
    u32 val;
    std::memcpy(&val, data + offset, 4);
    return val;
}

/// Bytes in one `width` x `height` image, or nullopt when `available` bytes cannot hold it.
/// Both numbers come from the file and their product can exceed 64 bits, so it is compared by
/// division first.
static std::optional<size_t> image_bytes(u32 width, u32 height, bool compressed,
                                         u32 unit, size_t available) {
    const u64 columns = compressed ? (u64{width} + 3) / 4 : width;
    const u64 rows = compressed ? (u64{height} + 3) / 4 : height;
    const u64 row_bytes = columns * unit; // below 2^37
    if (rows > available / row_bytes) return std::nullopt;
    return static_cast<size_t>(rows * row_bytes);
}

std::optional<DDSTexture> parse_dds(const std::vector<char>& file_data,
                                    std::string_view name,
                                    u32 max_dimension) {
    if (file_data.size() < HEADER_SIZE)
        return reject_file("DDS", name, "too small for a header ({} bytes)",
                           file_data.size());

    const char* raw = file_data.data();

    u32 magic = read_u32(raw, 0);
    if (magic != DDS_MAGIC)
        return reject_file("DDS", name, "bad magic 0x{:08X}", magic);

    u32 height   = read_u32(raw, OFF_HEIGHT);
    u32 width    = read_u32(raw, OFF_WIDTH);
    u32 mip_raw  = read_u32(raw, OFF_MIPCOUNT);
    u32 fourcc   = read_u32(raw, OFF_FOURCC);

    // Compressed, or plain colours?
    u32 pf_flags = read_u32(raw, OFF_PF_FLAGS);
    VkFormat format = VK_FORMAT_UNDEFINED;
    u32 bytes_per_block = 0;
    bool compressed = false;
    bool expand_24 = false;
    bool expand_16 = false;
    bool expand_alpha = false;
    u32 expand_16_masks[4] = {0, 0, 0, 0}; // R, G, B, A

    if (pf_flags & DDPF_FOURCC) {
        compressed = true;
        switch (fourcc) {
            case FOURCC_DXT1:
                format = VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
                bytes_per_block = 8;
                break;
            case FOURCC_DXT3:
                format = VK_FORMAT_BC2_UNORM_BLOCK;
                bytes_per_block = 16;
                break;
            case FOURCC_DXT5:
                format = VK_FORMAT_BC3_UNORM_BLOCK;
                bytes_per_block = 16;
                break;
            default:
                return reject_file("DDS", name, "unsupported FourCC 0x{:08X}",
                                   fourcc);
        }
    } else if (pf_flags & DDPF_RGB) {
        // Plain, as in the masks of a map.
        compressed = false;
        u32 bpp = read_u32(raw, OFF_RGBBITCNT);
        if (bpp == 32) {
            // The order of the colours.
            u32 r_mask = read_u32(raw, OFF_RBITMASK);
            u32 g_mask = read_u32(raw, OFF_GBITMASK);
            u32 b_mask = read_u32(raw, OFF_BBITMASK);
            u32 a_mask = read_u32(raw, OFF_ABITMASK);
            spdlog::debug("DDS: 32bpp masks R=0x{:08X} G=0x{:08X} B=0x{:08X} A=0x{:08X}",
                          r_mask, g_mask, b_mask, a_mask);
            // BGRA, as DirectX has it.
            if (r_mask == 0x00FF0000 && b_mask == 0x000000FF) {
                format = VK_FORMAT_B8G8R8A8_UNORM;
            } else {
                format = VK_FORMAT_R8G8B8A8_UNORM;
            }
            bytes_per_block = 4; // bytes per pixel
        } else if (bpp == 24) {
            // 24 bits, in the order BGR: becomes RGBA.
            u32 r_mask = read_u32(raw, OFF_RBITMASK);
            u32 b_mask = read_u32(raw, OFF_BBITMASK);
            if (r_mask == 0x00FF0000 && b_mask == 0x000000FF) {
                format = VK_FORMAT_B8G8R8A8_UNORM;
            } else {
                format = VK_FORMAT_R8G8B8A8_UNORM;
            }
            expand_24 = true;
            bytes_per_block = 3; // bytes per pixel in the source
        } else if (bpp == 16) {
            // 16 bits a pixel (A1R5G5B5, A4R4G4B4, R5G6B5): becomes RGBA. Vulkan does not have
            // all of these in Direct3D's order. Only some 25 files of FAF have them, among them
            // strategic icons and the splat of the hydrocarbon deposits.
            const u32 r_mask = read_u32(raw, OFF_RBITMASK);
            const u32 g_mask = read_u32(raw, OFF_GBITMASK);
            const u32 b_mask = read_u32(raw, OFF_BBITMASK);
            const u32 a_mask = read_u32(raw, OFF_ABITMASK);
            if (r_mask == 0 || g_mask == 0 || b_mask == 0 ||
                (r_mask & 0xFFFF0000u) || (g_mask & 0xFFFF0000u) ||
                (b_mask & 0xFFFF0000u) || (a_mask & 0xFFFF0000u)) {
                return reject_file("DDS", name,
                                   "16bpp with unusable masks R=0x{:04X} "
                                   "G=0x{:04X} B=0x{:04X} A=0x{:04X}",
                                   r_mask, g_mask, b_mask, a_mask);
            }
            expand_16 = true;
            expand_16_masks[0] = r_mask;
            expand_16_masks[1] = g_mask;
            expand_16_masks[2] = b_mask;
            expand_16_masks[3] = a_mask;
            format = VK_FORMAT_R8G8B8A8_UNORM;
            bytes_per_block = 2; // bytes per pixel in the source
        } else if (bpp == 8) {
            format = VK_FORMAT_R8_UNORM;
            bytes_per_block = 1;
        } else {
            return reject_file("DDS", name, "unsupported uncompressed bpp={}",
                               bpp);
        }
    } else if ((pf_flags & DDPF_ALPHA) && read_u32(raw, OFF_RGBBITCNT) == 8) {
        // Only an alpha, as in the curve of the sky and a planet's glow. The colour is black, as
        // in Direct3D.
        expand_alpha = true;
        format = VK_FORMAT_R8G8B8A8_UNORM;
        bytes_per_block = 1; // bytes per pixel in the source
    } else {
        return reject_file("DDS", name,
                           "unsupported pixel format flags 0x{:08X}", pf_flags);
    }

    if (width == 0 || height == 0)
        return reject_file("DDS", name, "zero dimensions {}x{}", width, height);
    if (std::max(width, height) > max_dimension)
        return reject_file("DDS", name, "{}x{} is over this device's limit of {}",
                           width, height, max_dimension);

    // 0 means one level. Halving down to 1x1 ends the chain, so no texture has more levels than
    // its larger dimension has bits.
    const u32 mip_count =
        std::clamp<u32>(mip_raw, 1, std::bit_width(std::max(width, height)));

    // DDSCAPS2_CUBEMAP. The game's files have one level per face, FAF's have all of them, and
    // the levels of one face come before the next face.
    u32 caps2 = read_u32(raw, 112);
    if ((caps2 & 0x00000200u) != 0 && !expand_24 && !expand_16 && !expand_alpha) {
        DDSTexture cube;
        cube.format = format;
        cube.width = width;
        cube.height = height;
        cube.mip_count = mip_count;
        cube.is_cubemap = true;

        // A cube face is square: the format's cube textures have one edge length.
        if (width != height)
            return reject_file("DDS", name, "cubemap faces are {}x{}", width,
                               height);
        size_t offset = HEADER_SIZE;
        for (u32 face = 0; face < 6; face++) {
            for (u32 level = 0; level < mip_count; level++) {
                const u32 edge = std::max(1u, width >> level);
                const auto size = image_bytes(edge, edge, compressed, bytes_per_block,
                                              file_data.size() - offset);
                if (!size)
                    return reject_file("DDS", name,
                                       "{}x{} cubemap face {}, level {} does not fit in {} bytes",
                                       width, height, face, level, file_data.size());
                cube.faces.push_back({raw + offset, edge, edge, *size});
                offset += *size;
            }
        }

        spdlog::debug("DDS cubemap: {}x{} format=0x{:X} 6 faces, {} levels", width,
                      height, static_cast<u32>(format), mip_count);
        return cube;
    }

    DDSTexture tex;
    tex.format = format;
    tex.width = width;
    tex.height = height;

    // Which levels the file really holds, before anything is sized from them. A file cut short
    // keeps the levels it has.
    size_t offset = HEADER_SIZE;
    size_t expanded_bytes = 0;
    u32 mw = width;
    u32 mh = height;
    for (u32 i = 0; i < mip_count; i++) {
        const auto mip_size = image_bytes(mw, mh, compressed, bytes_per_block,
                                          file_data.size() - offset);
        if (!mip_size) {
            if (tex.mips.empty())
                return reject_file("DDS", name,
                                   "{}x{} image does not fit in {} bytes",
                                   width, height, file_data.size());
            spdlog::debug("DDS '{}': mip {} truncated (file={})", name, i,
                          file_data.size());
            break;
        }
        tex.mips.push_back({raw + offset, mw, mh, *mip_size});
        offset += *mip_size;
        expanded_bytes += *mip_size / bytes_per_block * 4;
        mw = std::max(1u, mw / 2);
        mh = std::max(1u, mh / 2);
    }
    tex.mip_count = static_cast<u32>(tex.mips.size());

    // 24-, 16- and 8-bit sources become RGBA. Sized once: the levels point into it.
    if (expand_24 || expand_16 || expand_alpha) tex.expanded.resize(expanded_bytes);
    size_t expanded_offset = 0;

    for (auto& level : tex.mips) {
        const char* src = level.data;
        const size_t npix = static_cast<size_t>(level.width) * level.height;
        if (expand_24) {
            // Three bytes become four.
            char* dst = reinterpret_cast<char*>(tex.expanded.data()) + expanded_offset;
            for (size_t p = 0; p < npix; p++) {
                dst[p * 4 + 0] = src[p * 3 + 0];
                dst[p * 4 + 1] = src[p * 3 + 1];
                dst[p * 4 + 2] = src[p * 3 + 2];
                dst[p * 4 + 3] = static_cast<char>(0xFF);
            }
            level.data = dst;
            level.size = npix * 4;
            expanded_offset += level.size;
        } else if (expand_16) {
            // By the masks, so that every order works. Without a mask for alpha the pixel is
            // opaque, as in Direct3D.
            char* dst = reinterpret_cast<char*>(tex.expanded.data()) + expanded_offset;
            // The highest value of a colour becomes exactly 255, whether it has 4 or 5 bits.
            u32 shift[4] = {0, 0, 0, 0};
            u32 maxv[4] = {0, 0, 0, 0};
            for (int c = 0; c < 4; c++) {
                const u32 m = expand_16_masks[c];
                if (!m) continue;
                u32 s = 0;
                while (((m >> s) & 1u) == 0) s++;
                shift[c] = s;
                maxv[c] = m >> s;
            }
            for (size_t p = 0; p < npix; p++) {
                u16 px;
                std::memcpy(&px, src + p * 2, 2);
                for (int c = 0; c < 4; c++) {
                    u8 v = 0xFF;
                    if (maxv[c]) {
                        const u32 raw_c =
                            (static_cast<u32>(px) & expand_16_masks[c]) >>
                            shift[c];
                        v = static_cast<u8>((raw_c * 255u + maxv[c] / 2) /
                                            maxv[c]);
                    }
                    dst[p * 4 + c] = static_cast<char>(v);
                }
            }
            level.data = dst;
            level.size = npix * 4;
            expanded_offset += level.size;
        } else if (expand_alpha) {
            // The rest of `expanded` is 0 from the start.
            char* dst = reinterpret_cast<char*>(tex.expanded.data()) + expanded_offset;
            for (size_t p = 0; p < npix; p++) dst[p * 4 + 3] = src[p];
            level.data = dst;
            level.size = npix * 4;
            expanded_offset += level.size;
        }
    }

    spdlog::debug("DDS: {}x{} format=0x{:X} mips={}", width, height,
                   static_cast<u32>(format), tex.mip_count);
    return tex;
}

} // namespace osc::renderer
