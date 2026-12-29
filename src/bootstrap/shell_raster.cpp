#include "bootstrap/shell_raster.hpp"

#include "bootstrap/text_face.hpp"
#include "core/utf8.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace osc::bootstrap {
namespace {

struct Rgba {
    std::uint8_t r = 0, g = 0, b = 0, a = 255;
};

// What is drawn when the bundle names no colors.
constexpr std::uint32_t kDefSurround       = 0x000000FFu;
constexpr std::uint32_t kDefBackground     = 0x0E1116FFu;
constexpr std::uint32_t kDefPanel          = 0x171C24FFu;
constexpr std::uint32_t kDefPanelEdge      = 0x272F3BFFu;
constexpr std::uint32_t kDefField          = 0x0A0D12FFu;
constexpr std::uint32_t kDefButton         = 0x222A36FFu;
constexpr std::uint32_t kDefButtonDisabled = 0x181C22FFu;
constexpr std::uint32_t kDefFocus          = 0x4E9AD6FFu;
constexpr std::uint32_t kDefText           = 0xD6DDE6FFu;
constexpr std::uint32_t kDefTextDim        = 0x86909EFFu;
constexpr std::uint32_t kDefHeading        = 0xECF1F7FFu;
constexpr std::uint32_t kDefError          = 0xE06C60FFu;
constexpr std::uint32_t kDefWarning        = 0xD8A64BFFu;
constexpr std::uint32_t kDefOk             = 0x6EC07EFFu;

Rgba unpack(std::uint32_t rgba) {
    return Rgba{static_cast<std::uint8_t>((rgba >> 24) & 0xFF),
                static_cast<std::uint8_t>((rgba >> 16) & 0xFF),
                static_cast<std::uint8_t>((rgba >> 8) & 0xFF),
                static_cast<std::uint8_t>(rgba & 0xFF)};
}

// Every colour the rasterizer draws with, resolved once per frame.
struct Palette {
    Rgba surround, background, panel, panel_edge, field, button, button_disabled;
    Rgba focus, text, text_dim, heading, error, warning, ok;
};

Palette palette_from(const BootstrapResources& r) {
    const auto pick = [&r](const char* role, std::uint32_t def) {
        return unpack(r.colour(role, def));
    };
    Palette p;
    p.surround        = pick("surround",        kDefSurround);
    p.background      = pick("background",      kDefBackground);
    p.panel           = pick("panel",           kDefPanel);
    p.panel_edge      = pick("panelEdge",       kDefPanelEdge);
    p.field           = pick("field",           kDefField);
    p.button          = pick("button",          kDefButton);
    p.button_disabled = pick("buttonDisabled",  kDefButtonDisabled);
    p.focus           = pick("focus",           kDefFocus);
    p.text            = pick("text",            kDefText);
    p.text_dim        = pick("textDim",         kDefTextDim);
    p.heading         = pick("heading",         kDefHeading);
    p.error           = pick("error",           kDefError);
    p.warning         = pick("warning",         kDefWarning);
    p.ok              = pick("ok",              kDefOk);
    return p;
}

void put(RasterImage& img, int x, int y, const Rgba& c) {
    if (x < 0 || y < 0 || x >= img.width || y >= img.height) return;
    const std::size_t i = (static_cast<std::size_t>(y) * img.width + x) * 4;
    img.rgba[i + 0] = c.r;
    img.rgba[i + 1] = c.g;
    img.rgba[i + 2] = c.b;
    img.rgba[i + 3] = c.a;
}

void fill_rect(RasterImage& img, int x, int y, int w, int h, const Rgba& c) {
    const int x1 = std::min(x + w, img.width);
    const int y1 = std::min(y + h, img.height);
    for (int yy = std::max(0, y); yy < y1; ++yy) {
        for (int xx = std::max(0, x); xx < x1; ++xx) put(img, xx, yy, c);
    }
}

void stroke_rect(RasterImage& img, int x, int y, int w, int h, int t,
                 const Rgba& c) {
    if (w <= 0 || h <= 0 || t <= 0) return;
    fill_rect(img, x, y, w, t, c);
    fill_rect(img, x, y + h - t, w, t, c);
    fill_rect(img, x, y, t, h, c);
    fill_rect(img, x + w - t, y, t, h, c);
}

// TextFace has both fonts behind it. All sizes here are pixels.

// The ground is opaque, so the result is.
void blend_px(RasterImage& dst, int x, int y, const unsigned char* src) {
    if (x < 0 || y < 0 || x >= dst.width || y >= dst.height) return;
    const unsigned a = src[3];
    if (a == 0) return;
    const std::size_t i = (static_cast<std::size_t>(y) * dst.width + x) * 4;
    if (a == 255) {
        dst.rgba[i + 0] = src[0];
        dst.rgba[i + 1] = src[1];
        dst.rgba[i + 2] = src[2];
        return;
    }
    for (int c = 0; c < 3; ++c) {
        const unsigned s = src[c], d = dst.rgba[i + c];
        dst.rgba[i + c] =
            static_cast<unsigned char>((s * a + d * (255u - a) + 127u) / 255u);
    }
}

// Draw `src` once at (dx, dy), clipped to `dst`.
void blit(RasterImage& dst, int dx, int dy, const BootstrapAsset& src) {
    for (int y = 0; y < src.height; ++y) {
        for (int x = 0; x < src.width; ++x) {
            const std::size_t si =
                (static_cast<std::size_t>(y) * src.width + x) * 4;
            blend_px(dst, dx + x, dy + y, &src.rgba[si]);
        }
    }
}

// Repeated and not stretched, so that thin lines stay thin.
void blit_tiled(RasterImage& dst, int dx, int dy, int w, int h,
                const BootstrapAsset& src) {
    if (w <= 0 || h <= 0 || src.width <= 0 || src.height <= 0) return;
    for (int oy = 0; oy < h; oy += src.height) {
        for (int ox = 0; ox < w; ox += src.width) {
            for (int y = 0; y < src.height && oy + y < h; ++y) {
                for (int x = 0; x < src.width && ox + x < w; ++x) {
                    const std::size_t si =
                        (static_cast<std::size_t>(y) * src.width + x) * 4;
                    blend_px(dst, dx + ox + x, dy + oy + y, &src.rgba[si]);
                }
            }
        }
    }
}

// The corners as they are, the edges repeated along their side, the middle both ways.
void draw_nine_slice(RasterImage& dst, const NineSlice& s, int x, int y,
                     int w, int h) {
    if (!s.complete() || w <= 0 || h <= 0) return;

    const int lw = s.ul->width, rw = s.ur->width;
    const int th = s.ul->height, bh = s.ll->height;

    // A box smaller than its corners still gets those.
    const int mid_w = std::max(0, w - lw - rw);
    const int mid_h = std::max(0, h - th - bh);

    if (mid_w > 0) {
        blit_tiled(dst, x + lw, y, mid_w, th, *s.top);
        blit_tiled(dst, x + lw, y + h - bh, mid_w, bh, *s.bottom);
    }
    if (mid_h > 0) {
        blit_tiled(dst, x, y + th, lw, mid_h, *s.left);
        blit_tiled(dst, x + w - rw, y + th, rw, mid_h, *s.right);
    }
    if (mid_w > 0 && mid_h > 0) {
        blit_tiled(dst, x + lw, y + th, mid_w, mid_h, *s.middle);
    }

    blit(dst, x, y, *s.ul);
    blit(dst, x + w - rw, y, *s.ur);
    blit(dst, x, y + h - bh, *s.ll);
    blit(dst, x + w - rw, y + h - bh, *s.lr);
}

// A sub-rectangle of a source asset, in source pixels.
struct SrcRect {
    int x = 0, y = 0, w = 0, h = 0;
};

// Without the empty margin that a picture may have around it.
SrcRect content_bounds(const BootstrapAsset& a) {
    int x0 = a.width, y0 = a.height, x1 = -1, y1 = -1;
    for (int y = 0; y < a.height; ++y) {
        const unsigned char* row =
            a.rgba.data() + static_cast<std::size_t>(y) * a.width * 4;
        for (int x = 0; x < a.width; ++x) {
            if (row[x * 4 + 3] == 0) continue;
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
        }
    }
    // All of an empty picture.
    if (x1 < x0 || y1 < y0) return SrcRect{0, 0, a.width, a.height};
    return SrcRect{x0, y0, x1 - x0 + 1, y1 - y0 + 1};
}

// Every pixel is the mean of the part of the source that it covers, so one way does for larger
// and smaller. With the colors times alpha, or the edges would get dark. The flips make four
// corners out of one.
void resample_into(RasterImage& dst, int dx, int dy, int dw, int dh,
                   const BootstrapAsset& src, const SrcRect& s,
                   bool flip_x = false, bool flip_y = false) {
    if (dw <= 0 || dh <= 0 || s.w <= 0 || s.h <= 0) return;

    const float x_step = static_cast<float>(s.w) / static_cast<float>(dw);
    const float y_step = static_cast<float>(s.h) / static_cast<float>(dh);

    for (int j = 0; j < dh; ++j) {
        float fy0 = static_cast<float>(s.y) + j * y_step;
        float fy1 = fy0 + y_step;
        if (y_step < 1.0f) {
            const float c = (fy0 + fy1) * 0.5f;
            fy0 = c - 0.5f;
            fy1 = c + 0.5f;
        }
        const int iy0 = static_cast<int>(std::floor(fy0));
        const int iy1 = static_cast<int>(std::ceil(fy1));

        for (int i = 0; i < dw; ++i) {
            float fx0 = static_cast<float>(s.x) + i * x_step;
            float fx1 = fx0 + x_step;
            if (x_step < 1.0f) {
                const float c = (fx0 + fx1) * 0.5f;
                fx0 = c - 0.5f;
                fx1 = c + 0.5f;
            }
            const int ix0 = static_cast<int>(std::floor(fx0));
            const int ix1 = static_cast<int>(std::ceil(fx1));

            float acc[3] = {0.0f, 0.0f, 0.0f};
            float acc_a = 0.0f, wsum = 0.0f;
            for (int sy = iy0; sy < iy1; ++sy) {
                const float wy = std::min(static_cast<float>(sy + 1), fy1) -
                                 std::max(static_cast<float>(sy), fy0);
                if (wy <= 0.0f) continue;
                // The outermost pixels count again beyond the edge.
                const int cy = std::clamp(sy, 0, src.height - 1);
                for (int sx = ix0; sx < ix1; ++sx) {
                    const float wx = std::min(static_cast<float>(sx + 1), fx1) -
                                     std::max(static_cast<float>(sx), fx0);
                    if (wx <= 0.0f) continue;
                    const int cx = std::clamp(sx, 0, src.width - 1);
                    const std::size_t si =
                        (static_cast<std::size_t>(cy) * src.width + cx) * 4;
                    const float weight = wx * wy;
                    const float a = src.rgba[si + 3] * (1.0f / 255.0f);
                    acc[0] += src.rgba[si + 0] * a * weight;
                    acc[1] += src.rgba[si + 1] * a * weight;
                    acc[2] += src.rgba[si + 2] * a * weight;
                    acc_a += a * weight;
                    wsum += weight;
                }
            }
            if (wsum <= 0.0f) continue;

            unsigned char px[4];
            px[3] = static_cast<unsigned char>(
                std::clamp(acc_a / wsum * 255.0f + 0.5f, 0.0f, 255.0f));
            for (int c = 0; c < 3; ++c) {
                const float v = acc_a > 0.0f ? acc[c] / acc_a : 0.0f;
                px[c] = static_cast<unsigned char>(
                    std::clamp(v + 0.5f, 0.0f, 255.0f));
            }
            blend_px(dst, dx + (flip_x ? dw - 1 - i : i),
                     dy + (flip_y ? dh - 1 - j : j), px);
        }
    }
}

// Top: at the upper edge of the box, so that it is level with the first field.
enum class FitAnchor { Centre, Top };

// Without stretching.
void draw_image_fit(RasterImage& dst, const BootstrapAsset& a, int x, int y,
                    int w, int h, FitAnchor anchor = FitAnchor::Centre,
                    bool flip_x = false, bool flip_y = false) {
    if (!a.decoded() || w <= 0 || h <= 0) return;
    const SrcRect s = content_bounds(a);
    const float k = std::min(static_cast<float>(w) / static_cast<float>(s.w),
                             static_cast<float>(h) / static_cast<float>(s.h));
    const int dw = std::max(1, static_cast<int>(s.w * k + 0.5f));
    const int dh = std::max(1, static_cast<int>(s.h * k + 0.5f));
    const int dy = anchor == FitAnchor::Top ? y : y + (h - dh) / 2;
    resample_into(dst, x + (w - dw) / 2, dy, dw, dh, a, s, flip_x, flip_y);
}

// At the height of the picture, whatever that of the box is.
void draw_rule(RasterImage& dst, const BootstrapAsset& a, int x, int y, int w,
               int h) {
    if (!a.decoded() || w <= 0 || h <= 0) return;
    const int rule_h = std::min(h, a.height);
    blit_tiled(dst, x, y + (h - rule_h) / 2, w, rule_h, a);
}

// The one the layout names, else that of its kind. Also for a name that nobody knows.
Rgba text_colour(const BootstrapResources& r, const ShellWidget& w,
                 const Rgba& fallback) {
    if (w.colour_role.empty()) return fallback;
    const std::uint32_t packed =
        (static_cast<std::uint32_t>(fallback.r) << 24) |
        (static_cast<std::uint32_t>(fallback.g) << 16) |
        (static_cast<std::uint32_t>(fallback.b) << 8) |
        static_cast<std::uint32_t>(fallback.a);
    return unpack(r.colour(w.colour_role, packed));
}

Rgba severity_colour(const Palette& p, config::Severity s) {
    switch (s) {
        case config::Severity::Error:   return p.error;
        case config::Severity::Warning: return p.warning;
        case config::Severity::Info:    break;
    }
    return p.ok;
}

// Front keeps the end, which tells one path from another. Back keeps the beginning, as for
// words.
enum class Elide { Back, Front };

// With "..." where something is missing.
std::string fit(const TextFace& face, std::string_view text, int box_w,
                Elide elide) {
    if (!face.ok() || face.measure(text) <= box_w) return std::string(text);

    // By measuring, because letters differ in width.
    const std::string ell = "...";
    const int ell_w = face.measure(ell);
    if (ell_w > box_w) return {};

    if (elide == Elide::Front) {
        // The end of a path stays.
        std::size_t from = text.size();
        while (from > 0) {
            std::size_t next = from;
            do --next;
            while (next > 0 && utf8::is_continuation(text[next]));
            if (ell_w + face.measure(text.substr(next)) > box_w) break;
            from = next;
        }
        return ell + std::string(text.substr(from));
    }
    std::size_t take = 0;
    while (take < text.size()) {
        const std::size_t next = utf8::after(text, take);
        if (ell_w + face.measure(text.substr(0, next)) > box_w) break;
        take = next;
    }
    return std::string(text.substr(0, take)) + ell;
}

// At most `max_lines` lines; only the last can be cut short.
std::vector<std::string> wrap_text(const TextFace& face, std::string_view text,
                                   int box_w, int max_lines) {
    std::vector<std::string> lines;
    if (!face.ok() || max_lines <= 0 || text.empty()) {
        if (!text.empty()) lines.emplace_back(text);
        return lines;
    }

    std::size_t at = 0;
    while (at < text.size() && static_cast<int>(lines.size()) < max_lines) {
        // No line begins with the blank it was broken at.
        while (at < text.size() && text[at] == ' ') ++at;
        if (at >= text.size()) break;

        // By measuring.
        std::size_t take = 0;
        while (at + take < text.size()) {
            const std::size_t next = utf8::after(text, at + take) - at;
            if (take > 0 && face.measure(text.substr(at, next)) > box_w) break;
            take = next;
        }

        if (at + take < text.size()) {
            // At a blank, or within the word if that is too long.
            const std::size_t sp = text.find_last_of(' ', at + take);
            if (sp != std::string_view::npos && sp > at) take = sp - at;
        }
        lines.emplace_back(text.substr(at, take));
        at += take;
    }

    // What is left must show.
    while (at < text.size() && text[at] == ' ') ++at;
    if (at < text.size() && !lines.empty()) {
        lines.back() = fit(face, lines.back() + " ...", box_w, Elide::Back);
    }
    return lines;
}

// As many lines as the box has room for, in the middle of its height.
// Below: the usual sizes, in units of the layout.
struct RoleSize { const char* role; int units; };
constexpr RoleSize kHeadingRole{"heading", 30};
constexpr RoleSize kBodyRole{"body", 21};
constexpr RoleSize kHelpRole{"help", 18};
constexpr RoleSize kControlRole{"control", 21};

// `bitmap_storage` is the caller's, because TextFace keeps a pointer to it.
TextFace make_face(const BootstrapResources& r, int px,
                   BitmapFont& bitmap_storage) {
    TextFace f;
    if (const BootstrapAsset* outline = r.asset("font", "body")) {
        f = TextFace::outline(outline->bytes, px);
    }
    if (!f.ok()) {
        if (const BootstrapAsset* bmp = r.asset("font", "bodyBitmap")) {
            bitmap_storage = parse_oscfont(bmp->bytes);
            if (bitmap_storage.ok) {
                // As high as it looks: an outline font's size includes what is above and below
                // the letters.
                constexpr float kBitmapShareOfEm = 0.667f;
                const int glyph_px =
                    std::max(1, static_cast<int>(px * kBitmapShareOfEm + 0.5f));
                const int scale = std::max(
                    1, (glyph_px + bitmap_storage.cell_h / 2) /
                           bitmap_storage.cell_h);
                f = TextFace::bitmap(bitmap_storage, scale);
            }
        }
    }
    return f;
}

// Horizontal alignment within a widget's box.
enum class Align { Left, Centre, Right };

// Top is for help, which hangs below its field.
enum class VAlign { Middle, Top };

// As usual for a name that nobody knows.
Elide elide_from(std::string_view name, Elide fallback) {
    if (name == "front") return Elide::Front;
    if (name == "back") return Elide::Back;
    return fallback;
}

Align align_from(std::string_view name) {
    // Left for a name that nobody knows.
    if (name == "centre" || name == "center") return Align::Centre;
    if (name == "right") return Align::Right;
    return Align::Left;
}

int align_offset(Align a, int box_w, int text_w) {
    if (a == Align::Centre) return std::max(0, (box_w - text_w) / 2);
    if (a == Align::Right) return std::max(0, box_w - text_w);
    return 0;
}

void draw_wrapped(RasterImage& img, const TextFace& face,
                  std::string_view text, int x, int y, int w, int h,
                  const Rgba& c, Align align = Align::Left,
                  VAlign valign = VAlign::Middle) {
    if (!face.ok() || text.empty()) return;
    const int line_h = std::max(1, face.line_height());
    const int max_lines = std::max(1, h / line_h);
    const auto lines = wrap_text(face, text, w, max_lines);
    if (lines.empty()) return;

    const std::uint32_t packed = (static_cast<std::uint32_t>(c.r) << 24) |
                                 (static_cast<std::uint32_t>(c.g) << 16) |
                                 (static_cast<std::uint32_t>(c.b) << 8) |
                                 static_cast<std::uint32_t>(c.a);

    const int block_h = static_cast<int>(lines.size()) * line_h;
    int pen_y = valign == VAlign::Top ? y
                                      : y + std::max(0, (h - block_h) / 2);
    for (const auto& line : lines) {
        // Each line by itself.
        const int dx = align_offset(align, w, face.measure(line));
        face.draw(img, line, x + dx, pen_y, packed);
        pen_y += line_h;
    }
}

// What a field shows. A long path is shown without its beginning, so the caret and a click both
// go by this.
struct ShownField {
    std::string text;       // what is drawn
    std::size_t offset = 0; // leading characters of the value that are hidden
    bool elided = false;

