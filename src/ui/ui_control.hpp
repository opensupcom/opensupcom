#pragma once

#include "core/types.hpp"

#include "video/video_decoder.hpp"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace osc::ui {

/// A mesh in the world that a script of the UI owns (retail CUIWorldMesh): the
/// marker of a rally point, FAF's cursor depth. What it can be told is described at
/// the top of the shipped controls/worldmesh.lua.
struct WorldMesh {
    std::string blueprint_id; ///< or these three
    std::string mesh_name, texture_name, shader_name;
    f32 uniform_scale = 1.0f;
    f32 lod_cutoff = 1000.0f;
    std::array<f32, 3> position{};
    std::array<f32, 4> orientation{0, 0, 0, 1};
    std::array<f32, 3> scale{1, 1, 1};
    f32 auxiliary = 0.0f, fraction_complete = 1.0f, fraction_health = 1.0f;
    f32 lifetime = 0.0f;  ///< ticks
    f32 born = -1.0f;     ///< the renderer's tick when it was first drawn
    bool hidden = false;
};

/// The texture border of the pictures round a panel and of a scrollbar, for which no
/// script names one (EXE 0x78d1d0, 0x7a9025).
inline constexpr i32 kPictureBorder = 1;

/// What is behind every control of the scripts, which have its address in _c_object. Where it
/// is on the screen is up to the scripts (LazyVars).
class UIControl {
public:
    UIControl() = default;
    virtual ~UIControl();  // defined in ui_control.cpp (unique_ptr needs complete type)

    u32 control_id() const { return control_id_; }
    void set_control_id(u32 id) { control_id_ = id; }

    const std::string& name() const { return name_; }
    void set_name(const std::string& n) { name_ = n; }

    // -- The script's table --
    int lua_table_ref() const { return lua_table_ref_; }
    void set_lua_table_ref(int ref) { lua_table_ref_ = ref; }

    UIControl* parent() const { return parent_; }
    void set_parent(UIControl* p);
    void add_child(UIControl* c);
    void remove_child(UIControl* c);
    void clear_children();
    const std::vector<UIControl*>& children() const { return children_; }

    bool hidden() const { return hidden_; }
    void set_hidden(bool h) { hidden_ = h; }

    f32 alpha() const { return alpha_; }
    void set_alpha(f32 a) { alpha_ = a; }

    bool hit_test_disabled() const { return hit_test_disabled_; }
    void set_hit_test_disabled(bool d) { hit_test_disabled_ = d; }

    i32 render_pass() const { return render_pass_; }
    void set_render_pass(i32 p) { render_pass_ = p; }

    bool needs_frame_update() const { return needs_frame_update_; }
    void set_needs_frame_update(bool n) { needs_frame_update_ = n; }

    bool has_keyboard_focus() const { return has_keyboard_focus_; }
    void set_keyboard_focus(bool f) { has_keyboard_focus_ = f; }
    bool blocks_key_down() const { return blocks_key_down_; }
    void set_blocks_key_down(bool b) { blocks_key_down_ = b; }

    bool destroyed() const { return destroyed_; }
    void mark_destroyed() { destroyed_ = true; }

    /// The root of all controls, which no script can destroy.
    bool is_frame() const { return frame_; }
    void set_frame() { frame_ = true; }

    enum class ControlType : u8 { Generic, Edit, ItemList, Scrollbar };
    ControlType control_type() const { return control_type_; }
    void set_control_type(ControlType t) { control_type_ = t; }

    const std::string& texture_path() const { return texture_path_; }
    void set_texture_path(const std::string& p) { texture_path_ = p; }
    /// How many texels at each edge of the file are not of the picture. Only
    /// SetNewTexture says so; a map preview is all of its file.
    i32 texture_border() const { return texture_border_; }
    void set_texture_border(i32 b) { texture_border_ = b; }
    i32 bitmap_width() const { return bitmap_width_; }
    void set_bitmap_width(i32 w) { bitmap_width_ = w; }
    i32 bitmap_height() const { return bitmap_height_; }
    void set_bitmap_height(i32 h) { bitmap_height_ = h; }

