// How much interface fits in a frame, and in which window.

#include <catch2/catch_test_macros.hpp>

#include "hostile_bytes.hpp"
#include "one_font.hpp"
#include "one_texel.hpp"
#include "real_window.hpp"

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "renderer/growing_buffer.hpp"
#include "renderer/overlay_renderer.hpp"
#include "sim/sim_state.hpp"
#include "ui/console_var.hpp"
#include "ui/control_layout.hpp"
#include "ui/ui_control.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <numeric>
#include <set>
#include <string>
#include <thread>
#include <vector>

extern "C" {
#include <lua.h>
}

using namespace osc;
using osc::test::GpuProbe;
using osc::test::RealWindow;

namespace {

/// A user state with the engine's controls and no game files, whose layout
/// variables hold plain numbers.
struct Interface {
    lua::LuaState lua;
    ui::UIControlRegistry registry;
    sim::SimState sim{lua.raw(), nullptr};

    Interface() {
        lua::register_moho_bindings(lua, sim);
        lua::register_ui_bindings(lua, registry);
        run(R"(
            root = GetFrame(0)
            function place(c, left, top, width, height, depth)
                c.Left[1], c.Top[1] = left, top
                c.Width[1], c.Height[1] = width, height
                c.Right[1], c.Bottom[1] = left + width, top + height
                c.Depth[1] = depth
            end
            function square(color, left, top, width, height, depth)
                local c = {}
                InternalCreateBitmap(c, root)
                moho.bitmap_methods.InternalSetSolidColor(c, color)
                place(c, left, top, width, height, depth)
                return c
            end
        )");
    }
    void run(const std::string& source) {
        const auto result = lua.do_string(source);
        INFO((result ? std::string() : result.error().message));
        REQUIRE(result.ok());
    }
};

} // namespace

