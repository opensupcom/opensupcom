#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "bootstrap/bootstrap_resources.hpp"
#include "bootstrap/shell_model.hpp"

// Draws the setup screen into one picture, by the CPU, because without the game's files there
// are no fonts for the ordinary interface. No GPU is needed, so tests compare the pixels. Only
// done anew when something has changed.

namespace osc::bootstrap {

// A bitmap font of our own, .oscfont:
//   oscfont 1
//   cell <w> <h>            size of a letter in pixels
//   advance <n>             from letter to letter
//   line <n>                from line to line
//   glyph <cp> <h0..h6>     a hexadecimal byte for each row, the lowest <w> bits
struct BitmapFont {
    bool ok = false;
    std::string error;

    int cell_w = 0;
    int cell_h = 0;
    int advance = 0;
    int line = 0;

    // codepoint -> one bitmask per row, LSB = leftmost column.
    std::unordered_map<int, std::vector<std::uint8_t>> glyphs;

    bool has(int codepoint) const { return glyphs.count(codepoint) != 0; }

    // In pixels. A letter that is missing takes its room and is blank.
    int measure(std::string_view text) const;
};

BitmapFont parse_oscfont(const std::vector<unsigned char>& bytes);

// RGBA8, the first pixel at the top left.
struct RasterImage {
    int width = 0;
    int height = 0;
    std::vector<unsigned char> rgba;

    bool empty() const { return rgba.empty(); }

    // For tests, as 0xRRGGBBAA.
    std::uint32_t at(int x, int y) const;
};

// The border of a box in nine pictures, by the names that the game uses for its own
// (`<family>_brd_ul` and so on). The pictures are ours.
struct NineSlice {
    const BootstrapAsset* ul = nullptr;
    const BootstrapAsset* ur = nullptr;
    const BootstrapAsset* ll = nullptr;
    const BootstrapAsset* lr = nullptr;
    const BootstrapAsset* top = nullptr;     // horz_um, tiles horizontally
    const BootstrapAsset* bottom = nullptr;  // lm,      tiles horizontally
    const BootstrapAsset* left = nullptr;    // vert_l,  tiles vertically
    const BootstrapAsset* right = nullptr;   // vert_r,  tiles vertically
    const BootstrapAsset* middle = nullptr;  // m,       tiles both ways

    // With a part missing it counts as not there.
    bool complete() const;
};

// Not complete when the bundle has no such pictures.
NineSlice nine_slice(const BootstrapResources& resources,
                     std::string_view family);

// Where the screen is within a window of that size: in the middle and in its own shape. For
// drawing, which works with pixels, and for the mouse, which works with points.
struct ShellViewport {
    int x = 0, y = 0, w = 0, h = 0;

    bool valid() const { return w > 0 && h > 0; }
};

ShellViewport shell_viewport(int px_w, int px_h, int layout_w, int layout_h);

// In units of the layout. For the text and the caret.
inline constexpr float kTextPadUnits = 10.0f;

// Before which character of `value` a click lands. From the left edge of the field, in units of
// the layout.
int field_caret_index(const BootstrapResources& resources,
                      std::string_view value, float width_units,
                      float x_units);

// Draws one frame at that size in pixels. The same input gives the same picture.
RasterImage rasterize_shell(const ShellFrame& frame,
                            const BootstrapResources& resources,
                            int px_w, int px_h);

}  // namespace osc::bootstrap
