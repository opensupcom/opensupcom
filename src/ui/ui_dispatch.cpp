#include "ui/ui_dispatch.hpp"
#include "ui/build_in_hand.hpp"
#include "ui/ui_control.hpp"
#include "ui/command_mode.hpp"
#include "ui/console_var.hpp"
#include "ui/control_layout.hpp"
#include "ui/keyboard_focus.hpp"
#include "ui/keymap.hpp"
#include "ui/lua_call.hpp"
#include "ui/world_view.hpp"
#include "core/frame_meter.hpp"
#include "core/game_state.hpp"
#include "core/profiler.hpp"
#include "core/game_profile.hpp"
#include "sim/command_names.hpp"
#include "picture/picture_source.hpp"
#include "renderer/camera.hpp"
#include "renderer/command_graph.hpp"
#include "renderer/render_transform.hpp"
#include "ui/input_handler.hpp"
#include "sim/sim_state.hpp"
#include "sim/entity_registry.hpp"
#include "sim/unit.hpp"
#include "sim/unit_command.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/lua_state.hpp"
#include "lua/lua_value.hpp"
#include "lua/script_task.hpp"
#include "lua/sim_callbacks.hpp"
#include "blueprints/blueprint_store.hpp"
#include "sim/formation_instance.hpp"

#include <GLFW/glfw3.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <utility>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::ui {

/// What the player saw when the mouse did something: the cameras, and for a click where everything was
/// drawn. The match may be calculated just then, and then the event waits while the view goes on.
struct SeenView {
    std::vector<std::pair<const renderer::Camera*, renderer::Camera>> cameras;
    std::shared_ptr<const renderer::RenderTransformInterpolator> places;
    bool waited = false;
};

// From the blueprint, in the interface's own state.
static int area_selection_priority(lua_State* L, const std::string& bp_id,
                                   bool unfinished, bool low_priority) {
    if (faf_unfinished_low_selection_priority() && unfinished && low_priority)
        return 6;
    const int top = lua_gettop(L);
    int priority = 1;
    lua_getglobal(L, "__blueprints");
    if (lua_istable(L, -1)) {
        lua_pushstring(L, bp_id.c_str()); lua_gettable(L, -2);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "General"); lua_gettable(L, -2);
            if (lua_istable(L, -1)) {
                lua_pushstring(L, "SelectionPriority"); lua_gettable(L, -2);
                const double value = lua_tonumber(L, -1);
                if (lua_isnumber(L, -1) && std::isfinite(value))
                    priority = static_cast<int>(std::clamp(value, 1.0,
                        static_cast<double>(std::numeric_limits<int>::max())));
            }
        }
    }
    lua_settop(L, top);
    return priority;
}

/// SelectionMeshScaleX, Y and Z of a unit's blueprint: how much of its mesh the
/// selection rectangle has to touch.
static std::array<f32, 3> selection_mesh_scale(lua_State* L,
                                               const std::string& bp_id) {
    std::array<f32, 3> scale{1, 1, 1};
    const int top = lua_gettop(L);
    lua_getglobal(L, "__blueprints");
    if (lua_istable(L, -1)) {
        lua_pushstring(L, bp_id.c_str());
        lua_gettable(L, -2);
        const char* const names[] = {"SelectionMeshScaleX", "SelectionMeshScaleY",
                                     "SelectionMeshScaleZ"};
        for (size_t i = 0; i < 3 && lua_istable(L, top + 2); ++i) {
            lua_pushstring(L, names[i]);
            lua_gettable(L, top + 2);
            if (lua_isnumber(L, -1))
                scale[i] = static_cast<f32>(lua_tonumber(L, -1));
            lua_settop(L, top + 2);
        }
    }
    lua_settop(L, top);
    return scale;
}

// formation_drag.hpp knows neither the simulation nor Lua, so this is here.
FormationDrag::FormationDrag() = default;
FormationDrag::~FormationDrag() = default;
f32 FormationDrag::heading() const { return command().formation_heading; }

const sim::UnitCommand& FormationDrag::command() const {
    static const sim::UnitCommand empty{};
    return command_ ? *command_ : empty;
}
void FormationDrag::cancel() {
    command_.reset();
    members_.clear(); choices_.clear(); locations_.clear(); layout_members_.clear();
    button_ = -1; army_ = -1; ready_ = false; append_ = false;
    layout_dirty_ = true;
}

void FormationDrag::begin(sim::UnitCommand command, std::vector<u32> members,
                          i32 army, int button, bool append, double now,
                          std::vector<std::string> choices) {
    cancel();
    command_ = std::make_unique<sim::UnitCommand>(std::move(command));
    command_->command_id = 0;
    command_->formation.reset();
    members_ = std::move(members);
    choices_ = std::move(choices);
    army_ = army;
    button_ = button;
    append_ = append;
    began_ = now;
    last_direction_point_ = command_->target_pos;
}

void FormationDrag::cycle(double now) {
    // The next formation of the list. The place of the press stays (Moho 0x10400940).
    if (!active() || choices_.size() <= 1) return;
    const auto it = std::find(choices_.begin(), choices_.end(), command_->formation_name);
    const size_t index = it == choices_.end() ? 0 :
        (static_cast<size_t>(it - choices_.begin()) + 1) % choices_.size();
    command_->formation_name = choices_[index];
    began_ = now - .5;
    layout_dirty_ = true;
}

void FormationDrag::update(lua_State* L, const sim::SimState& sim,
                           Vector3 cursor, double now) {
    if (!active() || !L || command_->formation_name.empty()) return;
    // After half a second, and then when the mouse has gone far enough in the world, from the
    // press and from the last place (Moho 0x1040011d, 0x104007c0). The distance says nothing
    // about the spacing.
    if (now - began_ < .5) return;
    auto distance2 = [](Vector3 a, Vector3 b) {
        float x = a.x-b.x, y = a.y-b.y, z = a.z-b.z;
        return x*x + y*y + z*z;
    };
    const bool rotate = distance2(last_direction_point_, cursor) >= .0025f &&
                        distance2(command_->target_pos, cursor) >= .0025f;
    if (rotate) {
        command_->formation_heading = std::atan2(cursor.x-command_->target_pos.x,
                                                cursor.z-command_->target_pos.z)
                                      * (180.f / 3.1415927410125732f);
        last_direction_point_ = cursor;
    }
    ready_ = true;
    // Only the player's own units. Whether a place is taken is asked when they arrive; here it
    // would give away what is hidden.
    std::vector<const sim::Unit*> units;
    std::vector<u32> live;
    for (u32 id : members_) {
        const auto* e = sim.entity_registry().find(id);
        if (!e || !e->is_unit() || e->destroyed() || e->is_killed() ||
            army_ < 0 || e->army() != army_) continue;
        const auto* u = static_cast<const sim::Unit*>(e);
        if (u->max_speed() <= 0 || u->transport_id() || u->is_being_built()) continue;
        units.push_back(u);
        live.push_back(id);
    }
    // Only when the mouse has moved far enough, or when a unit has died (Moho 0x104007c0).
    if (!rotate && !layout_dirty_ && live == layout_members_ && !locations_.empty()) return;
    layout_members_ = std::move(live);
    layout_dirty_ = false;
    const auto authored = sim::authored_formation_locations(
        L, units, command_->formation_name, command_->target_pos,
        sim::euler_to_quat(command_->formation_heading * .017453292519943295f, 0, 0),
        [&](const sim::Unit& u) {
            // The interface's tables of the units. formations.lua reads only their blueprints.
            lua::push_unit_for_ui(L, const_cast<sim::Unit*>(&u));
        });
    locations_.clear();
    for (const auto& slot : authored)
        locations_.push_back({slot.entity_id, slot.position, slot.authored_position});
    auto* store = lua::LuaState::get_blueprint_store(L);
    for (auto& slot : locations_) {
        const auto* unit = static_cast<const sim::Unit*>(sim.entity_registry().find(slot.entity_id));
        float size_y = unit->blueprint_size().y, elevation = 0;
        const int top = lua_gettop(L);
        if (store) if (const auto* bp = store->find(unit->blueprint_id())) {
            store->push_lua_table(*bp, L);
            lua_pushstring(L,"Physics"); lua_gettable(L,-2);
            if (lua_istable(L,-1)) {
                lua_pushstring(L,"Elevation"); lua_gettable(L,-2);
                if (lua_isnumber(L,-1)) elevation = static_cast<float>(lua_tonumber(L,-1));
            }
        }
        lua_settop(L,top);
        // The height for the preview only: the ground or the water, plus SizeY and
        // Physics.Elevation (Moho 0x1041e44b).
        slot.position.y = sim.surface_height(slot.position.x,slot.position.z) + size_y + elevation;
    }
}

static sim::SimState* wv_get_sim(lua_State* L);
static UIControlRegistry* wv_get_ui_registry(lua_State* L);
static ui::InputHandler* wv_get_input_handler(lua_State* L);
static bool is_press(const UIEvent& ev);
static void issue_order(lua_State* L, sim::SimState& sim, const std::vector<u32>& ids,
                        sim::UnitCommand cmd, bool append);

std::vector<u32> take_rally_factories(const sim::SimState& sim, sim::CommandType type,
                                      std::vector<u32>& ids) {
    std::vector<u32> factories;
    if (type != sim::CommandType::Move && type != sim::CommandType::AggressiveMove &&
        type != sim::CommandType::Patrol && type != sim::CommandType::TransportLoad)
        return factories;
    std::erase_if(ids, [&](u32 id) {
        const auto* e = sim.entity_registry().find(id);
        if (!e || !e->is_unit() || !e->has_category("RALLYPOINT")) return false;
        factories.push_back(id);
        return true;
    });
    return factories;
}

std::vector<PlannedBuilding> planned_buildings(lua_State* L, const sim::SimState& sim,
                                               f32 ax, f32 az, f32 bx, f32 bz, i32 army) {
    std::vector<PlannedBuilding> planned;
    const BuildInHand& in_hand = build_in_hand(L);
    const std::string& building = in_hand.blueprint;
    const f32 foot_x = in_hand.foot_x, foot_z = in_hand.foot_z;
    const auto plan = [&](const std::string& id, f32 x, f32 z) {
        const Vector3 at = sim.build_place(id, x, z);
        planned.push_back({id, at});
        planned.back().allowed = sim.can_order_build_at(id, at.x, at.z, army, &planned.back().refusal);
    };
    // Whether there is a row at all is up to the building of the mode, which of a
    // template is the first one (exe 0x00828c91).
    const f32 step = sim.build_row_step(building);
    if (step <= 0) bx = ax, bz = az;
    const auto group = lua::active_build_template(L);
    if (group.buildings.empty()) {
        for (const auto& s : build_line_sites(ax, az, bx, bz, foot_x, foot_z, step, step))
            plan(building, s.x, s.z);
    } else {
        // One template beside the other. Its places are counted from the middle of the
        // first cell (exe 0x00829034).
        for (const auto& s :
             build_line_sites(ax, az, bx, bz, foot_x, foot_z, group.width, group.depth))
            for (const auto& b : group.buildings)
                plan(b.blueprint, s.x - 0.5f * foot_x + 0.5f + b.x, s.z - 0.5f * foot_z + 0.5f + b.z);
        return planned;
    }
    if (!in_hand.in_reach) return planned;
    // Within reach of everybody who is selected, by their middles (exe 0x008c73b0).
    const auto* ih = wv_get_input_handler(L);
    const auto builders = ih ? ih->commanded(sim) : std::vector<u32>{};
    for (auto& b : planned)
        b.allowed = b.allowed && !builders.empty() &&
                    std::all_of(builders.begin(), builders.end(), [&](u32 id) {
                        const auto& unit =
                            static_cast<const sim::Unit&>(*sim.entity_registry().find(id));
                        const f32 reach = sim::max_build_distance(L, unit);
                        return reach <= 0 || std::hypot(unit.position().x - b.at.x,
                                                        unit.position().z - b.at.z) <= reach;
                    });
    return planned;
}

std::optional<std::vector<PlannedBuilding>> buildings_at_mouse(lua_State* L, const UIControlRegistry* registry,
                                                               const renderer::Camera& camera, f32 width,
                                                               f32 height, f32 mouse_x, f32 mouse_y, i32 army) {
    const auto& in_hand = build_in_hand(L);
    const auto* sim = L && !in_hand.blueprint.empty() ? wv_get_sim(L) : nullptr;
    if (!sim || !sim->terrain()) return std::nullopt;
    const auto* under = registry ? static_cast<const WorldView*>(registry->world_cursor().view) : nullptr;
    const bool own_view = under && under->has_own_camera();
    const bool row = in_hand.press.has_value();
    f32 x, y, z;
    if (!(!own_view ? pick_terrain_point(camera, sim->terrain(), mouse_x, mouse_y, width, height, x, y, z)
          : row     ? under->get_mouse_world_pos(mouse_x, mouse_y, x, y, z)
                    : place_under_mouse(L, *sim, *under, mouse_x, mouse_y, x, y, z)))
        return std::nullopt;
    if (!own_view && !row) draw_to_deposit(L, *sim, camera, width, height, x, y, z);
    const Vector3 press = in_hand.press.value_or(Vector3{x, y, z});
    return planned_buildings(L, *sim, press.x, press.z, x, z, army);
}

