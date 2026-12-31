#include "picture/picture_difference.hpp"

#include "sim/prop.hpp"

#include <fmt/format.h>

namespace osc::picture {
namespace {

bool same(const std::shared_ptr<const Pose>& a, const std::shared_ptr<const Pose>& b) {
    if (a == b) return true;
    return a && b && a->skeleton == b->skeleton && a->local == b->local && a->jumped_from == b->jumped_from &&
           a->revision == b->revision && a->world == b->world && a->palette == b->palette;
}

bool same(const Unit& a, const Unit& b) {
    return static_cast<const Thing&>(a) == b && same(a.pose, b.pose) && a.bone_count == b.bone_count &&
           a.hidden_bones == b.hidden_bones && a.footprint_x == b.footprint_x && a.shield == b.shield &&
           a.fuel == b.fuel && a.work == b.work && a.being_built == b.being_built &&
           a.being_upgraded == b.being_upgraded && a.flies == b.flies && a.carried == b.carried &&
           a.on_carrier == b.on_carrier && a.as_blip == b.as_blip && a.custom_name == b.custom_name &&
           a.underlay == b.underlay;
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

template <class Row> u32 number_of(const Row& row, size_t at) {
    if constexpr (requires { row.id; }) return row.id;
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
                              rows("army", a.armies, b.armies, alike), rows("deposit", a.deposits, b.deposits, alike)})
        if (!found.empty()) return found;
    if (!a.props != !b.props) return "props: only one has them";
    if (!a.props) return "";
    return rows("cell of props", a.props->cells, b.props->cells, [&](const auto& x, const auto& y) {
        if (x == y) return true;
        return x && y && x->bounded == y->bounded && x->lo == y->lo && x->hi == y->hi &&
               rows("prop", x->props, y->props, alike).empty();
    });
}

} // namespace osc::picture
