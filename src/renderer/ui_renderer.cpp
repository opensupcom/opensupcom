#include "core/profiler.hpp"
#include "core/utf8.hpp"
#include "renderer/ui_renderer.hpp"
#include "renderer/draw_counter.hpp"
#include "ui/control_layout.hpp"
#include "ui/edit_control.hpp"
#include "ui/scrolling.hpp"
#include "ui/world_view.hpp"

#include <spdlog/spdlog.h>
#include <vk_mem_alloc.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <utility>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::renderer {

ClipRect ClipRect::intersect(const ClipRect& a, const ClipRect& b) {
    i32 x0 = std::max(a.x, b.x);
    i32 y0 = std::max(a.y, b.y);
    i32 x1 = std::min(a.x + a.w, b.x + b.w);
    i32 y1 = std::min(a.y + a.h, b.y + b.h);
    if (x1 <= x0 || y1 <= y0) return {0, 0, 0, 0};
    return {x0, y0, x1 - x0, y1 - y0};
}

/// From parts of a picture to parts of its file, whose outermost `border` texels at each side
/// are for the filter alone (exe 0x00448c30, 0x00447520).
static void place_in_file(f32 uv[4], const GPUTexture& file, i32 border) {
    if (border == 0 || file.width == 0 || file.height == 0) return;
    const auto edge = static_cast<f32>(border);
    for (int i = 0; i < 4; ++i) {
        const auto size = static_cast<f32>(i % 2 ? file.height : file.width);
        uv[i] = (edge + uv[i] * (size - 2 * edge)) / size;
    }
}

void append_tiles(std::vector<UIQuad>& quads, const UIQuad& whole, f32 tile_w,
                  f32 tile_h) {
    const auto& [left, top, width, height] = whole.inst.rect;
    const auto& [u0, v0, u1, v1] = whole.inst.uv;
    if (!(tile_w > 0) || !(tile_h > 0)) return;
    const auto range = [](f32 from, f32 size, f32 tile, i32 clip_from, i32 clip_size) {
        const f32 first = std::floor((static_cast<f32>(clip_from) - from) / tile);
        const f32 end = std::ceil((static_cast<f32>(clip_from + clip_size) - from) / tile);
        return std::pair{static_cast<i64>(std::max(first, 0.0f)),
                         static_cast<i64>(std::min(end, std::ceil(size / tile)))};
    };
    const auto [x0, x1] = range(left, width, tile_w, whole.clip.x, whole.clip.w);
    const auto [y0, y1] = range(top, height, tile_h, whole.clip.y, whole.clip.h);
    for (i64 x = x0; x < x1; ++x) {
        for (i64 y = y0; y < y1; ++y) {
            const f32 dx = static_cast<f32>(x) * tile_w, dy = static_cast<f32>(y) * tile_h;
            const f32 w = std::min(tile_w, width - dx), h = std::min(tile_h, height - dy);
            if (!(w > 0) || !(h > 0)) continue;
            UIQuad& tile = quads.emplace_back(whole);
            tile.inst.rect[0] = left + dx;
            tile.inst.rect[1] = top + dy;
            tile.inst.rect[2] = w;
            tile.inst.rect[3] = h;
            tile.inst.uv[2] = u0 + (u1 - u0) * (w / tile_w);
            tile.inst.uv[3] = v0 + (v1 - v0) * (h / tile_h);
        }
    }
}

void UIRenderer::init(VkDevice /*device*/, VmaAllocator allocator) {
    // One quad is one glyph, so a full FAF lobby is thousands of them.
    instances_.init(allocator, "Interface quads", sizeof(UIInstance), 4096);
}

/// For the census: does this lazy variable have a fixed value or a function? When a layout
/// cannot be worked out one has to know which are fixed. Older scripts keep the function in
/// `compute` and newer ones of FAF in [4], so it is fixed only if both are empty.
static bool lazyvar_is_pinned(lua_State* L, int table_idx, const char* field) {
    bool pinned = false;
    lua_pushstring(L, field);
    lua_rawget(L, table_idx);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "compute");
        lua_rawget(L, -2);
        const bool named_empty = lua_isnil(L, -1);
        lua_pop(L, 1);
        lua_rawgeti(L, -1, 4);
        const bool slot_empty = lua_isnil(L, -1);
        lua_pop(L, 1);
        pinned = named_empty && slot_empty;
    }
    lua_pop(L, 1);
    return pinned;
}

f32 UIRenderer::read_lazyvar(lua_State* L, int table_idx, const char* field,
                             bool* failed) {
    if (failed) *failed = false;
    if (table_idx < 0) table_idx = lua_gettop(L) + table_idx + 1;

    lua_pushstring(L, field);
    lua_rawget(L, table_idx); // get LazyVar table
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return 0.0f;
    }

    // The value that was worked out last is at [1], and nil when it is no longer valid. Reading
    // it there saves the call, of which there would be thousands in a frame.
    lua_rawgeti(L, -1, 1);
    if (lua_isnumber(L, -1)) {
        f32 cached = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 2); // cached value + LazyVar table
        return cached;
    }
    lua_pop(L, 1); // nil/non-number cache — fall through and evaluate

    // Otherwise it is called.
    lua_pushvalue(L, -1); // push LazyVar table as the function to call
    if (lua_pcall(L, 0, 1, 0) != 0) {
        // It could not be worked out, mostly because the layout has not fixed four of the six.
        // The 0 is not a place, so it is said.
        if (failed) *failed = true;
        lua_pop(L, 2); // error msg + LazyVar table
        return 0.0f;
    }

    f32 val = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 2); // result + LazyVar table
    return val;
}

void UIRenderer::argb_to_rgba(u32 argb, f32 out[4]) {
    out[0] = static_cast<f32>((argb >> 16) & 0xFF) / 255.0f; // R
    out[1] = static_cast<f32>((argb >> 8) & 0xFF) / 255.0f;  // G
    out[2] = static_cast<f32>((argb >> 0) & 0xFF) / 255.0f;  // B
    out[3] = static_cast<f32>((argb >> 24) & 0xFF) / 255.0f;  // A
}