    // Index in `text` -> index in the value.
    std::size_t to_value(std::size_t shown_idx) const {
        if (!elided) return shown_idx;
        // On the "...": the beginning of what is shown.
        return offset + (shown_idx <= 3 ? 0 : shown_idx - 3);
    }

    // Index in the value -> index in `text`, clamped to what is on screen.
    std::size_t from_value(std::size_t value_idx) const {
        if (!elided) return std::min(value_idx, text.size());
        if (value_idx <= offset) return 3;
        return std::min<std::size_t>(3 + (value_idx - offset), text.size());
    }
};

ShownField shown_field(const TextFace& face, std::string_view value,
                       int avail) {
    ShownField out;
    out.text = fit(face, value, std::max(0, avail), Elide::Front);
    out.elided = out.text.size() >= 3 &&
                 out.text.compare(0, 3, "...") == 0 &&
                 out.text.size() - 3 < value.size();
    if (out.elided) out.offset = value.size() - (out.text.size() - 3);
    return out;
}

// One line.
void draw_line(RasterImage& img, const TextFace& face, std::string_view text,
               int x, int y_top, int box_w, const Rgba& c,
               Align align = Align::Left, Elide elide = Elide::Back) {
    if (!face.ok() || text.empty()) return;
    const std::string shown = fit(face, text, box_w, elide);
    const std::uint32_t packed = (static_cast<std::uint32_t>(c.r) << 24) |
                                 (static_cast<std::uint32_t>(c.g) << 16) |
                                 (static_cast<std::uint32_t>(c.b) << 8) |
                                 static_cast<std::uint32_t>(c.a);
    face.draw(img, shown, x + align_offset(align, box_w, face.measure(shown)),
              y_top, packed);
}

}  // namespace