/// What is refused in the row is left out, so a drag across a cliff or a shore orders the rest.
/// An order that has been given is not looked at again until the builder is there. The first
/// one takes the place of the orders there were unless Shift is held, and every one after it
/// queues.
void UIDispatch::issue_build_line(lua_State* L, sim::SimState* sim, ui::InputHandler* ih,
                                  f32 ax, f32 az, f32 bx, f32 bz, bool shift) {
    const auto ids = ih->commanded(*sim);
    if (ids.empty()) return;

    // All of them before the first order: it can end the mode, and the template with it.
    const auto planned = planned_buildings(L, *sim, ax, az, bx, bz, ih->player_army());
    int placed = 0;
    for (const auto& p : planned) {
        if (!p.allowed) {
            spdlog::debug("no '{}' at ({:.1f},{:.1f}): {}", p.blueprint, p.at.x, p.at.z,
                          p.refusal.empty() ? "out of reach" : p.refusal);
            continue;
        }
        sim::UnitCommand cmd;
        cmd.type = sim::CommandType::BuildMobile;
        cmd.blueprint_id = p.blueprint;
        cmd.target_pos = p.at;
        const bool clear = (placed == 0) && !shift;
        lua::send_in_turn(L, *sim, {.unit_ids = ids, .what = sim::SimInput::Order{cmd, clear}});
        ++placed;
        IssuedCommand issued;
        issued.type = command_type_name(cmd.type);
        issued.blueprint = cmd.blueprint_id;
        issued.x = p.at.x; issued.y = p.at.y; issued.z = p.at.z;
        issued.unit_ids.assign(ids.begin(), ids.end());
        issued.clear = clear;
        notify_command_issued(L, issued, sim);
    }
    if (planned.size() > 1 || placed != 1) {
        spdlog::debug("build drag: {} building(s) planned, {} ordered, {} builder(s)",
                      planned.size(), placed, ids.size());
    }
}

/// Not glfwGetTime(), which stays 0 in tests without a window.
static f64 now_seconds() {
    using clock = std::chrono::steady_clock;
    static const auto t0 = clock::now();
    return std::chrono::duration<f64>(clock::now() - t0).count();
}

// For GLFW's callbacks; the window's own pointer is the renderer's.
static UIDispatch* s_dispatch = nullptr;

void UIDispatch::reset() {
    // What points into a state or a registry that is about to go.
    cached_L_ = nullptr;
    cached_root_ = nullptr;
    hover_control_ = nullptr;
    edit_drag_id_ = 0;
    scroll_drag_ = {};
    cancel_formation_drag();
    end_world_drag();
    spin_view_ = nullptr;
    command_graph_shown_ = false;
    order_graph_.reset();
    pictures_ = nullptr;
    seen_ = nullptr;
    for (auto& ev : pending_events_) ev.seen = nullptr;
}

void UIDispatch::install_callbacks(GLFWwindow* window) {
    s_dispatch = this;
    window_ = window;
    clipboard_.set_window(window);
    glfwSetWindowFocusCallback(window, [](GLFWwindow*, int focused) {
        if (s_dispatch) s_dispatch->on_focus(focused != 0);
    });
    glfwSetKeyCallback(window, [](GLFWwindow*, int key, int /*scancode*/,
                                   int action, int mods) {
        if (s_dispatch) s_dispatch->on_key(key, action, mods);
    });
    glfwSetMouseButtonCallback(window, [](GLFWwindow*, int button,
                                           int action, int mods) {
        if (s_dispatch) s_dispatch->on_mouse_button(button, action, mods);
    });
    glfwSetCursorPosCallback(window, [](GLFWwindow*, double x, double y) {
        // In points, as the interface is laid out; the renderer scales it up when it draws.
        if (s_dispatch) s_dispatch->on_cursor_pos(x, y);
    });
    glfwSetCharCallback(window, [](GLFWwindow*, unsigned int cp) {
        if (s_dispatch) s_dispatch->on_char(cp);
    });
    spdlog::debug("UIDispatch: installed GLFW callbacks via static pointer");
}

void UIDispatch::cancel_formation_drag() {
    formation_drag_.cancel();
    formation_view_ = nullptr;
}

void UIDispatch::end_world_drag() {
    if (drag_view_) {
        drag_view_->set_selection_box({});
        auto* cam = drag_view_->camera();
        if (world_drag_ == WorldDrag::Pan && cam && !cam->free()) cam->revert_rotation(); // EXE 0x873e00
    }
    drag_view_ = nullptr;
    world_drag_ = WorldDrag::None;
    boxed_units_.clear();
    mark_drag_ = {};
}

void UIDispatch::hold_pointer(lua_State* L) {
    const bool hold = world_drag_ == WorldDrag::Pan || spin_view_ != nullptr;
    if (!hold && !pointer_held_) return;
    if (hold != pointer_held_) {
        pointer_held_ = hold;
        if (hold) {
            held_x_ = mouse_x_;
            held_y_ = mouse_y_;
        }
        // GLFW keeps a disabled pointer in place and unseen, and has it back
        // there when it is enabled again.
        if (window_)
            glfwSetInputMode(window_, GLFW_CURSOR,
                             hold ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_HIDDEN);
        if (!hold) {
            mouse_x_ = held_x_;
            mouse_y_ = held_y_;
        }
        // The arrow we draw ourselves is the script's own cursor.
        lua_pushstring(L, "__osc_active_cursor");
        lua_rawget(L, LUA_REGISTRYINDEX);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "_c_object");
            lua_rawget(L, -2);
            if (auto* arrow = static_cast<UIControl*>(lua_touserdata(L, -1)))
                arrow->set_cursor_visible(!hold);
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
    if (!hold || !window_) return;
    // To the middle every frame, so that nothing takes it for being at an edge of the screen.
    glfwSetCursorPos(window_, logical_w_ * 0.5, logical_h_ * 0.5);
    glfwGetCursorPos(window_, &mouse_x_, &mouse_y_);
    (spin_view_ ? spin_x_ : drag_x_) = mouse_x_;
    (spin_view_ ? spin_y_ : drag_y_) = mouse_y_;
}

void UIDispatch::stretch_selection_box(lua_State* L, const UIEvent& ev) {
    // Once there is a rectangle it stays one, however small it gets: retail
    // latches the flag (EXE 0x86aa14), so dragging back to the press point
    // selects nothing instead of clicking there.
    const f64 dx = ev.mouse_x - drag_x_;
    const f64 dy = ev.mouse_y - drag_y_;
    if (!drag_view_->selection_box() &&
        dx * dx + dy * dy <= SELECT_DRAG_PX * SELECT_DRAG_PX)
        return;
    drag_view_->set_selection_box(WorldView::SelectionBox{
        static_cast<f32>(std::min(drag_x_, ev.mouse_x)),
        static_cast<f32>(std::min(drag_y_, ev.mouse_y)),
        static_cast<f32>(std::max(drag_x_, ev.mouse_x)),
        static_cast<f32>(std::max(drag_y_, ev.mouse_y))});
    boxed_units_.clear();
    const auto* sim = wv_get_sim(L);
    const auto* ih = wv_get_input_handler(L);
    if (sim && ih)
        for (u32 id : drag_view_->units_in_box(*sim, ih->player_army(),
                                               *drag_view_->selection_box()))
            boxed_units_.insert(id);
}

/// gamemain.lua's IsNISMode: a scripted sequence owns the camera.
static bool in_nis_mode(lua_State* L) {
    if (!osc::core::push_gamemain_or_global(L, "IsNISMode") ||
        !call_lua(L, 0, 1, "IsNISMode", "gamemain"))
        return false;
    const bool nis = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return nis;
}

bool UIDispatch::handle_world_drag(lua_State* L, const UIEvent& ev) {
    if (!drag_view_) return false;
    if (drag_view_->destroyed()) {
        end_world_drag();
        return false;
    }
    const int button = world_drag_ == WorldDrag::Pan ? 2 : 0;
    if (ev.type == UIEventType::BUTTON_RELEASE && ev.key_code == button) {
        if (world_drag_ == WorldDrag::Mark)
            drop_mark(L, ev);
        else if (world_drag_ != WorldDrag::Pan && world_drag_ != WorldDrag::MiniMap)
            handle_world_view_click(L, drag_view_, ev);
        end_world_drag();
        return true;
    }
    // Another button puts a mark back, and the middle one pans then as ever.
    if (world_drag_ == WorldDrag::Mark && is_press(ev)) {
        end_world_drag();
        return ev.key_code != 2;
    }
    // Placing: only the release has to find its way back. A right press still
    // reaches the view and abandons the mode.
    if (world_drag_ == WorldDrag::Build) return false;
    switch (ev.type) {
    case UIEventType::KEY_DOWN:
        if (ev.key_code != GLFW_KEY_ESCAPE || ev.is_repeat) return false;
        end_world_drag();
        return true;
    case UIEventType::KEY_UP:
    case UIEventType::CHAR:
        return false;
    case UIEventType::MOUSE_MOTION:
        if (world_drag_ == WorldDrag::Select) {
            stretch_selection_box(L, ev);
        } else if (world_drag_ == WorldDrag::MiniMap) {
            follow_minimap(L, ev);
        } else if (world_drag_ == WorldDrag::Mark) {
            drag_mark(L, ev);
        } else {
            if (auto* cam = drag_view_->camera(); cam && !in_nis_mode(L)) {
                // FAF's option turns the drag round, and nothing else that pans.
                lua_pushstring(L, "__osc_invert_mid_mouse");
                lua_rawget(L, LUA_REGISTRYINDEX);
                const f32 way = lua_toboolean(L, -1) ? -1.0f : 1.0f;
                lua_pop(L, 1);
                cam->pan(way * static_cast<f32>(ev.mouse_x - drag_x_),
                         way * static_cast<f32>(ev.mouse_y - drag_y_),
                         static_cast<f32>(drag_view_->viewport_width()));
            }
            drag_x_ = ev.mouse_x;
            drag_y_ = ev.mouse_y;
        }
        return true;
    default: // the wheel and the other buttons, as during any drag
        return true;
    }
}

void UIDispatch::follow_minimap(lua_State* L, const UIEvent& ev) {
    // CMiniMapDragger (EXE 0x873ed0) puts the camera where the session's mouse
    // is on the ground, and a view only keeps that up to date while the mouse
    // is in it (0x876d2f). Beyond the edge the camera waits.
    const auto mx = static_cast<f32>(ev.mouse_x);
    const auto my = static_cast<f32>(ev.mouse_y);
    const auto* reg = wv_get_ui_registry(L);
    if (!reg || !drag_view_->contains(mx, my)) return;
    const auto& name = drag_view_->tracked_camera();
    auto* tracked = find_world_view(*reg, name);
    auto* cam = tracked ? tracked->camera()
                        : name == "WorldCamera" ? world_camera_ : nullptr;
    f32 x = 0, y = 0, z = 0;
    if (cam && drag_view_->get_mouse_world_pos(mx, my, x, y, z))
        cam->target_location(x, z);
}

bool UIDispatch::key_is_down(const UIControlRegistry& registry, std::initializer_list<i32> keys,
                             const std::set<i32>& held) {
    const auto* focus = registry.keyboard_focus();
    return !(focus && focus->blocks_key_down()) &&
           std::any_of(keys.begin(), keys.end(), [&](i32 key) { return held.contains(key); });
}

void UIDispatch::drive_views(lua_State* L, const UIControlRegistry& registry, f64 dt) {
    // Retail adds its speeds, in pixels of a drag, once for every frame it draws. The
    // mode both games' options begin with is 1024,768,60 with vertical sync, so what
    // they were chosen for is sixty frames a second; here they go by the time instead,
    // or a screen of 120 would be twice as quick and one of 30 half. A frame that took
    // longer (a map being loaded, the menu bar coming down) is no reason to move
    // further: two steps are the most.
    constexpr f64 RETAIL_FRAMES = 60;
    const auto frames = static_cast<f32>(std::min(dt * RETAIL_FRAMES, 2.0));
    const auto down = [&](std::initializer_list<i32> keys) { return key_is_down(registry, keys, keys_down_); };

    const bool fast = down({GLFW_KEY_LEFT_CONTROL, GLFW_KEY_RIGHT_CONTROL});
    f32 pan = console_var_float("ui_KeyboardPanSpeed", 90.0f) * frames;
    f32 turn = console_var_float("ui_KeyboardRotateSpeed", 10.0f) * frames;
    if (fast) {
        pan *= console_var_float("ui_KeyboardPanAccelerateMultiplier", 4.0f);
        turn *= console_var_float("ui_KeyboardRotateAccelerateMultiplier", 2.0f);
    }

    f32 x = 0, y = 0;
    // A pointer that is held for a pan or a spin is in the middle, out of sight.
    if (!pointer_held_ && console_var_bool("ui_ScreenEdgeScrollView", true)) {
        x -= static_cast<f32>(side_x_);
        y -= static_cast<f32>(side_y_);
    }
    if (console_var_bool("ui_ArrowKeysScrollView", true)) {
        x += static_cast<f32>(down({GLFW_KEY_LEFT}) - down({GLFW_KEY_RIGHT}));
        y += static_cast<f32>(down({GLFW_KEY_UP}) - down({GLFW_KEY_DOWN}));
    }
    const i32 spin = down({GLFW_KEY_INSERT}) ? 1 : down({GLFW_KEY_DELETE}) ? -1 : 0;
    // With Alt held the arrows change the layout and the skin.
    if ((x == 0 && y == 0 && spin == 0) || down({GLFW_KEY_LEFT_ALT, GLFW_KEY_RIGHT_ALT})) return;

    for (auto* c : registry.world_views()) {
        auto* view = static_cast<WorldView*>(c);
        if (view->destroyed() || !view->camera() || !view->gets_global_camera_commands() ||
            view->is_input_locked())
            continue;
        const auto width = static_cast<f32>(view->viewport_width() ? view->viewport_width() : logical_w_);
        if (!(width > 0)) continue;
        if (spin != 0 && !view->is_minimap())
            view->camera()->spin(static_cast<f32>(spin) * turn, 0, width);
        if ((x != 0 || y != 0) && !in_nis_mode(L))
            view->camera()->pan(x * pan, y * pan, width);
    }
}