void UIRenderer::emit_text_quads(ui::UIControl* ctrl, FontCache& font_cache,
                                  f32 left, f32 top, f32 width, f32 height,
                                  f32 depth, const ClipRect& clip) {
    const auto& text = ctrl->text_content();
    if (text.empty()) return;

    FontAtlas* atlas = font_cache.get(ctrl->font_family(),
                                      ctrl->font_pointsize());
    if (!atlas) return;

    // How opaque it is, the control says and not the colour (exe 0x007aa81d).
    f32 color[4];
    argb_to_rgba(ctrl->text_color(), color);
    color[3] = ctrl->alpha();

    f32 cursor_x = left;
    f32 baseline_y = top + atlas->metrics.ascent;

    // In the middle from top to bottom
    if (ctrl->centered_vertically()) {
        // What is centred is the part above the baseline without its internal leading, about a
        // capital letter, and not the line (exe 0x007aa669).
        baseline_y = top + (height + atlas->metrics.ascent -
                            atlas->metrics.internal_leading) * 0.5f;
    }

    // And from left to right
    f32 total_advance = 0.0f;
    if (ctrl->centered_horizontally()) {
        total_advance = atlas->advance(text);
        cursor_x = left + (width - total_advance) * 0.5f;
    }

    emit_glyph_run(*atlas, text, cursor_x, baseline_y, color,
                   ctrl->drop_shadow(), depth,
                   ctrl->clip_to_width() ? left + width
                                         : std::numeric_limits<f32>::max(),
                   clip);
}

f32 UIRenderer::emit_glyph_run(FontAtlas& atlas, std::string_view text,
                               f32 pen, f32 baseline_y, const f32 color[4],
                               bool drop_shadow, f32 depth, f32 max_right,
                               const ClipRect& clip) {
    for (size_t pos = 0; pos < text.size();) {
        const auto& gi = atlas.glyph(utf8::next(text, pos));
        if (gi.page) { // a space is in none
            const f32 gx = pen + gi.x_offset;
            if (gx + gi.width > max_right) break;

            QuadEntry entry{};
            entry.texture_ds = gi.page;
            entry.clip = clip;
            entry.inst.rect[0] = gx;
            entry.inst.rect[1] = baseline_y + gi.y_offset;
            entry.inst.rect[2] = gi.width;
            entry.inst.rect[3] = gi.height;
            entry.inst.uv[0] = gi.u0;
            entry.inst.uv[1] = gi.v0;
            entry.inst.uv[2] = gi.u1;
            entry.inst.uv[3] = gi.v1;
            std::memcpy(entry.inst.color, color, sizeof(f32) * 4);
            entry.depth = depth + 0.01f; // text slightly above background

            if (drop_shadow) {
                QuadEntry shadow = entry;
                shadow.inst.rect[0] += 1.0f;
                shadow.inst.rect[1] += 1.0f;
                shadow.inst.color[0] = 0.0f;
                shadow.inst.color[1] = 0.0f;
                shadow.inst.color[2] = 0.0f;
                shadow.inst.color[3] = color[3]; // as the text (0x7aa6df)
                shadow.depth = depth + 0.005f; // shadow behind text
                quads_.push_back(shadow);
            }
            quads_.push_back(entry);
        }
        pen += gi.x_advance;
    }
    return pen;
}

void UIRenderer::emit_edit_quads(ui::UIControl* ctrl, TextureCache& tex_cache,
                                  FontCache& font_cache,
                                  f32 left, f32 top, f32 width, f32 height,
                                  f32 depth, const ClipRect& clip) {
    const f32 alpha = ctrl->alpha();
    const auto rect = [&](f32 x, f32 y, f32 w, f32 h, u32 argb, f32 a, f32 z) {
        emit_rect(tex_cache, argb | 0xff000000u, a, x, y, w, h, z, clip);
    };
    const auto color_alpha = [&](u32 argb) {
        return static_cast<f32>(argb >> 24) / 255.0f * alpha;
    };

    if (ctrl->bg_visible())
        rect(left, top, width, height, ctrl->background_color(),
             color_alpha(ctrl->background_color()), depth - 0.001f);

    FontAtlas* atlas = font_cache.get(ctrl->font_family(),
                                      ctrl->font_pointsize());
    if (!atlas) return;

    // CMauiEdit::Render (exe 0x00796db0): the shown stretch of the text in three runs, the
    // middle one being the selection in its own colours on a filled rectangle, then the caret.
    // Everything starts at the control's edge.
    const std::string& text = ctrl->text_content();
    const i32 first = ctrl->edit_scroll();
    const i32 last = first + ui::edit::visible_count(*ctrl, width);
    const i32 sel_begin = std::clamp(ctrl->edit_sel_begin(), first, last);
    const i32 sel_end = std::clamp(ctrl->edit_sel_end(), sel_begin, last);
    const f32 line = atlas->metrics.ascent + atlas->metrics.descent;
    const f32 baseline = top + atlas->metrics.ascent;

    f32 pen = left;
    const auto emit_run = [&](i32 from, i32 to, u32 argb) {
        f32 color[4];
        argb_to_rgba(argb, color);
        color[3] *= alpha;
        pen = emit_glyph_run(*atlas, utf8::substr(text, from, to - from), pen,
                             baseline, color, ctrl->drop_shadow(), depth,
                             std::numeric_limits<f32>::max(), clip);
    };
    const auto run_width = [&](i32 from, i32 to) {
        return atlas->advance(utf8::substr(text, from, to - from));
    };
    emit_run(first, sel_begin, ctrl->foreground_color());
    if (sel_end > sel_begin) {
        if (ctrl->bg_visible())
            rect(pen, top, run_width(sel_begin, sel_end), height,
                 ctrl->highlight_bg_color(),
                 color_alpha(ctrl->highlight_bg_color()), depth);
        emit_run(sel_begin, sel_end, ctrl->highlight_fg_color());
    }
    emit_run(sel_end, last, ctrl->foreground_color());

    const i32 caret = ctrl->caret_position();
    if (ctrl->caret_visible() && caret >= first && caret <= last)
        rect(left + run_width(first, caret), top, 1.0f, line,
             ctrl->caret_color(), ctrl->caret_alpha() / 255.0f * alpha,
             depth + 0.02f);
}

void UIRenderer::emit_rect(TextureCache& tex_cache, u32 argb, f32 alpha, f32 left,
                           f32 top, f32 width, f32 height, f32 depth,
                           const ClipRect& clip) {
    QuadEntry q{};
    q.texture_ds = tex_cache.fallback_descriptor();
    q.clip = clip;
    q.depth = depth;
    q.inst.rect[0] = left;
    q.inst.rect[1] = top;
    q.inst.rect[2] = width;
    q.inst.rect[3] = height;
    q.inst.uv[2] = q.inst.uv[3] = 1.0f;
    argb_to_rgba(argb, q.inst.color);
    q.inst.color[3] *= alpha;
    quads_.push_back(q);
}

