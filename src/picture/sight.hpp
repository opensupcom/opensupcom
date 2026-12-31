#pragma once

#include "core/types.hpp"

#include <array>
#include <map>
#include <memory>
#include <vector>

namespace osc::map {
class IntelGrid;
class VisibilityGrid;
} // namespace osc::map

namespace osc::picture {

/// What an army and its allies see, place by place (map::VisibilityGrid, for one army). Squares in
/// which nothing has changed are shared with the picture before.
class Sight {
public:
    /// In sight now, above the water or below it.
    bool has_vision(f32 x, f32 z) const { return above_.covers(x, z) || below_.covers(x, z); }
    bool has_layer_vision(f32 x, f32 z, bool underwater) const {
        return (underwater ? below_ : above_).covers(x, z);
    }
    /// At any time so far.
    bool ever_seen(f32 x, f32 z) const { return ever_.covers(x, z); }

    bool operator==(const Sight& other) const;

private:
    friend class SightMaker;
    static constexpr u32 SIDE = 64;
    using Square = std::array<u8, SIDE * SIDE>; ///< a cell is 0 or 1
    struct Layer {
        bool everywhere = false;
        u32 cell_size = 1, width = 0, height = 0;
        std::vector<std::shared_ptr<const Square>> squares; ///< null where nothing is seen
        bool covers(f32 x, f32 z) const;
        bool operator==(const Layer& other) const;
    };
    Layer above_, below_, ever_;
};

/// Makes the next one out of the last.
class SightMaker {
public:
    std::shared_ptr<const Sight> make(const map::VisibilityGrid& grid, u32 army);
    void forget() { *this = {}; }

private:
    /// Of each grid the clock when it was last looked at.
    using Seen = std::map<const map::IntelGrid*, u64>;
    bool follow(Sight::Layer& layer, const std::vector<const map::IntelGrid*>& grids, bool everywhere,
                bool anew);

    std::shared_ptr<const Sight> last_;
    const map::VisibilityGrid* grid_ = nullptr;
    u32 armies_ = 0;
    Seen seen_;
};

} // namespace osc::picture
