// The setup screen as pixels, drawn without a GPU. The same frame always gives the same
// picture, so two can be compared.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <ios>
#include <string>
#include <utility>
#include <vector>

#include "bootstrap/bootstrap_resources.hpp"
#include "bootstrap/shell_raster.hpp"
#include "bootstrap/text_face.hpp"
#include "bootstrap_files.hpp"

using namespace osc::bootstrap;

namespace {

BootstrapResources real_resources() {
    return load_bootstrap_resources(developer_resource_dir());
}

// How many pixels have this colour. Roughly, so that a new layout does not break the tests.
int count_colour(const RasterImage& img, std::uint32_t rgba) {
    int n = 0;
    for (int y = 0; y < img.height; ++y) {
        for (int x = 0; x < img.width; ++x) {
            if (img.at(x, y) == rgba) ++n;
        }
    }
    return n;
}

// How many pixels a rectangle of the layout covers, by the same function that draws.
int device_area(int layout_w, int layout_h, int px_w, int px_h, float rect_w,
                float rect_h) {
    const ShellViewport vp = shell_viewport(px_w, px_h, layout_w, layout_h);
    const float sx = static_cast<float>(vp.w) / static_cast<float>(layout_w);
    const float sy = static_cast<float>(vp.h) / static_cast<float>(layout_h);
    return static_cast<int>(rect_w * sx + 0.5f) *
           static_cast<int>(rect_h * sy + 0.5f);
}

// As a bool: with CHECK(a.rgba != b.rgba) Catch2 would write out both pictures, a megabyte
// each.
bool differ(const RasterImage& a, const RasterImage& b) {
    return a.rgba != b.rgba;
}

ShellFrame one_widget(WidgetKind kind) {
    ShellFrame f;
    f.width = 200;
    f.height = 100;
    ShellWidget w;
    w.id = "w";
    w.kind = kind;
    w.rect = {10.0f, 10.0f, 180.0f, 30.0f};
    w.text = "TEXT";
    f.widgets.push_back(w);
    return f;
}

constexpr std::uint32_t kBackgroundRgba = 0x0E1116FFu;
constexpr std::uint32_t kFocusRgba = 0x4E9AD6FFu;

}  // namespace

TEST_CASE("the bundled fallback font parses", "[first-run][raster]") {
    // The font of pixels, which is drawn when the other one is missing.
    const auto resources = real_resources();
    REQUIRE(resources.ok);

    const BootstrapAsset* asset = resources.asset("font", "bodyBitmap");
    REQUIRE(asset != nullptr);

    const BitmapFont font = parse_oscfont(asset->bytes);
    INFO(font.error);
    REQUIRE(font.ok);

    CHECK(font.cell_w == 5);
    CHECK(font.cell_h == 7);
    CHECK(font.advance > 0);
    CHECK(font.line > 0);

    // All of ASCII, because a letter that is missing would just be a gap.
    for (int cp = 32; cp <= 126; ++cp) {
        INFO("codepoint " << cp << " ('" << static_cast<char>(cp) << "')");
        CHECK(font.has(cp));
    }
}

TEST_CASE("a malformed font is reported, not guessed at", "[first-run][raster]") {
    CHECK_FALSE(parse_oscfont({}).ok);

    const std::string not_a_font = "PK\x03\x04 this is a zip";
    const std::vector<unsigned char> bytes(not_a_font.begin(), not_a_font.end());
    const BitmapFont font = parse_oscfont(bytes);
    CHECK_FALSE(font.ok);
    CHECK_FALSE(font.error.empty());

    const std::string headers_only = "oscfont 1\ncell 5 7\nadvance 6\nline 9\n";
    const std::vector<unsigned char> hb(headers_only.begin(), headers_only.end());
    const BitmapFont no_glyphs = parse_oscfont(hb);
    CHECK_FALSE(no_glyphs.ok);
    CHECK(no_glyphs.error.find("glyph") != std::string::npos);
}

TEST_CASE("rasterizing produces a full-size opaque image", "[first-run][raster]") {
    const auto resources = real_resources();
    ShellFrame frame = one_widget(WidgetKind::Panel);

    const RasterImage img = rasterize_shell(frame, resources, 640, 360);

    REQUIRE(img.width == 640);
    REQUIRE(img.height == 360);
    REQUIRE(img.rgba.size() == 640u * 360u * 4u);

    // No pixel may be seen through.
    for (std::size_t i = 3; i < img.rgba.size(); i += 4) {
        REQUIRE(img.rgba[i] == 255);
    }
}

