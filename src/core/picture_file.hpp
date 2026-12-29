#pragma once

// PNG, TGA, JPEG and BMP files as RGBA pixels, for the scripts, maps and mods that name some.
// The original reads them too.
// A file may come from a mod, so every length is held against the bytes that are there, and a
// picture larger than its bytes can unpack to is refused.

#include "core/types.hpp"

#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace osc {

struct Picture {
    u32 width = 0, height = 0;
    std::vector<u8> rgba; ///< four bytes a pixel, from the top left
};

enum class PictureKind { Unknown, Dds, Png, Tga, Jpeg, Bmp };

/// What the bytes say. A TGA has no mark of its own: it is what has a header
/// that makes sense and is nothing else.
PictureKind picture_kind(const std::vector<char>& file);

/// Width and height from the header alone; nothing for a file that is no
/// picture.
std::optional<std::pair<u32, u32>> picture_size(const std::vector<char>& file);

/// The longest side that is decoded: the largest texture of the shader model 3
/// cards that the games were made for. Such a picture is 64 MB, and none that the
/// interface of either game shows is larger than 2048.
inline constexpr u32 MAX_PICTURE_SIDE = 4096;

/// Decode any of them but a DDS. When it is refused the log has one line with `name`
/// and why. `max_side` is the device's own limit, if that is the smaller one.
std::optional<Picture> decode_picture(const std::vector<char>& file,
                                      std::string_view name,
                                      u32 max_side = MAX_PICTURE_SIDE);

} // namespace osc