    u32 solid_color() const { return solid_color_; }
    void set_solid_color(u32 c) { solid_color_ = c; }
    bool has_solid_color() const { return has_solid_color_; }
    void set_has_solid_color(bool h) { has_solid_color_ = h; }

    u32 color_mask() const { return color_mask_; }
    void set_color_mask(u32 c) { color_mask_ = c; }

    f32 uv_u0() const { return uv_u0_; }
    f32 uv_v0() const { return uv_v0_; }
    f32 uv_u1() const { return uv_u1_; }
    f32 uv_v1() const { return uv_v1_; }
    void set_uv(f32 u0, f32 v0, f32 u1, f32 v1) {
        uv_u0_ = u0; uv_v0_ = v0; uv_u1_ = u1; uv_v1_ = v1;
    }

    bool tiled() const { return tiled_; }
    void set_tiled(bool t) { tiled_ = t; }
    bool alpha_hit_test() const { return alpha_hit_test_; }
    void set_alpha_hit_test(bool a) { alpha_hit_test_ = a; }

    i32 current_frame() const { return current_frame_; }
    void set_current_frame(i32 f) { current_frame_ = f; }
    i32 num_frames() const { return num_frames_; }
    void set_num_frames(i32 n) { num_frames_ = n; }
    f32 frame_rate() const { return frame_rate_; }
    void set_frame_rate(f32 r) { frame_rate_ = r; }
    bool anim_playing() const { return anim_playing_; }
    void set_anim_playing(bool p) { anim_playing_ = p; }
    bool anim_looping() const { return anim_looping_; }
    void set_anim_looping(bool l) { anim_looping_ = l; }
    const std::vector<i32>& frame_pattern() const { return frame_pattern_; }
    void set_frame_pattern(std::vector<i32> p) { frame_pattern_ = std::move(p); }
    f32 anim_accumulator() const { return anim_accumulator_; }
    void set_anim_accumulator(f32 a) { anim_accumulator_ = a; }
    i32 pattern_index() const { return pattern_index_; }
    void set_pattern_index(i32 i) { pattern_index_ = i; }

    // SetNewTexture takes several.
    const std::vector<std::string>& textures() const { return textures_; }
    void set_textures(std::vector<std::string> t) {
        textures_ = std::move(t);
        num_frames_ = static_cast<i32>(textures_.size());
    }

    // -- The picture --
    // A plain color is a texture too, in the same list as the files. Both SetNewTexture (exe
    // 0x007884e0) and InternalSetSolidColor (0x00788a50) empty the list, go to frame 0 and
    // begin the pattern anew. Playing, looping and the frame rate stay.
    void replace_with_textures(std::vector<std::string> t) {
        texture_path_ = t.empty() ? std::string() : t.front();
        set_textures(std::move(t));
        has_solid_color_ = false;
        reset_frames();
    }
    void replace_with_solid_color(u32 argb) {
        texture_path_.clear();
        textures_.clear();
        num_frames_ = 1; // the colour counts as the one texture
        solid_color_ = argb;
        has_solid_color_ = true;
        reset_frames();
    }
    /// ShareTextures (exe 0x00787280): the list, colors too, but not the frame.
    void share_visual_from(const UIControl& other) {
        texture_path_ = other.texture_path_;
        textures_ = other.textures_;
        num_frames_ = other.num_frames_;
        solid_color_ = other.solid_color_;
        has_solid_color_ = other.has_solid_color_;
    }

    const std::string& text_content() const { return text_content_; }
    void set_text_content(const std::string& t) { text_content_ = t; }

    const std::string& font_family() const { return font_family_; }
    void set_font_family(const std::string& f) { font_family_ = f; }
    i32 font_pointsize() const { return font_pointsize_; }
    void set_font_pointsize(i32 s) { font_pointsize_ = s; }

    u32 text_color() const { return text_color_; }
    void set_text_color(u32 c) { text_color_ = c; }