void UIRenderer::emit_itemlist_quads(lua_State* L, ui::UIControl* ctrl,
                                      TextureCache& tex_cache,
                                      FontCache& font_cache,
                                      f32 left, f32 top, f32 width, f32 height,
                                      f32 depth, const ClipRect& clip) {
    const f32 alpha = ctrl->alpha();
    emit_rect(tex_cache, ctrl->item_bg_color(), alpha, left, top, width, height,
              depth - 0.001f, clip);

    // CMauiItemList::Draw (exe 0x007a0fe0). A row's bar is as high as the text and leaves the
    // leading free; the selection's covers the mouse's, but the text under the mouse is in the
    // mouse's colour.
    const f32 row_height = ui::item_row_height(*ctrl);
    const f32 bar_height = row_height - ctrl->font_external_leading();
    const i32 visible = ui::item_visible_rows(L, *ctrl);
    const i32 first = ctrl->scroll_top();
    const auto row_y = [&](i32 row) {
        return top + static_cast<f32>(row - first) * row_height;
    };
    const auto bar = [&](i32 row, u32 color) {
        if (row >= first && row < first + visible)
            emit_rect(tex_cache, color, alpha, left, row_y(row), width, bar_height,
                      depth, clip);
    };
    const i32 under_mouse = ctrl->show_mouseover() ? ctrl->mouseover_row() : -1;
    const i32 selected = ctrl->show_selection() ? ctrl->selection() : -1;
    bar(under_mouse, ctrl->item_mo_bg_color());
    bar(selected, ctrl->item_sel_bg_color());

    FontAtlas* atlas = font_cache.get(ctrl->font_family(),
                                      ctrl->font_pointsize());
    if (!atlas) return;
    for (i32 row = first; row < first + visible; ++row) {
        f32 color[4];
        argb_to_rgba(row == under_mouse ? ctrl->item_mo_fg_color()
                     : row == selected  ? ctrl->item_sel_fg_color()
                                        : ctrl->item_fg_color(), color);
        color[3] *= alpha;
        emit_glyph_run(*atlas, ctrl->items()[row], left,
                       row_y(row) + atlas->metrics.ascent, color, false, depth,
                       left + width, clip);
    }
}

void UIRenderer::emit_scrollbar_quads(lua_State* L, ui::UIControl* ctrl,
                                       TextureCache& tex_cache,
                                       f32 left, f32 top, f32 width, f32 height,
                                       f32 depth, const ClipRect& clip) {
    const bool vertical = ctrl->scroll_axis() != "Horz";
    const auto piece = [&](const GPUTexture* tex, f32 from, f32 to, f32 z) {
        if (!tex || !(to > from)) return;
        QuadEntry q{};
        q.texture_ds = tex_cache.clamped_descriptor(*tex);
        q.clip = clip;
        q.depth = z;
        q.inst.rect[0] = vertical ? left : from;
        q.inst.rect[1] = vertical ? from : top;
        q.inst.rect[2] = vertical ? width : to - from;
        q.inst.rect[3] = vertical ? to - from : height;
        q.inst.uv[2] = q.inst.uv[3] = 1.0f;
        place_in_file(q.inst.uv, *tex, ui::kPictureBorder);
        q.inst.color[0] = q.inst.color[1] = q.inst.color[2] = 1.0f;
        q.inst.color[3] = ctrl->alpha();
        quads_.push_back(q);
    };
    const auto texture = [&](const std::string& path) {
        return path.empty() ? nullptr : tex_cache.get(path);
    };
    const f32 lo = vertical ? top : left;
    const f32 hi = vertical ? top + height : left + width;
    piece(texture(ctrl->sb_bg_texture()), lo, hi, depth - 0.001f);

    // CMauiScrollbar::Draw (exe 0x007a7dd0): no thumb without all three parts. The two ends
    // keep their size, so a thumb shorter than both is drawn as just them, centred on where it
    // is.
    const GPUTexture* head = texture(ctrl->sb_thumb_top());
    const GPUTexture* tail = texture(ctrl->sb_thumb_bot());
    const GPUTexture* middle = texture(ctrl->sb_thumb_mid());
    if (!head || !tail || !middle) return;
    auto thumb = ui::scroll_thumb(
        ui::scroll_values(L, ctrl->scrollable_ref(), ctrl->scroll_axis()), lo, hi);
    thumb.from = std::floor(thumb.from);
    thumb.to = std::floor(thumb.to);
    const auto length = [&](const GPUTexture& t) {
        return static_cast<f32>(vertical ? t.height : t.width) - 2.0f * ui::kPictureBorder;
    };
    const f32 head_length = length(*head), tail_length = length(*tail);
    if (head_length + tail_length >= thumb.to - thumb.from) {
        const f32 centre = (thumb.from + thumb.to) * 0.5f;
        thumb = {centre - head_length, centre + tail_length};
    }
    piece(head, thumb.from, thumb.from + head_length, depth);
    piece(tail, thumb.to - tail_length, thumb.to, depth);
    piece(middle, thumb.from + head_length, thumb.to - tail_length, depth);
}

void UIRenderer::emit_selection_box(const ui::WorldView& view,
                                    TextureCache& tex_cache, f32 depth,
                                    const ClipRect& clip) {
    if (!view.selection_box()) return;
    const auto [x0, y0, x1, y1] = *view.selection_box();
    // A dark veil, then a frame two pixels wide centred on the edges, with the corners in the
    // horizontal strips so nothing blends twice (exe 0x0086ac30).
    constexpr u32 kVeil = 0x30000000, kFrame = 0xa0ffffff;
    const f32 w = x1 - x0, h = y1 - y0;
    const auto rect = [&](u32 argb, f32 rx, f32 ry, f32 rw, f32 rh) {
        emit_rect(tex_cache, argb, 1.0f, rx, ry, rw, rh, depth, clip);
    };
    rect(kVeil, x0, y0, w, h);
    rect(kFrame, x0 - 1, y0 - 1, w + 2, 2);
    rect(kFrame, x0 - 1, y1 - 1, w + 2, 2);
    rect(kFrame, x0 - 1, y0 + 1, 2, h - 2);
    rect(kFrame, x1 - 1, y0 + 1, 2, h - 2);
}

