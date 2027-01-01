#pragma once

#include <functional>
#include <string_view>

namespace osc {

/// Which program's behaviour is followed: that of the original or that of FAF, which has
/// patches for it. FAF if nothing says otherwise.
enum class GameProfile {
    FafExe,      ///< DEFAULT — FAF's patched exe.
    VanillaExe,  ///< Retail's unpatched engine.
};

GameProfile game_profile();
void set_game_profile(GameProfile p);
std::string_view game_profile_name();

/// By the files that are mounted, not by a path or a setting. With a function that asks for a
/// file, because osc_core must not know of the file system.
GameProfile detect_game_profile(
    const std::function<bool(std::string_view)>& file_exists);

/// For the game that is played, and it is logged. Others only detect.
void adopt_game_profile(const std::function<bool(std::string_view)>& file_exists);

// -- Where the two differ --
// One function for each place where FAF's program does something else, so that they can be
// found by `grep faf_`. Named after what is done.

/// An intel circle left behind by a slow unit is painted again after 5 ticks; vanilla waits 30
/// (exe 0x007767e8, FAF 0x0076f258).
bool faf_intel_raster_fast();

/// A paused unit reclaims nothing and earns nothing by it; in vanilla a pause does not reach a
/// reclaim at all (FAF 0x0061ff7b).
bool faf_pause_stops_reclaim();

/// A silo takes what its army has for the missile and gets on by that part of a block, and so
/// does whoever helps it. Vanilla's takes a block when it is paid for in full (FAF 0x005cf030,
/// 0x005cf430).
bool faf_fractional_silo_progress();

/// A unit that guards goes for no enemy beyond the range of its weapons; the original goes by
/// the blueprint's GuardScanRadius alone, and so do FAF's patrols (FAF 0x006acc95).
bool faf_guards_look_as_far_as_they_shoot();

/// OnMotionTurnEventChange is never called for aircraft in FAF (0x006b8fb9; exe 0x006bfa39). In
/// vanilla see Unit::update_air_turn_event.
bool faf_air_turn_events_suppressed();

/// What is still being built takes orders for later, an upgrade above all, when it is a CQUEMOV
/// unit; vanilla lets a FACTORY only (exe 0x006f6545, FAF 0x006efac9).
bool faf_unfinished_cquemov_takes_orders();

/// A unit still being built may be selected, if it carries CQUEMOV; vanilla allows it for a
/// FACTORY only, FAF for both (FAF 0x008c05fe).
bool faf_unfinished_cquemov_selectable();

/// A selected unit whose ranges are shown is left out of the overlays that are switched on, so
/// that it has them once (exe 0x007fefed, FAF 0x007f944d).
bool faf_selected_ranges_once();

/// TeamColorMode also takes a text with a colour for each army (FAF 0x00847e51, 0x0085db68);
/// vanilla has one for oneself, allies, enemies and neutrals each, from GameColors.lua.
bool faf_team_color_for_each_army();

/// A double click on a wall selects the walls in view, as it does with any other unit; vanilla
/// does nothing for WALL (exe 0x0086baa2, FAF 0x00865ec2).
bool faf_double_click_takes_walls();

/// FAF's gamemain.lua selects the commander at the start of a match when its panels are
/// there to show it (`repeat ... if not gameUIHidden`), vanilla's after three seconds.
bool faf_waits_for_its_panels();

/// The Reclaim button on empty ground gives no order (FAF 0x008218ab). Vanilla's sends the
/// selection there to reclaim nothing.
bool faf_reclaim_needs_a_target();

/// Ctrl does not make a move one in formation (FAF 0x0082074d). Dragging still does, and an
/// attack with Ctrl is one in formation.
bool faf_no_formation_move_by_key();

/// ChangeUnitArmy hands over a commander; vanilla's refuses (exe 0x00762da6, FAF 0x0075b816).
/// That a player cannot give theirs away is a rule of FAF's scripts. Both refuse a transport
/// that carries one, so ask this for the unit itself only.
bool faf_command_units_transferable();

/// A gun aims one tick ahead of the target only if that has not been moved yet in this tick
/// (FAF 0x00631a72). Vanilla always does (exe 0x00638280).
bool faf_aim_velocity_lead_conditional();

/// The point to aim at of a unit without TargetBones: half its height plus the blueprint's
/// CollisionOffset (FAF 0x006ab34d). In vanilla only half its height (Moho 0x10289c10).
bool faf_target_point_collision_offset();
// What a shot passes in a tick is made 1 % longer and not 10 %.
bool faf_narrow_projectile_collision_margin();
/// A shot hits the nearest of what it meets. In vanilla it is the first one in the order of the
/// grid (exe 0x006a45ce), and after a unit only that unit's own shield can still come before
/// it.
bool faf_shot_hits_the_nearest();
/// A mass deposit near the mouse draws a template as well as a single building. The original
/// draws single ones only (exe 0x00875bd0), and in FAF that is still so for hydrocarbon
/// (0x00870044).
bool faf_mass_deposit_draws_templates();
/// The ground is looked for before the water, so a projectile that meets the ground first does
/// not hear OnEnterWater / OnExitWater. The original looks at the water first (exe 0x006a3d21,
/// the ground at 0x006a403f).
bool faf_ground_before_water();
/// The ground goes on beyond the edge of the map, as high as the nearest point of it, so a projectile
/// that has left the map hits it (ProjectileMapEdgeCollision.cpp of FAF's patches). The original finds
/// no ground out there (exe 0x004776e0), and a shell falls until its lifetime is over.
bool faf_ground_beyond_the_map();

/// An aircraft does not react to the ground it touches (FAF 0x006c018b; Moho 0x1029ae30).
bool faf_air_skips_ground_contact();

/// What may come down over water is what has the category CANLANDONWATER (FAF 0x0062b84a),
/// which FAF's scripts give to transports, gunships and pods. In retail it is TRANSPORTATION
/// (exe 0x00632250).
bool faf_landing_on_water_by_category();

/// What a transport carries does not slow it (FAF 0x006a8b30).
bool faf_cargo_weighs_nothing();

/// Of what lies on its site a builder reclaims first what is OBSTRUCTSBUILDING, a category of
/// FAF's for wrecks, rocks and groups of trees, and the script does away with the rest (FAF
/// 0x005f6ed2). In vanilla it is all that is RECLAIMABLE, each single tree (exe 0x005fd9a2).
bool faf_reclaims_only_what_obstructs();

/// An engineer that mends a shield gives it as much of a tick's health as its army has paid of the
/// tick's work (ShieldRepairEfficiency.hook of FAF's patches). In the original it is all or nothing
/// (exe 0x005fcb7d).
bool faf_mends_shields_as_paid();

/// Nobody mends the shield of a damaged unit while that is off or down (ShieldRepairRegenFix.hook). The
/// original asks for it only when the unit itself is whole (exe 0x005fcabf).
bool faf_mends_no_shield_that_is_off();

/// How many steps of path search an army gets per tick: path_ArmyBudget is 2500 in FAF's exe
/// (0x00bd9b83), 1000 in retail's (0x00c1d213). The other path_ variables are the same in both.
bool faf_path_army_budget();

/// How many buffers of 200 particles there are: 4,096 in FAF's exe since game version 3841 (0x004928ed),
/// 400 in the original (exe 0x0049940d) and in FAF's before it.
bool faf_has_room_for_more_particles();

/// The panel of a unit works out its abilities from the blueprint (unitviewDetail.lua);
/// vanilla's shows Display.Abilities. For tests.
bool faf_unitview_ability_autodetect();

/// Unfinished LOWSELECTPRIO units have the selection priority 6 and not their blueprint's (FAF
/// 0x00863c13).
bool faf_unfinished_low_selection_priority();

/// The game speed goes up to 50 steps, which no machine keeps: as fast as it can. The original
/// ends at 10, that is ten times (exe 0x00892e1e, 0x00893dc8; FAF 0x0088d1fe, 0x0088e1a8).
bool faf_speed_without_end();

/// FAF has an effects/mesh.fx of its own: rocks and swaying trees go in before the water, the
/// personal shields sit closer to the hull and three dome shields are drawn from both sides.
/// Read by find_technique.
bool faf_mesh_effect_file();

/// FAF has an effects/cartographic.fx of its own: a map without colours for its heights gets
/// some, where vanilla's stays black. Read by the renderer.
bool faf_cartographic_effect_file();

/// FAF's TerrainAlbedoXP returns alpha 0.01, the plain ground of the other
/// terrain programs; vanilla's returns 0, so that ground adds nothing to the
/// glow. Read by the renderer when it builds a scene.
bool faf_terrain_xp_ground_alpha();

} // namespace osc