bool NineSlice::complete() const {
    const BootstrapAsset* parts[] = {ul, ur, ll, lr, top,
                                     bottom, left, right, middle};
    for (const BootstrapAsset* a : parts) {
        if (a == nullptr || !a->decoded()) return false;
    }
    return true;
}

int field_caret_index(const BootstrapResources& resources,
                      std::string_view value, float width_units,
                      float x_units) {
    // One pixel for each unit, so all widths here are the layout's.
    BitmapFont storage;
    const TextFace face =
        make_face(resources, resources.text_size(kControlRole.role,
                                                 kControlRole.units),
                  storage);
    if (!face.ok()) return static_cast<int>(value.size());

    const int avail =
        static_cast<int>(width_units - kTextPadUnits * 2.0f + 0.5f);
    const ShownField shown = shown_field(face, value, avail);

    // Between two letters, whichever gap is nearer.
    const float rel = x_units - kTextPadUnits;
    std::size_t idx = 0;
    while (idx < shown.text.size()) {
        const std::size_t next = utf8::after(shown.text, idx);
        const float before =
            static_cast<float>(face.measure(std::string_view(shown.text).substr(0, idx)));
        const float after =
            static_cast<float>(face.measure(std::string_view(shown.text).substr(0, next)));
        if (rel < (before + after) * 0.5f) break;
        idx = next;
    }
    return static_cast<int>(std::min(shown.to_value(idx), value.size()));
}