void UIDispatch::end_spin() {
    auto* cam = spin_view_ ? spin_view_->camera() : nullptr;
    if (cam && !cam->free()) cam->revert_rotation();
    spin_view_ = nullptr;
}

void UIDispatch::spin_with_space(const UIControlRegistry& registry,
                                 WorldView* wv, const UIEvent& ev) {
    auto* cam = wv->camera();
    if (ev.type != UIEventType::MOUSE_MOTION || !cam ||
        (cam->distance() >= SPIN_BELOW_ZOOM && !cam->free()) || !key_is_down(registry, {GLFW_KEY_SPACE})) {
        end_spin();
        return;
    }
    if (spin_view_ == wv)
        cam->spin(static_cast<f32>(ev.mouse_x - spin_x_),
                  static_cast<f32>(ev.mouse_y - spin_y_),
                  static_cast<f32>(wv->viewport_width()));
    spin_view_ = wv;
    spin_x_ = ev.mouse_x;
    spin_y_ = ev.mouse_y;
}

void UIDispatch::show_command_graph(lua_State* L, const UIControlRegistry& registry) {
    const auto& views = registry.world_views();
    const bool world = std::any_of(views.begin(), views.end(), [](const UIControl* c) {
        const auto* view = static_cast<const WorldView*>(c);
        return !view->destroyed() && !view->hidden() && !view->is_minimap();
    });
    const bool show = shift_held_ != 0 && world;
    if (show == command_graph_shown_) return;
    command_graph_shown_ = show;
    static constexpr const char* kModule = "/lua/ui/game/commandgraph.lua";
    const int top = lua_gettop(L);
    lua_getglobal(L, "import");
    lua_pushstring(L, kModule);
    if (call_lua(L, 1, 1, "import", kModule) && lua_istable(L, -1)) {
        lua_pushstring(L, "OnCommandGraphShow");
        lua_gettable(L, -2);
        lua_pushboolean(L, show);
        call_lua(L, 1, 0, "OnCommandGraphShow", kModule);
    }
    lua_settop(L, top);
}

// -- The marks of the orders --

void UIDispatch::follow_orders(lua_State* L, UIControlRegistry& registry) {
    auto& cursor = registry.world_cursor();
    const auto* sim = wv_get_sim(L);
    const auto* ih = wv_get_input_handler(L);
    if (!command_graph_shown_ || !sim || !ih) {
        order_graph_.reset();
        cursor.order = 0;
        return;
    }
    // A drag keeps the mouse from the view: it may be elsewhere than the view knows.
    cursor.order = pointer_held_ ? 0 : order_under(registry, mouse_x_, mouse_y_);
    renderer::ShownOrders shown;
    shown.army = ih->player_army();
    shown.selected = &shown_selected(ih->selected());
    lua_pushstring(L, "__osc_hover_entity_id");
    lua_rawget(L, LUA_REGISTRYINDEX);
    shown.hovered = static_cast<u32>(std::max(0.0, double{lua_tonumber(L, -1)}));
    lua_pop(L, 1);
    shown.under_mouse = cursor.order;
    if (mark_drag_.moved) {
        shown.dragged = mark_drag_.order;
        shown.drag_to = {mark_drag_.x, mark_drag_.y, mark_drag_.z};
    }
    // With what the player has ordered in this frame.
    const auto picture = pictures_ ? pictures_->now(shown.army) : picture::picture_of(*sim, shown.army);
    order_graph_ = std::make_shared<renderer::CommandGraph>(renderer::graph_of_orders(*picture, drawn_, shown));
}

u64 UIDispatch::order_under(const UIControlRegistry& registry, f64 x, f64 y) const {
    if (mark_drag_.order != 0) return mark_drag_.order;
    const auto* view = static_cast<const WorldView*>(registry.world_cursor().view);
    // Neither in the minimap nor where SetHighlightEnabled is off (exe 0x00875b44).
    if (!order_graph_ || !view || view->destroyed() || view->hidden() || !view->camera() ||
        view->is_minimap() || view->is_cartographic() || !view->highlight_enabled())
        return 0;
    const u64 order = renderer::order_at(
        *order_graph_, view->seen_camera(), view->view_proj_matrix(), static_cast<f32>(view->viewport_width()),
        static_cast<f32>(view->viewport_height()), static_cast<f32>(x) - view->left(),
        static_cast<f32>(y) - view->top());
    return order >> 63 ? 0 : order; // it has no number, see OrderReader::read
}

/// To the shipped commandgraph.lua: OnCommandDragBegin(), or OnCommandDragEnd(event, order)
/// when the mark is let go of (exe 0x008299e0, 0x00829aa0).
static void tell_command_graph(lua_State* L, const UIEvent* released, u64 order) {
    const int top = lua_gettop(L);
    const char* const name = released ? "OnCommandDragEnd" : "OnCommandDragBegin";
    if (osc::core::push_module_fn(L, "/lua/ui/game/commandgraph.lua", name)) {
        if (released) {
            push_event_table(L, *released);
            lua_pushnumber(L, static_cast<lua_Number>(order));
        }
        call_lua(L, released ? 2 : 0, 0, name, "commandgraph");
    }
    lua_settop(L, top);
}

bool UIDispatch::take_mark(lua_State* L, WorldView* wv, const UIEvent& ev) {
    const auto* registry = wv_get_ui_registry(L);
    const auto* ih = wv_get_input_handler(L);
    const u64 order = registry && ih && ih->player_army() >= 0 ? registry->world_cursor().order : 0;
    if (order == 0) return false;
    if (ev.type != UIEventType::BUTTON_PRESS) return true; // the second of a double click
    end_world_drag();
    world_drag_ = WorldDrag::Mark;
    drag_view_ = wv;
    mark_drag_.order = order;
    tell_command_graph(L, nullptr, order);
    return true;
}

void UIDispatch::drag_mark(lua_State* L, const UIEvent& ev) {
    const auto* sim = wv_get_sim(L);
    const auto* ih = wv_get_input_handler(L);
    auto& drag = mark_drag_;
    f32 wx = 0, wy = 0, wz = 0;
    if (!sim || !ih ||
        !drag_view_->get_mouse_world_pos(static_cast<f32>(ev.mouse_x), static_cast<f32>(ev.mouse_y), wx, wy, wz))
        return;
    drag.moved = true;
    drag.x = wx;
    drag.y = wy;
    drag.z = wz;
    const auto* order = sim->find_order(drag.order, ih->player_army()).order;
    if (!order || order->type != sim::CommandType::BuildMobile) return;
    const auto foot = build_footprint(L, order->blueprint_id);
    f32 x = drag.x, z = drag.z;
    snap_build_site(foot.x, foot.z, x, z);
    drag.allowed = sim->can_order_build_at(order->blueprint_id, x, z, ih->player_army(), nullptr,
                                           drag.order);
}

void UIDispatch::drop_mark(lua_State* L, const UIEvent& ev) {
    drag_mark(L, ev);
    const MarkDrag drag = mark_drag_;
    auto* sim = wv_get_sim(L);
    const auto* ih = wv_get_input_handler(L);
    if (sim && ih && drag.moved && drag.allowed) {
        const i32 army = ih->player_army();
        const auto& units = sim->entity_registry();
        const auto [order, holders] = sim->find_order(drag.order, army);
        sim::UnitCommand to;
        to.type = sim::CommandType::SetTarget;
        to.command_id = static_cast<u32>(drag.order);
        // One ogrid off the edge of the ground in play at least (0x0082f894).
        f32 x = drag.x, z = drag.z;
        if (const auto play = sim->ground_in_play()) {
            x = std::max(play->x0 + 1, std::min(play->x1 - 1, x));
            z = std::max(play->z0 + 1, std::min(play->z1 - 1, z));
        }
        bool found = order != nullptr;
        if (order && order->target_id != 0) {
            // On to the nearest unit of the same army that has not this order itself. A
            // tree or a wreck has no army (0x0082f936 to 0x0082fa62).
            const auto* old = units.find(order->target_id);
            f32 nearest = std::numeric_limits<f32>::infinity();
            if (old && old->is_unit())
                for (u32 id : units.ordered_unit_ids(old->army())) {
                    const auto* e = units.find(id);
                    if (!e || e->destroyed() || e->is_killed() || !sim->interface_has(*e, army) ||
                        std::find(holders.begin(), holders.end(), id) != holders.end())
                        continue;
                    const auto* blip = sim->recon_presentation_for(id, army);
                    const Vector3 at = blip ? blip->last_known_position : e->position();
                    const f32 away = std::hypot(at.x - x, at.z - z);
                    if (away >= nearest) continue;
                    nearest = away;
                    to.target_id = id;
                    to.target_pos = at;
                }
            const auto* target = units.find(to.target_id);
            found = target && (order->type != sim::CommandType::TransportLoad || // 0x008b6de0
                               target->has_category("FERRYBEACON") || target->has_category("TRANSPORTATION") ||
                               target->has_category("AIRSTAGINGPLATFORM"));
            if (found && sim->fog_presentation_enabled() &&
                sim->get_blip_snapshot(to.target_id, static_cast<u32>(army)))
                to.blip = to.target_id;
        } else if (order) {
            to.target_pos = order->type == sim::CommandType::BuildMobile // (0x0082fafe)
                                ? sim->build_place(order->blueprint_id, x, z)
                                : Vector3{x, sim->surface_height(x, z), z};
        }
        const auto* brain = sim->get_army(army);
        const auto* holder = holders.empty() ? nullptr : units.find(holders.front());
        if (found && holder && ((brain && brain->ignores_playable_rect()) || sim->on_playable_ground(to.target_pos)) &&
            !sim->beyond_no_rush(static_cast<const sim::Unit&>(*holder), to.target_pos)) {
            lua::send_in_turn(L, *sim, {.unit_ids = holders, .what = sim::SimInput::Order{to, /*clear_existing=*/false}});
        }
    }
    mark_drag_ = {};
    tell_command_graph(L, &ev, drag.order);
}

bool UIDispatch::withdraw_order(lua_State* L, UIControlRegistry& registry, const UIEvent& ev) {
    constexpr i32 KEYS = GLFW_MOD_SHIFT | GLFW_MOD_CONTROL;
    if (ev.type != UIEventType::BUTTON_RELEASE || ev.key_code != 1 || (ev.modifiers & KEYS) != KEYS ||
        registry.any_input_capture())
        return false;
    auto* sim = wv_get_sim(L);
    const auto* ih = wv_get_input_handler(L);
    const u64 order = order_under(registry, ev.mouse_x, ev.mouse_y);
    if (!sim || !ih || order == 0) return false;
    cancel_formation_drag(); // what this click began otherwise
    sim::UnitCommand out;
    out.type = sim::CommandType::Withdraw;
    out.command_id = static_cast<u32>(order);
    lua::send_in_turn(L, *sim, {.unit_ids = sim->find_order(order, ih->player_army()).units,
                     .what = sim::SimInput::Order{out, /*clear_existing=*/false}});
    return true;
}

void UIDispatch::on_focus(bool focused) {
    if (!focused) {
        cancel_formation_drag();
        end_world_drag();
        end_spin();
        scroll_drag_ = {};
        held_keys_.clear();
        keys_down_.clear();
        shift_held_ = 0;
        mouse_buttons_held_ = 0;
        pending_events_.clear();
        // The release of a drag that has been given up.
    }
}

/// With Ctrl several units do it in formation: travel to a place (not in FAF), attack
/// what is under the mouse, or go to where they attack (exe 0x008262e8, 0x008259ec,
/// 0x00825b84). The keys count that were held at the press.
static bool in_formation_by_key(sim::CommandType type, i32 modifiers) {
    return (modifiers & GLFW_MOD_CONTROL) &&
           (type == sim::CommandType::Attack || !faf_no_formation_move_by_key());
}

void UIDispatch::begin_formation_drag(lua_State* L, WorldView* wv,
                                     sim::SimState& sim, const UIEvent& ev,
                                     sim::UnitCommand command,
                                     const std::vector<u32>& members, i32 army) {
    std::vector<u32> own;
    for (u32 id : members) {
        const auto* e = sim.entity_registry().find(id);
        if (army >= 0 && e && e->is_unit() && !e->destroyed() &&
            !e->is_killed() && e->army() == army) own.push_back(id);
    }
    if (own.empty()) return;
    mouse_x_ = ev.mouse_x;
    mouse_y_ = ev.mouse_y;
    const bool append = (ev.modifiers & GLFW_MOD_SHIFT) != 0;
    command.in_formation = in_formation_by_key(command.type, ev.modifiers);
    std::vector<std::string> choices;
    prepare_ground_formation(L, sim, own, append, army, command, &choices);
    formation_drag_.begin(std::move(command), std::move(own), army,
                          ev.key_code, append, input_time_, std::move(choices));
    formation_view_ = wv;
}

/// With Alt a move is an attack-move, by the button or by a right click (exe
/// 0x0082624a). The keys count that were held at the press (0x00876b15).
static sim::CommandType move_with(sim::CommandType type, i32 modifiers) {
    return type == sim::CommandType::Move && (modifiers & GLFW_MOD_ALT) ? sim::CommandType::AggressiveMove : type;
}