    bool drop_shadow() const { return drop_shadow_; }
    void set_drop_shadow(bool s) { drop_shadow_ = s; }
    bool clip_to_width() const { return clip_to_width_; }
    void set_clip_to_width(bool c) { clip_to_width_ = c; }
    bool centered_vertically() const { return centered_vertically_; }
    void set_centered_vertically(bool c) { centered_vertically_ = c; }
    bool centered_horizontally() const { return centered_horizontally_; }
    void set_centered_horizontally(bool c) { centered_horizontally_ = c; }

    f32 font_ascent() const { return font_ascent_; }
    void set_font_ascent(f32 a) { font_ascent_ = a; }
    f32 font_descent() const { return font_descent_; }
    void set_font_descent(f32 d) { font_descent_ = d; }
    f32 font_external_leading() const { return font_external_leading_; }
    void set_font_external_leading(f32 l) { font_external_leading_ = l; }
    f32 text_advance() const { return text_advance_; }
    void set_text_advance(f32 a) { text_advance_ = a; }

    // -- An edit's text --
    u32 foreground_color() const { return foreground_color_; }
    void set_foreground_color(u32 c) { foreground_color_ = c; }
    u32 background_color() const { return background_color_; }
    void set_background_color(u32 c) { background_color_ = c; }
    u32 caret_color() const { return caret_color_; }
    void set_caret_color(u32 c) { caret_color_ = c; }
    u32 highlight_fg_color() const { return highlight_fg_color_; }
    void set_highlight_fg_color(u32 c) { highlight_fg_color_ = c; }
    u32 highlight_bg_color() const { return highlight_bg_color_; }
    void set_highlight_bg_color(u32 c) { highlight_bg_color_ = c; }
    i32 caret_position() const { return caret_position_; }
    void set_caret_position(i32 p) { caret_position_ = p; }
    bool caret_visible() const { return caret_visible_; }
    void set_caret_visible(bool v) { caret_visible_ = v; }
    bool bg_visible() const { return bg_visible_; }
    void set_bg_visible(bool v) { bg_visible_ = v; }
    bool input_enabled() const { return input_enabled_; }
    void set_input_enabled(bool e) { input_enabled_ = e; }
    i32 max_chars() const { return max_chars_; }
    void set_max_chars(i32 m) { max_chars_ = m; }
    f32 caret_cycle_secs() const { return caret_cycle_secs_; }
    f32 caret_min_alpha() const { return caret_min_alpha_; }
    f32 caret_max_alpha() const { return caret_max_alpha_; }
    void set_caret_cycle(f32 secs, f32 min_a, f32 max_a) {
        caret_cycle_secs_ = secs; caret_min_alpha_ = min_a; caret_max_alpha_ = max_a;
    }
    /// The caret fades between the two alphas (0 to 255) once in each cycle.
    void advance_caret(f32 dt) {
        caret_time_ += dt;
        if (caret_time_ > caret_cycle_secs_) caret_time_ = 0.0f;
    }
    f32 caret_alpha() const {
        if (caret_cycle_secs_ <= 0.0f) return caret_max_alpha_;
        const f32 t = caret_time_ / caret_cycle_secs_;
        return caret_min_alpha_ + (caret_max_alpha_ - caret_min_alpha_) *
                                      (t > 0.5f ? 1.0f - t : t) * 2.0f;
    }
    /// The first character shown, and the selection, in code points. Nothing is selected when
    /// begin == end.
    i32 edit_scroll() const { return edit_scroll_; }
    void set_edit_scroll(i32 first) { edit_scroll_ = first; }
    i32 edit_sel_begin() const { return edit_sel_begin_; }
    i32 edit_sel_end() const { return edit_sel_end_; }
    void set_edit_selection(i32 begin, i32 end) {
        edit_sel_begin_ = begin; edit_sel_end_ = end;
    }
    i32 edit_sel_anchor() const { return edit_sel_anchor_; } // of a mouse drag
    void set_edit_sel_anchor(i32 a) { edit_sel_anchor_ = a; }
    bool edit_notifying() const { return edit_notifying_; }
    void set_edit_notifying(bool n) { edit_notifying_ = n; }