ShellViewport shell_viewport(int px_w, int px_h, int layout_w, int layout_h) {
    ShellViewport v;
    if (px_w <= 0 || px_h <= 0 || layout_w <= 0 || layout_h <= 0) return v;

    // How much of the shorter side the screen takes.
    constexpr float kDialogFraction = 0.70f;

    const float k = std::min(static_cast<float>(px_w) / layout_w,
                             static_cast<float>(px_h) / layout_h) *
                    kDialogFraction;
    v.w = std::max(1, static_cast<int>(layout_w * k + 0.5f));
    v.h = std::max(1, static_cast<int>(layout_h * k + 0.5f));
    v.x = (px_w - v.w) / 2;
    v.y = (px_h - v.h) / 2;
    return v;
}

NineSlice nine_slice(const BootstrapResources& resources,
                     std::string_view family) {
    const auto part = [&](const char* suffix) -> const BootstrapAsset* {
        return resources.asset("image", std::string(family) + suffix);
    };
    NineSlice s;
    s.ul     = part("_ul");
    s.ur     = part("_ur");
    s.ll     = part("_ll");
    s.lr     = part("_lr");
    s.top    = part("_horz_um");
    s.bottom = part("_lm");
    s.left   = part("_vert_l");
    s.right  = part("_vert_r");
    s.middle = part("_m");
    return s;
}

