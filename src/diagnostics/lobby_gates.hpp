#pragma once

#include "core/types.hpp"
#include <string>

// The tests that run inside the program and need the menu, the lobby or a network.

namespace osc::lua { class LuaState; }
namespace osc::sim { class SimState; class ThreadManager; }
namespace osc::ui { class UIControlRegistry; class WldUIProvider; }

namespace osc::diagnostics {

int run_mp_lan_test(bool is_host, const std::string& address,
                    osc::u16 port, osc::u32 frames, bool inject_desync);
int run_lan_lobby_test(bool is_host, const std::string& address,
                       osc::u16 port, osc::u32 frames, osc::u32 drop_at);
int run_stress_test(osc::sim::SimState* sim_state);
int run_dialog_skin_test(osc::lua::LuaState& ui_lua_state,
                         osc::ui::UIControlRegistry& ui_registry,
                         const std::string& map_path);
int run_uiutil_restart_test(osc::lua::LuaState& ui_lua_state,
                            osc::ui::UIControlRegistry& ui_registry,
                            const std::string& map_path);
int run_gameui_test(osc::lua::LuaState& ui_lua_state,
                    osc::ui::UIControlRegistry& ui_registry,
                    const std::string& map_path,
                    osc::ui::WldUIProvider& wld_provider);
int run_lobby_ai_test(osc::lua::LuaState& ui_lua_state,
                      osc::ui::UIControlRegistry& ui_registry,
                      const std::string& map_path,
                      osc::u32& ui_frame_count,
                      osc::sim::ThreadManager& ui_thread_manager);
int run_lobby_flow_test(osc::lua::LuaState& ui_lua_state,
                        osc::ui::UIControlRegistry& ui_registry,
                        const std::string& map_path,
                        osc::u32& ui_frame_count,
                        osc::sim::ThreadManager& ui_thread_manager);
int run_draw_test(osc::sim::SimState* sim_state);

/// Kills every commander but the first army's (or that one too) and plays on
/// until the shipped scripts end the match. Returns SimState::result_of(0).
osc::i32 play_to_the_end(osc::sim::SimState& sim, bool first_army_too);
int run_dispatch_test(osc::lua::LuaState& ui_lua_state,
                      osc::ui::UIControlRegistry& ui_registry,
                      const std::string& map_path);
int run_combo_test(osc::lua::LuaState& ui_lua_state,
                   osc::ui::UIControlRegistry& ui_registry,
                   const std::string& map_path);

/// `OSC_STAGE_UI_LUA`: a piece of Lua that runs once in the interface's state, for pictures of
/// its panels and dialogs. `OSC_STAGE_LUA` (src/main.cpp) does the same in the simulation's. At
/// frame `OSC_STAGE_UI_FRAME` (300 if not given), when a match from the lobby has its
/// interface.
/// At the same frame `OSC_STAGE_HOLD_KEY` (a GLFW key code; 340 is Shift) goes down and stays
/// down, and `OSC_STAGE_MOUSE` ("x,y", interface pixels) moves the mouse. With two places
/// ("x,y,x,y") and three frames the mouse drags from one to the other: at the second frame the
/// left button goes down, at the third the mouse is at the other.
/// A chunk that leaves the global `osc_stage_click` clicks there, down in this frame and up in
/// the next: a place, `{ x, y }`, or a text that is to be seen, in its middle. One that leaves
/// `osc_stage_texts`, a name, has every text that is to be seen written to the log, with its
/// place and colour, and how many plain rectangles there are of each colour. One that leaves
/// `osc_stage_keys` types that text; "\n", "\b", "\127" and "\27" are Enter, Backspace, Delete
/// and Escape. One that leaves `osc_stage_close` closes the window at the end of the frame.
/// At the first of `OSC_STAGE_MOVE_FRAMES` ("200,205") `OSC_STAGE_MOVE_KEY` (key codes with
/// commas between them) goes down and the side of the screen `OSC_STAGE_MOVE_SIDE` ("1,0" is
/// the right one) is pushed; at the second they are let go.
void stage_ui_lua_once(osc::lua::LuaState& ui_lua_state, long frame_index);

} // namespace osc::diagnostics
