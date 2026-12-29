#pragma once

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

#include "bootstrap/shell_raster.hpp"

// One font, of either kind. The bitmap font is always there and used when the outline font
// (Chakra Petch) is missing or broken. All sizes are pixels.

namespace osc::bootstrap {

class TextFace {
public:
    // Draws nothing and has no width.
    TextFace() = default;

    // By whole numbers only, or the pixels would become uneven.
    static TextFace bitmap(const BitmapFont& font, int scale);

    // `px_height` is the size of the em box. ok() is false if the bytes are no font.
    static TextFace outline(const std::vector<unsigned char>& bytes,
                            int px_height);

    bool ok() const;

    // For the log.
    bool is_outline() const;

    // The glyph box, used to centre one line vertically in a widget.
    int height() const;

    // Baseline to baseline, for wrapped text.
    int line_height() const;

    // In pixels. Letters differ in width.
    int measure(std::string_view text) const;

    // (x, y_top) is the upper left corner, `rgba` is 0xRRGGBBAA.
    void draw(RasterImage& img, std::string_view text, int x, int y_top,
              std::uint32_t rgba) const;

private:
    struct Impl;
    // So that it can be copied.
    std::shared_ptr<Impl> impl_;
};

}  // namespace osc::bootstrap