int BitmapFont::measure(std::string_view text) const {
    return static_cast<int>(text.size()) * advance;
}

std::uint32_t RasterImage::at(int x, int y) const {
    if (x < 0 || y < 0 || x >= width || y >= height) return 0;
    const std::size_t i = (static_cast<std::size_t>(y) * width + x) * 4;
    return (static_cast<std::uint32_t>(rgba[i + 0]) << 24) |
           (static_cast<std::uint32_t>(rgba[i + 1]) << 16) |
           (static_cast<std::uint32_t>(rgba[i + 2]) << 8) |
           static_cast<std::uint32_t>(rgba[i + 3]);
}

BitmapFont parse_oscfont(const std::vector<unsigned char>& bytes) {
    BitmapFont font;
    if (bytes.empty()) {
        font.error = "font asset is empty";
        return font;
    }

    std::istringstream in(std::string(bytes.begin(), bytes.end()));
    std::string line;

    if (!std::getline(in, line) || line.rfind("oscfont", 0) != 0) {
        font.error = "not an oscfont file (missing magic)";
        return font;
    }

    while (std::getline(in, line)) {
        // Strip trailing comments: the file documents its own glyphs inline.
        const auto hash = line.find('#');
        if (hash != std::string::npos) line = line.substr(0, hash);
        std::istringstream ls(line);
        std::string key;
        if (!(ls >> key)) continue;

        if (key == "cell") {
            ls >> font.cell_w >> font.cell_h;
        } else if (key == "advance") {
            ls >> font.advance;
        } else if (key == "line") {
            ls >> font.line;
        } else if (key == "glyph") {
            int cp = 0;
            if (!(ls >> cp)) continue;
            std::vector<std::uint8_t> rows;
            std::string hex;
            while (ls >> hex) {
                rows.push_back(static_cast<std::uint8_t>(
                    std::strtoul(hex.c_str(), nullptr, 16)));
            }
            if (!rows.empty()) font.glyphs[cp] = std::move(rows);
        }
    }

    if (font.cell_w <= 0 || font.cell_h <= 0) {
        font.error = "font declares no cell size";
        return font;
    }
    if (font.glyphs.empty()) {
        font.error = "font declares no glyphs";
        return font;
    }
    if (font.advance <= 0) font.advance = font.cell_w + 1;
    if (font.line <= 0) font.line = font.cell_h + 2;

    font.ok = true;
    return font;
}

