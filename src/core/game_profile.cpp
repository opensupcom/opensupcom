#include "game_profile.hpp"

#include "log.hpp"

#include <algorithm>
#include <iterator>

namespace osc {

bool faf_air_skips_ground_contact() { return game_profile()==GameProfile::FafExe; }
bool faf_landing_on_water_by_category() { return game_profile() == GameProfile::FafExe; }
bool faf_cargo_weighs_nothing() { return game_profile() == GameProfile::FafExe; }
bool faf_reclaims_only_what_obstructs() { return game_profile() == GameProfile::FafExe; }
bool faf_mends_shields_as_paid() { return game_profile() == GameProfile::FafExe; }
bool faf_mends_no_shield_that_is_off() { return game_profile() == GameProfile::FafExe; }
bool faf_path_army_budget() { return game_profile() == GameProfile::FafExe; }
bool faf_has_room_for_more_particles() { return game_profile() == GameProfile::FafExe; }
namespace {

/// One for the whole program, because there is one game at a time. Asked again for each match.
GameProfile g_profile = GameProfile::FafExe;

/// Files that only FAF has. Several, so that one new name does no harm.
constexpr std::string_view kFafMarkers[] = {
    "/lua/sim/NavUtils.lua",
    "/lua/sim/NavGenerator.lua",
    "/lua/sim/MatchState.lua",
};

} // namespace

GameProfile game_profile() { return g_profile; }

void set_game_profile(GameProfile p) { g_profile = p; }

std::string_view game_profile_name() {
    return g_profile == GameProfile::FafExe ? "faf-exe" : "vanilla-exe";
}

GameProfile detect_game_profile(
    const std::function<bool(std::string_view)>& file_exists) {
    // None of them means vanilla.
    return std::any_of(std::begin(kFafMarkers), std::end(kFafMarkers), file_exists)
               ? GameProfile::FafExe
               : GameProfile::VanillaExe;
}

void adopt_game_profile(const std::function<bool(std::string_view)>& file_exists) {
    set_game_profile(detect_game_profile(file_exists));
    // In the log, so that a mistake shows.
    spdlog::info("[profile] {} ({})", game_profile_name(),
                 g_profile == GameProfile::FafExe ? "the game with FAF's files"
                                                  : "the original game; FAF's files are not used, if there are any");
}

// -- Where the two differ --

bool faf_intel_raster_fast() { return g_profile == GameProfile::FafExe; }
bool faf_guards_look_as_far_as_they_shoot() { return g_profile == GameProfile::FafExe; }
bool faf_fractional_silo_progress() { return g_profile == GameProfile::FafExe; }
bool faf_pause_stops_reclaim() { return g_profile == GameProfile::FafExe; }
bool faf_air_turn_events_suppressed() { return g_profile == GameProfile::FafExe; }
bool faf_unfinished_cquemov_takes_orders() {
    return g_profile == GameProfile::FafExe;
}
bool faf_unfinished_cquemov_selectable() {
    return g_profile == GameProfile::FafExe;
}
bool faf_selected_ranges_once() { return g_profile == GameProfile::FafExe; }
bool faf_team_color_for_each_army() { return g_profile == GameProfile::FafExe; }
bool faf_double_click_takes_walls() {
    return g_profile == GameProfile::FafExe;
}
bool faf_waits_for_its_panels() { return g_profile == GameProfile::FafExe; }
bool faf_reclaim_needs_a_target() { return g_profile == GameProfile::FafExe; }
bool faf_no_formation_move_by_key() { return g_profile == GameProfile::FafExe; }
bool faf_command_units_transferable() {
    return g_profile == GameProfile::FafExe;
}
bool faf_aim_velocity_lead_conditional() {
    return g_profile == GameProfile::FafExe;
}
bool faf_target_point_collision_offset() {
    return g_profile == GameProfile::FafExe;
}
bool faf_narrow_projectile_collision_margin() {
    return g_profile == GameProfile::FafExe;
}
bool faf_shot_hits_the_nearest() {
    return g_profile == GameProfile::FafExe;
}
bool faf_mass_deposit_draws_templates() {
    return g_profile == GameProfile::FafExe;
}
bool faf_ground_before_water() {
    return g_profile == GameProfile::FafExe;
}
bool faf_ground_beyond_the_map() { return g_profile == GameProfile::FafExe; }
bool faf_unitview_ability_autodetect() {
    return g_profile == GameProfile::FafExe;
}

bool faf_unfinished_low_selection_priority() {
    return g_profile == GameProfile::FafExe;
}

bool faf_speed_without_end() { return g_profile == GameProfile::FafExe; }
bool faf_mesh_effect_file() { return g_profile == GameProfile::FafExe; }
bool faf_cartographic_effect_file() {
    return g_profile == GameProfile::FafExe;
}
bool faf_terrain_xp_ground_alpha() {
    return g_profile == GameProfile::FafExe;
}

} // namespace osc
