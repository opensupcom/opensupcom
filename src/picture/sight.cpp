#include "picture/sight.hpp"

#include "map/visibility_grid.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace osc::picture {

bool Sight::Layer::covers(f32 x, f32 z) const {
    if (everywhere) return true;
    if (squares.empty() || !std::isfinite(x) || !std::isfinite(z)) return false;
    // As IntelGrid::is_visible.
    const auto cell = [this](f32 world) {
        return static_cast<u32>(static_cast<i32>(std::floor(world * (1.0f / static_cast<f32>(cell_size)))));
    };
    const u32 cx = cell(x), cz = cell(z);
    if (cx >= width || cz >= height) return false;
    const auto& square = squares[cz / SIDE * ((width + SIDE - 1) / SIDE) + cx / SIDE];
    return square && (*square)[cz % SIDE * SIDE + cx % SIDE] != 0;
}

bool Sight::Layer::operator==(const Layer& other) const {
    if (everywhere || other.everywhere) return everywhere == other.everywhere;
    // Without a square nothing is seen there, and without any nowhere.
    const auto same = [](const std::shared_ptr<const Square>& a, const std::shared_ptr<const Square>& b) {
        static const Square nothing{};
        return a == b || (a ? *a : nothing) == (b ? *b : nothing);
    };
    for (size_t i = 0; i < std::max(squares.size(), other.squares.size()); ++i)
        if (!same(i < squares.size() ? squares[i] : nullptr, i < other.squares.size() ? other.squares[i] : nullptr))
            return false;
    return true;
}

bool Sight::operator==(const Sight& other) const {
    return above_ == other.above_ && below_ == other.below_ && ever_ == other.ever_;
}

/// The compiler makes sixteen at a time of this, for the two do not overlap.
static void add_cells(u8* __restrict seen, const u8* __restrict sources, u32 cells) {
    for (u32 i = 0; i < cells; ++i) seen[i] = static_cast<u8>(seen[i] | (sources[i] != 0));
}

/// Is anything in it another than before?
bool SightMaker::follow(Sight::Layer& layer, const std::vector<const map::IntelGrid*>& grids, bool everywhere,
                        bool anew) {
    if (everywhere) {
        const bool changed = !layer.everywhere;
        if (changed) layer = {.everywhere = true};
        return changed;
    }
    const auto unseen = [&](const map::IntelGrid* grid) {
        const auto known = seen_.find(grid);
        return anew || known == seen_.end() ? u64{0} : known->second;
    };
    anew = anew || layer.everywhere;
    if (!anew && std::all_of(grids.begin(), grids.end(), [&](const auto* g) { return g->clock() == unseen(g); }))
        return false;

    const auto& shape = *grids.front();
    if (anew) layer = {.cell_size = shape.cell_size(), .width = shape.width(), .height = shape.height()};
    layer.squares.resize(shape.squares());
    constexpr u32 kSide = Sight::SIDE;
    static_assert(kSide == map::IntelGrid::SQUARE);
    bool changed = anew;
    for (u32 s = 0; s < shape.squares(); ++s) {
        if (!anew && std::none_of(grids.begin(), grids.end(), [&](const auto* g) { return g->painted(s) > unseen(g); }))
            continue;
        const u32 columns = std::min(kSide, shape.width() - s % shape.squares_across() * kSide);
        const u32 rows = std::min(kSide, shape.height() - s / shape.squares_across() * kSide);
        Sight::Square square{};
        for (const auto* grid : grids) {
            const u8* from = grid->cells_of(s);
            if (!from) continue;
            for (u32 row = 0; row < rows; ++row)
                add_cells(square.data() + size_t{row} * kSide, from + size_t{row} * shape.width(), columns);
        }
        static const Sight::Square nothing{};
        const bool any = square != nothing;
        auto& before = layer.squares[s];
        // Whoever moves is taken away and painted again, and mostly all is as it was.
        if (any ? before && *before == square : !before) continue;
        before = any ? std::make_shared<const Sight::Square>(square) : nullptr;
        changed = true;
    }
    return changed;
}

std::shared_ptr<const Sight> SightMaker::make(const map::VisibilityGrid& grid, u32 army) {
    const u32 armies = grid.shared_with(army);
    const bool anew = !last_ || grid_ != &grid || armies_ != armies;
    if (anew) seen_.clear();
    grid_ = &grid;
    armies_ = armies;

    using Kind = map::IntelLayer;
    std::vector<const map::IntelGrid*> above, below, ever;
    for (u32 left = armies; left; left &= left - 1) {
        const u32 from = static_cast<u32>(std::countr_zero(left));
        above.push_back(&grid.layer(from, Kind::Vision));
        below.push_back(&grid.layer(from, Kind::WaterVision));
        ever.push_back(&grid.seen(from));
    }
    auto next = anew ? std::make_shared<Sight>() : std::make_shared<Sight>(*last_);
    bool changed = anew;
    if (!armies) {
        last_ = std::move(next);
        return last_;
    }
    changed |= follow(next->above_, above, !grid.fog(), anew);
    changed |= follow(next->below_, below, !grid.fog(), anew);
    changed |= follow(next->ever_, ever, !grid.fog() || grid.explored(), anew);
    for (const auto* grids : {&above, &below, &ever})
        for (const auto* g : *grids) seen_[g] = g->clock();
    if (changed) last_ = std::move(next);
    return last_;
}

} // namespace osc::picture
