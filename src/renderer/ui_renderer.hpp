#pragma once

#include "renderer/vk_types.hpp"
#include "renderer/texture_cache.hpp"
#include "renderer/font_cache.hpp"
#include "renderer/growing_buffer.hpp"
#include "renderer/ui_viewport.hpp"
#include "core/types.hpp"
#include "ui/ui_control.hpp"

#include <vulkan/vulkan.h>

#include <unordered_map>
#include <unordered_set>
#include <string>
#include <string_view>
#include <vector>

struct lua_State;

namespace osc::ui { class WorldView; }

namespace osc::renderer {

/// A rectangle beyond which nothing is drawn.
struct ClipRect {
    i32 x = 0;
    i32 y = 0;
    i32 w = 0;
    i32 h = 0;

    bool operator==(const ClipRect& o) const {
        return x == o.x && y == o.y && w == o.w && h == o.h;
    }
    bool operator!=(const ClipRect& o) const { return !(*this == o); }

    /// What both have in common, or w=0, h=0.
    static ClipRect intersect(const ClipRect& a, const ClipRect& b);
};

/// What the card gets for a quad.
struct UIInstance {
    f32 rect[4];   // x, y, w, h in pixels
    f32 uv[4];     // u0, v0, u1, v1
    f32 color[4];  // r, g, b, a
};

/// Quads that follow each other with the same texture and the same limits.
struct UIDrawGroup {
    VkDescriptorSet texture_ds = VK_NULL_HANDLE;
    ClipRect clip{};
    u32 instance_offset = 0;
    u32 instance_count = 0;
};

/// One quad of a UI frame, before batching.
struct UIQuad {
    UIInstance inst;
    VkDescriptorSet texture_ds = VK_NULL_HANDLE;
    ClipRect clip{};
    f32 depth = 0.0f;
};

/// A picture that repeats over `whole.inst.rect`, as one quad for each tile, and the last of a
/// row or column cut off (exe 0x00455150). One quad with a wrapping picture would mix the edges
/// of neighbours at each seam. `whole.inst.uv` is the picture; tiles outside `whole.clip` are
/// left out.
void append_tiles(std::vector<UIQuad>& quads, const UIQuad& whole, f32 tile_w,
                  f32 tile_h);

/// A picture above the text of a loading screen. Its size is in points: half its pixels makes
/// one pixel of it one of a Retina screen.
struct OverlayImage {
    VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
    f32 width = 0;
    f32 height = 0;
    f32 gap_below = 0;   ///< space between image and first text line
};

/// Goes through the controls, makes quads of them and draws these.
class UIRenderer {
public:
    void init(VkDevice device, VmaAllocator allocator);

    /// Once a frame.
    void update(lua_State* L, const ui::UIControlRegistry& registry,
                TextureCache& tex_cache, FontCache& font_cache,
                u32 viewport_w, u32 viewport_h,
                f32 mouse_x = 0, f32 mouse_y = 0);

    /// The next picture of each animation. In seconds.
    void advance_animations(lua_State* L, const ui::UIControlRegistry& registry,
                            f32 delta_time);

    /// A line of text in the middle, in place of what update() has made. For the loading
    /// screen, when there is no interface yet.
    void build_text_overlay(FontAtlas& atlas,
                            const std::vector<std::string>& lines,
                            f32 centre_x, f32 centre_y,
                            const f32 color[4], u32 viewport_w,
                            u32 viewport_h, i32 pointsize,
                            const OverlayImage* image = nullptr);

    /// A picture over the whole window, for the setup screen, which has no font to draw with.
    /// Then render_ui_only().
    void build_image_overlay(const OverlayImage& image, u32 viewport_w,
                             u32 viewport_h);

    /// The interface's pipeline has to be bound.
    void render(VkCommandBuffer cmd, VkPipelineLayout layout,
                const UIViewport& view);

    /// Forgets the size of the layout. build_image_overlay() sets it to that of its picture,
    /// which is in pixels, and the loading screen after it would be laid out by that.
    void reset_layout() { layout_w_ = 0; layout_h_ = 0; }

    f32 layout_width() const { return layout_w_; }
    f32 layout_height() const { return layout_h_; }

    void destroy(VkDevice device, VmaAllocator allocator);

    void set_frame_index(u32 fi) { fi_ = fi; }

    u32 quad_count() const { return static_cast<u32>(quads_.size()); }
    /// The frame's quads in drawing order. Without a device update() still collects them,
    /// except those that need a texture.
    const std::vector<UIQuad>& quads() const { return quads_; }

