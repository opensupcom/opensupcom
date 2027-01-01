#pragma once

#include "core/types.hpp"
#include "ui/edit_control.hpp"
#include "ui/formation_drag.hpp"
#include "ui/scrolling.hpp"

#include <initializer_list>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

struct GLFWwindow;
struct lua_State;

namespace osc::sim {
class SimState;
enum class CommandType : u8;
}
namespace osc::picture {
class PictureSource;
}
namespace osc::renderer {
class Camera;
class RenderTransformInterpolator;
struct CommandGraph;
}

namespace osc::ui {

class InputHandler;
class UIControl;
class UIControlRegistry;
class WorldView;

/// The names are those of the scripts' event tables.
enum class UIEventType : u8 {
    KEY_DOWN = 0,
    KEY_UP = 1,
    MOUSE_MOTION = 2,
    BUTTON_PRESS = 3,
    BUTTON_RELEASE = 4,
    MOUSE_WHEEL = 5,
    CHAR = 6,
    MOUSE_ENTER = 7,   // synthetic: hover entered a control
    MOUSE_EXIT = 8,    // synthetic: hover left a control
    BUTTON_DCLICK = 9, // synthetic: second press of a double-click
    MOUSE_HOVER = 10,  // synthetic: cursor dwelled on a control
};
// These are all that retail has (MET_*).

struct SeenView; ///< what the player saw when an event came (ui_dispatch.cpp)

struct UIEvent {
    UIEventType type;
    i32 key_code = 0;     // GLFW key code or mouse button
    f64 mouse_x = 0;
    f64 mouse_y = 0;
    i32 modifiers = 0;    // GLFW mod bits
    f64 wheel_delta = 0;
    u32 char_code = 0;    // Unicode codepoint for CHAR events
    bool is_repeat = false; // GLFW_REPEAT (held key) vs fresh press
    i32 mouse_buttons = 0;  // held-button bitmask (1<<0 L, 1<<1 R, 1<<2 M) —
                            // for motion and wheel; a button's event has key_code
    std::shared_ptr<SeenView> seen; ///< of the mouse's
};

/// The table that scripts get for an event.
void push_event_table(lua_State* L, const UIEvent& ev);

/// Windows' own values for the time and the distance between two clicks.
inline constexpr f64 kDoubleClickSeconds = 0.5;
inline constexpr f64 kDoubleClickSlopPx = 4.0;
/// Windows' default hover time (SPI_GETMOUSEHOVERTIME).
inline constexpr f64 kMouseHoverSeconds = 0.4;

/// An order to go somewhere is, for a factory, an order for what it builds. Takes
/// those out of `ids` and returns them: the units of the category RALLYPOINT, and
/// only for Move, attack-move, Patrol and boarding (exe 0x008241c3, for the orders
/// at 0x0082623a, 0x008264fe and 0x00826ae9).
std::vector<u32> take_rally_factories(const sim::SimState& sim, sim::CommandType type,
                                      std::vector<u32>& ids);

struct PlannedBuilding {
    std::string blueprint;
    Vector3 at;
    bool allowed = false; ///< red, and left out, when it is not
    std::string refusal;  ///< the rule that says so, as can_order_build_at names it
};
/// What letting go of the button at (bx, bz) places after a press at (ax, az): the
/// building of the mode, or the active template with all of its buildings, once or in a
/// row. The preview draws this (exe 0x00858950) and the release orders it (0x00828dc0).
std::vector<PlannedBuilding> planned_buildings(lua_State* L, const sim::SimState& sim,
                                               f32 ax, f32 az, f32 bx, f32 bz, i32 army);
/// The same for the mouse where it is, on the ground or, over the minimap, where that says it is; in
/// points of a window of that size. Nothing without a building in hand, or away from the ground.
std::optional<std::vector<PlannedBuilding>> buildings_at_mouse(lua_State* L, const UIControlRegistry* registry,
                                                               const renderer::Camera& camera, f32 width,
                                                               f32 height, f32 mouse_x, f32 mouse_y, i32 army);

/// From GLFW's input to the scripts' HandleEvent.
class UIDispatch {
public:
    /// Forgets all pointers into a Lua state and its controls, because this lives longer than
    /// they do. To be called before such a state goes.
    void reset();

