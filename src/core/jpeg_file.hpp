#pragma once

// JPEG for decode_picture: baseline and progressive, eight bits, grey or in
// colour, which is what a camera, a browser and a picture editor write.

#include "core/picture_file.hpp"

namespace osc {

bool is_jpeg(const std::vector<char>& file);
std::optional<std::pair<u32, u32>> jpeg_size(const std::vector<char>& file);
std::optional<Picture> decode_jpeg(const std::vector<char>& file,
                                   std::string_view name, u32 max_side);

} // namespace osc