void UIDispatch::update_formation_preview(lua_State* L) {
    if (!formation_drag_.active()) return;
    auto* sim = wv_get_sim(L);
    auto* ih = wv_get_input_handler(L);
    if (!formation_view_ || formation_view_->destroyed() || !sim || !ih ||
        ih->player_army() != formation_drag_.army()) {
        cancel_formation_drag();
        return;
    }
    const auto mode = query_command_mode(L);
    sim::CommandType mode_type;
    if ((formation_drag_.button() == 0 && (!mode.is_order() ||
         !order_name_to_command(mode.name, mode_type) ||
         (mode_type != formation_drag_.command().type &&
          move_with(mode_type, GLFW_MOD_ALT) != formation_drag_.command().type))) ||
        (formation_drag_.button() == 1 && mode.active())) {
        cancel_formation_drag();
        return;
    }
    f32 x, y, z;
    if (formation_view_->get_mouse_world_pos(static_cast<f32>(mouse_x_),
            static_cast<f32>(mouse_y_), x, y, z))
        formation_drag_.update(L, *sim, {x,y,z}, input_time_);
}

bool UIDispatch::handle_formation_drag(lua_State* L, const UIEvent& ev) {
    if (!formation_drag_.active()) return false;
    if (ev.type == UIEventType::KEY_DOWN && ev.key_code == GLFW_KEY_ESCAPE) {
        const bool mode = formation_drag_.button() == 0;
        cancel_formation_drag();
        if (mode && query_command_mode(L).active()) end_command_mode(L, true);
        return true;
    }
    // A left press during the drag with the right button takes the next formation (Moho
    // 0x104354c4).
    if (is_press(ev) && ev.key_code == 0 && formation_drag_.button() == 1) {
        formation_drag_.cycle(input_time_);
        update_formation_preview(L);
        return true;
    }
    if (is_press(ev) && ev.key_code != formation_drag_.button()) {
        const bool mode = formation_drag_.button() == 0;
        cancel_formation_drag();
        if (mode && query_command_mode(L).active()) end_command_mode(L, true);
        return true;
    }
    if (ev.type == UIEventType::MOUSE_WHEEL) return true;
    if (ev.type != UIEventType::MOUSE_MOTION &&
        ev.type != UIEventType::BUTTON_RELEASE && !is_press(ev)) return false;
    mouse_x_ = ev.mouse_x;
    mouse_y_ = ev.mouse_y;
    update_formation_preview(L);
    if (!formation_drag_.active()) return true;
    if (ev.type != UIEventType::BUTTON_RELEASE ||
        ev.key_code != formation_drag_.button()) return true;

    auto* sim = wv_get_sim(L);
    auto* ih = wv_get_input_handler(L);
    auto cmd = formation_drag_.command();
    const auto selection = formation_drag_.members();
    const bool append = (ev.modifiers & GLFW_MOD_SHIFT) != 0;
    // Before the preview is there it is an ordinary click, where the button came up. After that
    // the place of the press counts (Moho 0x103e92b1).
    if (!formation_drag_.ready() || formation_drag_.locations().size() < 2) {
        f32 x, y, z;
        if (!formation_view_->get_mouse_world_pos(static_cast<f32>(ev.mouse_x),
                static_cast<f32>(ev.mouse_y), x, y, z)) {
            cancel_formation_drag();
            return true;
        }
        cmd.target_pos = {x,y,z};
        cmd.formation_name.clear();
        prepare_ground_formation(L, *sim, selection, append,
                                  ih->player_army(), cmd);
    } else cmd.in_formation = true; // exe 0x008262ef
    // First, for a script that is called from here could come back.
    cancel_formation_drag();
    std::vector<u32> own;
    for (u32 id : selection) {
        const auto* e = sim->entity_registry().find(id);
        if (e && e->is_unit() && !e->destroyed() && !e->is_killed() &&
            e->army() == ih->player_army()) own.push_back(id);
    }
    if (!own.empty()) issue_order(L, *sim, own, cmd, append);
    return true;
}

namespace {

/// With Cmd held a key is none of the game's (KeyMapRegistry::key_name), and what was held before it
/// comes down ends there. Ctrl, Alt and the like are held on.
void note_key(std::set<i32>& held, const UIEvent& ev) {
    if (ev.type == UIEventType::KEY_DOWN && !ev.is_repeat) held.insert(ev.key_code);
    else if (ev.type == UIEventType::KEY_UP) held.erase(ev.key_code);
    if (ev.type == UIEventType::KEY_DOWN && (ev.modifiers & GLFW_MOD_SUPER))
        std::erase_if(held, [](i32 key) { return key < GLFW_KEY_LEFT_SHIFT; });
}

/// While it lives the world views are looked through as they were `seen`.
class LookingBack {
public:
    LookingBack(const UIControlRegistry& registry, const SeenView* seen) : registry_(seen ? &registry : nullptr) {
        if (!seen) return;
        for (auto* c : registry.world_views()) {
            auto* view = static_cast<WorldView*>(c);
            const auto at = std::find_if(seen->cameras.begin(), seen->cameras.end(),
                                         [&](const auto& one) { return one.first == view->camera(); });
            view->look_through(at == seen->cameras.end() ? nullptr : &at->second, seen->places.get());
        }
    }
    ~LookingBack() {
        if (registry_)
            for (auto* c : registry_->world_views()) static_cast<WorldView*>(c)->look_through(nullptr, nullptr);
    }
    LookingBack(const LookingBack&) = delete;
    LookingBack& operator=(const LookingBack&) = delete;

private:
    const UIControlRegistry* registry_;
};

} // namespace

std::shared_ptr<SeenView> UIDispatch::what_is_seen() {
    if (!seen_) {
        seen_ = std::make_shared<SeenView>();
        if (world_camera_) seen_->cameras.emplace_back(world_camera_, *world_camera_);
    }
    return seen_;
}

void UIDispatch::keep_what_was_seen(const UIControlRegistry& registry) {
    for (const auto& ev : pending_events_) {
        if (!ev.seen || ev.seen->waited) continue;
        auto& seen = *ev.seen;
        // Those that only drive_views() and the scripts move are still where they were.
        for (const auto* c : registry.world_views()) {
            const auto* camera = static_cast<const WorldView*>(c)->camera();
            if (camera && std::none_of(seen.cameras.begin(), seen.cameras.end(),
                                       [&](const auto& one) { return one.first == camera; }))
                seen.cameras.emplace_back(camera, *camera);
        }
    }
    for (const auto& ev : pending_events_)
        if (ev.seen) ev.seen->waited = true;
}

void UIDispatch::on_key(i32 key, i32 action, i32 mods) {
    UIEvent e;
    e.type = (action == GLFW_RELEASE) ? UIEventType::KEY_UP
                                       : UIEventType::KEY_DOWN;
    e.key_code = key;
    e.mouse_x = mouse_x_;
    e.mouse_y = mouse_y_;
    e.modifiers = mods;
    e.is_repeat = (action == GLFW_REPEAT);
    note_key(keys_down_, e);
    pending_events_.push_back(e);
}

void UIDispatch::on_mouse_button(i32 button, i32 action, i32 mods) {
    if (button >= 0 && button <= 2) {
        if (action == GLFW_RELEASE)
            mouse_buttons_held_ &= ~(1 << button);
        else
            mouse_buttons_held_ |= (1 << button);
    }
    UIEvent e;
    e.type = (action == GLFW_RELEASE) ? UIEventType::BUTTON_RELEASE
                                       : UIEventType::BUTTON_PRESS;
    e.key_code = button;
    e.mouse_x = mouse_x_;
    e.mouse_y = mouse_y_;
    e.modifiers = mods;
    e.mouse_buttons = mouse_buttons_held_;

    // The second click comes as a double-click and not as a press: the scripts tell the two
    // apart.
    const f64 t = now_seconds();
    if (action != GLFW_RELEASE) {
        if (button == last_release_button_ &&
            t - last_release_time_ <= kDoubleClickSeconds &&
            std::abs(mouse_x_ - last_release_x_) <= kDoubleClickSlopPx &&
            std::abs(mouse_y_ - last_release_y_) <= kDoubleClickSlopPx) {
            e.type = UIEventType::BUTTON_DCLICK;
            last_release_button_ = -1; // a triple click is press, dclick, press
        }
    } else {
        last_release_time_ = t;
        last_release_button_ = button;
        last_release_x_ = mouse_x_;
        last_release_y_ = mouse_y_;
    }
    e.seen = what_is_seen();
    if (drawn_ && !e.seen->places) e.seen->places = drawn_->keep_places();
    pending_events_.push_back(e);
}

void UIDispatch::on_cursor_pos(f64 x, f64 y) {
    mouse_x_ = x;
    mouse_y_ = y;
    last_motion_time_ = now_seconds();
    hover_fired_ = false; // the cursor moved — dwell starts over
    UIEvent e;
    e.type = UIEventType::MOUSE_MOTION;
    e.mouse_x = x;
    e.mouse_y = y;
    e.mouse_buttons = mouse_buttons_held_;
    e.seen = what_is_seen();
    pending_events_.push_back(e);
}

void UIDispatch::on_scroll(f64 y_offset) {
    UIEvent e;
    e.type = UIEventType::MOUSE_WHEEL;
    e.mouse_x = mouse_x_;
    e.mouse_y = mouse_y_;
    e.wheel_delta = y_offset;
    e.seen = what_is_seen();
    pending_events_.push_back(e);
}

void UIDispatch::on_char(u32 codepoint) {
    UIEvent e;
    e.type = UIEventType::CHAR;
    e.char_code = codepoint;
    e.mouse_x = mouse_x_;
    e.mouse_y = mouse_y_;
    pending_events_.push_back(e);
}

/// {Type='ButtonPress', KeyCode=N, MouseX=N, MouseY=N, Modifiers={...}}
void push_event_table(lua_State* L, const UIEvent& ev) {
    lua_newtable(L);

    const char* type_str = "Unknown";
    switch (ev.type) {
    case UIEventType::KEY_DOWN:       type_str = "KeyDown"; break;
    case UIEventType::KEY_UP:         type_str = "KeyUp"; break;
    case UIEventType::MOUSE_MOTION:   type_str = "MouseMotion"; break;
    case UIEventType::BUTTON_PRESS:   type_str = "ButtonPress"; break;
    case UIEventType::BUTTON_RELEASE: type_str = "ButtonRelease"; break;
    case UIEventType::MOUSE_WHEEL:    type_str = "WheelRotation"; break;
    case UIEventType::CHAR:           type_str = "Char"; break;
    case UIEventType::MOUSE_ENTER:    type_str = "MouseEnter"; break;
    case UIEventType::MOUSE_EXIT:     type_str = "MouseExit"; break;
    case UIEventType::BUTTON_DCLICK:  type_str = "ButtonDClick"; break;
    case UIEventType::MOUSE_HOVER:    type_str = "MouseHover"; break;
    }
    lua_pushstring(L, "Type");
    lua_pushstring(L, type_str);
    lua_rawset(L, -3);

    // Translated only here; everything before works with GLFW's codes. KeyCode is the engine's
    // own numbering, and RawKeyCode that of Windows, by which keybindings.lua looks up names.
    int key_code = ev.key_code;
    int raw_key_code = ev.key_code;
    switch (ev.type) {
    case UIEventType::KEY_DOWN:
    case UIEventType::KEY_UP:
        raw_key_code = glfw_key_to_vk(ev.key_code);
        key_code = vk_to_key_code(raw_key_code);
        break;
    case UIEventType::BUTTON_PRESS:
    case UIEventType::BUTTON_RELEASE:
    case UIEventType::BUTTON_DCLICK:
        // splash.lua and campaignmovies.lua dismiss on KeyCode 1 and 3.
        raw_key_code = glfw_button_to_vk(ev.key_code);
        key_code = glfw_button_to_key_code(ev.key_code);
        break;
    case UIEventType::CHAR:
        key_code = raw_key_code = static_cast<int>(ev.char_code);
        break;
    default:
        break; // motion/wheel/enter/exit carry nothing
    }
    lua_pushstring(L, "KeyCode");
    lua_pushnumber(L, key_code);
    lua_rawset(L, -3);

    lua_pushstring(L, "RawKeyCode");
    lua_pushnumber(L, raw_key_code);
    lua_rawset(L, -3);

    lua_pushstring(L, "MouseX");
    lua_pushnumber(L, ev.mouse_x);
    lua_rawset(L, -3);

    lua_pushstring(L, "MouseY");
    lua_pushnumber(L, ev.mouse_y);
    lua_rawset(L, -3);

    if (ev.type == UIEventType::MOUSE_WHEEL) {
        // In units of 120 for each notch, and WheelDelta is 120. gamemain.lua divides one by
        // the other.
        lua_pushstring(L, "WheelRotation");
        lua_pushnumber(L, ev.wheel_delta * 120.0);
        lua_rawset(L, -3);
        lua_pushstring(L, "WheelDelta");
        lua_pushnumber(L, 120.0);
        lua_rawset(L, -3);
    }

    if (ev.type == UIEventType::CHAR) {
        lua_pushstring(L, "CharCode");
        lua_pushnumber(L, ev.char_code);
        lua_rawset(L, -3);
    }

    lua_pushstring(L, "Modifiers");
    lua_newtable(L);
    if (ev.modifiers & GLFW_MOD_SHIFT) {
        lua_pushstring(L, "Shift");
        lua_pushboolean(L, 1);
        lua_rawset(L, -3);
    }
    if (ev.modifiers & GLFW_MOD_CONTROL) {
        lua_pushstring(L, "Ctrl");
        lua_pushboolean(L, 1);
        lua_rawset(L, -3);
    }
    if (ev.modifiers & GLFW_MOD_ALT) {
        lua_pushstring(L, "Alt");
        lua_pushboolean(L, 1);
        lua_rawset(L, -3);
    }
    // Which buttons are down; the scripts ask for Modifiers.Left all the time. In a button's
    // event it is that button, in others those that are held.
    bool m_left, m_right, m_middle;
    if (ev.type == UIEventType::BUTTON_PRESS ||
        ev.type == UIEventType::BUTTON_DCLICK ||
        ev.type == UIEventType::BUTTON_RELEASE) {
        m_left = (ev.key_code == 0);
        m_right = (ev.key_code == 1);
        m_middle = (ev.key_code == 2);
    } else {
        m_left = (ev.mouse_buttons & (1 << 0)) != 0;
        m_right = (ev.mouse_buttons & (1 << 1)) != 0;
        m_middle = (ev.mouse_buttons & (1 << 2)) != 0;
    }
    if (m_left) {
        lua_pushstring(L, "Left");
        lua_pushboolean(L, 1);
        lua_rawset(L, -3);
    }
    if (m_right) {
        lua_pushstring(L, "Right");
        lua_pushboolean(L, 1);
        lua_rawset(L, -3);
    }
    if (m_middle) {
        lua_pushstring(L, "Middle");
        lua_pushboolean(L, 1);
        lua_rawset(L, -3);
    }
    lua_rawset(L, -3);
}