RasterImage rasterize_shell(const ShellFrame& frame,
                            const BootstrapResources& resources, int px_w,
                            int px_h) {
    RasterImage img;
    if (px_w <= 0 || px_h <= 0) return img;

    img.width = px_w;
    img.height = px_h;
    img.rgba.assign(static_cast<std::size_t>(px_w) * px_h * 4, 0);
    const Palette pal = palette_from(resources);

    // Once a frame. What the bundle does not have is drawn plainly.
    const NineSlice ns_panel       = nine_slice(resources, "panel_brd");
    const NineSlice ns_field       = nine_slice(resources, "field_brd");
    const NineSlice ns_field_focus = nine_slice(resources, "field_focus_brd");
    const NineSlice ns_btn         = nine_slice(resources, "button_up_brd");
    const NineSlice ns_btn_focus   = nine_slice(resources, "button_over_brd");
    const NineSlice ns_btn_dis     = nine_slice(resources, "button_dis_brd");
    const BootstrapAsset* accent = resources.asset("image",
                                                   "panel_corner_accent");

    // The ground first and the screen upon it.
    const ShellViewport vp =
        shell_viewport(px_w, px_h, frame.width, frame.height);
    fill_rect(img, 0, 0, px_w, px_h, pal.surround);
    fill_rect(img, vp.x, vp.y, vp.w, vp.h, pal.background);

    // sx and sy are the same, because the shape is kept.
    const float sx = frame.width > 0 ? static_cast<float>(vp.w) / frame.width : 1.0f;
    const float sy = frame.height > 0 ? static_cast<float>(vp.h) / frame.height : 1.0f;
    const auto to_px = [](float v, float s) { return static_cast<int>(v * s + 0.5f); };
    const float s_min = std::min(sx, sy);

    // The fonts, one for each size. In units of the layout: `text <role> <units>` in the
    // manifest, and these where that names nothing.
    const BootstrapAsset* outline_asset = resources.asset("font", "body");
    const BootstrapAsset* bitmap_asset = resources.asset("font", "bodyBitmap");
    const BitmapFont bitmap =
        bitmap_asset ? parse_oscfont(bitmap_asset->bytes) : BitmapFont{};

    // Made once for each size.
    std::map<int, TextFace> faces;
    const auto face_at = [&](const RoleSize& r) -> const TextFace& {
        const int units = resources.text_size(r.role, r.units);
        const int px = std::max(1, to_px(static_cast<float>(units), s_min));
        auto it = faces.find(px);
        if (it != faces.end()) return it->second;

        TextFace f;
        if (outline_asset != nullptr) {
            f = TextFace::outline(outline_asset->bytes, px);
        }
        // The bitmap font if the other one is missing or broken. About two thirds of the size,
        // so that it looks as large.
        if (!f.ok() && bitmap.ok) {
            constexpr float kBitmapShareOfEm = 0.667f;
            const int glyph_px = std::max(1, static_cast<int>(px * kBitmapShareOfEm + 0.5f));
            const int scale = std::max(1, (glyph_px + bitmap.cell_h / 2) / bitmap.cell_h);
            f = TextFace::bitmap(bitmap, scale);
        }
        return faces.emplace(px, std::move(f)).first->second;
    };

    // By the layout, not by the text.
    const int border = std::max(1, to_px(2.0f, s_min));

    for (const ShellWidget& w : frame.widgets) {
        const int x = vp.x + to_px(w.rect.x, sx);
        const int y = vp.y + to_px(w.rect.y, sy);
        const int ww = to_px(w.rect.w, sx);
        const int wh = to_px(w.rect.h, sy);
        const Align align = align_from(w.align);

        // The layout may name another one.
        const RoleSize& role =
            w.kind == WidgetKind::Heading ? kHeadingRole
          : w.kind == WidgetKind::Help    ? kHelpRole
          : w.kind == WidgetKind::Label   ? kBodyRole
          : w.kind == WidgetKind::Status  ? kBodyRole
                                          : kControlRole;
        const RoleSize named{w.text_role.empty() ? role.role : w.text_role.c_str(),
                             role.units};
        const TextFace& face = face_at(named);
        const int line_box = face.ok() ? face.height() : 0;

        // Vertically centre one line of text in the widget box.
        const int text_y = y + std::max(0, (wh - line_box) / 2);
        const int pad = std::max(2, to_px(kTextPadUnits, s_min));

        // As large as the text beside it.
        const int icon = std::max(8, std::min(line_box, wh - 4));
        const int icon_y = y + std::max(0, (wh - icon) / 2);

        switch (w.kind) {
            case WidgetKind::Panel:
                if (ns_panel.complete()) {
                    draw_nine_slice(img, ns_panel, x, y, ww, wh);
                } else {
                    fill_rect(img, x, y, ww, wh, pal.panel);
                    stroke_rect(img, x, y, ww, wh, border, pal.panel_edge);
                }
                // One picture for all four corners, drawn over the border.
                if (accent != nullptr && accent->decoded()) {
                    const int a = to_px(48.0f, std::min(sx, sy));
                    const auto mid = FitAnchor::Centre;
                    draw_image_fit(img, *accent, x, y, a, a, mid, false, false);
                    draw_image_fit(img, *accent, x + ww - a, y, a, a, mid, true,
                                   false);
                    draw_image_fit(img, *accent, x, y + wh - a, a, a, mid,
                                   false, true);
                    draw_image_fit(img, *accent, x + ww - a, y + wh - a, a, a,
                                   mid, true, true);
                }
                break;

            case WidgetKind::Image: {
                const BootstrapAsset* art = resources.asset("image", w.value);
                if (art == nullptr || !art->decoded()) break;
                if (w.tile) {
                    draw_rule(img, *art, x, y, ww, wh);
                } else {
                    draw_image_fit(img, *art, x, y, ww, wh, FitAnchor::Top);
                }
                break;
            }

            case WidgetKind::Heading:
                // One line only.
                draw_line(img, face, w.text, x, text_y, ww,
                          text_colour(resources, w, pal.heading), align,
                          elide_from(w.elide, Elide::Back));
                break;

            case WidgetKind::Label:
                draw_wrapped(img, face, w.text, x, y, ww, wh,
                             text_colour(resources, w, pal.text), align);
                break;

            case WidgetKind::Help:
                // Close to what it explains.
                draw_wrapped(img, face, w.text, x, y, ww, wh,
                             text_colour(resources, w, pal.text_dim), align,
                             VAlign::Top);
                break;

            case WidgetKind::Field: {
                const NineSlice& fs = w.focused ? ns_field_focus : ns_field;
                if (fs.complete()) {
                    draw_nine_slice(img, fs, x, y, ww, wh);
                } else {
                fill_rect(img, x, y, ww, wh, pal.field);
                // The focus is a thicker line, for color alone would not do.
                stroke_rect(img, x, y, ww, wh,
                            w.focused ? border * 2 : border,
                            w.focused ? pal.focus : pal.panel_edge);
                }
                // A path keeps its end.
                const int avail = ww - pad * 2;
                const ShownField shown = shown_field(face, w.value, avail);
                if (!shown.text.empty()) {
                    const std::uint32_t packed =
                        w.value.empty()
                            ? ((static_cast<std::uint32_t>(pal.text_dim.r) << 24) |
                               (static_cast<std::uint32_t>(pal.text_dim.g) << 16) |
                               (static_cast<std::uint32_t>(pal.text_dim.b) << 8) | 0xFFu)
                            : ((static_cast<std::uint32_t>(pal.text.r) << 24) |
                               (static_cast<std::uint32_t>(pal.text.g) << 16) |
                               (static_cast<std::uint32_t>(pal.text.b) << 8) | 0xFFu);
                    face.draw(img, shown.text, x + pad, text_y, packed);
                }

                // The caret, only in the field with the focus.
                if (w.focused && w.caret >= 0) {
                    const std::size_t at =
                        shown.from_value(static_cast<std::size_t>(w.caret));
                    const int cx =
                        x + pad +
                        face.measure(std::string_view(shown.text).substr(0, at));
                    const int cw = std::max(1, to_px(2.0f, s_min));
                    // In the color of the focus.
                    fill_rect(img, cx, text_y, cw, std::max(1, line_box),
                              pal.focus);
                }
                break;
            }

            case WidgetKind::Button:
            case WidgetKind::Choice: {
                const NineSlice& bs = !w.enabled ? ns_btn_dis
                                    : w.focused  ? ns_btn_focus
                                                 : ns_btn;
                if (bs.complete()) {
                    draw_nine_slice(img, bs, x, y, ww, wh);
                } else {
                fill_rect(img, x, y, ww, wh,
                          w.enabled ? pal.button : pal.button_disabled);
                stroke_rect(img, x, y, ww, wh,
                            w.focused ? border * 2 : border,
                            w.focused ? pal.focus : pal.panel_edge);
                }

                // Whether it is chosen, by a picture or by a text.
                const BootstrapAsset* check = nullptr;
                if (w.kind == WidgetKind::Choice) {
                    const char* name = w.enabled
                        ? (w.checked ? "check_on" : "check_off")
                        : (w.checked ? "check_on_dis" : "check_off_dis");
                    check = resources.asset("image", name);
                    if (check != nullptr && !check->decoded()) check = nullptr;
                }

                int text_x = x;
                if (check != nullptr) {
                    draw_image_fit(img, *check, x + pad, icon_y, icon, icon);
                    text_x = x + pad + icon + pad;
                }
                {
                    std::string label = w.text;
                    if (w.kind == WidgetKind::Choice && check == nullptr) {
                        label = (w.checked ? "[x] " : "[ ] ") + label;
                    }
                    // Within both margins.
                    int avail = x + ww - pad - text_x;
                    if (w.kind == WidgetKind::Button) {
                        avail = ww - pad * 2;
                        text_x = x + pad;
                    }
                    // The layout may say otherwise: a path is on the left and keeps its end.
                    const Align default_align = w.kind == WidgetKind::Button
                                                    ? Align::Centre
                                                    : Align::Left;
                    draw_line(img, face, label, text_x, text_y, avail,
                              w.enabled ? pal.text : pal.text_dim,
                              w.align.empty() ? default_align : align,
                              elide_from(w.elide, Elide::Back));
                }
                break;
            }

            case WidgetKind::Status: {
                if (w.text.empty()) break;
                // Its shape says how serious it is, not only its color.
                const char* name =
                    w.severity == config::Severity::Error   ? "status_error"
                    : w.severity == config::Severity::Warning ? "status_warning"
                                                              : "status_ok";
                const BootstrapAsset* badge = resources.asset("image", name);
                int text_x = x;
                if (badge != nullptr && badge->decoded()) {
                    draw_image_fit(img, *badge, x, icon_y, icon, icon);
                    text_x = x + icon + pad;
                }
                draw_wrapped(img, face, w.text, text_x, y, x + ww - text_x, wh,
                             severity_colour(pal, w.severity));
                break;
            }
        }
    }

    return img;
}

}  // namespace osc::bootstrap