void UIRenderer::collect_control(lua_State* L, ui::UIControl* ctrl,
                                 TextureCache& tex_cache,
                                 FontCache& font_cache,
                                 u32 vp_w, u32 vp_h,
                                 const ClipRect& parent_clip) {
    if (!ctrl) return;
    // -- The census --
    // Why controls are drawn or not, by their textures.
    if (collect_census_) {
        collect_census_->visited++;
        if (ctrl->hidden()) {
            collect_census_->hidden++;
            // By the texture, because these rarely have a name.
            if (collect_census_->hidden <= 16)
                spdlog::debug("  census hidden: '{}' tex='{}' type={}",
                              ctrl->name(), ctrl->texture_path(),
                              static_cast<int>(ctrl->control_type()));
        }
    }
    if (ctrl->destroyed()) return;
    // Each control says for itself whether it is hidden. SetHidden tells the children by
    // OnHide, and a child may stay visible, as the cells of a Grid.
    if (ctrl->hidden()) {
        for (auto* child : ctrl->children())
            collect_control(L, child, tex_cache, font_cache, vp_w, vp_h,
                            parent_clip);
        return;
    }
    // Counted, because a frame gets slower with it.
    ::osc::Profiler::instance().count("ui controls drawn");

    // The control's table.
    int ref = ctrl->lua_table_ref();
    if (ref < 0) {
        if (collect_census_) collect_census_->noref++;
        for (auto* child : ctrl->children())
            collect_control(L, child, tex_cache, font_cache, vp_w, vp_h,
                            parent_clip);
        return;
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return;
    }

    int tbl_idx = lua_gettop(L);

    // Where it is.
    bool fl = false, ft = false, fr = false, fb = false, fw = false, fh = false;
    f32 left = read_lazyvar(L, tbl_idx, "Left", &fl);
    f32 top = read_lazyvar(L, tbl_idx, "Top", &ft);
    f32 right = read_lazyvar(L, tbl_idx, "Right", &fr);
    f32 bottom = read_lazyvar(L, tbl_idx, "Bottom", &fb);
    f32 width = read_lazyvar(L, tbl_idx, "Width", &fw);
    f32 height = read_lazyvar(L, tbl_idx, "Height", &fh);
    f32 depth = read_lazyvar(L, tbl_idx, "Depth");
    bool lz_fail = fl || ft || fr || fb || fw || fh;

    // The edges count, and width and height only where an edge is missing. A layout may set
    // more than it needs to: FAF's construction panel sets left, right and a width that does
    // not fit, and in retail the edges win. An edge that failed is 0 and does not count.
    width = ui::resolve_extent(left, right, !fl, !fr, width);
    height = ui::resolve_extent(top, bottom, !ft, !fb, height);

    // A picture whose edges have changed places is drawn all the same, turned over: the
    // original hands the four of them to the batcher as they are (exe 0x00787e60, 0x00454e20).
    // The shares behind the lines of FAF's graph of the scores have their bottom above their
    // top.
    const bool picture = (!ctrl->texture_path().empty() || ctrl->has_solid_color()) &&
                         !ctrl->tiled() && !ctrl->video_decoder();
    const bool over_x = picture && !fl && !fr && right < left;
    const bool over_y = picture && !ft && !fb && bottom < top;
    if (over_x) { std::swap(left, right); width = right - left; }
    if (over_y) { std::swap(top, bottom); height = bottom - top; }

    // Has something to draw and is never seen: outside the window, or without a size. Only for
    // controls with a texture, because a group may well have no size.
    if (collect_census_ &&
        ctrl->texture_path().find("construct-panel") != std::string::npos) {
        spdlog::warn("  census PANEL-FILL tex='{}' rect=({:.0f},{:.0f}) "
                     "{:.0f}x{:.0f} depth={:.2f} alpha={:.2f} hidden={} "
                     "VISITED",
                     ctrl->texture_path(), left, top, width, height, depth,
                     ctrl->alpha(), ctrl->hidden());
    }

    if (collect_census_ && !ctrl->texture_path().empty()) {
        // In the units of the layout and not in pixels.
        const f32 lw = layout_w_ > 0.0f ? layout_w_ : static_cast<f32>(vp_w);
        const f32 lh = layout_h_ > 0.0f ? layout_h_ : static_cast<f32>(vp_h);
        // First those that could not be worked out, because they look as if they had no size.
        if (lz_fail) {
            collect_census_->lazy_fail++;
            if (collect_census_->lazy_fail <= 8) {
                // Which are fixed and which have failed. Four of the six have to be fixed. If a
                // bitmap's width and height have failed its texture has no size.
                static const char* kVars[6] = {"Left", "Top", "Right",
                                               "Bottom", "Width", "Height"};
                const bool raised[6] = {fl, ft, fr, fb, fw, fh};
                std::string pinned_list, raised_list;
                for (int i = 0; i < 6; ++i) {
                    if (lazyvar_is_pinned(L, tbl_idx, kVars[i])) {
                        if (!pinned_list.empty()) pinned_list += ',';
                        pinned_list += kVars[i];
                    }
                    if (raised[i]) {
                        if (!raised_list.empty()) raised_list += ',';
                        raised_list += kVars[i];
                    }
                }
                spdlog::warn("  census UNRESOLVABLE LAYOUT bitmap tex='{}' "
                             "bitmap={}x{} pinned=[{}] raised=[{}] — "
                             "control.lua's cycle needs 4 of 6 pinned; the "
                             "control cannot be placed",
                             ctrl->texture_path(), ctrl->bitmap_width(),
                             ctrl->bitmap_height(),
                             pinned_list.empty() ? "none" : pinned_list.c_str(),
                             raised_list.c_str());
            }
        }
        const bool degenerate = (width <= 0.0f || height <= 0.0f);
        const bool outside = (right <= 0.0f || bottom <= 0.0f ||
                              left >= lw || top >= lh);
        if (degenerate) {
            collect_census_->zero_size++;
            if (collect_census_->zero_size <= 8)
                // By the texture, because it has no name.
                spdlog::warn("  census ZERO-SIZE bitmap tex='{}' at "
                             "({:.0f},{:.0f}) {:.0f}x{:.0f} — laid out but "
                             "undrawable",
                             ctrl->texture_path(), left, top, width, height);
        } else if (outside) {
            collect_census_->offscreen++;
            if (collect_census_->offscreen <= 8)
                spdlog::warn("  census OFF-SCREEN bitmap '{}' tex='{}' rect "
                             "({:.0f},{:.0f})-({:.0f},{:.0f}) vs layout "
                             "{:.0f}x{:.0f} — drawn outside the window",
                             ctrl->name(), ctrl->texture_path(), left, top,
                             right, bottom, lw, lh);
        }
    }

    // A film: the edges count, because movie.lua sets its width and height to the film's own
    // size, and layouts set the edges.
    if (ctrl->video_decoder()) {
        if (right > left) { width = right - left; }
        if (bottom > top) { height = bottom - top; }
        if (movie_layout_logged_.insert(ctrl).second) {
            spdlog::debug("MovieControl: '{}' rect from edges "
                          "({:.0f},{:.0f})-({:.0f},{:.0f}) -> {:.0f}x{:.0f}",
                          ctrl->movie_filename(), left, top, right, bottom,
                          width, height);
        }
    }

    // What is seen of it. Children are not cut off at their parent, so this is for its own
    // pictures and text only.
    // A control whose layout is not complete yet can have a width that is no number.
    const auto whole = [](f32 value) { return std::abs(value) < 1e9f ? static_cast<i32>(value) : 0; };
    ClipRect self_clip =
        ClipRect::intersect(parent_clip, {whole(left), whole(top), whole(width), whole(height)});

    // Not seen itself, but its children may be.
    bool offscreen = (self_clip.w <= 0 || self_clip.h <= 0);

    // UIRP_UnderWorld and nothing else: drawn before the world, and the main view, which fills
    // the window, is drawn over it. The background of the minimap's window is one, in front of
    // which there would be no minimap.
    constexpr i32 UIRP_UNDER_WORLD = 1;
    if (world_shown_ && ctrl->render_pass() == UIRP_UNDER_WORLD)
        offscreen = true;

    // With a size.
    bool has_visual = false;
    QuadEntry entry{};
    f32 tile_w = 0, tile_h = 0; // of a picture that repeats

    if (!offscreen && width > 0 && height > 0) {
        // A film: its picture of now, if there is one.
        if (!has_visual && ctrl->video_decoder() && ctrl->movie_loaded() &&
            ctrl->video_decoder()->is_open() &&
            ctrl->video_decoder()->first_frame_ready()) {
            auto* dec = ctrl->video_decoder();
            char key[40];
            std::snprintf(key, sizeof(key), "__movie_%p",
                          static_cast<const void*>(ctrl));
            const GPUTexture* tex = tex_cache.upload_rgba(
                key, dec->rgba_data(), dec->width(), dec->height());
            if (tex) movie_textures_[key] = frame_;
            if (tex && ctrl->video_needs_upload()) {
                tex_cache.update_rgba(tex, dec->rgba_data(),
                                      dec->width(), dec->height());
                ctrl->set_video_needs_upload(false);
            }
            if (tex) {
                if (movie_draw_logged_.insert(ctrl).second) {
                    spdlog::info(
                        "MovieControl: drawing '{}' ({}x{} frame, playing={})",
                        ctrl->movie_filename(), dec->width(), dec->height(),
                        ctrl->movie_playing());
                }
                entry.texture_ds = tex_cache.clamped_descriptor(*tex);
                f32 a = ctrl->alpha();
                entry.inst.color[0] = 1.0f;
                entry.inst.color[1] = 1.0f;
                entry.inst.color[2] = 1.0f;
                entry.inst.color[3] = a;
                entry.inst.uv[0] = 0.0f; entry.inst.uv[1] = 0.0f;
                entry.inst.uv[2] = 1.0f; entry.inst.uv[3] = 1.0f;
                has_visual = true;
            }
        }

        if (!has_visual && !ctrl->texture_path().empty()) {
            // The picture of this moment, if it is an animation.
            std::string tex_path = ctrl->texture_path();
            if (ctrl->textures().size() > 1) {
                i32 frame = ctrl->current_frame();
                if (!ctrl->frame_pattern().empty()) {
                    i32 pi = ctrl->pattern_index();
                    i32 ps = static_cast<i32>(ctrl->frame_pattern().size());
                    if (pi >= 0 && pi < ps)
                        frame = ctrl->frame_pattern()[pi];
                }
                if (frame >= 0 && frame < static_cast<i32>(ctrl->textures().size()))
                    tex_path = ctrl->textures()[frame];
            }
            const GPUTexture* tex = tex_cache.get(tex_path);
            if (!tex && collect_census_) {
                collect_census_->tex_miss++;
                if (collect_census_->tex_miss <= 16)
                    spdlog::debug("  census tex-miss: '{}' path='{}' "
                                  "rect=({:.0f},{:.0f},{:.0f},{:.0f})",
                                  ctrl->name(), tex_path, left, top, width,
                                  height);
            }
            if (tex) {
                entry.texture_ds = tex_cache.clamped_descriptor(*tex);
                f32 cm[4];
                argb_to_rgba(ctrl->color_mask(), cm);
                cm[3] *= ctrl->alpha();
                std::memcpy(entry.inst.color, cm, sizeof(cm));
                const i32 border = ctrl->texture_border();
                const f32 picture_w = static_cast<f32>(tex->width) - 2.0f * border;
                const f32 picture_h = static_cast<f32>(tex->height) - 2.0f * border;
                if (ctrl->tiled() && picture_w > 0 && picture_h > 0) {
                    // The whole picture, whatever SetUV said (exe 0x00787f00).
                    tile_w = picture_w;
                    tile_h = picture_h;
                    entry.inst.uv[2] = entry.inst.uv[3] = 1.0f;
                    // How often it is repeated. Often in both directions means that it should
                    // have been stretched.
                    if (collect_census_) {
                        collect_census_->tiled++;
                        if (collect_census_->tiled <= 8)
                            spdlog::warn("  census TILED tex='{}' {:.0f}x{:.0f} "
                                         "over bitmap {}x{} -> repeats {:.1f}x{:.1f}",
                                         tex_path, width, height, tile_w, tile_h,
                                         width / tile_w, height / tile_h);
                    }
                } else {
                    entry.inst.uv[0] = ctrl->uv_u0();
                    entry.inst.uv[1] = ctrl->uv_v0();
                    entry.inst.uv[2] = ctrl->uv_u1();
                    entry.inst.uv[3] = ctrl->uv_v1();
                    if (over_x) std::swap(entry.inst.uv[0], entry.inst.uv[2]);
                    if (over_y) std::swap(entry.inst.uv[1], entry.inst.uv[3]);
                }
                place_in_file(entry.inst.uv, *tex, border);
                has_visual = true;
                // With an alpha of 0 it is drawn and not seen.
                if (collect_census_ && entry.inst.color[3] <= 0.01f) {
                    collect_census_->zero_alpha++;
                    if (collect_census_->zero_alpha <= 8)
                        spdlog::warn("  census ZERO-ALPHA bitmap tex='{}' "
                                     "alpha={:.3f} mask=0x{:08x} at "
                                     "({:.0f},{:.0f}) {:.0f}x{:.0f}",
                                     tex_path, ctrl->alpha(),
                                     ctrl->color_mask(), left, top,
                                     width, height);
                }
            } else if (tex_cache.missing(tex_path)) {
                // The engine's stand-in for a file it cannot load (exe 0x007886bc, 0x0078882b):
                // one colour, tinted like a picture.
                constexpr u32 kNoPicture = 0xffaaaa00;
                if (missing_logged_.insert(tex_path).second)
                    spdlog::info("no picture {}, a plain color takes its place",
                                 tex_path);
                entry.texture_ds = tex_cache.fallback_descriptor();
                f32 tint[4];
                argb_to_rgba(kNoPicture, entry.inst.color);
                argb_to_rgba(ctrl->color_mask(), tint);
                tint[3] *= ctrl->alpha();
                for (int i = 0; i < 4; ++i) entry.inst.color[i] *= tint[i];
                entry.inst.uv[2] = entry.inst.uv[3] = 1.0f;
                has_visual = true;
            }
        } else if (ctrl->has_solid_color()) {
            // One colour
            entry.texture_ds = tex_cache.fallback_descriptor();
            argb_to_rgba(ctrl->solid_color(), entry.inst.color);
            entry.inst.color[3] *= ctrl->alpha();
            entry.inst.uv[0] = 0.0f; entry.inst.uv[1] = 0.0f;
            entry.inst.uv[2] = 1.0f; entry.inst.uv[3] = 1.0f;
            has_visual = true;
        }

        if (ctrl->has_border_solid_color() && !has_visual) {
            entry.texture_ds = tex_cache.fallback_descriptor();
            argb_to_rgba(ctrl->border_solid_color(), entry.inst.color);
            entry.inst.color[3] *= ctrl->alpha();
            entry.inst.uv[0] = 0.0f; entry.inst.uv[1] = 0.0f;
            entry.inst.uv[2] = 1.0f; entry.inst.uv[3] = 1.0f;
            has_visual = true;
        }

        // A border of eight pieces
        if (!ctrl->border_tex_ul().empty()) {
            f32 bw = read_lazyvar(L, tbl_idx, "BorderWidth");
            f32 bh = read_lazyvar(L, tbl_idx, "BorderHeight");
            if (bw > 0 && bh > 0) {
                f32 alpha = ctrl->alpha();
                f32 white[4] = {1.0f, 1.0f, 1.0f, alpha};
                f32 full_uv[4] = {0.0f, 0.0f, 1.0f, 1.0f};

                auto emit_border_quad = [&](const std::string& tex_path,
                                            f32 qx, f32 qy, f32 qw, f32 qh) {
                    if (tex_path.empty()) return;
                    const GPUTexture* tex = tex_cache.get(tex_path);
                    if (!tex) return;
                    QuadEntry q{};
                    q.texture_ds = tex_cache.clamped_descriptor(*tex);
                    q.clip = parent_clip;
                    q.depth = depth - 0.001f; // border behind content
                    q.inst.rect[0] = qx; q.inst.rect[1] = qy;
                    q.inst.rect[2] = qw; q.inst.rect[3] = qh;
                    std::memcpy(q.inst.uv, full_uv, sizeof(full_uv));
                    place_in_file(q.inst.uv, *tex, ui::kPictureBorder);
                    std::memcpy(q.inst.color, white, sizeof(white));
                    quads_.push_back(q);
                };

                f32 inner_w = width - 2.0f * bw;
                f32 inner_h = height - 2.0f * bh;
                if (inner_w < 0) inner_w = 0;
                if (inner_h < 0) inner_h = 0;

                // The corners
                emit_border_quad(ctrl->border_tex_ul(), left,              top,               bw, bh);
                emit_border_quad(ctrl->border_tex_ur(), left + bw + inner_w, top,             bw, bh);
                emit_border_quad(ctrl->border_tex_ll(), left,              top + bh + inner_h, bw, bh);
                emit_border_quad(ctrl->border_tex_lr(), left + bw + inner_w, top + bh + inner_h, bw, bh);
                // The edges
                emit_border_quad(ctrl->border_tex_horiz(), left + bw, top,               inner_w, bh); // top
                emit_border_quad(ctrl->border_tex_horiz(), left + bw, top + bh + inner_h, inner_w, bh); // bottom
                emit_border_quad(ctrl->border_tex_vert(),  left,      top + bh,           bw, inner_h); // left
                emit_border_quad(ctrl->border_tex_vert(),  left + bw + inner_w, top + bh, bw, inner_h); // right
            }
        }

        if (has_visual) {
            entry.inst.rect[0] = left;
            entry.inst.rect[1] = top;
            entry.inst.rect[2] = width;
            entry.inst.rect[3] = height;
            entry.clip = parent_clip;
            entry.depth = depth;
            if (tile_w > 0) append_tiles(quads_, entry, tile_w, tile_h);
            else quads_.push_back(entry);
        }

        if (const auto* view = dynamic_cast<const ui::WorldView*>(ctrl))
            emit_selection_box(*view, tex_cache, depth, parent_clip);

        // A field for text
        if (ctrl->control_type() == ui::UIControl::ControlType::Edit) {
            emit_edit_quads(ctrl, tex_cache, font_cache, left, top, width,
                            height, depth, self_clip);
        }
        // A list
        else if (ctrl->control_type() == ui::UIControl::ControlType::ItemList) {
            emit_itemlist_quads(L, ctrl, tex_cache, font_cache, left, top, width,
                                height, depth, self_clip);
        }
        // A scrollbar
        else if (ctrl->control_type() == ui::UIControl::ControlType::Scrollbar) {
            emit_scrollbar_quads(L, ctrl, tex_cache, left, top, width, height,
                                  depth, self_clip);
        }
        // Text
        else if (!ctrl->text_content().empty()) {
            emit_text_quads(ctrl, font_cache, left, top, width, height, depth,
                            parent_clip);
        }

    }

    lua_pop(L, 1); // pop Lua table

    // The children, with the same limits as their parent, because they may reach beyond it, as
    // a drop-down list does.
    for (auto* child : ctrl->children()) {
        collect_control(L, child, tex_cache, font_cache, vp_w, vp_h,
                        parent_clip);
    }
}