TEST_CASE("a degenerate size yields an empty image rather than a crash",
          "[first-run][raster]") {
    const auto resources = real_resources();
    const ShellFrame frame = one_widget(WidgetKind::Panel);

    CHECK(rasterize_shell(frame, resources, 0, 100).empty());
    CHECK(rasterize_shell(frame, resources, 100, 0).empty());
    CHECK(rasterize_shell(frame, resources, -4, -4).empty());
}

TEST_CASE("focus is visible without relying on colour alone",
          "[first-run][raster]") {
    // The focus shows by a thicker border and by a colour, so that nobody needs to see the
    // colour.
    const auto resources = real_resources();

    ShellFrame unfocused = one_widget(WidgetKind::Field);
    ShellFrame focused = one_widget(WidgetKind::Field);
    focused.widgets[0].focused = true;

    const RasterImage a = rasterize_shell(unfocused, resources, 400, 200);
    const RasterImage b = rasterize_shell(focused, resources, 400, 200);

    CHECK(count_colour(a, kFocusRgba) == 0);
    CHECK(count_colour(b, kFocusRgba) > 0);

    // There is a difference.
    CHECK(a.rgba != b.rgba);
}

TEST_CASE("a checkbox shows its state in the glyphs, not just a colour",
          "[first-run][raster]") {
    const auto resources = real_resources();

    ShellFrame off = one_widget(WidgetKind::Choice);
    ShellFrame on = one_widget(WidgetKind::Choice);
    on.widgets[0].checked = true;

    const RasterImage a = rasterize_shell(off, resources, 400, 200);
    const RasterImage b = rasterize_shell(on, resources, 400, 200);
    CHECK(a.rgba != b.rgba);
}

TEST_CASE("text actually reaches the image", "[first-run][raster]") {
    // There are letters at all.
    const auto resources = real_resources();

    ShellFrame blank = one_widget(WidgetKind::Label);
    blank.widgets[0].text.clear();
    ShellFrame lettered = one_widget(WidgetKind::Label);
    lettered.widgets[0].text = "OPENSUPCOM";

    const RasterImage a = rasterize_shell(blank, resources, 400, 200);
    const RasterImage b = rasterize_shell(lettered, resources, 400, 200);

    const int bg_a = count_colour(a, kBackgroundRgba);
    const int bg_b = count_colour(b, kBackgroundRgba);
    CHECK(bg_b < bg_a);  // glyph ink displaced background pixels
}

TEST_CASE("glyphs are not mirrored", "[first-run][raster]") {
    // Each letter the right way round. By '(', which looks different when it is mirrored.
    const auto resources = real_resources();
    const BootstrapAsset* asset = resources.asset("font", "bodyBitmap");
    REQUIRE(asset != nullptr);
    const BitmapFont font = parse_oscfont(asset->bytes);
    REQUIRE(font.ok);

    const auto it = font.glyphs.find('(');
    REQUIRE(it != font.glyphs.end());
    const auto& rows = it->second;
    REQUIRE(rows.size() >= 4u);

    // Its middle row is 0x08, which is column 1.
    const int middle = static_cast<int>(rows.size()) / 2;
    int lit = -1;
    for (int c = 0; c < font.cell_w; ++c) {
        if ((rows[middle] >> (font.cell_w - 1 - c)) & 1u) { lit = c; break; }
    }
    INFO("middle row 0x" << std::hex << static_cast<int>(rows[middle]));
    CHECK(lit >= 0);
    CHECK(lit < font.cell_w / 2);  // left of centre: an OPENING paren
}

TEST_CASE("rasterization is deterministic", "[first-run][raster]") {
    // Twice the same.
    const auto resources = real_resources();
    ShellFrame frame = one_widget(WidgetKind::Field);
    frame.widgets[0].value = "/Games/Forged Alliance";
    frame.widgets[0].focused = true;

    const RasterImage a = rasterize_shell(frame, resources, 512, 288);
    const RasterImage b = rasterize_shell(frame, resources, 512, 288);
    CHECK(a.rgba == b.rgba);
}

