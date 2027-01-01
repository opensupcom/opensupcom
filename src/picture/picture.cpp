#include "picture/picture.hpp"

#include <algorithm>

namespace osc::picture {
namespace {

template <class Row>
const Row* by_id(const std::vector<Row>& rows, u32 id) {
    const auto at = std::lower_bound(rows.begin(), rows.end(), id,
                                     [](const Row& row, u32 wanted) { return row.id < wanted; });
    return at != rows.end() && at->id == id ? &*at : nullptr;
}

} // namespace

template <class Rows>
void Picture::Places::note(const Rows& rows) {
    first.clear();
    for (size_t i = 0; i < rows.size(); ++i)
        if (const size_t block = rows[i].id / BLOCK; block >= first.size())
            first.resize(block + 1, static_cast<u32>(i));
    first.push_back(static_cast<u32>(rows.size()));
}
template void Picture::Places::note(const std::vector<Unit>& rows);
template void Picture::Places::note(const std::vector<Thing>& rows);

template <class Rows>
const typename Rows::value_type* Picture::Places::find(const Rows& rows, u32 id) const {
    const size_t block = id / BLOCK;
    if (block + 1 >= first.size()) return nullptr;
    const auto end = rows.begin() + static_cast<std::ptrdiff_t>(first[block + 1]);
    const auto at = std::lower_bound(rows.begin() + static_cast<std::ptrdiff_t>(first[block]), end, id,
                                     [](const auto& row, u32 wanted) { return row.id < wanted; });
    return at != end && at->id == id ? &*at : nullptr;
}

const Unit* Picture::find_unit(u32 id) const { return units_at_.find(units, id); }

const Blip* Picture::find_blip(u32 id) const { return by_id(blips, id); }

const WeaponBeam* Picture::find_beam(u32 id) const { return by_id(beams, id); }

const Thing* Picture::find(u32 id) const {
    if (const Thing* unit = find_unit(id)) return unit;
    if (const Thing* other = others_at_.find(others, id)) return other;
    return by_id(bearers, id);
}

u32 Picture::marks_shown(u32 number) const {
    if (viewer < 0) return ~0u;
    if (!found) return 0;
    const auto at = std::lower_bound(found->begin(), found->end(), number,
                                     [](const MarksFound& piece, u32 wanted) { return piece.number < wanted; });
    return at != found->end() && at->number == number ? at->ids : 0;
}

map::GridRect Heights::part(size_t square, u32 grid_width, u32 grid_height) {
    const u32 across = (grid_width + SIDE - 1) / SIDE;
    const u32 x = static_cast<u32>(square % across) * SIDE, z = static_cast<u32>(square / across) * SIDE;
    return {x, z, std::min(x + SIDE, grid_width) - 1, std::min(z + SIDE, grid_height) - 1};
}

Army::Regard Picture::regard(i32 army, i32 other) const {
    if (army < 0 || other < 0 || static_cast<size_t>(army) >= armies.size()) return Army::Regard::Neutral;
    const auto& row = armies[static_cast<size_t>(army)].regards;
    return static_cast<size_t>(other) < row.size() ? row[static_cast<size_t>(other)] : Army::Regard::Neutral;
}

} // namespace osc::picture
