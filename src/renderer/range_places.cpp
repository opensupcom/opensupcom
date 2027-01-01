#include "renderer/range_places.hpp"

#include <algorithm>
#include <cmath>

namespace osc::renderer {

namespace {
// A draw costs the processor little, a piece that is asked about over too much of the picture
// costs the graphics chip more: so many places a side, but no more places than pieces.
constexpr u32 MOST_CELLS = 32;
constexpr f32 EDGE = 2; ///< pixels
} // namespace

void RangePlaces::begin(u32 count, const Picture& picture) {
    picture_ = picture;
    cells_ = std::clamp(static_cast<u32>(std::sqrt(static_cast<f32>(count))), 1u, MOST_CELLS);
    seen_.clear();
}

void RangePlaces::see(const RangeOutline::Piece& piece, u32 index, const std::array<f32, 2>& radii) {
    std::array<std::array<f32, 2>, 4> corners;
    if (piece.from == piece.to) {
        const f32 r = std::max(std::abs(radii[0]), std::abs(radii[1]));
        corners = {{{piece.x - r, piece.z - r}, {piece.x + r, piece.z - r}, {piece.x - r, piece.z + r},
                    {piece.x + r, piece.z + r}}};
    } else {
        size_t i = 0;
        for (const auto& end : {piece.from, piece.to})
            for (const f32 r : radii) corners[i++] = {piece.x + end[0] * r, piece.z + end[1] * r};
    }
    const f32 width = static_cast<f32>(picture_.width), height = static_cast<f32>(picture_.height);
    Box box{width, height, 0, 0};
    const auto& m = picture_.view_proj;
    for (const auto& [x, z] : corners)
        for (const f32 y : {piece.low, piece.high}) {
            const f32 w = m[3] * x + m[7] * y + m[11] * z + m[15];
            if (w <= 0) {
                // Beside the camera or behind it.
                box = {0, 0, width, height};
                break;
            }
            const f32 px = ((m[0] * x + m[4] * y + m[8] * z + m[12]) / w + 1) * 0.5f * width;
            const f32 py = ((m[1] * x + m[5] * y + m[9] * z + m[13]) / w + 1) * 0.5f * height;
            box = {std::min(box[0], px), std::min(box[1], py), std::max(box[2], px), std::max(box[3], py)};
        }
    box = {std::max(box[0] - EDGE, 0.0f), std::max(box[1] - EDGE, 0.0f), std::min(box[2] + EDGE, width),
           std::min(box[3] + EDGE, height)};
    if (box[0] >= box[2] || box[1] >= box[3]) return;
    const auto cell = [&](f32 from, f32 to, f32 side) {
        return std::min(static_cast<u32>((from + to) * 0.5f / side * static_cast<f32>(cells_)), cells_ - 1);
    };
    seen_.push_back({index, cell(box[1], box[3], height) * cells_ + cell(box[0], box[2], width), box});
}

const std::vector<RangePlace>& RangePlaces::finish(const std::vector<RangeOutline::Piece>& pieces,
                                                   std::vector<RangeOutline::Piece>& out) {
    const size_t cells = size_t{cells_} * cells_;
    counts_.assign(cells, 0);
    boxes_.assign(cells, {1e9f, 1e9f, 0, 0});
    for (const auto& seen : seen_) {
        ++counts_[seen.cell];
        auto& box = boxes_[seen.cell];
        box = {std::min(box[0], seen.box[0]), std::min(box[1], seen.box[1]), std::max(box[2], seen.box[2]),
               std::max(box[3], seen.box[3])};
    }
    places_.clear();
    next_.resize(cells);
    u32 first = static_cast<u32>(out.size());
    for (size_t i = 0; i < cells; ++i) {
        if (counts_[i] == 0) continue;
        const i32 x = static_cast<i32>(boxes_[i][0]), y = static_cast<i32>(boxes_[i][1]);
        places_.push_back({x, y, static_cast<u32>(std::ceil(boxes_[i][2])) - static_cast<u32>(x),
                           static_cast<u32>(std::ceil(boxes_[i][3])) - static_cast<u32>(y), first, counts_[i]});
        next_[i] = first;
        first += counts_[i];
    }
    out.resize(first);
    for (const auto& seen : seen_) out[next_[seen.cell]++] = pieces[seen.piece];
    return places_;
}

} // namespace osc::renderer