namespace {

/// The last control of a very full interface is still drawn.
void draws_all_of_it(RealWindow& window) {
    Interface ui;
    ui.run("place(root, 0, 0, 320, 200, 0)");
    // More than any buffer begins with, and in the last place the one to see.
    ui.run(R"(
        for i = 1, 20000 do square('ff202020', math.mod(i, 300), 0, 10, 10, 1) end
        square('ff00ff00', 100, 100, 50, 50, 2)
    )");
    for (int frame = 0; frame < 3; ++frame) // both frames in flight, and again
        window.renderer().render_ui_only(ui.lua.raw(), &ui.registry);
    const auto picture = window.picture();
    CHECK(picture.at(125, 125) == 0x00ff00);
    CHECK(picture.at(150, 5) == 0x202020);
    CHECK(picture.at(300, 190) == 0x000000);
}

/// The interface follows a window that gets another size.
void follows_the_window(RealWindow& window) {
    auto& renderer = window.renderer();
    Interface ui;
    lua_State* L = ui.lua.raw();
    ui.run(R"(
        square('ff0000ff', 500, 380, 50, 20, 1) -- the lower right corner of the larger one
        told = {}
        __modules = {['/lua/ui/uimain.lua'] =
            {OnApplicationResize = function(...) told = arg end}}
    )");
    ui::set_root_frame_size(L, renderer.ui_width(), renderer.ui_height());
    CHECK_FALSE(ui::follow_window_size(L, renderer.ui_width(), renderer.ui_height()));
    renderer.render_ui_only(L, &ui.registry);
    CHECK(window.picture().width == 320);

    CHECK(renderer.wait_for_image()); // fetched for a picture that is not drawn any more
    window.resize(550, 400);
    REQUIRE(renderer.width() == 550);
    REQUIRE(renderer.ui_height() == 400);
    CHECK(ui::follow_window_size(L, renderer.ui_width(), renderer.ui_height()));
    ui.run("assert(told[1] == 0 and told[2] == 550 and told[3] == 400)");
    ui.run("assert(root.Width() == 550 and root.Height() == 400)");
    renderer.render_ui_only(L, &ui.registry);
    const auto picture = window.picture();
    REQUIRE(picture.width == 550);
    REQUIRE(picture.height == 400);
    // One unit of the layout is one pixel, on both axes.
    CHECK(picture.at(501, 381) == 0x0000ff);
    CHECK(picture.at(548, 398) == 0x0000ff);
    CHECK(picture.at(498, 390) == 0x000000);
    CHECK(picture.at(520, 378) == 0x000000);
}

/// The setup screen's picture goes when the game takes over.
void lets_the_setup_screen_go(RealWindow& window) {
    const std::vector<u8> shell(550 * 400 * 4, 255);
    REQUIRE(window.renderer().present_shell_frame(shell.data(), 550, 400));
    CHECK(window.picture().at(10, 10) == 0xffffff);
    const auto with = window.renderer().gpu_memory();
    window.renderer().reset_after_setup_shell();
    const auto without = window.renderer().gpu_memory();
    CHECK(with.bytes - without.bytes >= shell.size());
}

/// There is a descriptor for every font, and text has its shadow.
void has_room_for_fonts(RealWindow& window) {
    osc::test::SomeFonts game;
    window.renderer().init_ui_caches(&game.files);
    auto& fonts = window.renderer().font_cache();
    for (int points = 8; points < 8 + 150; ++points) {
        INFO(points);
        REQUIRE(fonts.get("Arial", points)->descriptor_set != VK_NULL_HANDLE);
    }
    // White on white shows nothing but its shadow, and that is as black as the
    // text is white. How opaque the colour is does not come into it.
    Interface ui;
    ui.run(R"(
        place(root, 0, 0, 550, 400, 0)
        square('ffffffff', 0, 0, 550, 400, 1)
        local t = {}
        InternalCreateText(t, root)
        moho.text_methods.SetNewFont(t, 'Arial', 60)
        moho.text_methods.SetNewColor(t, '40ffffff')
        moho.text_methods.SetDropShadow(t, true)
        moho.text_methods.SetText(t, 'HHH')
        place(t, 100, 100, 200, 80, 2)
    )");
    window.renderer().render_ui_only(ui.lua.raw(), &ui.registry);
    const auto picture = window.picture();
    u32 darkest = 255;
    for (u32 y = 90; y < 200; ++y)
        for (u32 x = 90; x < 320; ++x)
            darkest = std::min(darkest, picture.at(x, y) & 0xFF);
    CHECK(darkest < 40);
    CHECK(picture.at(50, 50) == 0xffffff);
    fonts.set_vfs(nullptr);
    window.renderer().texture_cache().set_vfs(nullptr);
}

/// An arrow that moves is many pictures, each asked for when its turn comes. A match does not
/// wait for one, as a menu does: until it is there the one before it stays.
void keeps_the_arrow(RealWindow& window) {
    vfs::VirtualFileSystem files;
    files.mount("/", std::make_unique<osc::test::FontMount>(
                         std::map<std::string, std::vector<char>>{
                             {"red.dds", osc::test::dds(255, 0, 0)},
                             {"green.dds", osc::test::dds(0, 255, 0)}}),
                /*game_folder=*/true);
    auto& renderer = window.renderer();
    renderer.init_ui_caches(&files);
    Interface ui;
    ui.run(R"(
        place(root, 0, 0, 550, 400, 0)
        arrow = {}
        _c_CreateCursor(arrow)
        SetCursor(arrow)
        function show(name) moho.cursor_methods.SetNewTexture(arrow, name, 0, 0) end
        show('/red.dds')
    )");
    renderer.ui_dispatch().on_cursor_pos(100, 100);
    ui::console_var_apply(*ui::find_console_var("ren_Oblivion"), "true"); // without its world
    const auto drawn = [&] {
        renderer.render(ui.lua.raw(), &ui.registry);
        return window.picture().at(110, 110);
    };
    /// What was drawn from now until `last` was, or for so many frames.
    const auto until = [&](u32 last, int frames) {
        std::set<u32> seen;
        while (frames-- > 0 && !seen.count(last)) {
            seen.insert(drawn());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return seen;
    };
    constexpr u32 kRed = 0xff0000, kGreen = 0x00ff00;
    REQUIRE(until(kRed, 500).count(kRed) == 1);
    ui.run("show('/green.dds')");
    CHECK(until(kGreen, 500) == std::set<u32>{kRed, kGreen});
    ui.run("show('/not_there.dds')");
    CHECK(until(kRed, 20) == std::set<u32>{kGreen});
    ui.run("moho.cursor_methods.Hide(arrow)");
    CHECK(until(kGreen, 5) == std::set<u32>{0});
    ui::console_vars_reset();
    renderer.font_cache().set_vfs(nullptr);
    renderer.texture_cache().set_vfs(nullptr);
}

} // namespace

TEST_CASE("A window draws all of its interface at its size, and leaves nothing behind",
          "[ui][gpu]") {
    if (!GpuProbe::instance()) SKIP(GpuProbe::reason());
    osc::test::LogLines log;
    {
        RealWindow window(320, 200); // one for all: it compiles every shader
        draws_all_of_it(window);
        follows_the_window(window);
        lets_the_setup_screen_go(window);
        has_room_for_fonts(window);
        keeps_the_arrow(window);
    }
    CHECK(log.naming("never freed") == 0);
}

namespace {

/// A TGA of this size, `red` and `green` where the two say so, blue all over.
template <typename Red, typename Green>
std::vector<char> tga(int width, int height, Red red, Green green) {
    std::vector<char> file(18, 0);
    file[2] = 2;               // plain colours
    file[12] = static_cast<char>(width);
    file[14] = static_cast<char>(height);
    file[16] = 32;             // bits
    file[17] = 0x28;           // the first row is the upper one, and 8 bits are alpha
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            for (int byte : {255, green(x, y) ? 255 : 0, red(x, y) ? 255 : 0, 255})
                file.push_back(static_cast<char>(byte));
    return file;
}

/// Four by four: red in its right half, green in its lower half. So each edge has none
/// of a colour of which the opposite one is full.
std::vector<char> quarters() {
    return tga(4, 4, [](int x, int) { return x >= 2; }, [](int, int y) { return y >= 2; });
}

/// Blue, and its outermost texels are red as well.
std::vector<char> ringed(int width, int height) {
    return tga(width, height, [=](int x, int y) {
        return x == 0 || y == 0 || x == width - 1 || y == height - 1;
    }, [](int, int) { return false; });
}

/// How many pixels along the edges of the picture drawn at this place, given in
/// pixels, have something of the opposite edge in them.
int strays(const RealWindow::Picture& seen, u32 left, u32 top, u32 width, u32 height) {
    const auto red = [&](u32 x, u32 y) { return seen.at(x, y) >> 16 & 0xff; };
    const auto green = [&](u32 x, u32 y) { return seen.at(x, y) >> 8 & 0xff; };
    int count = 0;
    for (u32 y = top; y < top + height; ++y)
        count += (red(left, y) != 0) + (red(left + width - 1, y) != 255);
    for (u32 x = left; x < left + width; ++x)
        count += (green(x, top) != 0) + (green(x, top + height - 1) != 255);
    return count;
}

} // namespace

// The controls that show all of their file show whether the edges are clamped: the pictures and
// tiles with a border of 0, the map, the arrow and the film. The scrollbar and the pieces round
// a panel have a border of 1 and show that nothing else reaches over it.
TEST_CASE("A picture of the interface shows nothing of its opposite edge", "[ui][gpu]") {
    if (!GpuProbe::instance()) SKIP(GpuProbe::reason());
    vfs::VirtualFileSystem files;
    files.mount("/", std::make_unique<osc::test::FontMount>(
                         std::map<std::string, std::vector<char>>{{"quarters.tga", quarters()}}),
                /*game_folder=*/true);
    RealWindow window(320, 200, 2); // a pixel is half a texel there
    auto& renderer = window.renderer();
    renderer.init_ui_caches(&files);
    Interface ui;
    ui.lua.set_vfs(&files);
    ui.run(R"(
        place(root, 0, 0, 320, 200, 0)
        file = '/quarters.tga'
        function picture(name, left, top, width, height)
            local c = {}
            InternalCreateBitmap(c, root)
            moho.bitmap_methods.SetNewTexture(c, name, 0)
            place(c, left, top, width, height, 1)
            return c
        end
        picture(file, 10, 10, 4, 4)
        picture(file, 20, 10, 40, 40)
        moho.bitmap_methods.SetTiled(picture(file, 70, 10, 10, 6), true)
        local bar = {}
        InternalCreateScrollbar(bar, root, 'Vert')
        moho.scrollbar_methods.SetNewTextures(bar, file)
        place(bar, 100, 10, 40, 40, 1)
        local frame = {}
        InternalCreateBorder(frame, root)
        moho.border_methods.SetNewTextures(frame, file, file, file, file, file, file)
        frame.BorderWidth[1], frame.BorderHeight[1] = 20, 20
        place(frame, 150, 10, 60, 60, 1)
        local preview = {}
        InternalCreateMapPreview(preview, root)
        assert(moho.ui_map_preview_methods.SetTexture(preview, file))
        place(preview, 220, 10, 40, 40, 1)
        local arrow = {}
        _c_CreateCursor(arrow)
        SetCursor(arrow)
        moho.cursor_methods.SetNewTexture(arrow, file, 0, 0)
        picture('/film', 10, 100, 40, 40)
    )");
    // A film is a texture that gets another image when the next one is of another size.
    auto& textures = renderer.texture_cache();
    const std::vector<u8> dark(4 * 4 * 4, 0);
    REQUIRE(textures.upload_rgba("/film", dark.data(), 4, 4));
    renderer.ui_dispatch().on_cursor_pos(280, 10);
    renderer.render_ui_only(ui.lua.raw(), &ui.registry);
    std::vector<u8> bright;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            bright.insert(bright.end(), {static_cast<u8>(x < 4 ? 0 : 255),
                                         static_cast<u8>(y < 4 ? 0 : 255), 255, 255});
    REQUIRE(textures.upload_rgba("/film", bright.data(), 8, 8));
    renderer.render_ui_only(ui.lua.raw(), &ui.registry);

    const auto seen = window.picture();
    REQUIRE(seen.width == 640);
    CHECK(strays(seen, 20, 20, 8, 8) == 0);
    CHECK(strays(seen, 40, 20, 80, 80) == 0);
    CHECK(strays(seen, 200, 20, 80, 80) == 0); // the scrollbar's ground
    for (u32 y : {20u, 60u, 100u})             // the eight pieces round a panel
        for (u32 x : {300u, 340u, 380u})
            if (x != 340 || y != 60) CHECK(strays(seen, x, y, 40, 40) == 0);
    CHECK(strays(seen, 440, 20, 80, 80) == 0); // the map in the lobby
    CHECK(strays(seen, 560, 20, 8, 8) == 0);   // the arrow
    CHECK(strays(seen, 20, 200, 80, 80) == 0); // the film

    // Two and a half pictures beside each other, one and a half below: the seams too.
    CHECK(strays(seen, 140, 20, 8, 8) == 0);
    CHECK(strays(seen, 148, 20, 8, 8) == 0);
    CHECK(seen.at(156, 20) == 0x0000ff); // the third, as large as the others, and cut off
    CHECK(seen.at(157, 20) == 0x0000ff);
    CHECK(seen.at(159, 20) != 0);
    CHECK(seen.at(160, 20) == 0);
    CHECK(seen.at(140, 28) == 0x0000ff); // and the second row
    CHECK(seen.at(140, 29) == 0x0000ff);
    CHECK(seen.at(140, 31) != 0);
    CHECK(seen.at(140, 32) == 0);

    renderer.font_cache().set_vfs(nullptr);
    textures.set_vfs(nullptr);
}

TEST_CASE("The outermost texels of an interface picture are not of the picture",
          "[ui][gpu]") {
    if (!GpuProbe::instance()) SKIP(GpuProbe::reason());
    vfs::VirtualFileSystem files;
    files.mount("/", std::make_unique<osc::test::FontMount>(
                         std::map<std::string, std::vector<char>>{
                             {"ring.tga", ringed(12, 10)},
                             {"side.tga", ringed(8, 5)},
                             {"top.tga", ringed(7, 6)}}),
                /*game_folder=*/true);
    RealWindow window(320, 200); // a pixel is a texel
    auto& renderer = window.renderer();
    renderer.init_ui_caches(&files);
    Interface ui;
    ui.lua.set_vfs(&files);
    ui.run(R"(
        place(root, 0, 0, 320, 200, 0)
        bitmap = moho.bitmap_methods
        function picture(left, top, border)
            local c = {}
            InternalCreateBitmap(c, root)
            bitmap.SetNewTexture(c, '/ring.tga', border)
            place(c, left, top, c.BitmapWidth(), c.BitmapHeight(), 1)
            return c
        end
        -- What a script is told is the file without its border, which is 1 if it says nothing.
        local whole_w, whole_h = GetTextureDimensions('/ring.tga', 0)
        assert(whole_w == 12 and whole_h == 10)
        for border = 1, 3 do
            local w, h = GetTextureDimensions('/ring.tga', border)
            assert(w == whole_w - 2 * border and h == whole_h - 2 * border)
            local c = picture(20 * border, 150, border)
            assert(c.BitmapWidth() == w and c.BitmapHeight() == h)
        end
        local c, w, h = picture(10, 10), GetTextureDimensions('/ring.tga')
        assert(w == whole_w - 2 and h == whole_h - 2)
        assert(c.BitmapWidth() == w and c.BitmapHeight() == h)
        local other = {}
        InternalCreateBitmap(other, root)
        bitmap.ShareTextures(other, picture(40, 10, 0))
        assert(other.BitmapWidth() == whole_w and other.BitmapHeight() == whole_h)
        assert(GetTextureDimensions('/none.tga') == nil)

        local tiled = picture(70, 10)
        bitmap.SetTiled(tiled, true)
        place(tiled, 70, 10, 2 * w, 2 * h, 1)

        -- Round a panel: as wide as the picture of the sides, as high as that of the top.
        local frame = {}
        InternalCreateBorder(frame, root)
        moho.border_methods.SetNewTextures(frame, nil, nil, '/ring.tga')
        assert(frame.BorderWidth() == 0 and frame.BorderHeight() == 0)
        moho.border_methods.SetNewTextures(frame, '/side.tga', '/top.tga', '/ring.tga',
                                           '/ring.tga', '/ring.tga', '/ring.tga')
        assert(frame.BorderWidth() == GetTextureDimensions('/side.tga'))
        local _, top = GetTextureDimensions('/top.tga')
        assert(frame.BorderHeight() == top)
        place(frame, 120, 10, 6 + 5 + 6, 4 + 3 + 4, 1) -- the sides and the top as in their files

        local bar = {}
        InternalCreateScrollbar(bar, root, 'Vert')
        moho.scrollbar_methods.SetNewTextures(bar, '/ring.tga')
        place(bar, 200, 10, w, h, 1)
    )");
    renderer.render_ui_only(ui.lua.raw(), &ui.registry);
    const auto seen = window.picture();
    /// How many pixels of the place are not the blue of the picture.
    const auto others = [&](u32 left, u32 top, u32 width, u32 height) {
        int count = 0;
        for (u32 y = top; y < top + height; ++y)
            for (u32 x = left; x < left + width; ++x) count += seen.at(x, y) != 0x0000ff;
        return count;
    };
    CHECK(others(10, 10, 10, 8) == 0);
    CHECK(seen.at(20, 10) == 0);  // and it is no larger
    CHECK(seen.at(10, 18) == 0);
    CHECK(seen.at(40, 10) == 0xff00ff); // asked for all of the file, with the ring
    CHECK(seen.at(51, 19) == 0xff00ff);
    CHECK(others(41, 11, 10, 8) == 0);
    CHECK(others(70, 10, 20, 16) == 0);
    CHECK(others(200, 10, 10, 8) == 0);
    CHECK(others(120, 10, 17, 4) == 0);  // the top of the panel, its corners included
    CHECK(others(120, 10, 6, 11) == 0);  // and its left side
    CHECK(seen.at(128, 15) == 0);
    renderer.font_cache().set_vfs(nullptr);
    renderer.texture_cache().set_vfs(nullptr);
}

TEST_CASE("A tiled picture is one quad for each tile, the last ones cut off", "[ui]") {
    renderer::UIQuad whole{};
    whole.clip = {0, 0, 1000, 1000};
    const auto place = [&](f32 left, f32 top, f32 width, f32 height) {
        whole.inst = {{left, top, width, height}, {0, 0, 1, 1}, {1, 1, 1, 1}};
    };
    place(10, 20, 25, 9);
    std::vector<renderer::UIQuad> tiles;
    renderer::append_tiles(tiles, whole, 10, 6);
    REQUIRE(tiles.size() == 3 * 2);
    f32 area = 0;
    for (const auto& tile : tiles) {
        const auto& [x, y, w, h] = tile.inst.rect;
        CHECK(x >= 10);
        CHECK(y >= 20);
        CHECK(x + w <= 35);
        CHECK(y + h <= 29);
        // It shows as much of the picture as it is large, and never more than all.
        CHECK(tile.inst.uv[2] == w / 10);
        CHECK(tile.inst.uv[3] == h / 6);
        area += w * h;
    }
    CHECK(area == 25 * 9);

    // Only what can be seen: of a million tiles, those on the screen.
    tiles.clear();
    place(-3000, -3000, 10000, 10000);
    renderer::append_tiles(tiles, whole, 10, 10);
    CHECK(tiles.size() == 100 * 100);

    // No size, no tiles, and no endless loop.
    tiles.clear();
    renderer::append_tiles(tiles, whole, 0, 10);
    CHECK(tiles.empty());
}

TEST_CASE("No script destroys the root of the interface", "[ui]") {
    Interface user;
    user.run(R"(
        local methods, before, after = moho.control_methods, {}, {}
        InternalCreateGroup(before, root)
        methods.Destroy(root)
        InternalCreateGroup(after, GetFrame(0))
        assert(methods.GetParent(before) == root and methods.GetParent(after) == root)
        methods.Destroy(before)
        assert(methods.GetParent(before) == nil and methods.GetParent(after) == root)
    )");
}

TEST_CASE("SyncPlayableRect names the part of the map for every camera", "[ui]") {
    Interface ui;
    CHECK_FALSE(ui.registry.playable_rect());
    ui.run("SyncPlayableRect({x0 = 16, y0 = 32, x1 = 240, y1 = 224})");
    REQUIRE(ui.registry.playable_rect());
    CHECK(ui.registry.playable_rect()->z0 == 32);
    CHECK(ui.registry.playable_rect()->x1 == 240);
    // Nothing is left of this one. It is said, and the rest of the sync goes on.
    osc::test::LogLines log;
    ui.run("SyncPlayableRect({x0 = 5, y0 = 5, x1 = 5, y1 = 9}) went_on = true assert(went_on)");
    CHECK(ui.registry.playable_rect()->x0 == 16);
    CHECK(log.naming("invalid playable rect", "(5, 5) to (5, 9)") == 1);
}

TEST_CASE("An overlay buffer keeps its content when it grows", "[ui][gpu]") {
    if (!osc::test::GpuProbe::instance()) SKIP(osc::test::GpuProbe::reason());
    renderer::GrowingBuffer buffer;
    buffer.init(GpuProbe::instance()->allocator(), "test", sizeof(u32), 4);
    std::vector<u32> numbers(1000);
    std::iota(numbers.begin(), numbers.end(), 0u);
    CHECK(buffer.write(1, std::span<const u32>(numbers).first(4)) == 4);
    CHECK(buffer.reserve(1, 900) == 900);
    const auto* held = static_cast<const u32*>(buffer.data(1));
    for (u32 i = 0; i < 4; ++i) CHECK(held[i] == i);
    CHECK(buffer.write(1, std::span<const u32>(numbers)) == 1000);
    held = static_cast<const u32*>(buffer.data(1));
    CHECK(std::equal(numbers.begin(), numbers.end(), held));
    // The other frame has only what it was given to begin with.
    CHECK(buffer.fitting(0, 0, 10) == 4);
    CHECK(buffer.fitting(0, 3, 10) == 1);
    CHECK(buffer.fitting(0, 4, 10) == 0);
    buffer.destroy();
}

TEST_CASE("Every line that is asked for is projected", "[ui]") {
    renderer::OverlayRenderer overlay;
    // Across the middle of the picture, for a camera that leaves things as they are.
    std::array<f32, 16> identity{};
    identity[0] = identity[5] = identity[10] = identity[15] = 1.0f;
    for (int i = 0; i < 10000; ++i)
        overlay.queue_map_paint_line({-0.5f, 0, 0}, {0.5f, 0, 0}, {1, 1, 1, 1}, 0.1f);
    CHECK(overlay.project_map_paint_primitives(identity, 1600, 900).size() == 10000);
}
