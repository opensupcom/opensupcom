#pragma once

#include "core/types.hpp"

#include <vulkan/vulkan.h>

#include <optional>
#include <string_view>
#include <vector>

namespace osc::renderer {

/// One level of a picture. `data` points into the file's bytes.
struct DDSMipLevel {
    const char* data;   // not owned — points into the file_data vector
    u32 width;
    u32 height;
    size_t size;        // byte size of this mip level's data
};

/// What a DDS file says of itself, and where its levels are.
struct DDSTexture {
    VkFormat format = VK_FORMAT_UNDEFINED;
    u32 width = 0;
    u32 height = 0;
    u32 mip_count = 0;
    std::vector<DDSMipLevel> mips;
    /// For files whose colours had to be unpacked. The levels then point into this, also after
    /// a move.
    std::vector<u8> expanded;

    /// A cube map's six faces in the order +X, -X, +Y, -Y, +Z, -Z, each with its mip_count
    /// levels, the largest first.
    bool is_cubemap = false;
    std::vector<DDSMipLevel> faces;
};

/// The levels point into file_data, which has to live as long as the result. nullopt for a file
/// that is no DDS, cut short, of an unknown format or larger than `max_dimension`, with one
/// line in the log that names it. Pass the device's limit, because the driver ends the process
/// on a larger one.
std::optional<DDSTexture> parse_dds(const std::vector<char>& file_data,
                                    std::string_view name = "(memory)",
                                    u32 max_dimension = ~u32{0});

} // namespace osc::renderer
