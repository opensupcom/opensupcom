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

const Unit* Picture::find_unit(u32 id) const { return by_id(units, id); }

const Blip* Picture::find_blip(u32 id) const { return by_id(blips, id); }

const Thing* Picture::find(u32 id) const {
    if (const Thing* unit = by_id(units, id)) return unit;
    if (const Thing* other = by_id(others, id)) return other;
    return by_id(bearers, id);
}

Army::Regard Picture::regard(i32 army, i32 other) const {
    if (army < 0 || other < 0 || static_cast<size_t>(army) >= armies.size()) return Army::Regard::Neutral;
    const auto& row = armies[static_cast<size_t>(army)].regards;
    return static_cast<size_t>(other) < row.size() ? row[static_cast<size_t>(other)] : Army::Regard::Neutral;
}

} // namespace osc::picture
