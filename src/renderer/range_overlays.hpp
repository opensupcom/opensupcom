#pragma once

#include "core/types.hpp"
#include "picture/picture.hpp"

#include <array>
#include <functional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct lua_State;

namespace osc::renderer {

/// What lies between two circles on the ground.
struct RangeRing {
    f32 x = 0, z = 0, inner = 0, outer = 0;
};

/// How wide a line is: zoomed all the way in, and all the way out.
struct RangeThickness {
    f32 near_ = 0, far_ = 0;
    /// In squares. `zoom_share` is the camera's zoom as a part of its largest, which grows with
    /// `ground`, the longer side of the ground in play in squares (exe 0x007f51a7): so many
    /// pixels it is on any map. `coeff` is range_InnerThicknessCoeff or
    /// range_OuterThicknessCoeff.
    f32 at(f32 zoom_share, f32 ground, f32 coeff) const {
        return near_ + (far_ * coeff * ground - near_) * zoom_share;
    }
};

/// Rings that are drawn as one: only the outline of all of them together shows.
struct RangeRingGroup {
    std::array<f32, 4> color{}; ///< alpha is how much the line glows
    RangeThickness inner, outer;
    std::vector<RangeRing> rings;
    /// The first so many belong to what the main camera sees. The rest, which only a normal
    /// overlay has, are for the views that see the whole map.
    size_t in_view = 0;
};

/// The range overlays (Moho::RangeRenderer, exe 0x007f45a0): SetOverlayFilter describes them,
/// SetOverlayFilters says which of them every unit shows, and range_RenderBuild,
/// range_RenderSelected and range_RenderHighlighted show all of them for the building about to
/// be placed, the selection and the unit under the mouse.
class RangeOverlays {
public:
    struct Request {
        i32 army = -1;
        const std::set<u32>* selected = nullptr;
        u32 hovered = 0;
        /// The building in hand, and where the mouse is on the ground.
        std::string building;
        f32 building_x = 0, building_z = 0;
        bool render_selected = false;
        bool render_highlighted = false;
        bool render_build = false;
        /// Where a unit is drawn.
        std::function<Vector3(const picture::Unit&)> position;
        /// Whether the main camera has the unit in view: its mesh, not its ring (exe
        /// 0x007e4b60).
        std::function<bool(const picture::Unit&)> in_view;
    };

    /// The groups to draw, in retail's order. `L` is the interface's state, and the picture is made
    /// for `request.army`.
    const std::vector<RangeRingGroup>& collect(lua_State* L,
                                               const picture::Picture& picture,
                                               const Request& request);

private:
    void collect_overlays(lua_State* L, const picture::Picture& picture, const Request& request);
    /// What a unit's blueprint says about its ranges.
    struct WeaponRange {
        int category = 0; ///< RangeCategory's number
        f32 min = 0, max = 0;
        i32 index = -1; ///< the unit's weapon, -1 for a DummyWeapon
    };
    struct Ranges {
        std::unordered_set<std::string> categories;
        std::vector<WeaponRange> weapons;
        f32 radar = 0, sonar = 0, omni = 0;
        f32 counter_intel = 0;       ///< of the blueprint alone
        f32 jammer = 0;              ///< the part a live unit keeps
        f32 half_shield = 0;
        f32 misc = 0;
    };
    struct Overlay {
        std::string name;
        std::array<f32, 4> normal{}, select{}, rollover{};
        RangeThickness inner, outer;
        const void* categories = nullptr; ///< the Lua object, for the cache
        std::unordered_map<std::string, bool> matches;
    };

    const Ranges& ranges_of(lua_State* L, const std::string& blueprint);
    void read_overlays(lua_State* L);
    bool matches(lua_State* L, Overlay& overlay, const std::string& blueprint);
    static bool of_blueprint(const std::string& overlay, const Ranges& ranges,
                             RangeRing& out);
    static bool of_unit(const std::string& overlay, const Ranges& ranges,
                        const picture::Ranges& now, RangeRing& out);

    std::vector<Overlay> overlays_; ///< by name, as retail's map has them
    std::unordered_map<std::string, Ranges> blueprints_;
    const void* blueprint_table_ = nullptr;
    std::vector<RangeRingGroup> groups_;
};

} // namespace osc::renderer