    void install_callbacks(GLFWwindow* window);

    /// The interface's part of a frame, before the picture is drawn: what the window
    /// system sent, then update_controls(). A click is picked before the held keys move
    /// the view on, and an OnFrame that puts a label at a place in the world finds the
    /// view that the picture will have.
    void run_frame(lua_State* L, UIControlRegistry& registry, f64 dt);

    /// In place of it in a frame without the match's rest: held keys and the sides of the screen move
    /// the view on, and everything else waits. The `dt` of the next run_frame() has this one in it.
    void move_views(lua_State* L, const UIControlRegistry& registry, f64 dt);

    /// Dispatch all buffered events to Lua UI controls.
    void dispatch_events(lua_State* L, UIControlRegistry& registry);

    void update_controls(lua_State* L, UIControlRegistry& registry, f64 dt);

    // Called by GLFW.
    void on_key(i32 key, i32 action, i32 mods);
    void on_mouse_button(i32 button, i32 action, i32 mods);
    void on_cursor_pos(f64 x, f64 y);
    void on_scroll(f64 y_offset);
    void on_char(u32 codepoint);
    void on_focus(bool focused);

    // The interface's time; fixed steps in a capture.
    void advance_input_time(f64 dt) { if (dt > 0) input_time_ += dt; }
    void update_formation_preview(lua_State* L);
    const FormationDrag& formation_drag() const { return formation_drag_; }

    UIControl* hover_control() const { return hover_control_; }

    /// The window's size in points and the camera of the world, every frame, also for views
    /// that were made before there was a renderer. `drawn` says where units are drawn between
    /// two ticks, `pictures` what there is.
    void set_frame_context(u32 w, u32 h, renderer::Camera* cam,
                           const renderer::RenderTransformInterpolator* drawn = nullptr,
                           picture::PictureSource* pictures = nullptr) {
        logical_w_ = w;
        logical_h_ = h;
        world_camera_ = cam;
        seen_ = nullptr; // another picture
        drawn_ = drawn;
        pictures_ = pictures;
    }

    /// The sides of the screen the pointer is pushed against this frame, each -1, 0 or
    /// 1; none but in full screen.
    void push_screen_side(i32 x, i32 y) {
        side_x_ = x;
        side_y_ = y;
    }

    f64 mouse_x() const { return mouse_x_; }
    f64 mouse_y() const { return mouse_y_; }

    /// The control with the largest Depth at that point; with the same depth the last child.
    UIControl* hit_test(lua_State* L, UIControl* root, f64 x, f64 y);

    /// Clicks on the world: selecting, dragging and orders. The only way there. True if it was
    /// used.
    bool handle_world_view_click(lua_State* L, WorldView* wv,
                                 const UIEvent& ev);

    /// Give the selected units the orders for planned_buildings().
    void issue_build_line(lua_State* L, sim::SimState* sim, ui::InputHandler* ih,
                          f32 ax, f32 az, f32 bx, f32 bz, bool shift);

    /// Is the wheel the interface's and not the camera's? By the controls of the last dispatch.
    bool wheel_over_ui();

    /// One edge, 0 if it cannot be worked out. The renderer places the minimap by it.
    f32 read_control_edge(lua_State* L, const UIControl* c, const char* edge);

    /// The units to show as selected: `selected`, and while a rectangle is
    /// dragged those in it (EXE 0x86aa4c, drawn at 0x803153).
    const std::set<u32>& shown_selected(const std::set<u32>& selected) {
        if (boxed_units_.empty()) return selected;
        shown_units_ = selected;
        shown_units_.insert(boxed_units_.begin(), boxed_units_.end());
        return shown_units_;
    }
    /// Are the lines of the orders shown? While Shift is held and there is a world
    /// to draw them in (exe 0x008748e0).
    bool command_graph_shown() const { return command_graph_shown_; }
    /// The orders of this frame, null while they are not shown.
    const renderer::CommandGraph* order_graph() const { return order_graph_.get(); }
    /// An order whose mark is dragged to go somewhere else (UICommandDragger, exe
    /// 0x00829b80).
    struct MarkDrag {
        u64 order = 0;       ///< its number, UnitCommand::made; 0: none is dragged
        bool moved = false;  ///< the mark is at x, y, z and not where the order goes
        bool allowed = true; ///< a building may be put there
        f32 x = 0, y = 0, z = 0;
    };
    const MarkDrag& mark_drag() const { return mark_drag_; }
    bool pointer_held() const { return pointer_held_; }

private:
    bool handle_formation_drag(lua_State* L, const UIEvent& ev);
    void begin_formation_drag(lua_State* L, WorldView* wv,
                             sim::SimState& sim, const UIEvent& ev,
                             sim::UnitCommand command,
                             const std::vector<u32>& members, i32 army);
    void cancel_formation_drag();