    const std::vector<std::string>& items() const { return items_; }
    void add_item(const std::string& text) { items_.push_back(text); }
    void delete_item(i32 index) {
        if (index >= 0 && index < static_cast<i32>(items_.size()))
            items_.erase(items_.begin() + index);
    }
    void delete_all_items() { items_.clear(); selection_ = -1; }
    void modify_item(i32 index, const std::string& text) {
        if (index >= 0 && index < static_cast<i32>(items_.size()))
            items_[index] = text;
    }
    const std::string& get_item(i32 index) const {
        static const std::string empty;
        if (index >= 0 && index < static_cast<i32>(items_.size()))
            return items_[index];
        return empty;
    }
    i32 item_count() const { return static_cast<i32>(items_.size()); }
    i32 selection() const { return selection_; }
    void set_selection(i32 s) { selection_ = s; }
    bool show_selection() const { return show_selection_; }
    void set_show_selection(bool s) { show_selection_ = s; }
    bool show_mouseover() const { return show_mouseover_; }
    void set_show_mouseover(bool m) { show_mouseover_ = m; }
    i32 scroll_top() const { return scroll_top_; }
    void set_scroll_top(i32 t) { scroll_top_ = t; }
    /// The row under the mouse, -1 for none.
    i32 mouseover_row() const { return mouseover_row_; }
    void set_mouseover_row(i32 r) { mouseover_row_ = r; }
    u32 item_fg_color() const { return item_fg_color_; }
    void set_item_fg_color(u32 c) { item_fg_color_ = c; }
    u32 item_bg_color() const { return item_bg_color_; }
    void set_item_bg_color(u32 c) { item_bg_color_ = c; }
    u32 item_sel_fg_color() const { return item_sel_fg_color_; }
    void set_item_sel_fg_color(u32 c) { item_sel_fg_color_ = c; }
    u32 item_sel_bg_color() const { return item_sel_bg_color_; }
    void set_item_sel_bg_color(u32 c) { item_sel_bg_color_ = c; }
    u32 item_mo_fg_color() const { return item_mo_fg_color_; }
    void set_item_mo_fg_color(u32 c) { item_mo_fg_color_ = c; }
    u32 item_mo_bg_color() const { return item_mo_bg_color_; }
    void set_item_mo_bg_color(u32 c) { item_mo_bg_color_ = c; }

    std::string scroll_axis() const { return scroll_axis_; }
    void set_scroll_axis(const std::string& a) { scroll_axis_ = a; }
    const std::string& sb_bg_texture() const { return sb_bg_texture_; }
    void set_sb_bg_texture(const std::string& t) { sb_bg_texture_ = t; }
    const std::string& sb_thumb_mid() const { return sb_thumb_mid_; }
    void set_sb_thumb_mid(const std::string& t) { sb_thumb_mid_ = t; }
    const std::string& sb_thumb_top() const { return sb_thumb_top_; }
    void set_sb_thumb_top(const std::string& t) { sb_thumb_top_ = t; }
    const std::string& sb_thumb_bot() const { return sb_thumb_bot_; }
    void set_sb_thumb_bot(const std::string& t) { sb_thumb_bot_ = t; }
    int scrollable_ref() const { return scrollable_ref_; }
    void set_scrollable_ref(int ref) { scrollable_ref_ = ref; }

