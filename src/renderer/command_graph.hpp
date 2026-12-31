#pragma once

#include "core/math_types.hpp"
#include "core/types.hpp"
#include <array>
#include <set>
#include <string>
#include <vector>

struct lua_State;

namespace osc::picture { struct Picture; }
namespace osc::renderer {
class Camera;
class RenderTransformInterpolator;

// How the lines of orders look, by the scripts. Only for drawing.
struct CommandStyle {
    std::string texture;
    f32 aspect = 1, rate = 0;
    std::array<f32, 4> color{};
    f32 glow = 0;
    bool operator==(const CommandStyle&) const = default;
};

struct CommandVertex {
    std::array<f32, 3> position;
    std::array<f32, 2> uv;
    std::array<f32, 4> color;
    f32 glow;
};

/// How a line or a mark is drawn, in the order of CommandGraphParams' three colours: an order
/// of nobody that is selected, one of a selected unit, and one under the mouse or of the unit
/// under it (exe 0x0082dd80).
enum class CommandLook : unsigned { Normal, Selected, Highlight };

/// The orders of one unit, or what a factory tells its products.
struct CommandQueue {
    struct Order {
        u64 id = 0;                ///< the same for all who were given it
        const char* name = nullptr; ///< UNITCOMMAND_ without the prefix; null: not shown
        std::array<f32, 3> place{};
        bool goes_round = false;   ///< to the back of the queue when it is done
        bool ferry = false;
    };
    std::array<f32, 3> position{};
    bool selected = false;
    std::vector<Order> orders;
};

/// All orders as retail draws them (UICommandGraph, exe 0x0082bce0): one mark for an order
/// however many units have it, one line from order to order, as wide as it has units, and one
/// line from the middle of the units whose first order is the same. Where orders go round, a
/// line goes from the last back to the first of them.
struct CommandGraph {
    struct Node {
        u64 order = 0; ///< 0: where units are
        const char* name = nullptr;
        std::array<f32, 3> place{};
        std::array<f32, 3> direction{}; ///< of the lines through it, or zero
        f32 size = 0;                   ///< a mark's, before its scale 
        CommandLook look = CommandLook::Normal;
        bool ferry = false;
        bool selected = false;          ///< a selected unit has it
    };
    struct Edge {
        u32 from = 0, to = 0;
        unsigned units = 0;
        CommandLook look = CommandLook::Normal;
    };
    std::vector<Node> nodes;
    std::vector<Edge> edges;
};

/// `under_mouse` is the order whose mark the mouse is on, `hovered` the orders of the unit it
/// is on.
CommandGraph build_command_graph(const std::vector<CommandQueue>& queues,
                                 u64 under_mouse, const std::set<u64>& hovered,
                                 int max_node_units);

/// Whose orders are shown, and which of them stand out.
struct ShownOrders {
    i32 army = -1;                          ///< -1: everybody's
    const std::set<u32>* selected = nullptr;
    u32 hovered = 0;                        ///< the unit under the mouse
    u64 under_mouse = 0;                    ///< the order whose mark is
    u64 dragged = 0;                        ///< its mark is at `drag_to` instead of its place
    std::array<f32, 3> drag_to{};
};
/// The graph of the orders in that picture, which is made for `shown.army`. Without `transforms`
/// units are where they are, not where they are drawn between two ticks.
CommandGraph graph_of_orders(const picture::Picture& picture, const RenderTransformInterpolator* transforms,
                             const ShownOrders& shown);
/// The order whose mark is at (x, y) of a view of that size, or 0: the nearest, but a ferry's
/// before one at the same place, and one of a selected unit before all others (exe 0x0082f3a0).
u64 order_at(const CommandGraph& graph, const Camera& camera, const std::array<f32, 16>& view_proj,
             f32 width, f32 height, f32 x, f32 y);

/// The orders retail leaves out of the graph (exe 0x0082bed5), by the number of
/// EUnitCommandType: Stop, Dive, missiles, a factory's own work, upgrades, scripts...
constexpr bool command_is_drawn(int number) {
    constexpr u64 hidden = 0x2'D80000EAull;
    return number > 0 && number < 64 && (hidden >> number & 1) == 0;
}

// Reads one kind of order from the scripts' table, with what it takes over from others. False
// if something is missing or wrong.
bool read_command_style(lua_State* L, int params, const char* command,
                        unsigned state, CommandStyle& result);
bool read_command_width(lua_State* L, int module, unsigned units, f32& width);
bool read_waypoint_style(lua_State* L, int params, const char* command,
                         unsigned state, CommandStyle& result, f32& scale);
f32 command_waypoint_extent(f32 pixel_world, f32 size, f32 scale,
                            f32 minimum_pixels, f32 maximum_pixels);
std::vector<CommandVertex> command_waypoint(const std::array<f32,3>& position,
                                           f32 extent, const CommandStyle& style);

// In ogrids and not in pixels (Moho 0x103f0e00).
f32 command_line_width(f32 pixel_world_a, f32 pixel_world_b,
                       f32 lua_width, f32 line_scale);
/// The width to draw a line in that wants `width` and was built with `built`. Every step of a
/// pan and a zoom changes the first a little, and a line is not built again for what nobody
/// sees: a quarter of a pixel, or one until its turn comes.
f32 kept_line_width(f32 width, f32 built, f32 pixel_world, bool its_turn);

// A curved band that lies on the ground (Moho 0x103eff40). The texture runs along it by its
// width. The tangents have the length one.
std::vector<CommandVertex> command_ribbon(
    const std::array<f32, 3>& a, const std::array<f32, 3>& b,
    const std::array<f32, 3>& tangent_a, const std::array<f32, 3>& tangent_b,
    f32 width, unsigned curve_segments, f32 smoothness,
    const CommandStyle& style, f32 time);

} // namespace osc::renderer