void UIRenderer::update(lua_State* L, const ui::UIControlRegistry& registry,
                        TextureCache& tex_cache, FontCache& font_cache,
                        u32 viewport_w, u32 viewport_h,
                        f32 mouse_x, f32 mouse_y) {
    mouse_x_ = mouse_x;
    mouse_y_ = mouse_y;
    quads_.clear();
    groups_.clear();
    ++frame_;
    world_shown_ = std::any_of(
        registry.world_views().begin(), registry.world_views().end(),
        [](const ui::UIControl* c) {
            return !c->destroyed() && !c->hidden() &&
                   !static_cast<const ui::WorldView*>(c)->has_own_camera();
        });

    lua_pushstring(L, "__osc_root_frame");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return;
    }
    int root_tbl = lua_gettop(L);

    // The size of the layout, which is in points on a Retina screen. All quads are enlarged
    // when they are drawn.
    {
        f32 rl = read_lazyvar(L, root_tbl, "Left");
        f32 rt = read_lazyvar(L, root_tbl, "Top");
        f32 rr = read_lazyvar(L, root_tbl, "Right");
        f32 rb = read_lazyvar(L, root_tbl, "Bottom");
        f32 rw = read_lazyvar(L, root_tbl, "Width");
        f32 rh = read_lazyvar(L, root_tbl, "Height");
        if (rw <= 0 && rr > rl) rw = rr - rl;
        if (rh <= 0 && rb > rt) rh = rb - rt;
        layout_w_ = rw;
        layout_h_ = rh;
    }

    lua_pushstring(L, "_c_object");
    lua_rawget(L, root_tbl);
    auto* root = static_cast<ui::UIControl*>(lua_touserdata(L, -1));
    lua_pop(L, 2); // pop _c_object + root table

    if (!root) return;

    // All of them, within the window.
    ClipRect viewport_clip{0, 0, static_cast<i32>(viewport_w),
                           static_cast<i32>(viewport_h)};
    // Only with OSC_HUD_CENSUS=1, because it writes many lines. It tells whether something is
    // not drawn at all or drawn where nobody sees it.
    Census census;
    static const bool census_enabled = [] {
        const char* v = std::getenv("OSC_HUD_CENSUS");
        return v && *v && *v != '0';
    }();
    static u32 s_census_tick = 0;
    if (census_enabled && (++s_census_tick % 300) == 0)
        collect_census_ = &census;

    collect_control(L, root, tex_cache, font_cache, viewport_w, viewport_h,
                    viewport_clip);

    if (collect_census_) {
        spdlog::debug("HUD census: visited={} hidden={} noref={} tex_miss={} "
                      "offscreen={} zero_size={} lazy_fail={} zero_alpha={} tiled={} quads={}",
                      census.visited, census.hidden, census.noref,
                      census.tex_miss, census.offscreen, census.zero_size,
                      census.lazy_fail, census.zero_alpha, census.tiled,
                      quads_.size());
        // One warning with the sums.
        if (census.offscreen || census.zero_size || census.lazy_fail ||
            census.zero_alpha) {
            spdlog::warn("HUD census: {} bitmap(s) OFF-SCREEN, {} ZERO-SIZE, {} "
                         "with UNRESOLVABLE LAYOUT — laid out but cannot be "
                         "seen (debug logging names them)",
                         census.offscreen, census.zero_size, census.lazy_fail);
            if (census.zero_alpha)
                spdlog::warn("HUD census: {} textured bitmap(s) drawn at ZERO "
                             "ALPHA — emitted but fully transparent",
                             census.zero_alpha);
        }
        collect_census_ = nullptr;
    }

    // The film that ended. No frame that showed it is on its way any more.
    std::erase_if(movie_textures_, [&](const auto& movie) {
        if (frame_ - movie.second <= 2 * GrowingBuffer::FRAMES_IN_FLIGHT)
            return false;
        tex_cache.release(movie.first);
        return true;
    });

    // The mouse's pointer, over everything
    emit_cursor_quad(L, tex_cache, viewport_w, viewport_h, viewport_clip);

    finalize_quads();
}