/// For everything but the scripts a double-click is a press.
static bool is_press(const UIEvent& ev) {
    return ev.type == UIEventType::BUTTON_PRESS ||
           ev.type == UIEventType::BUTTON_DCLICK;
}

/// What the window system says of the mouse.
static bool is_mouse_event(const UIEvent& ev) {
    return is_press(ev) || ev.type == UIEventType::BUTTON_RELEASE ||
           ev.type == UIEventType::MOUSE_MOTION || ev.type == UIEventType::MOUSE_WHEEL;
}

UIControl* UIDispatch::hit_test(lua_State* L, UIControl* root, f64 x, f64 y) {
    // Of all visible controls at that point, the one with the largest Depth. A child has its
    // parent's plus 1 unless a script says otherwise.
    UIControl* best = nullptr;
    f32 best_depth = -std::numeric_limits<f32>::max();
    f32 fx = static_cast<f32>(x);
    f32 fy = static_cast<f32>(y);

    // With a list of our own, without recursion.
    std::vector<UIControl*> stack;
    stack.push_back(root);
    while (!stack.empty()) {
        UIControl* node = stack.back();
        stack.pop_back();
        if (!node || node->destroyed()) continue;
        if (node->lua_table_ref() < 0) continue;

        // The last child comes first.
        auto& children = node->children();
        for (auto* child : children) stack.push_back(child);

        if (node->hidden()) continue;

        if (node->hit_test_disabled()) continue;

        lua_rawgeti(L, LUA_REGISTRYINDEX, node->lua_table_ref());
        int tbl = lua_gettop(L);
        const bool inside = layout_contains(L, tbl, fx, fy);
        const f32 depth = inside ? layout_var(L, tbl, "Depth") : 0.0f;
        lua_pop(L, 1);

        if (inside) {
            // With the same depth: among children of one parent the earlier one, because
            // combo.lua makes the rows of its list before the pictures behind them. Among
            // others the last one that is found first; what retail does there is not known.
            const bool sibling_tie = best && depth == best_depth &&
                                     node->parent() == best->parent();
            if (!best || depth > best_depth || sibling_tie) {
                best = node;
                best_depth = depth;
            }
        }
    }
    return best;
}

bool UIDispatch::fire_handle_event(lua_State* L, UIControl* ctrl,
                                    const UIEvent& ev) {
    if (!ctrl || ctrl->lua_table_ref() < 0) return false;

    // An edit is all engine: a HandleEvent of the script is never called, and it never uses an
    // event up (exe 0x00797a00). FAF has one that would swallow every key.
    if (ctrl->control_type() == UIControl::ControlType::Edit) {
        if (auto* reg = wv_get_ui_registry(L)) {
            if (ev.type == UIEventType::BUTTON_PRESS && ev.key_code == 0)
                edit_drag_id_ = ctrl->control_id();
            edit::handle_event(L, *reg, *ctrl, ev, clipboard_);
        }
        return false;
    }

    // Before the script runs, which may ask for the mouse's place (exe 0x008761c0).
    if (auto* wv = dynamic_cast<WorldView*>(ctrl))
        track_world_cursor(L, wv, ev);

    // First the script's HandleEvent.
    lua_rawgeti(L, LUA_REGISTRYINDEX, ctrl->lua_table_ref());
    lua_pushstring(L, "HandleEvent");
    lua_gettable(L, -2);  // gettable for metatable lookup (HandleEvent is on class)
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, -2); // self
        push_event_table(L, ev);
        // An error counts as no.
        if (!call_lua(L, 2, 1, "HandleEvent", control_label(ctrl).c_str())) {
            lua_pop(L, 1); // control table
        } else {
            bool consumed = lua_toboolean(L, -1) != 0;
            lua_pop(L, 2); // return value + control table
            if (consumed) return true;
        }
    } else {
        lua_pop(L, 2);
    }

    // Then what the engine does for this kind of control.
    return fire_base_behavior(L, ctrl, ev);
}

void UIDispatch::track_world_cursor(lua_State* L, WorldView* wv,
                                    const UIEvent& ev) {
    // A minimap made without a map has no camera, and the main one would put
    // the cursor on the wrong side of the world.
    if (wv->is_minimap() && !wv->has_own_camera()) return;
    auto* reg = wv_get_ui_registry(L);
    if (!reg) return;

    if (logical_w_ > 0 && logical_h_ > 0)
        wv->set_viewport(logical_w_, logical_h_);
    if (!wv->camera() && world_camera_)
        wv->register_camera(wv->camera_name().empty() ? "WorldCamera"
                                                      : wv->camera_name(),
                            world_camera_);
    if (!wv->terrain())
        if (auto* sim = wv_get_sim(L)) wv->set_terrain(sim->terrain());

    auto& cursor = reg->world_cursor();
    cursor.view = ev.type == UIEventType::MOUSE_EXIT ? nullptr : wv;
    cursor.screen_x = static_cast<f32>(ev.mouse_x);
    cursor.screen_y = static_cast<f32>(ev.mouse_y);
    f32 x = 0, y = 0, z = 0;
    const auto* sim = wv_get_sim(L);
    if (sim && place_under_mouse(L, *sim, *wv, cursor.screen_x, cursor.screen_y, x, y, z)) {
        cursor.world_x = x;
        cursor.world_y = y;
        cursor.world_z = z;
    }
    cursor.order = order_under(*reg, ev.mouse_x, ev.mouse_y);
}

bool UIDispatch::fire_base_behavior(lua_State* L, UIControl* ctrl,
                                    const UIEvent& ev) {
    if (ctrl->control_type() == UIControl::ControlType::ItemList)
        return item_list_event(L, *ctrl, ev);
    if (ctrl->control_type() == UIControl::ControlType::Scrollbar)
        return scrollbar_event(L, *ctrl, ev, scroll_drag_);
    if (auto* wv = dynamic_cast<WorldView*>(ctrl))
        return handle_world_view_click(L, wv, ev);
    return false;
}

// -- Clicks on the world --
// Units are picked on the screen, and orders go to the point of the ground under the mouse, not
// of a plane.

static osc::ui::InputHandler* wv_get_input_handler(lua_State* L) {
    lua_pushstring(L, "__osc_input_handler");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* p = static_cast<osc::ui::InputHandler*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return p;
}

static UIControlRegistry* wv_get_ui_registry(lua_State* L) {
    lua_pushstring(L, "osc_ui_registry");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* p = static_cast<UIControlRegistry*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return p;
}

static osc::sim::SimState* wv_get_sim(lua_State* L) {
    return lua::match_of(L);
}

/// What a click in an order mode aims at (exe 0x00825870): the entity under the mouse, the
/// ground, or whichever is there. `ids` loses the units that may not have the order
/// (0x006f6460). False when there is nothing to order.
static bool aim_order(lua_State* L, const WorldView& wv, const sim::SimState& sim,
                      i32 army, f32 mx, f32 my, std::vector<u32>& ids,
                      sim::UnitCommand& cmd) {
    using sim::CommandType;
    auto under_cursor = [&](TargetWant want) {
        return pick_command_target(wv, sim, army, mx, my,
                                   ui_select_tolerance(L), want);
    };
    auto unit = [&](u32 id) -> const sim::Unit* {
        const auto* e = sim.entity_registry().find(id);
        return e && e->is_unit() && !e->destroyed()
                   ? static_cast<const sim::Unit*>(e) : nullptr;
    };
    auto keep = [&](auto&& accepts) {
        ids.erase(std::remove_if(ids.begin(), ids.end(),
                                 [&](u32 id) {
                                     const auto* u = unit(id);
                                     return !u || !accepts(*u);
                                 }),
                  ids.end());
        return !ids.empty();
    };

    switch (cmd.type) {
    case CommandType::Attack:
    case CommandType::Nuke:
    case CommandType::Tactical:
        cmd.target_id = under_cursor(TargetWant::Enemy);
        return true;
    case CommandType::Guard:
        cmd.target_id = under_cursor(TargetWant::Friendly);
        return true;
    case CommandType::Reclaim:
        cmd.target_id = under_cursor(TargetWant::Reclaimable);
        return cmd.target_id || !faf_reclaim_needs_a_target();
    case CommandType::Script: // whatever is there (0x0082766f)
        for (auto want : {TargetWant::Enemy, TargetWant::Friendly,
                          TargetWant::Reclaimable})
            if (cmd.target_id == 0) cmd.target_id = under_cursor(want);
        return true;

    // An entity, or nothing is issued and the queue is left alone.
    case CommandType::Capture:
    case CommandType::Overcharge:
        cmd.target_id = under_cursor(TargetWant::Enemy);
        return cmd.target_id != 0;
    case CommandType::Repair: // a wreck, too (0x008273e2): FAF's OnCommandIssued has it built anew
        cmd.target_id = under_cursor(TargetWant::Friendly);
        if (cmd.target_id == 0) cmd.target_id = under_cursor(TargetWant::Reclaimable);
        return cmd.target_id != 0;
    case CommandType::Sacrifice:
    case CommandType::TransportLoad:
        cmd.target_id = under_cursor(TargetWant::Friendly);
        return cmd.target_id != 0;

    // The ground.
    case CommandType::Teleport:
        return keep([](const sim::Unit& u) {
            return u.has_command_cap("RULEUCC_Teleport");
        });
    case CommandType::Ferry:
        return keep([](const sim::Unit& u) {
            return u.has_category("TRANSPORTATION") && u.has_category("AIR") &&
                   !u.has_category("AIRSTAGINGPLATFORM") &&
                   u.has_transport_controller();
        });
    case CommandType::TransportUnload: {
        const auto* target = unit(under_cursor(TargetWant::Friendly));
        if (target && target->has_command_cap("RULEUCC_Transport") &&
            std::all_of(ids.begin(), ids.end(), [&](u32 id) {
                const auto* u = unit(id);
                return u && u->has_command_cap("RULEUCC_CallTransport");
            })) {
            // 0x00825350: units that can be carried, clicked onto a transport.
            cmd.type = CommandType::TransportLoad;
            cmd.target_id = target->entity_id();
            return true;
        }
        if (target && target->has_command_cap("RULEUCC_CallTransport")) {
            // One of them fetches it (DLL 0x103e9b5e).
            cmd.type = CommandType::TransportReverseLoad;
            cmd.target_id = target->entity_id();
            return true;
        }
        // Those picked out of the cargo get off, and nobody else (0x103e9c2c).
        if (const auto picked = lua::extra_selected_units(L); !picked.empty()) {
            cmd.type = CommandType::TransportUnloadSpecific;
            ids.insert(ids.end(), picked.begin(), picked.end());
            return true;
        }
        // Transports and ground units together: the ones help the others there
        // (0x103e9d52, the two kinds 0x103e76f0).
        const auto carries = [](const sim::Unit& u) {
            return u.has_category("TRANSPORTATION") && u.has_category("AIR") && !u.has_category("AIRSTAGINGPLATFORM");
        };
        bool transports = false, others = false;
        for (u32 id : ids)
            if (const auto* u = unit(id); u && u->max_speed() > 0) {
                transports |= carries(*u);
                others |= !carries(*u) && u->has_category("LAND");
            }
        if (transports && others) {
            cmd.type = CommandType::AssistMove;
            return keep([&](const sim::Unit& u) {
                return u.max_speed() > 0 && (carries(u) || u.has_category("LAND"));
            });
        }
        return keep([](const sim::Unit& u) {
            return u.has_transport_controller() || u.transport_id() != 0;
        });
    }
    default:
        return true;
    }
}

/// A ferry route is at least two points. Unless every transport's queue already
/// ends in a ferry order, retail issues one where the transports will be (the
/// average of their last queued points, or of where they stand) before the one
/// at the click (0x00823e80, called at 0x0082725d). False when one is enough.
static bool start_ferry_route(const sim::SimState& sim,
                              const std::vector<u32>& ids,
                              sim::UnitCommand& cmd) {
    f32 x = 0, z = 0;
    int n = 0;
    bool all_ferry = true;
    for (u32 id : ids) {
        const auto* e = sim.entity_registry().find(id);
        if (!e || !e->is_unit() || e->destroyed()) continue;
        const auto& u = static_cast<const sim::Unit&>(*e);
        const auto& q = u.command_queue();
        const Vector3 at = q.empty() ? u.position() : q.back().target_pos;
        all_ferry &= !q.empty() && q.back().type == sim::CommandType::Ferry;
        x += at.x;
        z += at.z;
        ++n;
    }
    if (n == 0 || all_ferry) return false;
    x /= static_cast<f32>(n);
    z /= static_cast<f32>(n);
    cmd.target_pos = {x, sim.surface_height(x, z), z};
    return true;
}

