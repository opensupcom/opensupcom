#pragma once

#include "core/types.hpp"

namespace osc::renderer {

/// `graphics_Fidelity`, the option Fidelity: 0 Low, 1 Medium, 2 High. We have the last two, and at
/// Low only fewer effects than at Medium.
u32 graphics_fidelity();

/// The console's switches for the picture, read once a frame, because a script may change one
/// in the middle.
struct PresentationSwitches {
    bool select_boxes = true;
    bool nis_render_icons = true;
    bool render_unit_bars = true;
    /// `ui_LifebarLOD` (exe 0x00fb7a38): no bars in a view as wide as this, by target_width().
    f32 life_bar_lod = 200.0f;
    /// `ui_ForceLifbarsOnEnemy`, FAF's option "Always Show Enemy Lifebars".
    bool force_enemy_bars = false;
    /// `ui_RenderCustomNames` (exe 0x00fb7a41), FAF's option "Always Show Custom Names" and an
    /// action for a key: the name a unit was given, under its bar. FAF's options begin with it off.
    bool custom_names = true;
    /// The player's option `show_attached_unit_lifebars`, no console variable; the renderer
    /// reads it from the profile. On in both games until switched off.
    bool attached_unit_bars = true;
    bool oblivion = false;
    bool render_ui = true;
    // The range rings (exe 0x01107420 to 0x01107423, all four off until the shipped Lua
    // switches them on; ren_Ranges is on).
    bool render_ranges = true;
    bool render_selected_ranges = false;
    bool render_highlighted_ranges = false;
    bool render_build_ranges = false;
    bool fill_ranges = false;
    // range_InnerThicknessCoeff and range_OuterThicknessCoeff (exe 0x00fb7d68, 0x00fb7d6c).
    f32 range_inner_coeff = 1.0f / 1024, range_outer_coeff = 1.0f / 1024;
    /// How far the ground may be drawn from its heights, as a part of the width of the view
    /// there, and how much of that at a shore (GroundDetail).
    f32 ground_error = 0.003f, ground_shore_error = 0.4f;
    bool playable_boundary = true; ///< ren_PlayableBoundary (EXE 0xfb7d12)
    bool sky = true; ///< ren_SkyDome (EXE 0xfb7d16), the option "Render Sky"
    /// `ui_FootprintMinThickness` (exe 0x00fb7a94): of a line round a building.
    f32 square_min_pixels = 2.0f;
    u32 fidelity = 2; ///< graphics_fidelity()
    bool render_shadows = true;
    /// `shadow_Fidelity`: 1 Low, 2 Medium, 3 High. The original keeps the depth of a shadow in 8
    /// bits at 1 and in 16 at 2 and 3 (exe 0x00803fd5); at 3 alone an edge on a unit is soft (exe
    /// 0x008049f0). The shadow on the ground is soft at every step.
    i32 shadow_fidelity = 3;
    /// `ren_ShadowSize`, the side of the shadow map. 1024 in the original (exe 0x00fb7d1c), and
    /// up to 2048 with FAF's option "Shadow Resolution". Ours begins with more.
    u32 shadow_size = 4096;
    /// How many steps the depth in the shadow map has, 0 for as many as we have.
    [[nodiscard]] f32 shadow_depth_steps() const {
        return shadow_fidelity >= 3 ? 0.0f : shadow_fidelity == 2 ? 65535.0f : 255.0f;
    }
    [[nodiscard]] bool soft_shadows() const { return shadow_fidelity >= 3; }
    /// `ren_ShadowLOD`: nothing has a shadow in a view wider than this. FAF's option "Shadow
    /// render distance".
    f32 shadow_lod = 250.0f;
    /// `ren_bloom`, the option "Bloom Render", which both games leave off.
    bool bloom = true;

    /// `ui_StrategicIconScale`, which newer versions of FAF have for the option "Scale
    /// strategic icons": 1.0, 1.5 or 2.0. Held within limits, because a player can also type
    /// it.
    f32 strategic_icon_scale = 1.0f;
    /// `ui_AlwaysRenderStrategicIcons` (exe 0x01107469).
    bool always_icons = false;
    // Up to which zoom shots have marks (Moho 0x10898d8c, 0x10898d91). Not the units' limit.
    f32 strategic_projectile_lod = 128.0f;
    bool force_weapons_yellow = true;
    bool render_projectile_icons = true;
    bool render_projectile_glow = true;
    f32 projectile_icon_scale = 1.0f;
    f32 projectile_glow_min = 0.01f;
    f32 projectile_glow_max = 0.15f;
    f32 projectile_glow_period = 2.0f;

    /// `SC_AntiAliasingSamples`: samples a pixel. The option's number is `count << 5 | quality`
    /// (exe 0x008cf3be), and 0 is none.
    u32 samples = 1;

    /// `ren_MipSkipLevels`, the option Texture Detail: 0 High, 1 Medium, 2 Low.
    u32 left_out_levels = 0;

    /// `cam_ShakeMult`, FAF's option "Shake intensity" (exe 0x00fb7ec4).
    f32 camera_shake = 1.0f;
    /// `SC_ToggleCursorClip`, the option "Lock Fullscreen Cursor To Window".
    bool clip_cursor = false;
    /// `SC_VerticalSync`, and `sc_FrameTimeClamp`: how many milliseconds a frame takes at least
    /// (exe 0x00fb18a4), FAF's option "Frametime".
    bool vertical_sync = true;
    f32 frame_time_clamp = 10.0f;

    // Distance fog and the picture behind the map (Moho 0x108990bd, 0x108990cc, 0x108990c2,
    // 0x10899104, 0x10899108).
    bool distance_fog = true;
    f32 fog_offset_multiplier = 1.01f;

    /// As they are now. What draws has to take them from here.
    static PresentationSwitches current();

    /// ren_Oblivion puts the world out, but not the interface.
    [[nodiscard]] bool draws_world() const { return !oblivion; }

    /// In a view this wide (exe 0x00804534 asks the zoom).
    [[nodiscard]] bool draws_shadows(f32 zoom) const { return render_shadows && zoom <= shadow_lod; }

    /// One switch for all that lies over the world.
    [[nodiscard]] bool draws_ui() const { return render_ui; }
};

} // namespace osc::renderer