    const std::string& border_tex_vert() const { return border_tex_vert_; }
    void set_border_tex_vert(const std::string& t) { border_tex_vert_ = t; }
    const std::string& border_tex_horiz() const { return border_tex_horiz_; }
    void set_border_tex_horiz(const std::string& t) { border_tex_horiz_ = t; }
    const std::string& border_tex_ul() const { return border_tex_ul_; }
    void set_border_tex_ul(const std::string& t) { border_tex_ul_ = t; }
    const std::string& border_tex_ur() const { return border_tex_ur_; }
    void set_border_tex_ur(const std::string& t) { border_tex_ur_ = t; }
    const std::string& border_tex_ll() const { return border_tex_ll_; }
    void set_border_tex_ll(const std::string& t) { border_tex_ll_ = t; }
    const std::string& border_tex_lr() const { return border_tex_lr_; }
    void set_border_tex_lr(const std::string& t) { border_tex_lr_ = t; }
    u32 border_solid_color() const { return border_solid_color_; }
    void set_border_solid_color(u32 c) { border_solid_color_ = c; }
    bool has_border_solid_color() const { return has_border_solid_color_; }
    void set_has_border_solid_color(bool h) { has_border_solid_color_ = h; }

    const std::string& cursor_texture() const { return cursor_texture_; }
    void set_cursor_texture(const std::string& t) { cursor_texture_ = t; }
    f32 cursor_hotspot_x() const { return cursor_hotspot_x_; }
    f32 cursor_hotspot_y() const { return cursor_hotspot_y_; }
    void set_cursor_hotspot(f32 x, f32 y) { cursor_hotspot_x_ = x; cursor_hotspot_y_ = y; }
    const std::string& cursor_default_texture() const { return cursor_default_texture_; }
    void set_cursor_default_texture(const std::string& t) { cursor_default_texture_ = t; }
    f32 cursor_default_hotspot_x() const { return cursor_default_hotspot_x_; }
    f32 cursor_default_hotspot_y() const { return cursor_default_hotspot_y_; }
    void set_cursor_default_hotspot(f32 x, f32 y) { cursor_default_hotspot_x_ = x; cursor_default_hotspot_y_ = y; }
    bool cursor_visible() const { return cursor_visible_; }
    void set_cursor_visible(bool v) { cursor_visible_ = v; }

    const std::string& movie_filename() const { return movie_filename_; }
    void set_movie_filename(const std::string& f) { movie_filename_ = f; }
    bool movie_loaded() const { return movie_loaded_; }
    void set_movie_loaded(bool l) { movie_loaded_ = l; }
    bool movie_playing() const { return movie_playing_; }
    void set_movie_playing(bool p) { movie_playing_ = p; }
    bool movie_looping() const { return movie_looping_; }
    void set_movie_looping(bool l) { movie_looping_ = l; }

    /// Playing, and there is nothing more to come.
    bool movie_finished() const {
        return movie_playing_ && !movie_looping_ && (!video_decoder_ || video_decoder_->ended());
    }

    video::VideoDecoder* video_decoder() { return video_decoder_.get(); }
    void set_video_decoder(std::unique_ptr<video::VideoDecoder> dec) { video_decoder_ = std::move(dec); }
    bool video_needs_upload() const { return video_needs_upload_; }
    void set_video_needs_upload(bool v) { video_needs_upload_ = v; }

    /// Set for what InternalCreateWorldMesh made, null for every other control.
    WorldMesh* world_mesh() const { return world_mesh_.get(); }
    void make_world_mesh() { world_mesh_ = std::make_unique<WorldMesh>(); }

private:
    /// Frame 0 of the forward pattern. An empty pattern IS the forward one.
    void reset_frames() {
        current_frame_ = 0;
        frame_pattern_.clear();
        pattern_index_ = 0;
    }

    u32 control_id_ = 0;
    std::string name_;
    int lua_table_ref_ = -2; // LUA_NOREF
    UIControl* parent_ = nullptr;
    std::vector<UIControl*> children_;
    bool hidden_ = false;
    f32 alpha_ = 1.0f;
    bool hit_test_disabled_ = false;
    i32 render_pass_ = 0;
    bool needs_frame_update_ = false;
    bool has_keyboard_focus_ = false;
    bool blocks_key_down_ = false;
    bool destroyed_ = false;
    bool frame_ = false;
    ControlType control_type_ = ControlType::Generic;

