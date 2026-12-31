#include "picture/picture_difference.hpp"

#include "sim/prop.hpp"

#include <fmt/format.h>

#include <algorithm>
#include <utility>

namespace osc::picture {
namespace {

bool same(const std::shared_ptr<const Pose>& a, const std::shared_ptr<const Pose>& b) {
    if (a == b) return true;
    return a && b && a->skeleton == b->skeleton && a->local == b->local && a->jumped_from == b->jumped_from &&
           a->revision == b->revision && a->world == b->world && a->palette == b->palette;
}

/// Two of what may be shared.
template <class T>
bool by_value(const std::shared_ptr<const T>& a, const std::shared_ptr<const T>& b) {
    return a == b || (a && b && *a == *b);
}

bool same(const Unit& a, const Unit& b) {
    return static_cast<const Thing&>(a) == b && same(a.pose, b.pose) && a.bone_count == b.bone_count &&
           a.hidden_bones == b.hidden_bones && a.footprint_x == b.footprint_x && a.shield == b.shield &&
           a.fuel == b.fuel && a.work == b.work && a.being_built == b.being_built &&
           a.being_upgraded == b.being_upgraded && a.flies == b.flies && a.carried == b.carried &&
           a.on_carrier == b.on_carrier && a.as_blip == b.as_blip && a.custom_name == b.custom_name &&
           a.underlay == b.underlay && a.mobile == b.mobile && by_value(a.orders, b.orders) &&
           by_value(a.ranges, b.ranges);
}

bool same(const Prop& a, const Prop& b) { return static_cast<const Thing&>(a) == b && a.wreck == b.wreck; }

bool same(const Blip& a, const Blip& b) {
    const bool palettes = a.palette && b.palette ? *a.palette == *b.palette : !a.palette == !b.palette;
    return a.id == b.id && a.army == b.army && a.shown == b.shown && a.layer == b.layer && a.mobile == b.mobile &&
           a.seen == b.seen && a.dead == b.dead && a.maybe_dead == b.maybe_dead && a.place == b.place &&
           a.scale == b.scale && a.fraction_complete == b.fraction_complete && a.health == b.health &&
           a.max_health == b.max_health && a.footprint_x == b.footprint_x && a.blueprint == b.blueprint &&
           a.mesh == b.mesh && a.source_blueprint == b.source_blueprint && palettes;
}

bool same(const Army& a, const Army& b) { return a.color == b.color && a.regards == b.regards; }

bool same(const Deposit& a, const Deposit& b) {
    return a.x == b.x && a.y == b.y && a.z == b.z && a.size == b.size && a.type == b.type;
}

bool same(const Effect& a, const Effect& b) {
    const auto alike = [](const Effect::Curve& x, const Effect::Curve& y) {
        return x.curve == y.curve && x.height == y.height && x.size == y.size;
    };
    return a.id == b.id && a.what == b.what && a.army == b.army && a.blueprint == b.blueprint && a.on == b.on &&
           a.to == b.to && a.bone == b.bone && a.to_bone == b.to_bone && a.offset == b.offset &&
           a.position == b.position && a.axes == b.axes && a.params == b.params &&
           std::equal(a.curves.begin(), a.curves.end(), b.curves.begin(), b.curves.end(), alike) &&
           a.revision == b.revision && a.length == b.length && a.thickness == b.thickness &&
           a.light_size == b.light_size && a.light_ticks == b.light_ticks && a.texture == b.texture &&
           a.ramp == b.ramp && a.turn == b.turn && a.width == b.width && a.depth == b.depth &&
           a.lod_cutoff == b.lod_cutoff && a.made == b.made;
}

bool same(const WeaponBeam& a, const WeaponBeam& b) {
    return a.id == b.id && a.side == b.side && a.from == b.from && a.to == b.to;
}

bool same(const Circle& a, const Circle& b) { return a.x == b.x && a.z == b.z && a.radius == b.radius; }

bool same(const Shake& a, const Shake& b) { return same(a.where, b.where) && a.most == b.most && a.least == b.least; }

bool same(const Drawn& a, const Drawn& b) {
    return a.circle == b.circle && a.from == b.from && a.to == b.to && a.radius == b.radius && a.color == b.color;
}

/// All effects of one list, in their order.
Effects::List listed(const Effects& effects, Effects::List Effects::Piece::*list) {
    Effects::List all;
    for (const auto& piece : effects.pieces) all.insert(all.end(), ((*piece).*list).begin(), ((*piece).*list).end());
    return all;
}

template <class Row> u32 number_of(const Row& row, size_t at) {
    if constexpr (requires { row->id; }) return row->id;
    else if constexpr (requires { row.id; }) return row.id;
    else return static_cast<u32>(at);
}

template <class Row, class Same>
std::string rows(const char* what, const std::vector<Row>& a, const std::vector<Row>& b, Same&& alike) {
    if (a.size() != b.size()) return fmt::format("{}: {} and {}", what, a.size(), b.size());
    for (size_t i = 0; i < a.size(); ++i)
        if (!alike(a[i], b[i])) return fmt::format("{} #{} and #{}", what, number_of(a[i], i), number_of(b[i], i));
    return "";
}

} // namespace

std::string first_difference(const Picture& a, const Picture& b) {
    if (a.match != b.match || a.tick != b.tick || a.viewer != b.viewer || a.in_fog != b.in_fog)
        return "of another match, tick or viewer";
    const auto alike = [](const auto& x, const auto& y) { return same(x, y); };
    const auto equal = [](const auto& x, const auto& y) { return x == y; };
    for (std::string found : {rows("unit", a.units, b.units, alike), rows("other", a.others, b.others, equal),
                              rows("bearer", a.bearers, b.bearers, alike), rows("blip", a.blips, b.blips, alike),
                              rows("army", a.armies, b.armies, alike), rows("deposit", a.deposits, b.deposits, alike),
                              rows("beam", a.beams, b.beams, alike), rows("circle of sight", a.looks, b.looks, alike),
                              rows("shake", a.shakes, b.shakes, alike), rows("shape", a.drawn, b.drawn, alike)})
        if (!found.empty()) return found;
    const auto shared = [](const auto& x, const auto& y) { return x == y || same(*x, *y); };
    using Piece = Effects::Piece;
    for (const auto& [what, list] : {std::pair{"emitter", &Piece::emitters}, {"beam effect", &Piece::beams}, {"mark", &Piece::marks}})
        if (auto found = rows(what, listed(*a.effects, list), listed(*b.effects, list), shared); !found.empty()) return found;
    if (a.newest_effect != b.newest_effect) return "the newest effect";
    if (!by_value(a.sight, b.sight)) return "what is in sight";
    if (a.no_rush.has_value() != b.no_rush.has_value() || (a.no_rush && !same(*a.no_rush, *b.no_rush)))
        return "the ground of No Rush";
    if (!a.props != !b.props) return "props: only one has them";
    if (!a.props) return "";
    return rows("cell of props", a.props->cells, b.props->cells, [&](const auto& x, const auto& y) {
        if (x == y) return true;
        return x && y && x->bounded == y->bounded && x->lo == y->lo && x->hi == y->hi &&
               rows("prop", x->props, y->props, alike).empty();
    });
}

} // namespace osc::picture
