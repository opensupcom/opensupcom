#pragma once
/// What the binding files share. They are split by the classes of the original's own list of
/// functions.
#include "core/types.hpp"

#include <spdlog/spdlog.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include "lua/lua_stubs.hpp"
#include "lua/lua_handles.hpp"

namespace osc {
struct Vector3;
}

namespace osc::sim {
class ArmyBrain;
using ::osc::Vector3;
class Entity;
class Manipulator;
class Projectile;
class Weapon;
class Platoon;
class SimCallbackQueue;
class SimState;
class Unit;
class Waitable;
}
namespace osc { class FrontEndData; class GameStateManager; }
namespace osc::audio { class SoundManager; }
namespace osc::renderer {
class Renderer;
}
namespace osc::ui {
class InputHandler;
class UIControl;
class WorldView;
class UIControlRegistry;
}

namespace osc::lua {

/// One row of a class's method table, which ends with {nullptr, nullptr}.
struct MethodEntry {
    const char* name;
    lua_CFunction func;

    /// Bit N: retail takes N values on the stack, self included. Zero: not looked up yet,
    /// nothing is checked.
    u64 retail_arity_mask = 0;

    /// Arguments, units and return values in words, for the rows that have been compared with
    /// retail.
    const char* retail_contract = nullptr;
};

// Null when there is none: a state for the interface has no simulation, and tests have no
// renderer.

sim::SimState* get_sim(lua_State* L);
renderer::Renderer* get_renderer(lua_State* L);
ui::InputHandler* get_input_handler(lua_State* L);
sim::SimCallbackQueue* get_callback_queue(lua_State* L);
ui::UIControlRegistry* get_ui_registry(lua_State* L);

// The object behind a script's `self`. Null and no error for one that is gone, because scripts
// go on calling after a unit's death.

// Entities, units, weapons, navigators, brains and platoons: lua_handles.hpp.
ui::UIControl* check_control(lua_State* L, int idx = 1);
void initialize_control_visibility(lua_State* L, ui::UIControl* ctrl);

// Used by several of the files.

i32 resolve_bone_index(const sim::Entity* e, lua_State* L, int arg);

/// Places that FindPlaceToBuild refused because of the threat there. For the log.
u64& find_place_threat_rejects();
u64& find_place_threat_rejects(i32 army);

/// Push a {x,y,z} array table, the shape every retail script expects.
void push_vector3(lua_State* L, const sim::Vector3& v);
void push_vector2(lua_State* L, f32 x, f32 y);
/// As an array or with x, y, z. False when it is neither.
bool read_vector3(lua_State* L, int idx, sim::Vector3& out);

/// By the name of the threat type ("Surface", "Air", ...).
f32 get_unit_threat_for_type(const sim::Unit* unit, const char* type);
sim::Manipulator* check_manip_base(lua_State* L);
sim::Manipulator* check_manip_base_at(lua_State* L, int index);
void destroy_manipulator(lua_State* L, sim::Manipulator* manipulator);

// A GLOBAL whose implementation travelled with a class family: _c_CreateDecal
// is registered by register_ui_bindings but defined in the UserDecal block.
// Globals and their class families do not partition cleanly, so a few of these
// are expected as the split proceeds.
int l_c_CreateDecal(lua_State* L);

// The method tables repeat what a class inherits, so entity methods are named in many of them.

int entity_AdjustHealth(lua_State* L);
int entity_BeenDestroyed(lua_State* L);
int entity_Destroy(lua_State* L);
int entity_GetArmy(lua_State* L);
int entity_GetBlueprint(lua_State* L);
int entity_GetEntityId(lua_State* L);
int entity_GetHealth(lua_State* L);
int entity_GetMaxHealth(lua_State* L);
int entity_GetOrientation(lua_State* L);
int entity_GetPosition(lua_State* L);
int entity_SetCollisionShape(lua_State* L);
int entity_SetHealth(lua_State* L);
int entity_SetMaxHealth(lua_State* L);
int entity_SetMesh(lua_State* L);
int entity_SetOrientation(lua_State* L);
int entity_SetPosition(lua_State* L);
int entity_SetScale(lua_State* L);
/// Display.UniformScale of its blueprint, and 1 for none: by this the scale that a script gives is ours.
f32 blueprint_scale(lua_State* L, const sim::Entity& e);

/// Defined with the sounds.
int weapon_PlaySound(lua_State* L);

int entity_GetHeading(lua_State* L);

/// Readers the interface's UserUnit shares with the sim's Unit: they answer from
/// the unit alone and touch neither state's tables (ui_user_unit.cpp).
int entity_GetFractionComplete(lua_State* L);
int entity_SetCustomName(lua_State* L);
int unit_GetBuildRate(lua_State* L);
int unit_GetEconData(lua_State* L);
int unit_GetFuelRatio(lua_State* L);
int unit_GetMissileInfo(lua_State* L);
int unit_GetShieldRatio(lua_State* L);
int unit_GetStat(lua_State* L);
int unit_GetUnitId(lua_State* L);
int unit_GetWorkProgress(lua_State* L);
int unit_IsAutoMode(lua_State* L);
int unit_IsIdleState(lua_State* L);
int unit_IsInCategory(lua_State* L);
int unit_IsOverchargePaused(lua_State* L);
int unit_IsRepeatQueue(lua_State* L);
int unit_IsStunned(lua_State* L);
/// Raise what retail's game-object extractor raises for the table at `idx`.
void raise_no_game_object(lua_State* L, int idx);
int entity_SetVizToAllies(lua_State* L);
int entity_SetVizToEnemies(lua_State* L);
int entity_SetVizToFocusPlayer(lua_State* L);
int entity_SetVizToNeutrals(lua_State* L);

// Short names for lua/lua_stubs.hpp. Pointers to functions, not functions.
inline int (*const stub_noop)(lua_State*) = lua_stubs::noop;
inline int (*const stub_return_false)(lua_State*) = lua_stubs::return_false;

// Defined with the texts, used wherever a control lays one out.

void update_font_metrics(ui::UIControl* ctrl);
void update_text_advance(ui::UIControl* ctrl);
void push_font_lazyvars(lua_State* L, int self_idx, ui::UIControl* ctrl);
void set_lazyvar_value(lua_State* L, int self_idx, const char* name, f32 value);

// Defined beside the control that each of them makes.

int l_AddInputCapture(lua_State* L);
int l_AnyInputCapture(lua_State* L);
int l_GetInputCapture(lua_State* L);
int l_InternalCreateBorder(lua_State* L);
int l_InternalCreateDragger(lua_State* L);
int l_InternalCreateHistogram(lua_State* L);
int l_InternalCreateMapPreview(lua_State* L);
int l_InternalCreateMovie(lua_State* L);
int l_PostDragger(lua_State* L);
int l_RemoveInputCapture(lua_State* L);
int l_c_CreateCursor(lua_State* L);
void call_on_init(lua_State* L, int self_idx, const char* factory);
void create_lazyvar(lua_State* L, int self_idx, const char* name);

/// The size of the picture in a file, or nothing if no file there has one. The
/// outermost `border` texels at each side are not of the picture: they are there for
/// the filter, and neither shown nor counted (EXE 0x448120). The controls that take a
/// file for a part of the interface say 1, and so do scripts that say nothing.
std::optional<std::pair<i32, i32>> picture_dimensions(lua_State* L, const std::string& path,
                                                      i32 border);
/// Whether there is such a file, and all of it makes a picture. It is then on the
/// graphics card, where the next frame finds it.
bool picture_is_readable(lua_State* L, const std::string& path);

ui::WorldView* check_world_view(lua_State* L, int idx = 1);
/// The registry keeps a raw pointer to the main world view; its destruction
/// must take that pointer with it.
void forget_main_world_view(lua_State* L, const ui::WorldView* wv);
// Only the present FAF calls these.
int l_UI_DrawCircle(lua_State* L);
int l_UI_DrawLine(lua_State* L);
int l_UI_DrawRect(lua_State* L);
/// UnProject(view, screen) -> place on the map.
int l_UnProject(lua_State* L);
int l_GetCamera(lua_State* L);
int l_SyncPlayableRect(lua_State* L);
int l_InternalCreateWldUIProvider(lua_State* L);
int l_InternalCreateWorldMesh(lua_State* L);

/// The scripts have asked for "tutorial" or "multiplayer", which we do not have. The
/// frame loop answers (serve_launch_request): the main menu, and a sentence.
void ask_for_unsupported(lua_State* L, const char* what);
/// Where a lobby keeps the name it was created with, as "_c_object" its object.
inline constexpr const char* kLobbyPlayerName = "_c_player_name";
int l_InternalCreateDiscoveryService(lua_State* L);
int l_InternalStartSteamDiscoveryService(lua_State* L);
int l_IsSignedInToSteam(lua_State* L);

bool extract_sound_table(lua_State* L, int idx,
                         std::string& bank, std::string& cue,
                         std::string* lod_cutoff = nullptr);
audio::SoundManager* get_sound_mgr(lua_State* L);

// --- Session/system globals shared across the UI files ---------------------
bool global_is_defined(lua_State* L, const char* name);
int l_ConExecute(lua_State* L);
int l_ConExecuteSave(lua_State* L);
int l_CurrentTime(lua_State* L);
int l_GetGameSpeed(lua_State* L);
int l_GetGameTime(lua_State* L);
int l_GetSimRate(lua_State* L);
int l_GetSystemTimeSeconds(lua_State* L);
int l_SessionRequestPause(lua_State* L);
int l_SessionResume(lua_State* L);
int l_SessionIsPaused(lua_State* L);
int l_SetGameSpeed(lua_State* L);
int l_ui_GameTick(lua_State* L);
int l_ui_GetGameTimeSeconds(lua_State* L);
int l_ui_GameTime(lua_State* L);
int l_ui_FormatTime(lua_State* L);
int l_ui_SessionGetScenarioInfo(lua_State* L);
osc::FrontEndData* get_front_end_data(lua_State* L);
osc::GameStateManager* get_game_state_mgr(lua_State* L);
/// The game's text for this key in the language of the interface, or `text`.
std::string game_text(lua_State* L, const char* key, const char* text);

int l_AudioSetLanguage(lua_State* L);
int l_DisableWorldSounds(lua_State* L);
int l_EnableWorldSounds(lua_State* L);
int l_HasLocalizedVO(lua_State* L);
int l_SoundIsPrepared(lua_State* L);
int l_GetCueBank(lua_State* L);
int l_StartSound(lua_State* L);
int l_ExitApplication(lua_State* L);
int l_ExitGame(lua_State* L);
int l_SetInvertMidMouseButton(lua_State* L); // faf_extensions.cpp
int l_GetArmyScore(lua_State* L);
int l_GetFromCurrentProfile(lua_State* L);
int l_GetFrontEndData(lua_State* L);
int l_HasCommandLineArg(lua_State* L);
int l_IsObserver(lua_State* L);
int l_PauseSound(lua_State* L);
int l_SetVolume(lua_State* L);
int l_GetAntiAliasingOptions(lua_State* L);
int l_GetVolume(lua_State* L);
int l_PauseVoice(lua_State* L);
int l_PlaySound(lua_State* L);
int l_PlayVoice(lua_State* L);
int l_SetFrontEndData(lua_State* L);
int l_SetToCurrentProfile(lua_State* L);
int l_StopSound(lua_State* L);
int l_StopAllSounds(lua_State* L);
// The interface's questions about the match, and its settings (exe 0x0089dd30, 0x0089db50,
// 0x0089e210, 0x008cf070, 0x0088bf60).
int l_ui_SessionIsMultiplayer(lua_State* L);
int l_ui_SessionIsReplay(lua_State* L);
int l_ui_SessionEndGame(lua_State* L);
int l_ui_GetOptions(lua_State* L);
int l_ui_PrefetchSession(lua_State* L);
int l_ui_GpgNetSend(lua_State* L);

// The panel of ranges and the border of the map (exe 0x0084c6b0, 0x0084cac0, 0x0084ddb0,
// 0x0084df20).
int l_ui_SetOverlayFilter(lua_State* L);
int l_ui_SetOverlayFilters(lua_State* L);
int l_ui_MapBorderAdd(lua_State* L);
int l_ui_MapBorderClear(lua_State* L);
int l_ui_TeamColorMode(lua_State* L);

// The files that the windows for saving, loading and replays show (ui_special_files.cpp).
int l_GetSpecialFiles(lua_State* L);
int l_GetSpecialFileInfo(lua_State* L);
int l_GetSpecialFilePath(lua_State* L);
int l_RemoveSpecialFile(lua_State* L);
int l_InternalSaveGame(lua_State* L);
int l_LaunchReplaySession(lua_State* L);
int l_CopyCurrentReplay(lua_State* L);
int l_RemoveProfileDirectories(lua_State* L);
int l_LoadSavedGame(lua_State* L);

int l_GetSessionClients(lua_State* L);
int l_RestartSession(lua_State* L);
int l_SessionCanRestart(lua_State* L);

int l_AddSelectUnits(lua_State* L);
int l_AddToSessionExtraSelectList(lua_State* L);
int l_GetArmyAvatars(lua_State* L);
int l_GetAssistingUnitsList(lua_State* L);
int l_GetFireState(lua_State* L);
int l_GetIdleEngineers(lua_State* L);
int l_GetIdleFactories(lua_State* L);
int l_GetIsAutoMode(lua_State* L);
int l_GetScriptBit(lua_State* L);
int l_ToggleScriptBit(lua_State* L);
int l_SetAutoMode(lua_State* L);
int l_GetIsAutoSurfaceMode(lua_State* L);
int l_GetIsPaused(lua_State* L);
int l_SetPaused(lua_State* L);
int l_GetIsSubmerged(lua_State* L);
int l_GetSelectedUnits(lua_State* L);
int l_GetValidAttackingUnits(lua_State* L);
int l_IssueDockCommand(lua_State* L);
int l_SelectUnits(lua_State* L);
/// What `focus`'s army remembers of a unit it cannot see, as the unit's own
/// table in the interface (ui_user_unit.cpp). push_unit_for_ui is the usual one.
void push_recon_unit_for_ui(lua_State* L, u32 entity_id, i32 focus);
/// Is it one of those the local player commands? An observer commands nobody, and is told of
/// everybody what the player is told of the player's own. Selecting a stranger is for looking:
/// its orders, queue, economy, cargo and modes are not shown.
bool players_own(lua_State* L, const sim::Entity& e);
/// What a unit works on: the target of its task, or else what a script gave to
/// SetFocusEntity. Retail keeps both in one field (Unit+0x4d0), which its tasks set
/// as well (DLL 0x101e16e0 build, upgrade and repair, 0x101ef47e capture, 0x10208eef
/// reclaim) and the user side copies (0x008ca509).
u32 focus_of(const sim::Unit& unit);

/// Retail's ProcessInfoPair: ask the sim to change a mode of these units on a
/// tick, through the queue the orders take (sim_input.cpp applies it).
void queue_process_info(lua_State* L, std::vector<u32> ids, const char* key,
                        const std::string& value);

/// Is argument 1, a table of the interface's, a unit that no longer exists?
bool user_unit_is_gone(lua_State* L);
int l_UISelectionByCategory(lua_State* L);
int l_UISelectAndZoomTo(lua_State* L);
int l_UIZoomTo(lua_State* L);
int l_SetAutoSurfaceMode(lua_State* L);
int l_SetFireState(lua_State* L);
int l_ValidateUnitsList(lua_State* L);

int l_AddCommandFeedbackBlip(lua_State* L);
int l_ClearBuildTemplates(lua_State* L);
int l_ClearSessionExtraSelectList(lua_State* L);
int l_GetActiveBuildTemplate(lua_State* L);
int l_GetAttachedUnitsList(lua_State* L);
int l_GetFocusArmy(lua_State* L);
int l_GetSessionExtraSelectList(lua_State* L);
int l_GetUnitCommandData(lua_State* L);
int l_GetUnitCommandFromCommandCap(lua_State* L);
int l_IssueBlueprintCommand(lua_State* L);
int l_IssueBuildMobile(lua_State* L);
int l_IssueCommand(lua_State* L);
int l_IssueUnitCommand(lua_State* L);
int l_RemoveFromSessionExtraSelectList(lua_State* L);
int l_SetActiveBuildTemplate(lua_State* L);
int l_GenerateBuildTemplateFromSelection(lua_State* L);
int l_ToggleFireState(lua_State* L);
int l_SetFocusArmy(lua_State* L);
int l_SimCallback(lua_State* L);

int l_ClearCurrentFactoryForQueueDisplay(lua_State* L);
int l_DecreaseBuildCountInQueue(lua_State* L);
int l_IncreaseBuildCountInQueue(lua_State* L);
int l_GetBlueprintIconPath(lua_State* L);
int l_GetCurrentUIState(lua_State* L);
int l_GetRolloverInfo(lua_State* L);
int l_GetHighlightCommand(lua_State* L);
int l_GetUnitById(lua_State* L);
int l_IN_AddKeyMapTable(lua_State* L);
int l_IN_ClearKeyMap(lua_State* L);
int l_IN_RemoveKeyMapTable(lua_State* L);
int l_IsKeyDown(lua_State* L);
int l_PeekCurrentFactoryForQueueDisplay(lua_State* L);
int l_SetCurrentFactoryForQueueDisplay(lua_State* L);
int l_SessionIsActive(lua_State* L);
int l_SessionIsGameOver(lua_State* L);
// Vector maths, for both states.
int l_VDist2(lua_State* L);
int l_VDist2Sq(lua_State* L);
int l_VDist3(lua_State* L);
int l_VDist3Sq(lua_State* L);
// The same for the rest of the family: a script of FAF names VDiff when it is loaded, so all
// must be there.
int l_VAdd(lua_State* L);
int l_VDiff(lua_State* L);
int l_VDot(lua_State* L);
int l_VMult(lua_State* L);
int l_VPerpDot(lua_State* L);
int l_MATH_Lerp(lua_State* L);

int l_GetArmiesTable(lua_State* L);
int l_ui_IsAlly(lua_State* L);
int l_ui_IsEnemy(lua_State* L);
int l_ui_IsNeutral(lua_State* L);
int l_SessionGetLocalCommandSource(lua_State* L);
int l_SessionGetCommandSourceNames(lua_State* L);
int l_ui_SessionGetScenarioInfo(lua_State* L);
int l_WorldIsLoading(lua_State* L);
int l_WorldIsPlaying(lua_State* L);
int l_ui_EntityCategoryContains(lua_State* L);
int l_ui_EntityCategoryFilterDown(lua_State* L);
int l_ui_EntityCategoryFilterOut(lua_State* L);
int l_ui_EntityCategoryGetUnitList(lua_State* L);

int l_LaunchSinglePlayerSession(lua_State* L);

int l_GetPreference(lua_State* L);
/// The names of the profiles in the settings.
std::vector<std::string> profile_names(lua_State* L);
/// Of the one that is in use, "" without one.
std::string current_profile_name(lua_State* L);
int l_DebugFacilitiesEnabled(lua_State* L);
int l_SavePreferences(lua_State* L);
int l_SetPreference(lua_State* L);
int l_ui_ForkThread(lua_State* L);
// A script of FAF reads the name when it is loaded.
int l_OpenURL(lua_State* L);
int l_ui_KillThread(lua_State* L);
int l_ui_WaitFor(lua_State* L);
/// When argument 1 is a camera: what WaitFor(camera) waits for. Null for anything else.
sim::Waitable* camera_arrival(lua_State* L);

// Method tables of the classes. `extern` is needed, because a const object at namespace scope
// is otherwise private to its file.

extern const MethodEntry camera_methods[];

// sim_manipulator.cpp
extern const MethodEntry manipulator_methods[];
extern const MethodEntry aim_manipulator_methods[];
extern const MethodEntry animation_manipulator_methods[];
extern const MethodEntry rotate_manipulator_methods[];
extern const MethodEntry slide_manipulator_methods[];
extern const MethodEntry thrust_manipulator_methods[];
extern const MethodEntry builder_arm_methods[];

// sim_effects_decals.cpp
extern const MethodEntry user_decal_methods[];
extern const MethodEntry ieffect_methods[];

// sim_collision_beam.cpp
extern const MethodEntry collision_beam_methods[];

// sim_shield_blip.cpp
extern const MethodEntry shield_methods[];
extern const MethodEntry blip_methods[];

// sim_ai.cpp
extern const MethodEntry aibrain_methods[];
extern const MethodEntry platoon_methods[];

// sim_weapon_projectile.cpp
extern const MethodEntry projectile_methods[];
extern const MethodEntry weapon_methods[];
extern const MethodEntry prop_methods[];

// ui_widgets.cpp
extern const MethodEntry ui_text_methods[];
extern const MethodEntry ui_edit_methods[];
extern const MethodEntry ui_item_list_methods[];
extern const MethodEntry ui_scrollbar_methods[];

// ui_chrome.cpp
extern const MethodEntry ui_border_methods[];
extern const MethodEntry ui_dragger_methods[];
extern const MethodEntry ui_cursor_methods[];
extern const MethodEntry ui_movie_methods[];
extern const MethodEntry ui_map_preview_methods[];
extern const MethodEntry ui_histogram_methods[];

// ui_world.cpp
extern const MethodEntry ui_world_mesh_methods[];
extern const MethodEntry ui_wlduiprovider_methods[];
extern const MethodEntry ui_worldview_methods[];

// ui_lobby.cpp
extern const MethodEntry ui_discovery_methods[];
extern const MethodEntry ui_lobby_methods[];

// ui_control.cpp
extern const MethodEntry ui_control_methods[];
extern const MethodEntry ui_group_methods[];
extern const MethodEntry ui_frame_methods[];
extern const MethodEntry ui_bitmap_methods[];

// sim_unit.cpp
extern const MethodEntry entity_methods[];
extern const MethodEntry unit_methods[];
extern const MethodEntry motor_fall_down_methods[];
extern const MethodEntry navigator_methods[];
extern const MethodEntry collision_manipulator_methods[];
extern const MethodEntry empty_methods[];
extern const MethodEntry decal_handle_methods[];
extern const MethodEntry entity_category_methods[];

// sim_ai.cpp
extern const MethodEntry aipersonality_methods[];

} // namespace osc::lua