    /// The value of a lazy variable. 0 if it could not be worked out, and then `failed` is
    /// true. That happens when a layout has fixed fewer than four of the six.
    static f32 read_lazyvar(lua_State* L, int table_idx, const char* field,
                            bool* failed = nullptr);

    /// 0xAARRGGBB as four numbers 0..1.
    static void argb_to_rgba(u32 argb, f32 out[4]);

    /// For tests.
    static ClipRect intersect_clips(const ClipRect& a, const ClipRect& b) {
        return ClipRect::intersect(a, b);
    }

private:
    /// By depth, to the card, and into groups. For update() and build_text_overlay().
    void finalize_quads();

    /// With its children.
    void collect_control(lua_State* L, ui::UIControl* ctrl,
                         TextureCache& tex_cache, FontCache& font_cache,
                         u32 vp_w, u32 vp_h, const ClipRect& parent_clip);

    /// A line of text.
    void emit_text_quads(ui::UIControl* ctrl, FontCache& font_cache,
                         f32 left, f32 top, f32 width, f32 height, f32 depth,
                         const ClipRect& clip);

    /// One line of glyphs from `pen`, for every kind of text control. Stops at the first glyph
    /// that would cross `max_right`. Returns where the pen ended up, which is `pen` plus
    /// FontAtlas::advance(text).
    f32 emit_glyph_run(FontAtlas& atlas, std::string_view text, f32 pen,
                       f32 baseline_y, const f32 color[4], bool drop_shadow,
                       f32 depth, f32 max_right, const ClipRect& clip);

    /// A rectangle of one colour.
    void emit_rect(TextureCache& tex_cache, u32 argb, f32 alpha, f32 left, f32 top,
                   f32 width, f32 height, f32 depth, const ClipRect& clip);

    /// A field: background, text, caret.
    void emit_edit_quads(ui::UIControl* ctrl, TextureCache& tex_cache,
                         FontCache& font_cache,
                         f32 left, f32 top, f32 width, f32 height, f32 depth,
                         const ClipRect& clip);

    /// A list: its rows, and the one that is selected.
    void emit_itemlist_quads(lua_State* L, ui::UIControl* ctrl,
                             TextureCache& tex_cache,
                             FontCache& font_cache,
                             f32 left, f32 top, f32 width, f32 height,
                             f32 depth, const ClipRect& clip);

    void emit_scrollbar_quads(lua_State* L, ui::UIControl* ctrl,
                              TextureCache& tex_cache,
                              f32 left, f32 top, f32 width, f32 height,
                              f32 depth, const ClipRect& clip);

    /// A world view's drag-selection rectangle, as part of the view.
    void emit_selection_box(const ui::WorldView& view, TextureCache& tex_cache,
                            f32 depth, const ClipRect& clip);

    /// The mouse's pointer, over everything.
    void emit_cursor_quad(lua_State* L, TextureCache& tex_cache,
                          u32 vp_w, u32 vp_h, const ClipRect& viewport_clip);

    GrowingBuffer instances_;
    u32 fi_ = 0;

    using QuadEntry = UIQuad;
    std::vector<QuadEntry> quads_;
    std::vector<UIDrawGroup> groups_;

    // Counts why controls are not seen, with OSC_HUD_CENSUS=1. One that is outside the window
    // or has no size is drawn like any other, so nothing else would tell.
    struct Census {
        u32 visited = 0, hidden = 0, noref = 0, tex_miss = 0;
        u32 offscreen = 0, zero_size = 0, lazy_fail = 0, zero_alpha = 0;
        u32 tiled = 0;
    };
    Census* collect_census_ = nullptr;
    bool world_shown_ = false; ///< the main view is up, this frame
    f32 mouse_x_ = 0;
    f32 mouse_y_ = 0;
    /// The arrow that was drawn last.
    struct Arrow {
        std::string texture;
        f32 width = 0, height = 0, hotspot_x = 0, hotspot_y = 0;
    } arrow_;
    f32 layout_w_ = 0;  // root frame dims captured in update() (layout space)
    f32 layout_h_ = 0;
    // Pictures that are not there, already logged (one info line each)
    std::unordered_set<std::string> missing_logged_;
    // The texture of each movie shown, by its key, and the last frame that drew it. A film is
    // some megabytes, and each match has one of its own.
    std::unordered_map<std::string, u64> movie_textures_;
    u64 frame_ = 0;
    // Films that the log has named already
    std::unordered_set<const void*> movie_draw_logged_;
    // And those whose parents it has named
    std::unordered_set<const void*> movie_layout_logged_;
};

} // namespace osc::renderer