    std::string texture_path_;
    i32 texture_border_ = 0;
    i32 bitmap_width_ = 0;
    i32 bitmap_height_ = 0;
    u32 solid_color_ = 0;
    bool has_solid_color_ = false;
    u32 color_mask_ = 0xFFFFFFFF;
    f32 uv_u0_ = 0.0f, uv_v0_ = 0.0f, uv_u1_ = 1.0f, uv_v1_ = 1.0f;
    bool tiled_ = false;
    bool alpha_hit_test_ = false;
    i32 current_frame_ = 0;
    i32 num_frames_ = 0;
    f32 frame_rate_ = 10.0f;
    bool anim_playing_ = false;
    bool anim_looping_ = false;
    f32 anim_accumulator_ = 0.0f;
    i32 pattern_index_ = 0;
    std::vector<i32> frame_pattern_;
    std::vector<std::string> textures_;

    std::string text_content_;
    std::string font_family_ = "Arial";
    i32 font_pointsize_ = 14;
    u32 text_color_ = 0xFFFFFFFF;
    bool drop_shadow_ = false;
    bool clip_to_width_ = false;
    bool centered_vertically_ = false;
    bool centered_horizontally_ = false;
    f32 font_ascent_ = 0.0f;
    f32 font_descent_ = 0.0f;
    f32 font_external_leading_ = 0.0f;
    f32 text_advance_ = 0.0f;

    u32 foreground_color_ = 0xFFFFFFFF;
    u32 background_color_ = 0xFF000000;
    u32 caret_color_ = 0xFFFFFFFF;
    u32 highlight_fg_color_ = 0xFFFFFFFF;
    u32 highlight_bg_color_ = 0xFF0000FF;
    i32 caret_position_ = 0;
    bool caret_visible_ = true;
    bool bg_visible_ = true;
    bool input_enabled_ = true;
    i32 max_chars_ = 0; // 0 = unlimited
    f32 caret_cycle_secs_ = 1.0f;
    f32 caret_min_alpha_ = 0.0f;
    f32 caret_max_alpha_ = 255.0f;
    f32 caret_time_ = 0.0f;
    i32 edit_scroll_ = 0;
    i32 edit_sel_begin_ = 0;
    i32 edit_sel_end_ = 0;
    i32 edit_sel_anchor_ = 0;
    bool edit_notifying_ = false; // inside OnTextChanged

    std::vector<std::string> items_;
    i32 selection_ = -1;
    bool show_selection_ = true;
    bool show_mouseover_ = true;
    i32 scroll_top_ = 0;
    i32 mouseover_row_ = -1;
    u32 item_fg_color_ = 0xFFFFFFFF;
    u32 item_bg_color_ = 0xFF000000;
    u32 item_sel_fg_color_ = 0xFFFFFFFF;
    u32 item_sel_bg_color_ = 0xFF0000FF;
    u32 item_mo_fg_color_ = 0xFFFFFFFF;
    u32 item_mo_bg_color_ = 0xFF333333;

    std::string scroll_axis_ = "Vert";
    std::string sb_bg_texture_;
    std::string sb_thumb_mid_;
    std::string sb_thumb_top_;
    std::string sb_thumb_bot_;
    int scrollable_ref_ = -2; // LUA_NOREF

    std::string border_tex_vert_;
    std::string border_tex_horiz_;
    std::string border_tex_ul_;
    std::string border_tex_ur_;
    std::string border_tex_ll_;
    std::string border_tex_lr_;
    u32 border_solid_color_ = 0;
    bool has_border_solid_color_ = false;

    std::string cursor_texture_;
    f32 cursor_hotspot_x_ = 0.0f;
    f32 cursor_hotspot_y_ = 0.0f;
    std::string cursor_default_texture_;
    f32 cursor_default_hotspot_x_ = 0.0f;
    f32 cursor_default_hotspot_y_ = 0.0f;
    bool cursor_visible_ = true;

    std::string movie_filename_;
    bool movie_loaded_ = false;
    bool movie_playing_ = false;
    bool movie_looping_ = false;
    std::unique_ptr<video::VideoDecoder> video_decoder_;
    bool video_needs_upload_ = false;

