#pragma once

#include "core/types.hpp"
#include "map/footprint.hpp"

#include <vector>

namespace osc::map {

class Terrain;

/// What a square of two by two ogrids is to a building site. See site_cell.
enum class CellPassability : u8 {
    Passable = 0,   // open terrain
    Impassable = 1, // cliff / steep slope
    Water = 2,      // its middle is under water
    /// The type of ground says `Blocking = true` (/lua/TerrainTypes.lua): nobody can be there,
    /// on land or water, whatever the slope and the depth (exe 0x0056b580).
    Blocked = 3,
};

/// The map in ogrids: who may stand where (Moho::COGrid with the height field under it). There
/// is one rule: may this body stand with its footprint's corner on this ogrid (`may_stand`)?
/// The search for a route, every step of a unit and whoever picks a place to go all ask it.
class PathfindingGrid {
public:
    /// `terrain` must outlive the grid; it is read, not copied, so levelled
    /// ground needs no update here.
    explicit PathfindingGrid(const Terrain& terrain);

    u32 grid_width() const { return width_; }
    u32 grid_height() const { return height_; }
    static constexpr u32 cell_size() { return 1; }

    // -- May this body stand here --

    /// What the ground alone allows a footprint that starts at `at`: the LayerBits left of its
    /// caps (exe 0x0056b580; Moho 0x101532e0, the same but for the terrain types).
    /// - no layer over the map's edge or on terrain marked Blocking;
    /// - none in or under water unless all of it is MinWaterDepth deep;
    /// - neither land nor seabed where any of it is deeper than MaxWaterDepth or a step between
    /// neighbouring vertices is more than MaxSlope.
    u8 ground_layers(const Footprint& body, Ogrid at) const;

    /// The same with what is built there taken off (exe 0x00727460). The two
    /// maps are asked about apart: one takes land and seabed away, unless the
    /// body ignores structures, the other the water's surface. Nothing built
    /// stops a submerged submarine.
    u8 open_layers(const Footprint& body, Ogrid at) const;

    /// Is any layer left? (exe 0x00631560; the route's test 0x005b1284.)
    bool may_stand(const Footprint& body, Ogrid at) const { return open_layers(body, at) != 0; }

    /// May it go straight from one ogrid to the other (Moho 0x1019e790)? A step asks only where
    /// it ends; further, both outer edges of the way are walked, ogrid by ogrid (0x102f44a0).
    bool may_walk(const Footprint& body, Ogrid from, Ogrid to) const;

    // -- What stands still --

    /// Something that does not move takes this ground (exe: the constructor of
    /// a unit without a navigator, and of a prop that can be reclaimed).
    /// `caps` says on which of the two maps: 7 the ground, 8 the water.
    ///
    /// Counted, where the original has bits: there the first of two overlapping
    /// owners to go frees the other's ground, and an upgrade needs a repair.
    void take_ground(const OgridRect& rect, u8 caps) { change_ground(rect, caps, +1); }
    void free_ground(const OgridRect& rect, u8 caps) { change_ground(rect, caps, -1); }
    bool ground_taken(Ogrid at) const { return at_ogrid(ground_taken_, at) != 0; }
    bool water_taken(Ogrid at) const { return at_ogrid(water_taken_, at) != 0; }

    // -- Where units mean to stop --
    // Asked by those who pick a place, never by a route (Unit::ReserveOgridRect, the third map
    // of COGrid, +0x58). Counted for the same reason.

    void reserve(const OgridRect& rect) { change(reserved_, rect, +1); }
    void release(const OgridRect& rect) { change(reserved_, rect, -1); }
    u8 reservation_count(Ogrid at) const { return at_ogrid(reserved_, at); }

    // -- What a building site is asked --

    /// A square of two by two ogrids by its corners' heights, their mean and the terrain types
    /// under it. Not how retail judges a site; SimState::can_build_at asks it.
    CellPassability site_cell(u32 gx, u32 gz) const;
    /// The squares a rectangle covers. One that ends exactly on a border does not take the
    /// square beyond it, or a power generator could not stand against a factory.
    void site_cells(f32 x0, f32 z0, f32 x1, f32 z1, u32& gx0, u32& gz0, u32& gx1,
                    u32& gz1) const;

private:
    void change(std::vector<u8>& map, const OgridRect& rect, int delta);
    void change_ground(const OgridRect& rect, u8 caps, int delta);
    /// Off the map nothing is taken: ground_layers has refused it already.
    u8 at_ogrid(const std::vector<u8>& map, Ogrid at) const {
        return map.empty() || at.x < 0 || at.z < 0 || at.x >= static_cast<i32>(width_) ||
                       at.z >= static_cast<i32>(height_)
                   ? u8{0}
                   : map[static_cast<size_t>(at.z) * width_ + static_cast<size_t>(at.x)];
    }
    bool any_taken(const std::vector<u8>& map, const OgridRect& rect) const;

    const Terrain& terrain_;
    u32 width_;  // in ogrids
    u32 height_;
    // Owners per ogrid; each empty until the first.
    std::vector<u8> ground_taken_, water_taken_, reserved_;
};

} // namespace osc::map
