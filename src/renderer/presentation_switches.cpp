#include "renderer/presentation_switches.hpp"

#include "ui/console_var.hpp"

#include <algorithm>

namespace osc::renderer {

u32 graphics_fidelity() {
    return static_cast<u32>(std::clamp(ui::console_var_int("graphics_Fidelity", 2), 0LL, 2LL));
}

PresentationSwitches PresentationSwitches::current() {
    // The values with which the exe begins.
    return {
        .select_boxes = ui::console_var_bool("ren_SelectBoxes", true),
        .nis_render_icons = ui::console_var_bool("ui_NisRenderIcons", true),
        .render_unit_bars = ui::console_var_bool("ui_RenderUnitBars", true),
        .life_bar_lod = ui::console_var_float("ui_LifebarLOD", 200.0f),
        .force_enemy_bars = ui::console_var_bool("ui_ForceLifbarsOnEnemy", false),
        .custom_names = ui::console_var_bool("ui_RenderCustomNames", true),
        .oblivion = ui::console_var_bool("ren_Oblivion", false),
        .render_ui = ui::console_var_bool("ren_Ui", true),
        .render_ranges = ui::console_var_bool("ren_Ranges", true),
        .render_selected_ranges =
            ui::console_var_bool("range_RenderSelected", false),
        .render_highlighted_ranges =
            ui::console_var_bool("range_RenderHighlighted", false),
        .render_build_ranges =
            ui::console_var_bool("range_RenderBuild", false),
        .fill_ranges = ui::console_var_bool("range_Fill", false),
        .range_inner_coeff =
            ui::console_var_float("range_InnerThicknessCoeff", 1.0f / 1024),
        .range_outer_coeff =
            ui::console_var_float("range_OuterThicknessCoeff", 1.0f / 1024),
        .ground_error = ui::console_var_float("ren_ViewError", 0.003f),
        .ground_shore_error = ui::console_var_float("ren_ShoreErrorCoeff", 0.4f),
        .playable_boundary = ui::console_var_bool("ren_PlayableBoundary", true),
        .sky = ui::console_var_bool("ren_SkyDome", true),
        .square_min_pixels = ui::console_var_float("ui_FootprintMinThickness", 2.0f),
        .fidelity = graphics_fidelity(),
        // No shadows at shadow_Fidelity 0 (exe 0x007fd8b3, 0x0080450d).
        .render_shadows = ui::console_var_bool("ren_Shadows", true) &&
                          ui::console_var_int("shadow_Fidelity", 3) > 0,
        .shadow_fidelity = static_cast<i32>(
            std::clamp(ui::console_var_int("shadow_Fidelity", 3), 0LL, 3LL)),
        .shadow_size = static_cast<u32>(
            std::clamp(ui::console_var_int("ren_ShadowSize", 4096), 64LL, 8192LL)),
        .shadow_lod = ui::console_var_float("ren_ShadowLOD", 250.0f), // EXE 0xfb7cc8
        .bloom = ui::console_var_bool("ren_bloom", true),             // EXE 0xfb7d15
        .strategic_icon_scale = std::clamp(
            static_cast<f32>(ui::console_var_float("ui_StrategicIconScale",
                                                   1.0f)),
            0.1f, 8.0f),
        .always_icons = ui::console_var_bool("ui_AlwaysRenderStrategicIcons", false),
        .strategic_projectile_lod = static_cast<f32>(
            ui::console_var_float("UI_StrategicProjectileLOD", 128.0f)),
        .force_weapons_yellow =
            ui::console_var_bool("UI_forceWeaponsToYellow", true),
        .render_projectile_icons = ui::console_var_bool("UI_RenProjectileIcons", true),
        .render_projectile_glow = ui::console_var_bool("UI_RenProjectileGlow", true),
        .projectile_icon_scale = std::clamp(static_cast<f32>(
            ui::console_var_float("ui_ProjectileIconScale", 1.0f)), 0.1f, 8.0f),
        .projectile_glow_min = static_cast<f32>(ui::console_var_float("UI_RenProjectileGlowMin", 0.01f)),
        .projectile_glow_max = static_cast<f32>(ui::console_var_float("UI_RenProjectileGlowMax", 0.15f)),
        .projectile_glow_period = static_cast<f32>(ui::console_var_float("UI_RenProjectileGlowPeriod", 2.0f)),
        .samples = static_cast<u32>(std::clamp(
            ui::console_var_int("SC_AntiAliasingSamples", 0) >> 5, 1LL, 64LL)),
        .left_out_levels = static_cast<u32>(
            std::clamp(ui::console_var_int("ren_MipSkipLevels", 0), 0LL, 31LL)),
        .camera_shake = ui::console_var_float("cam_ShakeMult", 1.0f),
        .clip_cursor = ui::console_var_bool("SC_ToggleCursorClip", false),
        .vertical_sync = ui::console_var_bool("SC_VerticalSync", true),
        .frame_time_clamp = ui::console_var_float("sc_FrameTimeClamp", 10.0f),
        .distance_fog = ui::console_var_bool("fog_DistanceFog", true),
        .fog_offset_multiplier = static_cast<f32>(
            ui::console_var_float("fog_OffsetMultiplier", 1.01f)),
    };
}

} // namespace osc::renderer