    std::unique_ptr<WorldMesh> world_mesh_;
};

class UIControlRegistry {
public:
    u32 create();

    /// For a control that exists already, such as a WorldView.
    u32 add(std::unique_ptr<UIControl> ctrl);

    UIControl* get(u32 id);

    /// Marks it. It is freed in purge_deleted(), so a control may destroy itself or others
    /// while its script runs.
    void destroy(u32 id);

    /// Frees what is marked. Once a frame, before its first event, and never while scripts run.
    void purge_deleted();

    bool has_pending_delete() const { return has_pending_delete_; }

    const std::vector<std::unique_ptr<UIControl>>& all() const { return controls_; }

    u32 count() const;

    /// How many were ever made, for tests.
    u32 total_created() const { return next_id_ - 1; }

    UIControl* keyboard_focus() const { return keyboard_focus_; }
    void set_keyboard_focus(UIControl* c) { keyboard_focus_ = c; }

    // -- Who has the input --
    // AddInputCapture and the like: while the list is not empty, all input goes to the last
    // control in it and what is below that.
    void push_input_capture(UIControl* c) { input_capture_stack_.push_back(c); }
    /// The last one, if it is there several times.
    void remove_input_capture(UIControl* c);
    /// Or null. One that has been destroyed is taken out here.
    UIControl* input_capture_top();
    bool any_input_capture() { return input_capture_top() != nullptr; }

    // -- The mouse over the game world --
    // What GetMouseWorldPos and GetMouseScreenPos answer. Only a WorldView writes it: at every
    // event it handles (exe 0x008761c0), and each frame while the mouse is over it
    // (0x00876d20), because the camera can move under a still mouse. Over a panel both stay
    // where the mouse left the world. When there is no ground under the mouse nothing changes.
    struct WorldCursor {
        UIControl* view = nullptr; // the WorldView under the pointer, or null
        f32 screen_x = 0, screen_y = 0;
        f32 world_x = 0, world_y = 0, world_z = 0;
        u64 order = 0; ///< the one whose mark it is on (session +0x4dc), or 0
    };
    WorldCursor& world_cursor() { return world_cursor_; }
    const WorldCursor& world_cursor() const { return world_cursor_; }

    // -- The world views --
    // In the order they were made. All are ui::WorldView, which this header does not know.
    const std::vector<UIControl*>& world_views() const { return world_views_; }
    void add_world_view(UIControl* view) { world_views_.push_back(view); }

    /// The part of the map that is played on, when a scenario has named one
    /// (SyncPlayableRect). For every camera, also one that is made later.
    struct PlayableRect {
        f32 x0 = 0, z0 = 0, x1 = 0, z1 = 0;
    };
    const std::optional<PlayableRect>& playable_rect() const {
        return playable_rect_;
    }
    void set_playable_rect(std::optional<PlayableRect> rect) {
        playable_rect_ = rect;
    }

    /// A mark where a click gave an order (AddCommandFeedbackBlip, EXE 0x85d7d0). It is
    /// there for so many seconds of the player's time, and fades by the game's.
    struct CommandMark {
        WorldMesh mesh;
        f32 seconds = 0;
    };
    std::vector<CommandMark>& command_marks() { return command_marks_; }
    void age_command_marks(f32 dt) {
        std::erase_if(command_marks_, [dt](CommandMark& mark) { return (mark.seconds -= dt) <= 0; });
    }

private:
    /// Before the control is freed.
    void forget(const UIControl* c);

    WorldCursor world_cursor_;
    std::vector<UIControl*> world_views_;
    std::optional<PlayableRect> playable_rect_;
    std::vector<CommandMark> command_marks_;
    std::vector<std::unique_ptr<UIControl>> controls_;
    u32 next_id_ = 1;
    UIControl* keyboard_focus_ = nullptr;
    std::vector<UIControl*> input_capture_stack_;
    bool has_pending_delete_ = false;
};

} // namespace osc::ui