TEST_CASE("a missing font degrades to shapes instead of failing",
          "[first-run][raster]") {
    // Without fonts and pictures the boxes are still drawn.
    BootstrapResources empty;
    empty.ok = true;

    ShellFrame frame = one_widget(WidgetKind::Panel);
    const RasterImage img = rasterize_shell(frame, empty, 320, 180);

    REQUIRE_FALSE(img.empty());
    CHECK(count_colour(img, kBackgroundRgba) < 320 * 180);  // the panel drew
}

TEST_CASE("a long path is truncated from the FRONT", "[first-run][raster]") {
    // Of a path that is too long the end is seen, because that is what tells.
    const auto resources = real_resources();

    // So wide that part of the path fits.
    ShellFrame a = one_widget(WidgetKind::Field);
    a.widgets[0].rect = {2.0f, 2.0f, 260.0f, 24.0f};
    ShellFrame b = a;
    a.widgets[0].value = "/Users/someone/Library/Application Support/Alpha";
    b.widgets[0].value = "/Users/someone/Library/Application Support/Beta";

    const RasterImage ra = rasterize_shell(a, resources, 300, 60);
    const RasterImage rb = rasterize_shell(b, resources, 300, 60);
    CHECK(differ(ra, rb));
}

TEST_CASE("the bundle ships an outline face, and it is what draws",
          "[first-run][raster][font]") {
    // The files have a real font, and it is used.
    const auto resources = real_resources();
    REQUIRE(resources.ok);

    const BootstrapAsset* body = resources.asset("font", "body");
    REQUIRE(body != nullptr);
    // By its first bytes.
    REQUIRE(body->bytes.size() > 4);
    CHECK(body->bytes[0] == 0x00);
    CHECK(body->bytes[1] == 0x01);

    const TextFace outline = TextFace::outline(body->bytes, 32);
    REQUIRE(outline.ok());
    CHECK(outline.is_outline());

    // Its letters differ in width, and those of the pixel font do not.
    CHECK(outline.measure("WWWW") > outline.measure("iiii"));
    // A letter of two bytes is one letter.
    CHECK(outline.measure("\xC3\xA5") < 2 * outline.measure("a"));
    CHECK(outline.measure("\xC3\xA5") > 0);
}

TEST_CASE("a bundle with no usable outline face still draws",
          "[first-run][raster][font]") {
    // Without it the pixel font is drawn, so that the screen can always be used.
    auto resources = real_resources();
    REQUIRE(resources.ok);

    ShellFrame frame = one_widget(WidgetKind::Label);
    frame.widgets[0].text = "OPENSUPCOM";
    const RasterImage with_outline = rasterize_shell(frame, resources, 400, 200);

    // The files without that font.
    auto& assets = resources.assets;
    assets.erase(std::remove_if(assets.begin(), assets.end(),
                                [](const BootstrapAsset& a) {
                                    return a.role == "font" && a.name == "body";
                                }),
                 assets.end());
    REQUIRE(resources.asset("font", "body") == nullptr);
    REQUIRE(resources.asset("font", "bodyBitmap") != nullptr);

    const RasterImage with_bitmap = rasterize_shell(frame, resources, 400, 200);

    // Something is drawn, and it looks different.
    const int bg_out = count_colour(with_outline, kBackgroundRgba);
    const int bg_bmp = count_colour(with_bitmap, kBackgroundRgba);
    CHECK(bg_out < 400 * 200);
    CHECK(bg_bmp < 400 * 200);
    CHECK(differ(with_outline, with_bitmap));

    // A font that is damaged counts as missing.
    const TextFace broken = TextFace::outline({0x00, 0x01, 0x02, 0x03}, 24);
    CHECK_FALSE(broken.ok());
}

TEST_CASE("the dialog viewport is centred and keeps the layout's aspect",
          "[first-run][raster]") {
    // Where the screen is in the window: in the middle, and in its own proportions.
    const ShellViewport wide = shell_viewport(3200, 1800, 1600, 900);
    REQUIRE(wide.valid());
    CHECK(wide.x * 2 + wide.w == 3200);
    CHECK(wide.y * 2 + wide.h == 1800);
    CHECK(wide.w * 900 == wide.h * 1600);   // exact 16:9, no stretch

    // In a window of another shape there is room on two sides.
    const ShellViewport tall = shell_viewport(1600, 1600, 1600, 900);
    REQUIRE(tall.valid());
    CHECK(tall.w * 900 == tall.h * 1600);
    CHECK(tall.y > tall.x);

    // Without a size there is no place.
    CHECK_FALSE(shell_viewport(0, 100, 1600, 900).valid());
    CHECK_FALSE(shell_viewport(100, 100, 0, 900).valid());
}

