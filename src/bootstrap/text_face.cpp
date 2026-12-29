// A copy of its own, so that this need not link the game's interface.
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb/stb_truetype.h"

#include "bootstrap/text_face.hpp"

#include "core/utf8.hpp"

#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace osc::bootstrap {
namespace {

// One rasterized glyph, in coverage (0..255), plus where to put it.
struct Glyph {
    int w = 0, h = 0;
    int xoff = 0, yoff = 0;   // from the pen position / baseline
    int advance = 0;
    std::vector<unsigned char> coverage;
};

void blend_coverage(RasterImage& img, int x, int y, unsigned cov,
                    std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    if (cov == 0) return;
    if (x < 0 || y < 0 || x >= img.width || y >= img.height) return;
    const std::size_t i = (static_cast<std::size_t>(y) * img.width + x) * 4;
    if (cov >= 255) {
        img.rgba[i + 0] = r;
        img.rgba[i + 1] = g;
        img.rgba[i + 2] = b;
        return;
    }
    const unsigned inv = 255u - cov;
    img.rgba[i + 0] =
        static_cast<unsigned char>((r * cov + img.rgba[i + 0] * inv + 127u) / 255u);
    img.rgba[i + 1] =
        static_cast<unsigned char>((g * cov + img.rgba[i + 1] * inv + 127u) / 255u);
    img.rgba[i + 2] =
        static_cast<unsigned char>((b * cov + img.rgba[i + 2] * inv + 127u) / 255u);
}

/// Each character of `text`, which is UTF-8: a path has the user's name in it.
template <typename Use>
void for_each_character(std::string_view text, const Use& use) {
    for (std::size_t pos = 0; pos < text.size();)
        use(static_cast<int>(utf8::next(text, pos)));
}

}  // namespace

struct TextFace::Impl {
    const BitmapFont* bmp = nullptr;
    int bmp_scale = 1;

    bool outline = false;
    std::vector<unsigned char> bytes;   // owned: stb keeps pointers into it
    stbtt_fontinfo info{};
    float scale = 0.0f;
    int ascent = 0, descent = 0, line_gap = 0;
    // Drawn once and kept.
    mutable std::unordered_map<int, Glyph> glyphs;

    const Glyph* glyph(int cp) const {
        const auto it = glyphs.find(cp);
        if (it != glyphs.end()) return &it->second;

        Glyph g;
        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&info, cp, &adv, &lsb);
        g.advance = static_cast<int>(adv * scale + 0.5f);

        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        stbtt_GetCodepointBitmapBox(&info, cp, scale, scale, &x0, &y0, &x1, &y1);
        g.w = x1 - x0;
        g.h = y1 - y0;
        g.xoff = x0;
        g.yoff = y0;   // relative to the BASELINE, negative above it
        if (g.w > 0 && g.h > 0) {
            g.coverage.assign(static_cast<std::size_t>(g.w) * g.h, 0);
            stbtt_MakeCodepointBitmap(&info, g.coverage.data(), g.w, g.h, g.w,
                                      scale, scale, cp);
        }
        return &glyphs.emplace(cp, std::move(g)).first->second;
    }
};

TextFace TextFace::bitmap(const BitmapFont& font, int scale) {
    TextFace f;
    if (!font.ok) return f;
    f.impl_ = std::make_shared<Impl>();
    f.impl_->bmp = &font;
    f.impl_->bmp_scale = std::max(1, scale);
    return f;
}

TextFace TextFace::outline(const std::vector<unsigned char>& bytes,
                           int px_height) {
    TextFace f;
    if (bytes.size() < 4 || px_height <= 0) return f;

    auto impl = std::make_shared<Impl>();
    // A copy, because stb_truetype keeps pointers into it.
    impl->bytes = bytes;

    const int offset = stbtt_GetFontOffsetForIndex(impl->bytes.data(), 0);
    if (offset < 0) return f;
    if (!stbtt_InitFont(&impl->info, impl->bytes.data(), offset)) return f;

    impl->scale = stbtt_ScaleForPixelHeight(&impl->info,
                                            static_cast<float>(px_height));
    int a = 0, d = 0, g = 0;
    stbtt_GetFontVMetrics(&impl->info, &a, &d, &g);
    impl->ascent = static_cast<int>(a * impl->scale + 0.5f);
    impl->descent = static_cast<int>(-d * impl->scale + 0.5f);
    impl->line_gap = static_cast<int>(g * impl->scale + 0.5f);
    impl->outline = true;

    f.impl_ = std::move(impl);
    return f;
}

bool TextFace::ok() const { return impl_ != nullptr; }

bool TextFace::is_outline() const { return impl_ && impl_->outline; }

int TextFace::height() const {
    if (!impl_) return 0;
    if (!impl_->outline) return impl_->bmp->cell_h * impl_->bmp_scale;
    return impl_->ascent + impl_->descent;
}

int TextFace::line_height() const {
    if (!impl_) return 0;
    if (!impl_->outline) return impl_->bmp->line * impl_->bmp_scale;
    return impl_->ascent + impl_->descent + impl_->line_gap;
}

int TextFace::measure(std::string_view text) const {
    if (!impl_) return 0;
    // Letters differ in width.
    int w = 0;
    for_each_character(text, [&](int ch) {
        w += impl_->outline ? impl_->glyph(ch)->advance
                            : impl_->bmp->advance * impl_->bmp_scale;
    });
    return w;
}

void TextFace::draw(RasterImage& img, std::string_view text, int x, int y_top,
                    std::uint32_t rgba) const {
    if (!impl_) return;
    const auto r = static_cast<std::uint8_t>((rgba >> 24) & 0xFF);
    const auto g = static_cast<std::uint8_t>((rgba >> 16) & 0xFF);
    const auto b = static_cast<std::uint8_t>((rgba >> 8) & 0xFF);

    if (!impl_->outline) {
        const BitmapFont& font = *impl_->bmp;
        const int scale = impl_->bmp_scale;
        int pen = x;
        for_each_character(text, [&](int ch) {
            const auto it = font.glyphs.find(ch);
            if (it != font.glyphs.end()) {
                const auto& rows = it->second;
                for (int ry = 0; ry < static_cast<int>(rows.size()); ++ry) {
                    const std::uint8_t bits = rows[ry];
                    for (int rx = 0; rx < font.cell_w; ++rx) {
                        // The highest bit is the leftmost column.
                        if (((bits >> (font.cell_w - 1 - rx)) & 1u) == 0) continue;
                        for (int py = 0; py < scale; ++py) {
                            for (int px = 0; px < scale; ++px) {
                                blend_coverage(img, pen + rx * scale + px,
                                               y_top + ry * scale + py, 255,
                                               r, g, b);
                            }
                        }
                    }
                }
            }
            pen += font.advance * scale;
        });
        return;
    }

    // From the baseline.
    const int baseline = y_top + impl_->ascent;
    int pen = x;
    for_each_character(text, [&](int ch) {
        const Glyph* gl = impl_->glyph(ch);
        for (int gy = 0; gy < gl->h; ++gy) {
            for (int gx = 0; gx < gl->w; ++gx) {
                blend_coverage(img, pen + gl->xoff + gx,
                               baseline + gl->yoff + gy,
                               gl->coverage[static_cast<std::size_t>(gy) * gl->w + gx],
                               r, g, b);
            }
        }
        pen += gl->advance;
    });
}

}  // namespace osc::bootstrap
