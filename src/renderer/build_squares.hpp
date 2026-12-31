#pragma once

#include "picture/picture.hpp"
#include "sim/skirt.hpp"
#include "ui/ui_dispatch.hpp"

#include <functional>
#include <string>
#include <vector>

struct lua_State;

namespace osc::renderer {

/// A building that is ordered: once, however many units have the order.
struct OrderedSite {
    u64 order = 0; ///< picture::Order::id
    std::string blueprint;
    Vector3 at;
    bool begun = false; ///< somebody is building it

    /// A ghost of it stands there: always until it is begun (exe 0x008590e0, every frame), and
    /// with the lines of the orders until it is done (exe 0x0082cf00).
    bool has_ghost(bool lines_shown) const { return lines_shown || !begun; }
};
/// What this army has ordered to be built, or with -1 everybody has: a player's interface knows
/// no other orders than those.
std::vector<OrderedSite> ordered_sites(const picture::Picture& picture, i32 army);

/// The line round the room of a building, its skirt (exe 0x008607c0).
struct BuildSquare {
    sim::GroundRect room;
    Vector3 at;             ///< of the building, which the width of the line goes by
    bool on_ground = false; ///< each corner lies on the ground; else all are as high as `at`
    u32 colour = 0;         ///< ARGB

    static constexpr u32 ORDERED = 0xC00080FF, FREE = 0xD800D800, REFUSED = 0xD8D80000,
                         HELPED = 0xFF00FF00;
};

/// Do two buildings of this room stand side by side, one of them along all of the other's side?
/// Less than an ogrid between them does not count (exe 0x0085a620).
bool side_by_side(const sim::GroundRect& a, const sim::GroundRect& b);

struct SquaresShown {
    i32 army = -1;
    /// Those of what is ordered (exe 0x00860970): while Shift is held (0x0087496e), and without
    /// it while a building is being placed (0x00859a8a).
    const std::vector<OrderedSite>* ordered = nullptr;
    const ui::UIDispatch::MarkDrag* dragged = nullptr; ///< its mark has one too (0x0082ead3)
    /// Those of a building that is being placed (exe 0x0085a760): round all it would put up,
    /// and round the player's own that stand. Null while none is.
    const std::vector<ui::PlannedBuilding>* planned = nullptr;
    /// Is a building of the player's in the view, and near enough for one?
    std::function<bool(const picture::Unit&)> near;
};
/// In the order they are drawn.
std::vector<BuildSquare> build_squares(lua_State* L, const picture::Picture& picture,
                                       const SquaresShown& shown);

} // namespace osc::renderer