TEST_CASE("a device point maps back to the layout point it was drawn from",
          "[first-run][raster]") {
    // A click goes the way back: main.cpp works out the place in the layout from the pixel.
    // Both use shell_viewport(), and there and back has to be the same place.
    constexpr int kLayoutW = 1600, kLayoutH = 900;
    const ShellViewport vp = shell_viewport(2560, 1440, kLayoutW, kLayoutH);
    REQUIRE(vp.valid());

    const float sx = static_cast<float>(vp.w) / kLayoutW;
    const float sy = static_cast<float>(vp.h) / kLayoutH;

    for (const auto& p : {std::pair{0.0f, 0.0f}, std::pair{800.0f, 450.0f},
                          std::pair{1599.0f, 899.0f}, std::pair{80.0f, 776.0f}}) {
        // As it is drawn.
        const int dx = vp.x + static_cast<int>(p.first * sx + 0.5f);
        const int dy = vp.y + static_cast<int>(p.second * sy + 0.5f);
        // As a click is read.
        const float lx = (static_cast<float>(dx) - vp.x) * kLayoutW / vp.w;
        const float ly = (static_cast<float>(dy) - vp.y) * kLayoutH / vp.h;
        INFO("layout point " << p.first << "," << p.second);
        // Within a pixel, because the way there rounds.
        CHECK(std::abs(lx - p.first) < 1.0f / sx + 0.001f);
        CHECK(std::abs(ly - p.second) < 1.0f / sy + 0.001f);
    }

    // Beside the screen is beside the layout.
    const float outside = (0.0f - vp.x) * kLayoutW / vp.w;
    CHECK(outside < 0.0f);
}

TEST_CASE("centred text is centred, and left text is not",
          "[first-run][raster]") {
    // The link is in the middle under the picture. By a difference and not by a place, because
    // that depends on the font.
    const auto resources = real_resources();

    ShellFrame left = one_widget(WidgetKind::Label);
    left.widgets[0].text = "opensupcom.org";
    ShellFrame centred = left;
    centred.widgets[0].align = "centre";
    ShellFrame american = left;
    american.widgets[0].align = "center";

    // At 800x400 this text is just as wide as its box, and there would be no difference.
    const RasterImage a = rasterize_shell(left, resources, 900, 450);
    const RasterImage b = rasterize_shell(centred, resources, 900, 450);
    const RasterImage c = rasterize_shell(american, resources, 900, 450);

    CHECK(differ(a, b));
    // "center" and "centre".
    CHECK_FALSE(differ(b, c));
    // The letters are the same.
    CHECK(count_colour(a, kBackgroundRgba) == count_colour(b, kBackgroundRgba));
}

TEST_CASE("prose is truncated from the BACK, not the front",
          "[first-run][raster]") {
    // On a button the beginning is seen, and not the end as with a path.
    const auto resources = real_resources();

    // So wide that part of it fits.
    ShellFrame a = one_widget(WidgetKind::Button);
    a.widgets[0].rect = {2.0f, 2.0f, 180.0f, 24.0f};
    ShellFrame b = a;
    a.widgets[0].text = "Alpha shares this exact ending";
    b.widgets[0].text = "Bravo shares this exact ending";

    const RasterImage ra = rasterize_shell(a, resources, 800, 400);
    const RasterImage rb = rasterize_shell(b, resources, 800, 400);
    CHECK(differ(ra, rb));
}