/// A patrol is at least two points. Unless the units patrol already, retail gives
/// one order more before the one at the click: where the units are (the middle of
/// them), or with Shift where the last order of one of them goes (0x00823bf0,
/// called at 0x00826777 and 0x0082688d). False when the click is enough.
static bool start_patrol(const sim::SimState& sim, const std::vector<u32>& ids, bool append,
                         sim::UnitCommand& cmd) {
    f32 x = 0, z = 0;
    int n = 0;
    std::optional<Vector3> queued;
    for (u32 id : ids) {
        const auto* e = sim.entity_registry().find(id);
        if (!e || !e->is_unit() || e->destroyed() || e->is_killed()) continue;
        const auto& u = static_cast<const sim::Unit&>(*e);
        x += u.position().x;
        z += u.position().z;
        ++n;
        if (!append) continue;
        const sim::UnitCommand* last = nullptr;
        if (!u.is_mobile() && !u.factory_orders().empty()) last = &u.factory_orders().back();
        else if (!u.command_queue().empty()) last = &u.command_queue().back();
        if (!last) continue;
        if (last->type == sim::CommandType::Patrol) return false;
        const auto* target = sim.entity_registry().find(last->target_id);
        queued = target ? target->position() : last->target_pos;
    }
    if (n == 0) return false;
    if (queued) x = queued->x, z = queued->z;
    else x /= static_cast<f32>(n), z /= static_cast<f32>(n);
    cmd.target_pos = {x, sim.surface_height(x, z), z};
    return true;
}

/// Issue one order from the player's click and tell the shipped command mode.
/// A script order is first shown to UserScriptCommand.lua, which may refuse it.
static void send_order(lua_State* L, sim::SimState& sim, const std::vector<u32>& ids,
                       sim::UnitCommand cmd, bool append) {
    // What the player points at is the army's blip, also while the unit is in sight.
    if (const auto* ih = wv_get_input_handler(L);
        ih && sim.fog_presentation_enabled() &&
        sim.get_blip_snapshot(cmd.target_id, static_cast<u32>(ih->player_army())))
        cmd.blip = cmd.target_id;
    IssuedCommand issued;
    if (cmd.formation_name.empty()) cmd.in_formation = false;
    issued.type = cmd.formation_name.empty() ? command_type_name(cmd.type) : sim::describe_command(cmd).command;
    issued.blueprint = cmd.blueprint_id;
    issued.x = cmd.target_pos.x;
    issued.y = cmd.target_pos.y;
    issued.z = cmd.target_pos.z;
    issued.unit_ids = ids;
    issued.target_entity_id = cmd.target_id;
    issued.clear = !append;
    if (cmd.type == sim::CommandType::Script) {
        if (!verify_script_command(L, issued, &sim)) return;
        lua::push_lua_value(L, issued.lua_params);
        cmd.script_params = lua::script_params_text(L, -1);
        lua_pop(L, 1);
    }

    lua::send_in_turn(L, sim, {.unit_ids = issued.unit_ids, .what = sim::SimInput::Order{cmd, issued.clear}});
    notify_command_issued(L, issued, &sim);
}

/// An attack on the ground is an attack-move for those that can go there and return
/// fire. `ids` keeps the others, who shoot at the place: what stands still, and what
/// is set to hold its fire or to fire at the ground (exe 0x008246c0, FAF 0x0081eb80;
/// the DLL, 0x103e7960, asks for ground fire only).
static std::vector<u32> take_attack_movers(const sim::SimState& sim, std::vector<u32>& ids) {
    std::vector<u32> movers;
    std::erase_if(ids, [&](u32 id) {
        const auto* e = sim.entity_registry().find(id);
        if (!e || !e->is_unit()) return false;
        const auto& u = static_cast<const sim::Unit&>(*e);
        if (!u.is_mobile() || u.fire_state() != 0) return false;
        movers.push_back(id);
        return true;
    });
    return movers;
}

/// A click's order to the whole selection. Factories get an order to go somewhere
/// for their products, without the formation of the units that go now (Moho
/// 0x103e944c), and a patrol gets its first point.
static void issue_order(lua_State* L, sim::SimState& sim,
                        const std::vector<u32>& selection, sim::UnitCommand cmd,
                        bool append) {
    auto units = selection;
    const auto factories = take_rally_factories(sim, cmd.type, units);
    const auto send = [&](sim::UnitCommand order) {
        if (!units.empty()) send_order(L, sim, units, order, append);
        if (factories.empty()) return;
        order.for_products = true;
        order.formation_name.clear();
        order.in_formation = false;
        send_order(L, sim, factories, order, append);
    };
    if (auto start = cmd; cmd.type == sim::CommandType::Patrol &&
                          start_patrol(sim, selection, append, start)) {
        send(start);
        append = true;
    }
    send(std::move(cmd));
}

bool UIDispatch::handle_world_view_click(lua_State* L, WorldView* wv,
                                         const UIEvent& ev) {
    if (handle_formation_drag(L, ev)) return true;
    if (!wv || (wv->is_minimap() && !wv->has_own_camera())) return false;

    // The wheel zooms, one step for each notch. Only here, so that a turn of the wheel that a
    // script has passed on does not count twice.
    if (ev.type == UIEventType::MOUSE_WHEEL) {
        if ((wv->viewport_width() == 0 || wv->viewport_height() == 0) &&
            logical_w_ > 0 && logical_h_ > 0)
            wv->set_viewport(logical_w_, logical_h_);
        if (!wv->camera() && world_camera_)
            wv->register_camera(wv->camera_name().empty() ? "WorldCamera"
                                                          : wv->camera_name(),
                                world_camera_);
        wv->zoom_scale(static_cast<f32>(ev.mouse_x),
                       static_cast<f32>(ev.mouse_y),
                       static_cast<f32>(ev.wheel_delta * 120.0), 120.0);
        return true;
    }

    if (ev.type == UIEventType::MOUSE_MOTION ||
        ev.type == UIEventType::MOUSE_EXIT) {
        if (const auto* reg = wv_get_ui_registry(L)) spin_with_space(*reg, wv, ev);
        return false;
    }
    if (!is_press(ev) && ev.type != UIEventType::BUTTON_RELEASE)
        return false;

    auto* sim = wv_get_sim(L);
    auto* ih = wv_get_input_handler(L);
    if (!sim || !ih) {
        spdlog::debug("handle_world_view_click: no sim/input handler "
                      "(sim={} ih={})", sim != nullptr, ih != nullptr);
        return false;
    }

    // A view that was made before the renderer knew of it has no size and no camera yet.
    if ((wv->viewport_width() == 0 || wv->viewport_height() == 0) &&
        logical_w_ > 0 && logical_h_ > 0) {
        wv->set_viewport(logical_w_, logical_h_);
        spdlog::debug("handle_world_view_click: healed 0x0 viewport -> {}x{}",
                      logical_w_, logical_h_);
    }
    if (!wv->camera() && world_camera_) {
        wv->register_camera(wv->camera_name().empty() ? "WorldCamera"
                                                      : wv->camera_name(),
                            world_camera_);
        spdlog::debug("handle_world_view_click: healed null camera ('{}')",
                      wv->camera_name());
    }
    if (!wv->terrain() && sim->terrain()) {
        // Without the ground a click would land behind the point that the player means.
        wv->set_terrain(sim->terrain());
        spdlog::debug("handle_world_view_click: healed null terrain");
    }

    // -- The middle button moves the view --
    // In every mode. The second press of a double-click is no press here (exe 0x008766ea).
    if (ev.key_code == 2 && ev.type == UIEventType::BUTTON_PRESS) {
        end_world_drag();
        world_drag_ = WorldDrag::Pan;
        drag_view_ = wv;
        drag_x_ = ev.mouse_x;
        drag_y_ = ev.mouse_y;
        return true;
    }

    const bool shift = (ev.modifiers & GLFW_MOD_SHIFT) != 0;

    // -- An order or a building that the scripts have set up --
    const bool wv_release = (ev.type == UIEventType::BUTTON_RELEASE);
    if ((is_press(ev) || wv_release) && (ev.key_code == 0 || ev.key_code == 1)) {
        CommandMode cm = query_command_mode(L);
        if (cm.active()) {
            // The right button ends the mode.
            if (ev.key_code == 1) {
                if (is_press(ev)) {
                    end_world_drag();
                    build_in_hand(L).press.reset();
                    end_command_mode(L, true);
                }
                return true;
            }

            // A marker for the allies, or the signal to a group of a mission: the press ends the
            // mode, and at an end that is no cancelling the scripts do the rest (exe 0x00825903).
            if (cm.is_ping()) {
                if (is_press(ev)) {
                    end_world_drag();
                    end_command_mode(L, false);
                }
                return true;
            }

            // A building is placed by a press and a drag: the press marks the place, and the
            // release gives the orders, one or a row. The scripts have nothing of it.
            if (cm.is_build() && !cm.name.empty()) {
                // Where the mouse is in this event (exe 0x008761c0), not where the
                // building was drawn last: that was a frame ago, elsewhere on the
                // screen or under another camera.
                sync_build_ghost(L); // the mode can be as new as the click
                // The press goes by the deposit (0x00828b61), the end of a row by the
                // ground alone (0x00828d1d, the camera's 0x007ae140).
                f32 ax = 0, ay = 0, az = 0;
                const auto mx = static_cast<f32>(ev.mouse_x), my = static_cast<f32>(ev.mouse_y);
                const bool anchored = is_press(ev)
                                          ? place_under_mouse(L, *sim, *wv, mx, my, ax, ay, az)
                                          : wv->get_mouse_world_pos(mx, my, ax, ay, az);
                if (is_press(ev)) {
                    end_world_drag();
                    if (anchored) {
                        world_drag_ = WorldDrag::Build;
                        drag_view_ = wv;
                        build_in_hand(L).press = Vector3{ax, ay, az};
                    }
                    return true;
                }
                // Whether there is still a row: sync_build_ghost() ends it when the mode is over.
                const bool dragging = world_drag_ == WorldDrag::Build;
                end_world_drag();
                if (!dragging) return true;
                const auto press = std::exchange(build_in_hand(L).press, std::nullopt);
                if (!press || !anchored) return true;
                issue_build_line(L, sim, ih, press->x, press->z, ax, az, shift);
                return true;
            }
            if (wv_release) return true; // order modes issue on the press

            auto ids = ih->commanded(*sim);

            f32 wx = 0, wy = 0, wz = 0;
            bool have_pos = wv->get_mouse_world_pos(
                static_cast<f32>(ev.mouse_x), static_cast<f32>(ev.mouse_y),
                wx, wy, wz);

            osc::sim::UnitCommand cmd;
            cmd.target_pos = {wx, wy, wz};
            bool issue = false;

            if (cm.is_order()) {
                issue = have_pos && !ids.empty() &&
                        order_name_to_command(cm.name, cmd.type) &&
                        aim_order(L, *wv, *sim, ih->player_army(),
                                  static_cast<f32>(ev.mouse_x),
                                  static_cast<f32>(ev.mouse_y), ids, cmd);
            }

            if (issue) {
                cmd.type = move_with(cmd.type, ev.modifiers);
                if (!cmd.target_id && (cmd.type == sim::CommandType::Move ||
                    cmd.type == sim::CommandType::AggressiveMove ||
                    cmd.type == sim::CommandType::Patrol)) {
                    begin_formation_drag(L, wv, *sim, ev, cmd, ids, ih->player_army());
                    return true;
                }
                bool append = shift; // shift queues
                if (cmd.type == osc::sim::CommandType::Ferry) {
                    osc::sim::UnitCommand start = cmd;
                    if (start_ferry_route(*sim, ids, start)) {
                        issue_order(L, *sim, ids, start, append);
                        append = true;
                    }
                }
                if (cmd.type == sim::CommandType::Attack && !cmd.target_id) {
                    // First those who go there (exe 0x00825ab7). Neither order asks
                    // who has a rally point.
                    sim::UnitCommand go = cmd;
                    go.type = sim::CommandType::AggressiveMove;
                    go.in_formation = in_formation_by_key(cmd.type, ev.modifiers);
                    prepare_ground_formation(L, *sim, ids, append, ih->player_army(), go);
                    if (const auto movers = take_attack_movers(*sim, ids); !movers.empty())
                        send_order(L, *sim, movers, go, append);
                    if (!ids.empty()) send_order(L, *sim, ids, cmd, append);
                    end_world_drag();
                    return true;
                }
                cmd.in_formation = in_formation_by_key(cmd.type, ev.modifiers);
                if (cmd.type != sim::CommandType::Attack || cmd.in_formation)
                    prepare_ground_formation(L, *sim, ids, append, ih->player_army(), cmd);
                spdlog::debug("command mode '{}' ({}) issued to {} units at "
                              "({:.0f},{:.0f})",
                              cm.mode, cm.name, ids.size(), wx, wz);

                // The mode ends by the scripts: OnCommandIssued notes the order, and the next
                // beat without Shift ends it.
                issue_order(L, *sim, ids, cmd, append);
            }

            end_world_drag(); // no drag/select from this press
            return true;      // consume the click either way
        }
    }

    // --- Left button in the minimap: the tracked camera goes there, at once,
    // and follows until the button is up (EXE 0x87690c..0x8769d3). Nothing is
    // ever selected there; the second press of a double-click does nothing.
    if (ev.key_code == 0 && wv->is_minimap()) {
        if (ev.type == UIEventType::BUTTON_PRESS && !wv->tracked_camera().empty()) {
            end_world_drag();
            world_drag_ = WorldDrag::MiniMap;
            drag_view_ = wv;
            follow_minimap(L, ev);
        }
        return is_press(ev);
    }

    if (ev.key_code == 0 && is_press(ev) && take_mark(L, wv, ev)) return true;

    if (ev.key_code == 0) {
        if (ev.type == UIEventType::BUTTON_DCLICK) {
            // The first click has selected already, and a second time would undo it with Shift
            // (Moho 0x1042ae10).
            end_world_drag();
            const u32 on = entity_under_mouse(*wv, *sim, ih->player_army(),
                static_cast<f32>(ev.mouse_x), static_cast<f32>(ev.mouse_y),
                ui_select_tolerance(L));
            auto sel = ih->selected();
            const auto matches = same_type_selection(*wv, *sim, ih->player_army(),
                                                      on, true);
            sel.insert(matches.begin(), matches.end());
            ih->set_selected(sel);
            return true;
        }
        if (is_press(ev)) {
            end_world_drag();
            world_drag_ = WorldDrag::Select;
            drag_view_ = wv;
            drag_x_ = ev.mouse_x;
            drag_y_ = ev.mouse_y;
            return true;
        }
        // Release: click or drag
        if (drag_view_ != wv || world_drag_ != WorldDrag::Select) return false;
        stretch_selection_box(L, ev);
        const auto box = wv->selection_box();
        end_world_drag();
        auto sel = ih->selected();
        const i32 army = ih->player_army();
        if (!box) {
            const u32 best_id = clicked_unit(*wv, *sim, army, static_cast<f32>(ev.mouse_x),
                                             static_cast<f32>(ev.mouse_y),
                                             ui_select_tolerance(L));
            // Beside everything, Ctrl keeps the selection as Shift does (EXE 0x0086b620).
            if (!shift && (best_id != 0 || !(ev.modifiers & GLFW_MOD_CONTROL))) sel.clear();
            if (best_id != 0) {
                const auto* picked_entity = sim->entity_registry().find(best_id);
                if ((ev.modifiers & GLFW_MOD_CONTROL) &&
                    picked_entity && picked_entity->army() == army) {
                    // Ctrl-click takes all of that kind on the map. With Shift as well they are
                    // added, or taken away if the clicked one was selected (Moho 0x1042aa6c).
                    const bool remove = shift && sel.count(best_id);
                    if (remove) {
                        // From those that are selected, whatever else is there.
                        for (auto it = sel.begin(); it != sel.end();) {
                            const auto* e = sim->entity_registry().find(*it);
                            if (e && e->blueprint_id() == picked_entity->blueprint_id())
                                it = sel.erase(it);
                            else ++it;
                        }
                    } else {
                        const auto matches = same_type_selection(*wv, *sim, army,
                                                                  best_id, false);
                        sel.insert(matches.begin(), matches.end());
                    }
                } else if (shift && sel.count(best_id))
                    sel.erase(best_id);
                else
                    sel.insert(best_id);
            }
            ih->set_selected(sel);
            spdlog::debug("WorldView click select: {} units (best={})",
                          sel.size(), best_id);
            return true;
        }

        if (!shift) sel.clear();
        // Without Shift, those of the first priority that has any (exe 0x00869683), each by its
        // own mesh. With Shift, all that are shown are added, or taken away if every one was
        // selected already.
        std::set<u32> candidates;
        int best_priority = std::numeric_limits<int>::max();
        for (u32 id : wv->units_in_box(*sim, army, *box)) {
            const auto& u = static_cast<const sim::Unit&>(
                *sim->entity_registry().find(id));
            int priority = 1;
            if (!shift) {
                const bool mobile = !u.motion_type().empty() &&
                                    u.motion_type() != "RULEUMT_None";
                if ((!mobile && u.has_unit_state("BeingUpgraded")) ||
                    !wv->mesh_in_box(u, *box,
                                     selection_mesh_scale(L, u.blueprint_id())))
                    continue;
                priority = area_selection_priority(L, u.blueprint_id(),
                                                   u.is_being_built(),
                                                   u.has_category("LOWSELECTPRIO"));
            }
            if (priority > best_priority) continue;
            if (priority < best_priority) candidates.clear();
            best_priority = priority;
            candidates.insert(id);
        }
        const bool remove = shift && std::all_of(candidates.begin(), candidates.end(),
            [&](u32 id) { return sel.contains(id); });
        if (remove) for (u32 id : candidates) sel.erase(id);
        else sel.insert(candidates.begin(), candidates.end());
        ih->set_selected(sel);
        spdlog::debug("WorldView drag select: {} units", sel.size());
        return true;
    }

    if (ev.key_code == 1 && is_press(ev)) {
        const auto sel_ids = ih->commanded(*sim);
        if (sel_ids.empty()) return false;

        f32 wx = 0, wy = 0, wz = 0;
        if (!wv->get_mouse_world_pos(static_cast<f32>(ev.mouse_x),
                                     static_cast<f32>(ev.mouse_y),
                                     wx, wy, wz))
            return false;

        // What the cursor shows and what the click gives are one answer.
        const i32 army = ih->player_army();
        const RightMouseOrder rmb = resolve_right_mouse_order(
            *sim, *wv, army, sel_ids, static_cast<f32>(ev.mouse_x),
            static_cast<f32>(ev.mouse_y), ui_select_tolerance(L));
        osc::sim::UnitCommand cmd;
        if (rmb.name.empty() || rmb.name == "RULEUCC_Invalid" ||
            !order_name_to_command(rmb.name, cmd.type))
            return true;
        cmd.target_id = rmb.target_id;
        cmd.type = move_with(cmd.type, ev.modifiers);
        // A transport's order on a unit fetches it (DLL 0x103e9b5e).
        if (cmd.type == osc::sim::CommandType::TransportUnload)
            cmd.type = osc::sim::CommandType::TransportReverseLoad;
        cmd.target_pos = {wx, wy, wz};
        if (!cmd.target_id && (cmd.type == sim::CommandType::Move ||
            cmd.type == sim::CommandType::AggressiveMove ||
            cmd.type == sim::CommandType::Patrol)) {
            begin_formation_drag(L, wv, *sim, ev, cmd, sel_ids, army);
            return true;
        }
        if (cmd.type == sim::CommandType::Attack &&
            (cmd.in_formation = in_formation_by_key(cmd.type, ev.modifiers)))
            prepare_ground_formation(L, *sim, sel_ids, shift, army, cmd);
        // With Ctrl and Shift on a mark the click is not about what is under it
        // (withdraw_order, when the button comes up).
        if (const auto* reg = wv_get_ui_registry(L);
            reg && reg->world_cursor().order != 0 && shift && (ev.modifiers & GLFW_MOD_CONTROL))
            return true;
        issue_order(L, *sim, sel_ids, cmd, shift);
        spdlog::debug("WorldView command: {} {} units at ({:.0f},{:.0f}) "
                      "cursor=({:.0f},{:.0f}) cam(target=({:.0f},{:.0f}) "
                      "dist={:.0f} yaw={:.2f} pitch={:.2f}) terrain={}",
                      command_type_name(cmd.type), sel_ids.size(), wx, wz,
                      ev.mouse_x, ev.mouse_y, wv->camera()->target_x(),
                      wv->camera()->target_z(), wv->camera()->distance(),
                      wv->camera()->yaw(), wv->camera()->pitch(),
                      wv->terrain() != nullptr);
        return true;
    }

    return false;
}