void UIRenderer::finalize_quads() {
    if (quads_.empty()) return;

    // By depth, the lowest first.
    std::stable_sort(quads_.begin(), quads_.end(),
                     [](const QuadEntry& a, const QuadEntry& b) {
                         return a.depth < b.depth;
                     });

    // To the card.
    const u32 count =
        instances_.reserve(fi_, static_cast<u32>(quads_.size()));
    auto* dst = static_cast<UIInstance*>(instances_.data(fi_));
    if (count == 0) return; // no device: quads() is all there is

    for (u32 i = 0; i < count; i++) {
        dst[i] = quads_[i].inst;
    }

    // Those that follow each other with the same texture and the same limits are one draw.
    UIDrawGroup current{};
    current.texture_ds = quads_[0].texture_ds;
    current.clip = quads_[0].clip;
    current.instance_offset = 0;
    current.instance_count = 1;

    for (u32 i = 1; i < count; i++) {
        if (quads_[i].texture_ds == current.texture_ds &&
            quads_[i].clip == current.clip) {
            current.instance_count++;
        } else {
            groups_.push_back(current);
            current.texture_ds = quads_[i].texture_ds;
            current.clip = quads_[i].clip;
            current.instance_offset = i;
            current.instance_count = 1;
        }
    }
    groups_.push_back(current);
}