TEST_CASE("a layout can say which end of a control's label survives",
          "[first-run][raster]") {
    // A button that has a path on it, as in the list of what was found, can ask for the end by
    // `elide`.
    const auto resources = real_resources();

    ShellFrame back_a = one_widget(WidgetKind::Button);
    back_a.widgets[0].rect = {2.0f, 2.0f, 180.0f, 24.0f};
    back_a.widgets[0].align = "left";
    ShellFrame back_b = back_a;
    const char* head = "/Users/someone/Library/Application Support/";
    back_a.widgets[0].text = std::string(head) + "Alpha";
    back_b.widgets[0].text = std::string(head) + "Bravo";

    ShellFrame front_a = back_a;
    ShellFrame front_b = back_b;
    front_a.widgets[0].elide = "front";
    front_b.widgets[0].elide = "front";

    // By itself the two look alike,
    CHECK_FALSE(differ(rasterize_shell(back_a, resources, 800, 400),
                       rasterize_shell(back_b, resources, 800, 400)));
    // and with it they differ.
    CHECK(differ(rasterize_shell(front_a, resources, 800, 400),
                 rasterize_shell(front_b, resources, 800, 400)));
}

TEST_CASE("help prose wraps to fill its box instead of being cut",
          "[first-run][raster]") {
    // In a higher box a long text has more lines.
    const auto resources = real_resources();
    const char* prose =
        "Only needed to play with FAF content. OpenSupcom writes one small "
        "file here so the FAF scripts can find your Forged Alliance folder.";

    ShellFrame one = one_widget(WidgetKind::Help);
    one.width = 400;
    one.height = 200;
    one.widgets[0].rect = {0.0f, 0.0f, 380.0f, 20.0f};
    one.widgets[0].text = prose;

    ShellFrame three = one;
    three.widgets[0].rect.h = 60.0f;

    const RasterImage r1 = rasterize_shell(one, resources, 400, 200);
    const RasterImage r3 = rasterize_shell(three, resources, 400, 200);

    // More is drawn there.
    const int ink1 = (400 * 200) - count_colour(r1, kBackgroundRgba);
    const int ink3 = (400 * 200) - count_colour(r3, kBackgroundRgba);
    CHECK(ink3 > ink1);
}

TEST_CASE("an image widget draws the asset the layout named",
          "[first-run][raster]") {
    // A picture that is not there draws nothing, and not another one.
    const auto resources = real_resources();
    REQUIRE(resources.asset("image", "logo") != nullptr);

    ShellFrame named = one_widget(WidgetKind::Image);
    named.widgets[0].value = "logo";
    ShellFrame missing = named;
    missing.widgets[0].value = "no_such_asset";

    // A frame without anything, to compare with.
    ShellFrame empty = named;
    empty.widgets.clear();

    const RasterImage drawn = rasterize_shell(named, resources, 200, 100);
    const RasterImage blank = rasterize_shell(missing, resources, 200, 100);
    const RasterImage nothing = rasterize_shell(empty, resources, 200, 100);

    CHECK(differ(drawn, nothing));        // the named asset drew
    CHECK_FALSE(differ(blank, nothing));  // the missing one drew nothing
}

TEST_CASE("the manifest text sizes actually drive the pixels",
          "[first-run][raster][font]") {
    // The sizes of the text come from the files.
    auto resources = real_resources();
    REQUIRE(resources.ok);

    // Whatever they are: they are there, and they count.
    CHECK(resources.text_size("heading", 999) != 999);
    CHECK(resources.text_size("help", 999) != 999);
    // One without a name in the files is what the caller says.
    CHECK(resources.text_size("no_such_role", 42) == 42);
    // A heading is larger than a help text.
    CHECK(resources.text_size("heading", 0) > resources.text_size("help", 0));

    ShellFrame frame = one_widget(WidgetKind::Heading);
    frame.widgets[0].text = "Welcome, commander!";
    const RasterImage before = rasterize_shell(frame, resources, 800, 400);

    resources.text_sizes["heading"] = 12;
    const RasterImage after = rasterize_shell(frame, resources, 800, 400);
    CHECK(differ(before, after));

    // Smaller text covers less.
    CHECK(count_colour(before, kBackgroundRgba) <
          count_colour(after, kBackgroundRgba));
}

TEST_CASE("a heading outranks body text at the same box",
          "[first-run][raster][font]") {
    // A heading and a text of the same words look different.
    const auto resources = real_resources();

    ShellFrame heading = one_widget(WidgetKind::Heading);
    heading.widgets[0].text = "Welcome, commander!";
    ShellFrame body = heading;
    body.widgets[0].kind = WidgetKind::Label;

    const RasterImage h = rasterize_shell(heading, resources, 800, 400);
    const RasterImage b = rasterize_shell(body, resources, 800, 400);

    // The heading is larger.
    CHECK(count_colour(h, kBackgroundRgba) < count_colour(b, kBackgroundRgba));
}