    /// A drag that began on the world: left to select or to place a row of
    /// structures, middle to pan. Retail makes each a dragger (EXE 0x876a03,
    /// 0x876a56, 0x876757), so the mouse is the drag's until the button comes
    /// up, whatever is under it then.
    /// Returns true when the event was the drag's.
    bool handle_world_drag(lua_State* L, const UIEvent& ev);
    /// Take the mouse into the selection rectangle, which exists from the first
    /// time it has moved more than SELECT_DRAG_PX from the press.
    void stretch_selection_box(lua_State* L, const UIEvent& ev);
    void follow_minimap(lua_State* L, const UIEvent& ev);
    void end_world_drag();

    /// While the camera is panned or spun the pointer is out of sight and stays
    /// where it is: only how far the mouse went counts, so no edge of the
    /// window ends it. Afterwards it is back where it was taken (EXE 0x873a10,
    /// 0x873bd0). Once a frame, after the events.
    void hold_pointer(lua_State* L);

    /// SPACE held while the mouse moves over the world spins its camera; the
    /// first motion without it, leaving the view, or letting go of the key
    /// turns the camera back (EXE 0x876543, 0x876dc4).
    void spin_with_space(const UIControlRegistry& registry, WorldView* wv,
                         const UIEvent& ev);
    void end_spin();

    /// Is one of these keys held? None is for a control that has the keyboard and asked
    /// for all of it (MAUI_KeyIsDown, EXE 0x7a4100): an edit takes the arrow keys.
    bool key_is_down(const UIControlRegistry& registry, std::initializer_list<i32> keys) const {
        return key_is_down(registry, keys, held_keys_);
    }
    static bool key_is_down(const UIControlRegistry& registry, std::initializer_list<i32> keys,
                            const std::set<i32>& held);
    /// The arrow keys, the sides of the screen, and Insert and Delete move the view that
    /// gets the global camera commands (CUIWorldView's frame, EXE 0x876d62..0x87702c).
    void drive_views(lua_State* L, const UIControlRegistry& registry, f64 dt);
    f64 moved_ = 0; ///< seconds by which move_views() has done it already

    /// Once a frame, after the events: show or hide the lines of the orders, and tell
    /// the shipped commandgraph.lua, which shows the pings then (exe 0x0082a323).
    void show_command_graph(lua_State* L, const UIControlRegistry& registry);

    // -- The marks of the orders --
    // Once a frame, after that: the orders as they are now, and the one the mouse is on.
    void follow_orders(lua_State* L, UIControlRegistry& registry);
    /// The order whose mark is there in the view under the mouse, or 0.
    u64 order_under(const UIControlRegistry& registry, f64 x, f64 y) const;
    /// A press on a mark takes it, at once: there is no distance to drag first (exe
    /// 0x00825476). True when there is one.
    bool take_mark(lua_State* L, WorldView* wv, const UIEvent& ev);
    void drag_mark(lua_State* L, const UIEvent& ev);
    /// The order gets its new target, if it may have it (exe 0x0082f87b, 0x008b6c90).
    void drop_mark(lua_State* L, const UIEvent& ev);
    /// Ctrl, Shift and the right button take the order under the mouse out of the queue
    /// of everybody who has it (exe 0x00876bd7).
    bool withdraw_order(lua_State* L, UIControlRegistry& registry, const UIEvent& ev);
    std::shared_ptr<const renderer::CommandGraph> order_graph_;
    MarkDrag mark_drag_;
    FormationDrag formation_drag_;
    WorldView* formation_view_ = nullptr; // cleared before registry purge/reset
    f64 input_time_ = 0;
    /// First the script's HandleEvent, then what the engine does for this kind of control. True
    /// if it was used up; an error counts as no.
    bool fire_handle_event(lua_State* L, UIControl* ctrl, const UIEvent& ev);