void UIRenderer::build_image_overlay(const OverlayImage& image, u32 viewport_w,
                                     u32 viewport_h) {
    quads_.clear();
    groups_.clear();

    if (image.descriptor_set == VK_NULL_HANDLE) return;
    if (viewport_w == 0 || viewport_h == 0) return;

    // The overlay is the whole layout of this frame, or that of an earlier interface would
    // count.
    layout_w_ = static_cast<f32>(viewport_w);
    layout_h_ = static_cast<f32>(viewport_h);

    const ClipRect clip{0, 0, static_cast<i32>(viewport_w),
                        static_cast<i32>(viewport_h)};

    QuadEntry e{};
    e.inst.rect[0] = 0.0f;
    e.inst.rect[1] = 0.0f;
    e.inst.rect[2] = static_cast<f32>(viewport_w);
    e.inst.rect[3] = static_cast<f32>(viewport_h);
    e.inst.uv[0] = 0.0f;
    e.inst.uv[1] = 0.0f;
    e.inst.uv[2] = 1.0f;
    e.inst.uv[3] = 1.0f;
    const f32 white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    std::memcpy(e.inst.color, white, sizeof(white));
    e.texture_ds = image.descriptor_set;
    e.clip = clip;
    e.depth = -1.0f;
    quads_.push_back(e);

    finalize_quads();
}

void UIRenderer::build_text_overlay(FontAtlas& atlas,
                                    const std::vector<std::string>& lines,
                                    f32 centre_x, f32 centre_y,
                                    const f32 color[4], u32 viewport_w,
                                    u32 viewport_h,
                                    [[maybe_unused]] i32 pointsize,
                                    const OverlayImage* image) {
    quads_.clear();
    groups_.clear();
    if (lines.empty()) return;

    const ClipRect clip{0, 0, static_cast<i32>(viewport_w),
                        static_cast<i32>(viewport_h)};

    // By the font's own height of a line.
    const f32 line_h = atlas.metrics.line_height > 0.0f
                           ? atlas.metrics.line_height
                           : atlas.metrics.ascent + atlas.metrics.descent;
    const f32 text_block = line_h * static_cast<f32>(lines.size());
    const f32 image_block =
        (image && image->descriptor_set) ? image->height + image->gap_below : 0.0f;
    // Picture and text together in the middle.
    const f32 block_top = centre_y - (image_block + text_block) * 0.5f;
    const f32 text_top = block_top + image_block;
    const f32 text_height = atlas.metrics.ascent + atlas.metrics.descent;

    if (image && image->descriptor_set && image->width > 0 &&
        image->height > 0) {
        QuadEntry e{};
        e.inst.rect[0] = centre_x - image->width * 0.5f;
        e.inst.rect[1] = block_top;
        e.inst.rect[2] = image->width;
        e.inst.rect[3] = image->height;
        e.inst.uv[0] = 0.0f; e.inst.uv[1] = 0.0f;
        e.inst.uv[2] = 1.0f; e.inst.uv[3] = 1.0f;
        const f32 white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        std::memcpy(e.inst.color, white, sizeof(white));
        e.texture_ds = image->descriptor_set;
        e.clip = clip;
        // Below the text.
        e.depth = -1.0f;
        quads_.push_back(e);
    }

    for (size_t li = 0; li < lines.size(); ++li) {
        const std::string& text = lines[li];
        if (text.empty()) continue;

        const f32 line_top = text_top + line_h * static_cast<f32>(li);
        const f32 baseline_y =
            line_top + (line_h - text_height) * 0.5f + atlas.metrics.ascent;
        emit_glyph_run(atlas, text, centre_x - atlas.advance(text) * 0.5f,
                       baseline_y, color, false, 0.0f,
                       std::numeric_limits<f32>::max(), clip);
    }

    finalize_quads();
}