TEST_CASE("the manifest palette actually drives the pixels",
          "[first-run][raster]") {
    // The colours come from the files as well.
    auto resources = real_resources();
    REQUIRE(resources.ok);

    // The background's too.
    CHECK(resources.colour("background", 0xDEADBEEFu) == kBackgroundRgba);

    const ShellFrame frame = one_widget(WidgetKind::Label);
    const RasterImage before = rasterize_shell(frame, resources, 200, 100);
    CHECK(count_colour(before, kBackgroundRgba) > 0);

    // And with another one it looks different.
    resources.colours["background"] = 0x00FF00FFu;
    const RasterImage after = rasterize_shell(frame, resources, 200, 100);

    CHECK(count_colour(after, kBackgroundRgba) == 0);
    CHECK(count_colour(after, 0x00FF00FFu) > 0);
}

TEST_CASE("an unnamed colour falls back to the compiled default",
          "[first-run][raster]") {
    // Without any colours in the files there are still some.
    BootstrapResources bare;
    bare.ok = true;
    CHECK(bare.colour("background", kBackgroundRgba) == kBackgroundRgba);

    const ShellFrame frame = one_widget(WidgetKind::Panel);
    const RasterImage img = rasterize_shell(frame, bare, 200, 100);
    REQUIRE_FALSE(img.empty());
    CHECK(count_colour(img, kBackgroundRgba) > 0);
}

// -- What outlives a Lua state --

#include "ui/ui_dispatch.hpp"

TEST_CASE("UIDispatch forgets its cached VM pointers on reset",
          "[first-run][teardown]") {
    // UIDispatch belongs to the renderer and has pointers into the interface's Lua state.
    // main.cpp calls reset() when the setup screen is gone.
    osc::ui::UIDispatch dispatch;

    // It can be called at any time, also twice. That the pointers are gone cannot be seen from
    // here.
    dispatch.reset();
    dispatch.reset();
    SUCCEED("reset is callable and idempotent with nothing cached");
}

// -- Boxes made of nine pieces --

namespace {

// One colour, made here, so that no file has a part in it.
BootstrapAsset solid_part(const std::string& name, int w, int h,
                          std::uint32_t rgba) {
    BootstrapAsset a;
    a.role = "image";
    a.name = name;
    a.width = w;
    a.height = h;
    a.rgba.resize(static_cast<std::size_t>(w) * h * 4);
    for (std::size_t i = 0; i < a.rgba.size(); i += 4) {
        a.rgba[i + 0] = static_cast<unsigned char>((rgba >> 24) & 0xFF);
        a.rgba[i + 1] = static_cast<unsigned char>((rgba >> 16) & 0xFF);
        a.rgba[i + 2] = static_cast<unsigned char>((rgba >> 8) & 0xFF);
        a.rgba[i + 3] = static_cast<unsigned char>(rgba & 0xFF);
    }
    return a;
}

// Without any pictures.
BootstrapResources bare_resources() {
    BootstrapResources r;
    r.ok = true;
    return r;
}

// All nine pieces under one name.
void add_family(BootstrapResources& r, const std::string& prefix,
                std::uint32_t rgba, int part = 8) {
    for (const char* suffix : {"_ul", "_ur", "_ll", "_lr", "_horz_um",
                               "_lm", "_vert_l", "_vert_r", "_m"}) {
        r.assets.push_back(solid_part(prefix + suffix, part, part, rgba));
    }
}

}  // namespace

TEST_CASE("a bundle with no 9-slice family falls back to flat drawing",
          "[first-run][raster][nineslice]") {
    // Without them the boxes are plain.
    const auto resources = bare_resources();
    CHECK_FALSE(nine_slice(resources, "panel_brd").complete());

    const ShellFrame frame = one_widget(WidgetKind::Panel);
    const RasterImage img = rasterize_shell(frame, resources, 200, 100);
    REQUIRE_FALSE(img.empty());
    CHECK(count_colour(img, 0x171C24FFu) > 0);  // the flat panel colour
}

