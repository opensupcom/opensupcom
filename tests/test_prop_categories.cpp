// Props have categories, too. Both games ask whether a prop is INVULNERABLE before it takes
// damage.

#include <catch2/catch_test_macros.hpp>

#include "sim/manipulator.hpp"
#include "sim/prop.hpp"
#include "sim/shield.hpp"
#include "sim/unit.hpp"

using osc::sim::Prop;
using osc::sim::Unit;

TEST_CASE("a Prop carries blueprint categories") {
    Prop p;
    CHECK_FALSE(p.has_category("INVULNERABLE"));

    p.add_category("INVULNERABLE");
    p.add_category("UNTARGETABLE");

    // As massDeposit01_prop.bp has them.
    CHECK(p.has_category("INVULNERABLE"));
    CHECK(p.has_category("UNTARGETABLE"));
    CHECK_FALSE(p.has_category("STRUCTURE"));
    CHECK(p.categories().size() == 2);
}

TEST_CASE("categories reach a Prop through the Entity base") {
    Prop p;
    p.add_category("INVULNERABLE");

    // By the base class, as the binding asks.
    osc::sim::Entity& e = p;
    CHECK(e.is_prop());
    CHECK_FALSE(e.is_unit());
    CHECK(e.has_category("INVULNERABLE"));
    CHECK(e.categories().count("INVULNERABLE") == 1);
}

TEST_CASE("moving categories to Entity did not disturb Unit") {
    Unit u;
    u.add_category("STRUCTURE");
    u.add_category("MASSEXTRACTION");

    CHECK(u.has_category("STRUCTURE"));
    CHECK(u.has_category("MASSEXTRACTION"));
    CHECK_FALSE(u.has_category("INVULNERABLE"));
    CHECK(u.categories().size() == 2);

    osc::sim::Entity& e = u;
    CHECK(e.is_unit());
    CHECK(e.has_category("STRUCTURE"));
}