void UIRenderer::render(VkCommandBuffer cmd, VkPipelineLayout layout,
                        const UIViewport& view) {
    // Now and then a line with the numbers, for reports that the interface cannot be seen.
    static u32 s_frame = 0;
    if ((++s_frame % 300) == 0) {
        u32 inst_total = 0;
        for (const auto& g : groups_) inst_total += g.instance_count;
        spdlog::debug("ui_render stats: groups={} instances={} buffer={}",
                      groups_.size(), inst_total,
                      instances_.buffer(fi_) != VK_NULL_HANDLE);
    }
    const VkBuffer buffer = instances_.buffer(fi_);
    if (groups_.empty() || !buffer) return;

    const f32 pixel_scale = view.pixel_scale;

    // The size of the layout.
    f32 push[2] = {view.push_w(), view.push_h()};
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 8, push);

    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &buffer, &offset);

    // To change it only when it is another one.
    ClipRect current_scissor{-1, -1, -1, -1};

    for (const auto& group : groups_) {
        // In pixels of the screen.
        if (group.clip != current_scissor) {
            VkRect2D scissor{};
            scissor.offset.x = std::max(static_cast<i32>(group.clip.x * pixel_scale), 0);
            scissor.offset.y = std::max(static_cast<i32>(group.clip.y * pixel_scale), 0);
            scissor.extent.width = static_cast<u32>(
                std::max(static_cast<i32>(group.clip.w * pixel_scale), 0));
            scissor.extent.height = static_cast<u32>(
                std::max(static_cast<i32>(group.clip.h * pixel_scale), 0));
            vkCmdSetScissor(cmd, 0, 1, &scissor);
            current_scissor = group.clip;
        }

        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                layout, 0, 1, &group.texture_ds,
                                0, nullptr);
        // Two triangles for each.
        cmd_draw(cmd, 6, group.instance_count, 0, group.instance_offset);
    }

    // The whole window again.
    VkRect2D full_scissor = view.full_scissor();
    vkCmdSetScissor(cmd, 0, 1, &full_scissor);
}

void UIRenderer::emit_cursor_quad(lua_State* L, TextureCache& tex_cache,
                                   u32 vp_w, u32 vp_h,
                                   const ClipRect& viewport_clip) {
    lua_pushstring(L, "__osc_active_cursor");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return; }

    lua_pushstring(L, "_c_object");
    lua_rawget(L, -2);
    auto* cursor = static_cast<ui::UIControl*>(lua_touserdata(L, -1));
    lua_pop(L, 2);

    if (!cursor || !cursor->cursor_visible()) return;

    if (cursor->cursor_texture().empty()) return;

    // A picture is there some frames after it was asked for, and an arrow that moves is many
    // pictures: until then the last one stays, as large as it was.
    const GPUTexture* tex = tex_cache.get(cursor->cursor_texture());
    if (tex) {
        arrow_ = {cursor->cursor_texture(), static_cast<f32>(cursor->bitmap_width()),
                  static_cast<f32>(cursor->bitmap_height()), cursor->cursor_hotspot_x(),
                  cursor->cursor_hotspot_y()};
        if (arrow_.width <= 0 || arrow_.height <= 0) arrow_.width = arrow_.height = 32.0f;
    } else if (arrow_.texture.empty() || !(tex = tex_cache.get(arrow_.texture))) {
        return;
    }

    QuadEntry entry{};
    entry.inst.rect[0] = mouse_x_ - arrow_.hotspot_x;
    entry.inst.rect[1] = mouse_y_ - arrow_.hotspot_y;
    entry.inst.rect[2] = arrow_.width;
    entry.inst.rect[3] = arrow_.height;
    entry.inst.uv[0] = 0.0f;
    entry.inst.uv[1] = 0.0f;
    entry.inst.uv[2] = 1.0f;
    entry.inst.uv[3] = 1.0f;
    entry.inst.color[0] = 1.0f;
    entry.inst.color[1] = 1.0f;
    entry.inst.color[2] = 1.0f;
    entry.inst.color[3] = 1.0f;
    entry.texture_ds = tex_cache.clamped_descriptor(*tex);
    entry.clip = viewport_clip;
    entry.depth = 999999.0f; // topmost
    quads_.push_back(entry);
}

void UIRenderer::advance_animations(lua_State* L,
                                     const ui::UIControlRegistry& registry,
                                     f32 delta_time) {
    for (auto& uptr : registry.all()) {
        auto* ctrl = uptr.get();
        if (!ctrl || !ctrl->anim_playing()) continue;
        if (ctrl->textures().size() <= 1) continue;

        f32 rate = ctrl->frame_rate();
        if (rate <= 0.0f) continue;

        f32 accum = ctrl->anim_accumulator() + delta_time;
        f32 frame_dur = 1.0f / rate;

        while (accum >= frame_dur) {
            accum -= frame_dur;

            if (!ctrl->frame_pattern().empty()) {
                i32 pi = ctrl->pattern_index() + 1;
                i32 ps = static_cast<i32>(ctrl->frame_pattern().size());
                if (pi >= ps) {
                    if (ctrl->anim_looping()) {
                        pi = 0;
                    } else {
                        pi = ps - 1;
                        ctrl->set_anim_playing(false);
                        accum = 0.0f;
                        break;
                    }
                }
                ctrl->set_pattern_index(pi);
                ctrl->set_current_frame(ctrl->frame_pattern()[pi]);
            } else {
                i32 f = ctrl->current_frame() + 1;
                i32 n = ctrl->num_frames();
                if (f >= n) {
                    if (ctrl->anim_looping()) {
                        f = 0;
                    } else {
                        f = n - 1;
                        ctrl->set_anim_playing(false);
                        accum = 0.0f;
                        break;
                    }
                }
                ctrl->set_current_frame(f);
            }
        }
        ctrl->set_anim_accumulator(accum);
    }
}

void UIRenderer::destroy(VkDevice /*device*/, VmaAllocator /*allocator*/) {
    instances_.destroy();
}

} // namespace osc::renderer
