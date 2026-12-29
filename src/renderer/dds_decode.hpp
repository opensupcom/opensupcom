#pragma once

#include "core/types.hpp"

#include <vector>

namespace osc::renderer {

/// A block of BC3 (DXT5) as 16 RGBA pixels, 64 bytes.
void decode_bc3_block(const u8* block, u8* out_rgba);

/// A whole level of a BC3 picture as RGBA, width * height * 4 bytes.
std::vector<u8> decode_bc3_to_rgba(const u8* block_data, u32 width, u32 height);

} // namespace osc::renderer