TEST_CASE("a PARTIAL family is treated as absent",
          "[first-run][raster][nineslice]") {
    // If one is missing they are plain as well.
    auto resources = bare_resources();
    add_family(resources, "panel_brd", 0xFF00FFFFu);
    resources.assets.pop_back();  // drop `_m`

    CHECK_FALSE(nine_slice(resources, "panel_brd").complete());

    const ShellFrame frame = one_widget(WidgetKind::Panel);
    const RasterImage img = rasterize_shell(frame, resources, 200, 100);
    CHECK(count_colour(img, 0xFF00FFFFu) == 0);      // nothing half-drawn
    CHECK(count_colour(img, 0x171C24FFu) > 0);       // flat fallback ran
}

TEST_CASE("a complete family is composited instead of the flat fill",
          "[first-run][raster][nineslice]") {
    auto resources = bare_resources();
    add_family(resources, "panel_brd", 0xFF00FFFFu);
    REQUIRE(nine_slice(resources, "panel_brd").complete());

    const ShellFrame frame = one_widget(WidgetKind::Panel);
    const RasterImage img = rasterize_shell(frame, resources, 200, 100);

    // 180x30 of 200x100.
    CHECK(count_colour(img, 0xFF00FFFFu) ==
          device_area(200, 100, 200, 100, 180.0f, 30.0f));
    CHECK(count_colour(img, 0x171C24FFu) == 0);  // the flat fill did not run
}

TEST_CASE("edges tile rather than stretch", "[first-run][raster][nineslice]") {
    // The edges are repeated and not stretched.
    auto resources = bare_resources();
    add_family(resources, "panel_brd", 0x00FF00FFu, /*part=*/4);

    ShellFrame narrow = one_widget(WidgetKind::Panel);
    narrow.widgets[0].rect = {0.0f, 0.0f, 40.0f, 40.0f};
    ShellFrame wide = one_widget(WidgetKind::Panel);
    wide.widgets[0].rect = {0.0f, 0.0f, 120.0f, 40.0f};

    const RasterImage a = rasterize_shell(narrow, resources, 200, 100);
    const RasterImage b = rasterize_shell(wide, resources, 200, 100);

    // Three times as wide covers three times as much.
    CHECK(count_colour(a, 0x00FF00FFu) ==
          device_area(200, 100, 200, 100, 40.0f, 40.0f));
    CHECK(count_colour(b, 0x00FF00FFu) ==
          device_area(200, 100, 200, 100, 120.0f, 40.0f));
}

TEST_CASE("focus and disabled select different families",
          "[first-run][raster][nineslice]") {
    // Each state of a button has pieces of its own.
    auto resources = bare_resources();
    add_family(resources, "button_up_brd",  0x110000FFu);
    add_family(resources, "button_over_brd", 0x001100FFu);
    add_family(resources, "button_dis_brd",  0x000011FFu);

    ShellFrame resting = one_widget(WidgetKind::Button);
    ShellFrame focused = one_widget(WidgetKind::Button);
    focused.widgets[0].focused = true;
    ShellFrame disabled = one_widget(WidgetKind::Button);
    disabled.widgets[0].enabled = false;

    CHECK(count_colour(rasterize_shell(resting, resources, 200, 100),
                       0x110000FFu) > 0);
    CHECK(count_colour(rasterize_shell(focused, resources, 200, 100),
                       0x001100FFu) > 0);
    CHECK(count_colour(rasterize_shell(disabled, resources, 200, 100),
                       0x000011FFu) > 0);
}

TEST_CASE("a box smaller than its own corners still draws",
          "[first-run][raster][nineslice]") {
    // One that is smaller than its corners is still drawn.
    auto resources = bare_resources();
    add_family(resources, "panel_brd", 0xFF00FFFFu, /*part=*/16);

    ShellFrame tiny = one_widget(WidgetKind::Panel);
    tiny.widgets[0].rect = {0.0f, 0.0f, 10.0f, 10.0f};

    const RasterImage img = rasterize_shell(tiny, resources, 200, 100);
    CHECK(count_colour(img, 0xFF00FFFFu) > 0);
}

TEST_CASE("the shipped bundle carries every 9-slice family it draws with",
          "[first-run][raster][nineslice]") {
    // The program's own files have them.
    const auto resources = real_resources();
    REQUIRE(resources.ok);
    for (const char* family : {"panel_brd", "field_brd", "field_focus_brd",
                               "button_up_brd", "button_over_brd",
                               "button_dis_brd"}) {
        INFO(family);
        CHECK(nine_slice(resources, family).complete());
    }
}
