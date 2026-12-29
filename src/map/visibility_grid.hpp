#pragma once

#include "core/types.hpp"

#include <array>
#include <vector>

namespace osc::map {

/// What an army's sources add up to in one cell.
enum class VisFlag : u8 {
    None     = 0,
    Vision   = 1 << 0, // surface or water vision
    Radar    = 1 << 1,
    Sonar    = 1 << 2,
    Omni     = 1 << 3,
    EverSeen = 1 << 4,
    SurfaceVision = 1 << 5,
    WaterVision   = 1 << 6,
};

inline VisFlag operator|(VisFlag a, VisFlag b) {
    return static_cast<VisFlag>(static_cast<u8>(a) | static_cast<u8>(b));
}
inline VisFlag operator&(VisFlag a, VisFlag b) {
    return static_cast<VisFlag>(static_cast<u8>(a) & static_cast<u8>(b));
}
inline VisFlag& operator|=(VisFlag& a, VisFlag b) {
    a = a | b;
    return a;
}
inline bool has_flag(VisFlag flags, VisFlag test) {
    return (static_cast<u8>(flags) & static_cast<u8>(test)) != 0;
}

/// The eight kinds of source that paint, in the order of retail's EIntel 1..8.
/// The last three hide what stands in them from every other army.
enum class IntelLayer : u8 {
    Vision,
    WaterVision,
    Radar,
    Sonar,
    Omni,
    RadarStealthField,
    SonarStealthField,
    CloakField,
};
inline constexpr u32 kIntelLayers = 8;

/// Moho::CIntelGrid: one byte a cell, the number of sources that cover it.
/// The byte wraps, as retail's does (exe 0x0050e11d).
class IntelGrid {
public:
    IntelGrid() = default;
    IntelGrid(u32 map_width, u32 map_height, u32 cell_size);

    /// Add or take away one circle (exe 0x0050e040). Both work in whole cells:
    /// the centre is the cell the source stands in, the radius is cut down to
    /// whole cells, and a source with less than one cell covers nothing.
    void raster(f32 x, f32 z, u32 radius, bool add);

    /// The same circle, set to one: a mark that stays.
    void mark(f32 x, f32 z, u32 radius);

    /// Does anything cover this place? Nothing is covered off the map
    /// (exe 0x005c4c90).
    bool is_visible(f32 x, f32 z) const;

private:
    template <typename Cell>
    void each_cell(f32 x, f32 z, u32 radius, Cell&& cell);

    u32 cell_size_ = 1;
    u32 width_ = 0;
    u32 height_ = 0;
    std::vector<u8> cells_; // made when the first circle comes
};

/// Every army's intel grids, and what each army sees with its allies.
class VisibilityGrid {
public:
    /// The vision grid is twice as fine as the others (exe 0x005c6ceb).
    static constexpr u32 FOG_CELL_SIZE = 2;
    static constexpr u32 CELL_SIZE = 4;
    static constexpr u32 MAX_ARMIES = 32;

    VisibilityGrid(u32 map_width, u32 map_height);

    u32 grid_width() const { return grid_width_; }
    u32 grid_height() const { return grid_height_; }
    u32 cell_size() const { return CELL_SIZE; }

    /// The nearest cell of the map.
    void world_to_grid(f32 wx, f32 wz, u32& gx, u32& gz) const;

    /// One source of `army` appears (or goes).
    void raster(u32 army, IntelLayer layer, f32 x, f32 z, u32 radius, bool add);

    /// Add one circle to each layer named by `flags`.
    void paint_circle(u32 army, f32 wx, f32 wz, f32 radius, VisFlag flags);

    /// Without fog every place is in sight. Radar, sonar and omni are not
    /// (exe 0x005d1e67).
    void set_fog(bool on) { fog_ = on; }
    bool fog() const { return fog_; }

    /// Whether the map counts as seen from the start.
    void set_explored(bool on) { explored_ = on; }

    /// The armies whose grids `viewer` reads: a bit each, itself included. What those armies
    /// get from their own allies is not passed on.
    void set_sharing(u32 viewer, u32 armies);

    /// Queries as one army and its allies see it.
    bool has_vision(f32 wx, f32 wz, u32 army) const;
    bool has_layer_vision(f32 wx, f32 wz, u32 army, bool underwater) const;
    bool has_radar(f32 wx, f32 wz, u32 army) const;
    bool has_sonar(f32 wx, f32 wz, u32 army) const;
    bool has_omni(f32 wx, f32 wz, u32 army) const;
    bool ever_seen(f32 wx, f32 wz, u32 army) const;

    /// Is this place in another army's stealth or cloak field? Retail paints a
    /// field into every grid but its owner's (exe 0x00776baf), allies included.
    bool in_foreign_field(f32 wx, f32 wz, u32 army, IntelLayer field) const;

    /// Everything known about one CELL_SIZE cell, taken at its centre.
    VisFlag get(u32 gx, u32 gz, u32 army) const;

private:
    bool seen_by(f32 wx, f32 wz, u32 army, IntelLayer layer) const;
    IntelGrid& grid(u32 army, IntelLayer layer) {
        return grids_[army][static_cast<u32>(layer)];
    }
    const IntelGrid& grid(u32 army, IntelLayer layer) const {
        return grids_[army][static_cast<u32>(layer)];
    }

    u32 grid_width_;
    u32 grid_height_;
    bool fog_ = true;
    bool explored_ = false;

    std::array<std::array<IntelGrid, kIntelLayers>, MAX_ARMIES> grids_;
    std::array<IntelGrid, MAX_ARMIES> seen_; // kept while !explored_
    std::array<u32, kIntelLayers> painters_{}; // armies that ever painted it
    std::array<u32, MAX_ARMIES> sharing_;
};

/// Is anything hidden from whoever watches as this army? Not from an observer, whose
/// army is below 0: a beaten player, everybody once the match is over, a replay.
constexpr bool has_fog(i32 army) { return army >= 0; }

/// The grid that hides things from it, or null. Everything that draws asks this, or
/// has_fog, before it asks what an army sees: there is no army below 0 to ask about.
inline const VisibilityGrid* fog_of(const VisibilityGrid* grid, i32 army) {
    return has_fog(army) ? grid : nullptr;
}

} // namespace osc::map