f32 UIDispatch::read_control_edge(lua_State* L, const UIControl* c,
                                  const char* edge) {
    return L && c ? layout_var(L, *c, edge) : 0.0f;
}

bool UIDispatch::wheel_over_ui() {
    if (formation_drag_.active() || world_drag_ == WorldDrag::Select ||
        world_drag_ == WorldDrag::Pan)
        return true;
    if (!cached_L_ || !cached_root_) return false;
    // While something is dragged, the wheel is the drag's as well.
    lua_pushstring(cached_L_, "__osc_active_dragger");
    lua_rawget(cached_L_, LUA_REGISTRYINDEX);
    bool drag_active = lua_istable(cached_L_, -1);
    lua_pop(cached_L_, 1);
    if (drag_active) return true;

    // And whoever has captured the input has the wheel too.
    {
        lua_pushstring(cached_L_, "osc_ui_registry");
        lua_rawget(cached_L_, LUA_REGISTRYINDEX);
        auto* reg = static_cast<UIControlRegistry*>(
            lua_touserdata(cached_L_, -1));
        lua_pop(cached_L_, 1);
        if (reg && reg->any_input_capture()) return true;
    }

    UIControl* target = hit_test(cached_L_, cached_root_, mouse_x_, mouse_y_);
    if (!target || target == cached_root_) return false;
    // Only what uses the wheel, such as a list or a scrollbar, since plain panels cover much of
    // the screen.
    for (UIControl* c = target; c && c != cached_root_; c = c->parent()) {
        auto t = c->control_type();
        if (t == UIControl::ControlType::ItemList ||
            t == UIControl::ControlType::Scrollbar)
            return true;
    }
    return false;
}

void UIDispatch::track_hover(lua_State* L, UIControl* root, const UIEvent& ev) {
    UIControl* target = root ? hit_test(L, root, ev.mouse_x, ev.mouse_y)
                             : nullptr;
    if (target == hover_control_) return;

    if (hover_control_ && !hover_control_->destroyed()) {
        UIEvent exit_ev = ev;
        exit_ev.type = UIEventType::MOUSE_EXIT;
        fire_handle_event(L, hover_control_, exit_ev);
    }
    if (target && target->destroyed()) target = nullptr;
    if (target) {
        UIEvent enter_ev = ev;
        enter_ev.type = UIEventType::MOUSE_ENTER;
        fire_handle_event(L, target, enter_ev);
    }
    hover_control_ = target;
    hover_fired_ = false; // a new control gets its own dwell
}

void UIDispatch::dispatch_hotkey(lua_State* L, const UIEvent& ev) {
    // Keys that are held come here too; which of them repeat the key map decides.
    bool consumed = false;
    lua_pushstring(L, "__osc_keymap_registry");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* km = static_cast<KeyMapRegistry*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    // Cmd+P is ours: the performance overlay, its chart, nothing. The game's keys for it
    // are on the number pad and among the F keys, which a MacBook does not have at hand.
    if (km && ev.modifiers == GLFW_MOD_SUPER && !ev.is_repeat && wv_get_sim(L) &&
        km->virtual_key(ev.key_code) == 'P') {
        FrameMeter::instance().cycle();
        return;
    }
    if (km) {
        const std::string key_name = km->key_name(ev.key_code, ev.modifiers);
        if (!key_name.empty())
            consumed = km->dispatch(L, key_name, ev.is_repeat);
    }
    if (consumed || ev.is_repeat || (ev.modifiers & GLFW_MOD_SUPER)) return;

    // Then uimain.lua's EscapeHandler(), a function of the module.
    if (ev.key_code == GLFW_KEY_ESCAPE) {
        if (osc::core::push_module_fn(L, "/lua/ui/uimain.lua",
                                      "EscapeHandler"))
            call_lua(L, 0, 0, "EscapeHandler", "uimain");
        return;
    }
    // Enter that no binding claims opens the chat: the engine's own action,
    // which is why no shipped key map has it (EXE 0x83e96e -> UI_ActivateChat
    // 0x8444f0, only while a game is running). Since FAF 3837 nobody else loads that file.
    if ((ev.key_code == GLFW_KEY_ENTER || ev.key_code == GLFW_KEY_KP_ENTER) &&
        wv_get_sim(L) &&
        osc::core::push_imported_fn(L, "/lua/ui/game/chat.lua",
                                    "ActivateChat")) {
        lua_newtable(L);
        const std::pair<const char*, i32> modifiers[] = {
            {"Shift", GLFW_MOD_SHIFT},
            {"Ctrl", GLFW_MOD_CONTROL},
            {"Alt", GLFW_MOD_ALT}};
        for (const auto& [name, bit] : modifiers) {
            if (!(ev.modifiers & bit)) continue;
            lua_pushstring(L, name);
            lua_pushboolean(L, 1);
            lua_rawset(L, -3);
        }
        call_lua(L, 1, 0, "ActivateChat", "chat");
        return;
    }
    // The other one is the key left of 1, for the console (EXE 0x83e973 ->
    // 0x843360). The engine uses the key up, so the character it also typed
    // does not reach the console's edit, which would close it again.
    if (vk_to_key_code(glfw_key_to_vk(ev.key_code)) == '~' &&
        osc::core::push_module_fn(L, "/lua/ui/uimain.lua", "ToggleConsole")) {
        call_lua(L, 0, 0, "ToggleConsole", "uimain");
        drop_char_ = true;
    }
}