    /// A key press no control took: the key map, then the two keys the engine
    /// itself answers (Esc, and Enter for the chat).
    void dispatch_hotkey(lua_State* L, const UIEvent& ev);

    /// Note where the mouse is over the game world (GetMouseWorldPos /
    /// GetMouseScreenPos), and give a view that was built before the renderer
    /// knew it its camera, viewport and terrain.
    void track_world_cursor(lua_State* L, WorldView* wv, const UIEvent& ev);

    /// What the engine does for this kind of control: rows of a list, a scrollbar, the world.
    /// Only when the script has not used the event.
    bool fire_base_behavior(lua_State* L, UIControl* ctrl, const UIEvent& ev);

    /// Enter and exit: at the top of everything the mouse sends, also buttons and the wheel
    /// (exe 0x007ac0f1). So a button that a script has made anew under a still mouse hears
    /// MouseEnter just before the press; button.lua clicks only then.
    void track_hover(lua_State* L, UIControl* root, const UIEvent& ev);

    std::vector<UIEvent> pending_events_;
    std::shared_ptr<SeenView> seen_; ///< for the events that come before the next picture
    std::shared_ptr<SeenView> what_is_seen();
    /// So that a waiting event is looked up in the picture it was meant for.
    void keep_what_was_seen(const UIControlRegistry& registry);
    u32 logical_w_ = 0;
    u32 logical_h_ = 0;
    renderer::Camera* world_camera_ = nullptr;
    const renderer::RenderTransformInterpolator* drawn_ = nullptr;
    picture::PictureSource* pictures_ = nullptr;
    f64 mouse_x_ = 0;
    f64 mouse_y_ = 0;
    i32 mouse_buttons_held_ = 0; // bitmask of currently-held mouse buttons
    UIControl* hover_control_ = nullptr;

    // For double-clicks. The same button must have come up in between.
    f64 last_release_time_ = -1e9;
    i32 last_release_button_ = -1;
    f64 last_release_x_ = 0;
    f64 last_release_y_ = 0;

    // For MouseHover, once for each control.
    f64 last_motion_time_ = -1e9;
    bool hover_fired_ = false;

    // An Edit whose text is being selected with the mouse (control id, 0 =
    // none), and the clipboard Edits cut to and paste from.
    u32 edit_drag_id_ = 0;
    /// The next character belongs to a key the engine used itself.
    bool drop_char_ = false;
    ScrollDrag scroll_drag_;
    Clipboard clipboard_;

    // The drag that began on a world view, and that view (null without one).
    // Cleared before the view is freed.
    enum class WorldDrag : u8 { None, Select, Build, Pan, MiniMap, Mark };
    WorldDrag world_drag_ = WorldDrag::None;
    WorldView* drag_view_ = nullptr;
    f64 drag_x_ = 0.0; // Select: where it began. Pan: where the mouse last was.
    f64 drag_y_ = 0.0;
    static constexpr f64 SELECT_DRAG_PX = 4.0; // EXE 0xe4d3e0, read at 0x86a9f8

    std::set<u32> boxed_units_; // in the rectangle
    std::set<u32> shown_units_;

    GLFWwindow* window_ = nullptr;
    bool pointer_held_ = false;
    f64 held_x_ = 0.0;
    f64 held_y_ = 0.0;

    std::set<i32> held_keys_;      ///< as far as the events have been dispatched
    std::set<i32> keys_down_;      ///< as they are, for moving the view: that does not wait for the match
    i32 side_x_ = 0;
    i32 side_y_ = 0;
    u8 shift_held_ = 0; // bit 0 the left one, bit 1 the right one
    bool command_graph_shown_ = false;
    // The view SPACE is spinning, and where the mouse last was in it.
    WorldView* spin_view_ = nullptr;
    f64 spin_x_ = 0.0;
    f64 spin_y_ = 0.0;
    /// Retail spins only from closer than this (EXE 0x87657a, the console
    /// variable ren_BgLowerBound).
    static constexpr f32 SPIN_BELOW_ZOOM = 125.0f;

    // For wheel_over_ui().
    lua_State* cached_L_ = nullptr;
    UIControl* cached_root_ = nullptr;
};

} // namespace osc::ui