void UIDispatch::dispatch_events(lua_State* L, UIControlRegistry& registry) {
    if (registry.any_input_capture()) {
        cancel_formation_drag();
        end_world_drag();
    }
    // What was destroyed in the last frame is freed here, before the first event. Pointers to
    // it go first.
    if (registry.has_pending_delete()) {
        if (formation_view_ && formation_view_->destroyed()) cancel_formation_drag();
        if (drag_view_ && drag_view_->destroyed()) end_world_drag();
        if (spin_view_ && spin_view_->destroyed()) spin_view_ = nullptr;
        if (hover_control_ && hover_control_->destroyed())
            hover_control_ = nullptr;
        registry.purge_deleted();
    }

    // The mouse has rested on a control. Before the return below, for nothing else happens in
    // such a frame. No shipped script uses it.
    if (hover_control_ && !hover_fired_ && !hover_control_->destroyed() &&
        now_seconds() - last_motion_time_ >= kMouseHoverSeconds) {
        hover_fired_ = true;
        UIEvent hov;
        hov.type = UIEventType::MOUSE_HOVER;
        hov.mouse_x = mouse_x_;
        hov.mouse_y = mouse_y_;
        hov.mouse_buttons = mouse_buttons_held_;
        fire_handle_event(L, hover_control_, hov);
    }

    if (pending_events_.empty()) {
        hold_pointer(L); // a drag can also end without an event
        show_command_graph(L, registry); // nor does losing the focus make one
        follow_orders(L, registry);
        return;
    }
    UIControl* root = nullptr;
    lua_pushstring(L, "__osc_root_frame");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "_c_object");
        lua_rawget(L, -2);
        if (lua_islightuserdata(L, -1))
            root = static_cast<UIControl*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    cached_L_ = L;
    cached_root_ = root;

    std::vector<UIEvent> events;
    events.swap(pending_events_);

    for (const auto& ev : events) {
        const LookingBack back(registry, ev.seen && ev.seen->waited ? ev.seen.get() : nullptr);
        note_key(held_keys_, ev);
        if (!held_keys_.contains(GLFW_KEY_SPACE)) end_spin();
        if ((ev.key_code == GLFW_KEY_LEFT_SHIFT || ev.key_code == GLFW_KEY_RIGHT_SHIFT) &&
            (ev.type == UIEventType::KEY_DOWN || ev.type == UIEventType::KEY_UP)) {
            const u8 bit = ev.key_code == GLFW_KEY_LEFT_SHIFT ? 1 : 2;
            shift_held_ = static_cast<u8>(ev.type == UIEventType::KEY_DOWN ? shift_held_ | bit
                                                                           : shift_held_ & ~bit);
        }
        if (ev.type == UIEventType::KEY_DOWN) {
            drop_char_ = false;
        } else if (ev.type == UIEventType::CHAR && drop_char_) {
            drop_char_ = false;
            continue;
        }
        // Before anything else, whatever the event is: see track_hover().
        UIControl* const capturer = registry.input_capture_top();
        if (is_mouse_event(ev)) track_hover(L, capturer ? capturer : root, ev);
        if (withdraw_order(L, registry, ev)) continue;
        // A formation that is being drawn has the mouse, also over a panel.
        if (handle_formation_drag(L, ev)) continue;
        if (handle_world_drag(L, ev)) continue;

        // Selecting text in an Edit is a drag like the ones below (retail's
        // CMauiEdit is its own IMauiDragger): it owns the mouse until the
        // button comes up.
        if (edit_drag_id_ != 0 && ev.type != UIEventType::KEY_DOWN &&
            ev.type != UIEventType::KEY_UP && ev.type != UIEventType::CHAR) {
            UIControl* field = registry.get(edit_drag_id_);
            if (field && ev.type == UIEventType::MOUSE_MOTION) {
                edit::drag_to(L, *field, ev.mouse_x);
            } else if (field && ev.type == UIEventType::BUTTON_RELEASE &&
                       ev.key_code == 0) {
                edit::drag_end(L, *field, ev.mouse_x);
                edit_drag_id_ = 0;
            } else if (!field) {
                edit_drag_id_ = 0;
            }
            if (field) continue;
        }

        // So is a scrollbar's thumb.
        if (scroll_drag_.bar != 0 && ev.type != UIEventType::KEY_DOWN &&
            ev.type != UIEventType::KEY_UP && ev.type != UIEventType::CHAR) {
            UIControl* bar = registry.get(scroll_drag_.bar);
            if (bar && ev.type == UIEventType::MOUSE_MOTION) {
                scrollbar_drag_to(L, *bar, ev, scroll_drag_);
            } else if (!bar || (ev.type == UIEventType::BUTTON_RELEASE &&
                                ev.key_code == 0)) {
                scroll_drag_ = {};
            }
            if (bar) continue;
        }

        // -- Something that a script drags --
        // From PostDragger until the button comes up all of the mouse is the dragger's: moving
        // calls OnMove, letting go OnRelease, Esc OnCancel. The enter and exit of controls goes
        // on, because button.lua asks at the end whether the mouse is over it.
        lua_pushstring(L, "__osc_active_dragger");
        lua_rawget(L, LUA_REGISTRYINDEX);
        bool has_dragger = lua_istable(L, -1);
        int dragger_idx = lua_gettop(L);

        if (has_dragger) {
            // OnCancel if the control where it began is gone.
            bool origin_dead = false;
            lua_pushstring(L, "__osc_dragger_origin_id");
            lua_rawget(L, LUA_REGISTRYINDEX);
            if (lua_isnumber(L, -1)) {
                int oid = static_cast<int>(lua_tonumber(L, -1));
                if (oid > 0 && !registry.get(static_cast<osc::u32>(oid)))
                    origin_dead = true;
            }
            lua_pop(L, 1);

            int posted_key = -1;
            lua_pushstring(L, "__osc_dragger_keycode");
            lua_rawget(L, LUA_REGISTRYINDEX);
            if (lua_isnumber(L, -1))
                posted_key = static_cast<int>(lua_tonumber(L, -1));
            lua_pop(L, 1);

            auto call_dragger = [&](const char* method, bool with_pos) {
                lua_pushstring(L, method);
                // By the class, because FAF's draggers have their functions there.
                lua_gettable(L, dragger_idx);
                if (lua_isfunction(L, -1)) {
                    lua_pushvalue(L, dragger_idx);
                    if (with_pos) {
                        lua_pushnumber(L, ev.mouse_x);
                        lua_pushnumber(L, ev.mouse_y);
                    }
                    call_lua(L, with_pos ? 3 : 1, 0, "Dragger", method);
                } else {
                    lua_pop(L, 1);
                }
            };
            auto clear_dragger = [&]() {
                lua_pushstring(L, "__osc_active_dragger");
                lua_pushnil(L);
                lua_rawset(L, LUA_REGISTRYINDEX);
            };

            if (origin_dead) {
                call_dragger("OnCancel", false);
                clear_dragger();
                lua_pop(L, 1); // dragger table
            } else {
                bool handled = true;
                if (ev.type == UIEventType::MOUSE_MOTION) {
                    call_dragger("OnMove", true);
                } else if (ev.type == UIEventType::BUTTON_RELEASE &&
                           glfw_button_to_key_code(ev.key_code) ==
                               posted_key) {
                    call_dragger("OnRelease", true);
                    clear_dragger();
                } else if (ev.type == UIEventType::KEY_DOWN &&
                           ev.key_code == 256 && !ev.is_repeat) {
                    call_dragger("OnCancel", false);
                    clear_dragger();
                } else if (is_press(ev) ||
                           ev.type == UIEventType::BUTTON_RELEASE ||
                           ev.type == UIEventType::MOUSE_WHEEL) {
                } else {
                    handled = false; // non-Esc keys → normal keyboard path
                }
                lua_pop(L, 1); // dragger table
                if (handled) continue;
            }
        } else {
            lua_pop(L, 1); // pop nil
        }

        // -- The keyboard --
        // In retail's order (exe 0x007ac4e6, 0x0083e8a0): the control with the focus and
        // nothing else, whether it uses the key or not; else whoever has captured the input,
        // again alone; else the hotkeys. AcquireKeyboardFocus's blocksKeyDown only concerns
        // MAUI_KeyIsDown.
        if (ev.type == UIEventType::KEY_DOWN ||
            ev.type == UIEventType::KEY_UP || ev.type == UIEventType::CHAR) {
            UIControl* target = registry.keyboard_focus();
            if (!target) target = registry.input_capture_top();
            if (target) fire_handle_event(L, target, ev);
            else if (ev.type == UIEventType::KEY_DOWN) dispatch_hotkey(L, ev);
            continue;
        }

        // A press anywhere but on the focused control takes the keyboard away
        // from it (EXE 0x7ac299).
        const auto press_moves_focus = [&](const UIControl* target) {
            if (is_press(ev) && registry.keyboard_focus() &&
                registry.keyboard_focus() != target)
                lose_keyboard_focus(L, registry);
        };

        // -- Captured input --
        // Only the control that has captured it and what is below that get the mouse; a click
        // beside it is lost.
        UIControl* const target =
            hover_control_ && !hover_control_->destroyed() ? hover_control_ : nullptr;
        if (capturer) {
            press_moves_focus(target);
            for (UIControl* c = target; c;
                 c = (c == capturer ? nullptr : c->parent())) {
                if (fire_handle_event(L, c, ev)) break;
            }
            continue;
        }

        press_moves_focus(target);

        if (is_press(ev)) {
            lua_pushstring(L, "OnMouseButtonPress");
            lua_rawget(L, LUA_GLOBALSINDEX);
            if (lua_isfunction(L, -1)) {
                lua_newtable(L);
                lua_pushstring(L, "Type");
                lua_pushstring(L, "ButtonPress");
                lua_rawset(L, -3);
                lua_pushstring(L, "x");
                lua_pushnumber(L, ev.mouse_x);
                lua_rawset(L, -3);
                lua_pushstring(L, "y");
                lua_pushnumber(L, ev.mouse_y);
                lua_rawset(L, -3);
                call_lua(L, 1, 0, "OnMouseButtonPress", "uimain");
            } else {
                lua_pop(L, 1);
            }
        }

        if (is_press(ev) || ev.type == UIEventType::BUTTON_RELEASE) {
            spdlog::debug("dispatch button{} {} at ({:.0f},{:.0f}) target={}",
                          ev.key_code,
                          ev.type == UIEventType::BUTTON_RELEASE
                              ? "release"
                              : (ev.type == UIEventType::BUTTON_DCLICK
                                     ? "dclick" : "press"),
                          ev.mouse_x, ev.mouse_y,
                          target ? target->name() : "<null>");
        }

        // First the control that was hit, then its parents until one uses the event up. A click
        // on a panel cannot get to the world, which is no parent of it.
        for (UIControl* c = target; c; c = c->parent()) {
            if (fire_handle_event(L, c, ev)) break;
        }
    }
    hold_pointer(L);
    show_command_graph(L, registry);
    follow_orders(L, registry);
}

/// The end of CMauiMovie::OnFrame (exe 0x007a6803): a film that is over, and not to be
/// repeated, stops and says OnFinished. The credits, the timeline and the briefings go
/// on from there.
static void finish_movies(lua_State* L, UIControlRegistry& registry) {
    std::vector<UIControl*> over; // the scripts destroy them, and create others
    for (auto& p : registry.all())
        if (p && !p->destroyed() && p->lua_table_ref() >= 0 && p->movie_finished())
            over.push_back(p.get());
    for (auto* film : over) {
        if (film->destroyed() || !film->movie_finished()) continue;
        film->set_movie_playing(false);
        lua_rawgeti(L, LUA_REGISTRYINDEX, film->lua_table_ref());
        lua_pushstring(L, "OnFinished");
        lua_gettable(L, -2);
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, -2);
            call_lua(L, 1, 0, "OnFinished", control_label(film).c_str());
        } else {
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
}

void UIDispatch::run_frame(lua_State* L, UIControlRegistry& registry, f64 dt) {
    {
        PROFILE_ZONE("Render::ui_dispatch");
        dispatch_events(L, registry);
    }
    if (dt > 0) {
        PROFILE_ZONE("Render::ui_onframe");
        update_controls(L, registry, dt);
    }
}

void UIDispatch::move_views(lua_State* L, const UIControlRegistry& registry, f64 dt) {
    keep_what_was_seen(registry);
    drive_views(L, registry, dt);
    moved_ += dt;
}

void UIDispatch::update_controls(lua_State* L, UIControlRegistry& registry,
                                  f64 dt) {
    drive_views(L, registry, dt - std::exchange(moved_, 0));

    // A copy of the list, for scripts make and destroy controls while this runs; each is asked
    // again before its turn. In the order they were made: no shipped script depends on it.
    auto& all = registry.all();
    std::vector<UIControl*> snapshot;
    snapshot.reserve(all.size());
    for (auto& p : all) {
        if (p && !p->destroyed() && p->needs_frame_update() &&
            p->lua_table_ref() >= 0)
            snapshot.push_back(p.get());
    }

    for (auto* ctrl : snapshot) {
        if (!ctrl || ctrl->destroyed() || ctrl->lua_table_ref() < 0) continue;
        if (!ctrl->needs_frame_update()) continue;

        lua_rawgeti(L, LUA_REGISTRYINDEX, ctrl->lua_table_ref());
        lua_pushstring(L, "OnFrame");
        // By the class, as for other callbacks, because FAF has OnFrame there.
        lua_gettable(L, -2);
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, -2); // self
            lua_pushnumber(L, dt);
            call_lua(L, 2, 0, "OnFrame", control_label(ctrl).c_str());
        } else {
            lua_pop(L, 1);
        }
        lua_pop(L, 1); // control table
        if (ctrl->control_type() == UIControl::ControlType::Edit)
            ctrl->advance_caret(static_cast<f32>(dt));
    }
    finish_movies(L, registry);
    frame_world_views(L, lua::LuaState::get_blueprint_store(L), registry,
                      static_cast<f32>(dt));
    registry.age_command_marks(static_cast<f32>(dt));

    // GetRolloverInfo, the brackets and the range rings of the unit under the
    // mouse read this.
    const auto* sim = wv_get_sim(L);
    const auto* input = wv_get_input_handler(L);
    lua_pushstring(L, "__osc_hover_entity_id");
    lua_pushnumber(L, sim && input ? hovered_unit(registry, *sim, input->player_army(),
                                                  ui_select_tolerance(L))
                                   : 0);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

} // namespace osc::ui
