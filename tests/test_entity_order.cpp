/// Entities have their turn in the order of their ids on every computer, and not in that of a
/// hash table. After some have gone and others have come, because before that the two might
/// agree by chance.
#include <catch2/catch_test_macros.hpp>

#include "sim/army_brain.hpp"
#include "sim/entity.hpp"
#include "sim/entity_registry.hpp"
#include "sim/manipulator.hpp" // Unit's unique_ptr members need the complete type
#include "sim/projectile.hpp"
#include "sim/prop.hpp"
#include "sim/shield.hpp"
#include "sim/unit.hpp"

#include <memory>

#include <algorithm>
#include <cmath>
#include <functional>
#include <random>
#include <vector>

using osc::u32;
using osc::sim::EntityRegistry;

TEST_CASE("ordered_ids returns every id, ascending", "[determinism]") {
    EntityRegistry reg;
    std::vector<u32> created;
    for (int i = 0; i < 64; ++i)
        created.push_back(reg.register_entity(std::make_unique<osc::sim::Entity>()));

    const std::vector<u32> ids = reg.ordered_ids();
    REQUIRE(ids.size() == created.size());
    REQUIRE(std::is_sorted(ids.begin(), ids.end()));

    std::vector<u32> expect = created;
    std::sort(expect.begin(), expect.end());
    REQUIRE(ids == expect);
}

TEST_CASE("ordered_ids is ascending after scrambled create/destroy",
          "[determinism]") {
    // By chance they agree in a new one.
    EntityRegistry reg;
    std::vector<u32> live;
    for (int i = 0; i < 200; ++i)
        live.push_back(reg.register_entity(std::make_unique<osc::sim::Entity>()));

    // Some go and new ones come.
    for (std::size_t i = 0; i < live.size(); i += 3) reg.unregister_entity(live[i]);
    for (int i = 0; i < 50; ++i)
        reg.register_entity(std::make_unique<osc::sim::Entity>());

    const std::vector<u32> ids = reg.ordered_ids();
    REQUIRE(std::is_sorted(ids.begin(), ids.end()));
    REQUIRE(ids.size() == reg.count());

    // And again the same.
    REQUIRE(reg.ordered_ids() == ids);
}

TEST_CASE("ordered_ids snapshots, so the caller may mutate while walking",
          "[determinism]") {
    // The list stays as it is while entities come and go.
    EntityRegistry reg;
    for (int i = 0; i < 16; ++i)
        reg.register_entity(std::make_unique<osc::sim::Entity>());

    std::vector<u32> ids = reg.ordered_ids();
    const std::size_t before = ids.size();
    for (u32 id : ids) {
        (void)id;
        reg.register_entity(std::make_unique<osc::sim::Entity>()); // mutate mid-walk
    }
    REQUIRE(ids.size() == before); // the snapshot did not change under us
    REQUIRE(reg.count() == before * 2);
}

TEST_CASE("ordered_unit_ids is an ascending per-army live-unit ledger",
          "[entity]") {
    EntityRegistry reg;

    auto spawn_unit = [&](int army) {
        auto unit = std::make_unique<osc::sim::Unit>();
        unit->set_army(army);
        return reg.register_entity(std::move(unit));
    };

    const u32 a0_first = spawn_unit(0);
    const u32 prop = reg.register_entity(std::make_unique<osc::sim::Entity>());
    const u32 a1 = spawn_unit(1);
    const u32 a0_second = spawn_unit(0);

    CHECK(reg.ordered_unit_ids(0) ==
          std::vector<u32>{a0_first, a0_second});
    CHECK(reg.ordered_unit_ids(1) == std::vector<u32>{a1});
    CHECK(reg.ordered_unit_ids(2).empty());
    CHECK(reg.ordered_unit_ids(-1).empty());
    const auto army_zero = reg.ordered_unit_ids(0);
    CHECK(std::find(army_zero.begin(), army_zero.end(), prop) ==
          army_zero.end());

    // One that goes is out at once.
    reg.unregister_entity(a0_first);
    CHECK(reg.ordered_unit_ids(0) == std::vector<u32>{a0_second});

    // The list is a copy.
    const auto snapshot = reg.ordered_unit_ids(0);
    const u32 a0_third = spawn_unit(0);
    CHECK(snapshot == std::vector<u32>{a0_second});
    CHECK(reg.ordered_unit_ids(0) ==
          std::vector<u32>{a0_second, a0_third});
}

/// What is near a place comes in the order of ids as well, with the grid and without it.
namespace {
osc::u32 spawn_at(EntityRegistry& reg, osc::f32 x, osc::f32 z) {
    auto e = std::make_unique<osc::sim::Entity>();
    e->set_position({x, 0.0f, z});
    return reg.register_entity(std::move(e));
}
} // namespace

TEST_CASE("spatial queries return ids ascending", "[determinism]") {
    EntityRegistry reg;
    reg.init_spatial_grid(256, 256);
    std::vector<u32> ids;
    for (int i = 0; i < 40; ++i)
        ids.push_back(spawn_at(reg, 10.0f + (i % 8), 10.0f + (i / 8)));

    // Some go, so that the cells are out of order.
    for (std::size_t i = 0; i < ids.size(); i += 3) reg.unregister_entity(ids[i]);
    for (int i = 0; i < 12; ++i) spawn_at(reg, 11.0f, 11.0f);

    const auto radius = reg.collect_in_radius(12.0f, 12.0f, 40.0f);
    const auto rect = reg.collect_in_rect(0.0f, 0.0f, 60.0f, 60.0f);
    REQUIRE(std::is_sorted(radius.begin(), radius.end()));
    REQUIRE(std::is_sorted(rect.begin(), rect.end()));
    REQUIRE_FALSE(radius.empty());
    REQUIRE_FALSE(rect.empty());
}

TEST_CASE("spatial queries agree with and without the grid", "[determinism]") {
    // The same list both ways.
    auto build = [](bool with_grid) {
        auto reg = std::make_unique<EntityRegistry>();
        if (with_grid) reg->init_spatial_grid(256, 256);
        std::vector<u32> ids;
        for (int i = 0; i < 40; ++i)
            ids.push_back(spawn_at(*reg, 10.0f + (i % 8), 10.0f + (i / 8)));
        for (std::size_t i = 0; i < ids.size(); i += 3)
            reg->unregister_entity(ids[i]);
        return reg;
    };
    auto gridded = build(true);
    auto plain = build(false);

    REQUIRE(gridded->collect_in_radius(12.0f, 12.0f, 40.0f) ==
            plain->collect_in_radius(12.0f, 12.0f, 40.0f));
    REQUIRE(gridded->collect_in_rect(0.0f, 0.0f, 60.0f, 60.0f) ==
            plain->collect_in_rect(0.0f, 0.0f, 60.0f, 60.0f));
}

/// The grid keeps units, props and the rest apart, and a query for one of them is the query for
/// everything without the other two.
TEST_CASE("a query among units is the query for all, less what is no unit", "[determinism]") {
    for (const bool with_grid : {true, false}) {
        EntityRegistry reg;
        if (with_grid) reg.init_spatial_grid(256, 256);
        std::vector<u32> units, others;
        const auto spawn = [&](std::unique_ptr<osc::sim::Entity> e, int i) {
            e->set_position({5.0f + static_cast<osc::f32>(i % 10) * 20.0f, 0.0f,
                             5.0f + static_cast<osc::f32>(i / 10) * 20.0f});
            return reg.register_entity(std::move(e));
        };
        for (int i = 0; i < 90; ++i) {
            if (i % 3 == 0) units.push_back(spawn(std::make_unique<osc::sim::Unit>(), i));
            else if (i % 3 == 1) spawn(std::make_unique<osc::sim::Prop>(), i);
            else others.push_back(spawn(std::make_unique<osc::sim::Projectile>(), i));
        }
        // Some walk into another cell, some go.
        for (std::size_t i = 0; i < units.size(); i += 4) reg.find(units[i])->set_position({200, 0, 30});
        reg.unregister_entity(units[1]);
        reg.unregister_entity(others[1]);
        units.erase(units.begin() + 1);
        others.erase(others.begin() + 1);

        const auto only = [&](std::vector<u32> ids, const std::vector<u32>& kind) {
            std::erase_if(ids, [&](u32 id) {
                return std::find(kind.begin(), kind.end(), id) == kind.end();
            });
            return ids;
        };
        using Among = EntityRegistry::Among;
        for (const osc::f32 radius : {10.0f, 45.0f, 400.0f}) {
            const auto all = reg.collect_in_radius(60, 60, radius);
            CHECK(reg.collect_in_radius(60, 60, radius, Among::Units) == only(all, units));
            CHECK(reg.collect_in_radius(60, 60, radius, Among::Others) == only(all, others));
            auto no_props = units;
            no_props.insert(no_props.end(), others.begin(), others.end());
            CHECK(reg.collect_in_radius(60, 60, radius, Among::AllButProps) == only(all, no_props));
        }
        CHECK(reg.collect_in_radius(60, 60, 400).size() == reg.count());
        CHECK(reg.units_in_rect(150, 10, 20, 90) ==
              only(reg.collect_in_rect(150, 10, 20, 90), units));

        std::vector<u32> walked;
        reg.for_each_unit([&](const osc::sim::Entity& e) { walked.push_back(e.entity_id()); });
        CHECK(walked == units);
        CHECK(reg.ordered_unit_ids() == units);
        walked.clear();
        reg.for_each_other([&](const osc::sim::Entity& e) { walked.push_back(e.entity_id()); });
        CHECK(walked == others);
    }
}

/// Whatever shapes there are, turned however they are, the query finds exactly the bodies whose
/// bounds touch the rectangle: those of a dome that stands far away as well.
TEST_CASE("collision candidates are the bodies that touch the rectangle", "[determinism]") {
    using namespace osc::sim;
    EntityRegistry reg;
    reg.init_spatial_grid(512, 512);
    std::mt19937 random(812);
    const auto any = [&](osc::f32 lo, osc::f32 hi) {
        return std::uniform_real_distribution<osc::f32>(lo, hi)(random);
    };
    for (int i = 0; i < 300; ++i) {
        std::unique_ptr<Entity> e;
        const bool dome = i % 50 == 7, personal = i % 10 == 3;
        if (dome || personal) e = std::make_unique<Shield>();
        else if (i % 3 == 0) e = std::make_unique<Unit>();
        else if (i % 3 == 1) e = std::make_unique<Prop>();
        else e = std::make_unique<Projectile>();
        e->set_position({any(0, 512), any(0, 40), any(0, 512)});
        e->set_orientation(euler_to_quat(any(-3, 3), any(-1, 1), any(-1, 1)));
        if (dome) e->set_collision_shape({CollisionShapeType::SPHERE, 0, 0, 0, any(20, 65), 0, 0});
        else if (personal) e->set_collision_shape({CollisionShapeType::SPHERE, 0, 0, 0, any(1, 5), 0, 0});
        else if (i % 5 != 0)
            e->set_collision_shape({CollisionShapeType::BOX, any(-1, 1), any(0, 2), any(-1, 1),
                                    any(0.2f, 8), any(0.2f, 4), any(0.2f, 8)});
        reg.register_entity(std::move(e));
    }
    std::size_t domes_far_off = 0;
    const auto shields = reg.ordered_shield_ids();
    for (int i = 0; i < 200; ++i) {
        // Shields go down, come up again and are changed for larger and smaller ones.
        if (auto* shield = reg.find(shields[random() % shields.size()]); shield && i % 4 == 0)
            shield->set_collision_shape(
                {any(0, 1) < 0.2f ? CollisionShapeType::NONE : CollisionShapeType::SPHERE,
                 0, 0, 0, any(0, 1) < 0.5f ? any(1, 5) : any(20, 65), 0, 0});
        if (i == 100) reg.find(1)->set_collision_shape( // now some domes are not the largest
            {CollisionShapeType::BOX, 0, 0, 0, 30, 3, 30});
        if (i == 150) reg.unregister_entity(shields[3]);
        const osc::f32 x = any(0, 512), z = any(0, 512);
        const osc::f32 x1 = x + any(0, 12), z1 = z + any(0, 12);
        std::vector<u32> touching;
        for (u32 id : reg.ordered_ids()) {
            const auto& e = *reg.find(id);
            if (!entity_has_collision_volume(e)) continue;
            const auto b = entity_collision_bounds(e);
            if (b.centre.x + b.half.x < x || b.centre.x - b.half.x > x1 ||
                b.centre.z + b.half.z < z || b.centre.z - b.half.z > z1)
                continue;
            touching.push_back(id);
            domes_far_off += e.is_shield() && std::abs(e.position().x - x) > 20;
        }
        REQUIRE(reg.collect_collision_in_rect(x, z, x1, z1) == touching); // an explosion
        std::erase_if(touching, [&](u32 id) { return reg.find(id)->is_prop(); });
        REQUIRE(reg.collect_shot_obstacles_in_rect(x, z, x1, z1) == touching);
        std::erase_if(touching, [&](u32 id) { return !reg.find(id)->is_shield(); });
        REQUIRE(reg.collect_shields_in_rect(x, z, x1, z1) == touching);
    }
    CHECK(domes_far_off > 0);
}

/// Whoever passes over a whole box of trees passes over none that is not in it.
TEST_CASE("every prop is in the box that is asked about") {
    using namespace osc::sim;
    EntityRegistry reg;
    reg.init_spatial_grid(100, 200); // no multiple of the cell
    std::mt19937 random(815);
    const auto any = [&](osc::f32 lo, osc::f32 hi) {
        return std::uniform_real_distribution<osc::f32>(lo, hi)(random);
    };
    std::vector<u32> props;
    for (int i = 0; i < 200; ++i) {
        std::unique_ptr<Entity> e;
        if (i % 4 == 0) e = std::make_unique<Unit>();
        else e = std::make_unique<Prop>();
        e->set_position({any(-30, 130), any(0, 50), any(-30, 230)}); // some off the map
        const u32 id = reg.register_entity(std::move(e));
        if (i % 4 != 0) props.push_back(id);
    }
    for (std::size_t i = 0; i < props.size(); i += 3) { // some sink, some are thrown
        auto* e = reg.find(props[i]);
        const auto p = e->position();
        e->set_position(i % 2 ? Vector3{p.x, p.y - 60, p.z} : Vector3{any(0, 100), 90, any(0, 200)});
    }
    std::vector<u32> seen;
    for (std::size_t cell = 0; cell < reg.prop_cells(); ++cell) {
        const auto box = reg.prop_box(cell);
        reg.for_each_prop(cell, [&](const Entity& e) {
            seen.push_back(e.entity_id());
            const auto& p = e.position();
            INFO(e.entity_id() << " at " << p.x << " " << p.y << " " << p.z);
            CHECK((p.x >= box.lo[0] && p.x <= box.hi[0] && p.y >= box.lo[1] &&
                   p.y <= box.hi[1] && p.z >= box.lo[2] && p.z <= box.hi[2]));
        });
    }
    std::sort(seen.begin(), seen.end());
    CHECK(seen == props);
}

/// There are tens of thousands of them, so whoever draws them looks only where something has changed.
TEST_CASE("a prop tells its cell of all that is seen of it") {
    using namespace osc::sim;
    for (const bool grid : {true, false}) {
        INFO((grid ? "with" : "without") << " a grid");
        EntityRegistry reg;
        if (grid) reg.init_spatial_grid(96, 96);
        const auto put = [&](osc::f32 x) -> Entity& {
            auto e = std::make_unique<Prop>();
            e->set_position({x, 0, 10});
            return *reg.find(reg.register_entity(std::move(e)));
        };
        Entity& tree = put(10);
        Entity& other = put(70);
        const auto cell_of = [&](const Entity& of) {
            for (std::size_t cell = 0; cell < reg.prop_cells(); ++cell) {
                bool here = false;
                reg.for_each_prop(cell, [&](const Entity& e) { here |= &e == &of; });
                if (here) return cell;
            }
            return reg.prop_cells();
        };
        const std::vector<std::pair<const char*, std::function<void()>>> changes{
            {"place", [&] { tree.set_position({11, 1, 11}); }},
            {"turn", [&] { tree.set_orientation({0, 1, 0, 0}); }},
            {"size", [&] { tree.set_scale(2, 2, 2); }},
            {"mesh", [&] { tree.set_mesh_override("/burnt_mesh"); }},
            {"blueprint", [&] { tree.set_blueprint_id("/other_prop.bp"); }},
            {"health", [&] { tree.set_health(3); }},
            {"most health", [&] { tree.set_max_health(5); }},
            {"how much is left", [&] { tree.set_fraction_complete(0.5f); }},
            {"army", [&] { tree.set_army(1); }},
            {"who sees it", [&] { tree.set_viz_enemies(VizMode::NEVER); }},
            {"what it hangs on", [&] { tree.set_parent(other.entity_id(), 0); }},
            {"how far from there", [&] { tree.set_parent_offset({0, 1, 0}); }},
            {"on its own again", [&] { tree.clear_parent(); }},
            {"bones", [&] { tree.set_bone_data(nullptr); }},
            {"the pose of a wreck", [&] { static_cast<Prop&>(tree).set_copied_pose(std::make_shared<CopiedPose>()); }},
            {"a jump", [&] { tree.snap_presentation_transform(); }},
            {"killed", [&] { tree.mark_killed(); }},
            {"destroyed", [&] { tree.mark_destroyed(); }},
        };
        for (const auto& [what, change] : changes) {
            INFO(what);
            const auto before = reg.prop_clock();
            change();
            CHECK(tree.look() > before);
            CHECK(reg.props_changed(cell_of(tree)) >= tree.look());
            CHECK(other.look() <= before);
            if (grid) CHECK(reg.props_changed(cell_of(other)) <= before);
        }
        // From one cell into another both have changed, and the one that it leaves by going.
        const auto before = reg.prop_clock();
        const auto left = cell_of(other);
        other.set_position({30, 0, 40});
        CHECK((reg.props_changed(left) > before && reg.props_changed(cell_of(other)) > before));
        const auto then = reg.prop_clock();
        const auto last = cell_of(other);
        reg.unregister_entity(other.entity_id());
        CHECK(reg.props_changed(last) > then);
        // A unit has nothing to do with it: it is looked at in every beat.
        const auto now = reg.prop_clock();
        reg.find(reg.register_entity(std::make_unique<Unit>()))->set_health(5);
        CHECK(reg.prop_clock() == now);
    }
}

/// The two queries that know how far each unit reaches find what a look at every unit finds:
/// whose upright box, or whose claimed ground, comes near.
TEST_CASE("units that can touch, and ground that is claimed", "[determinism]") {
    using namespace osc::sim;
    EntityRegistry reg;
    reg.init_spatial_grid(256, 256);
    std::mt19937 random(8122);
    const auto any = [&](osc::f32 lo, osc::f32 hi) {
        return std::uniform_real_distribution<osc::f32>(lo, hi)(random);
    };
    for (int i = 0; i < 200; ++i) {
        auto u = std::make_unique<Unit>();
        u->set_position({any(0, 256), any(0, 40), any(0, 256)});
        u->set_orientation(euler_to_quat(any(-3, 3), 0, 0));
        u->set_footprint_size(any(1, 6), any(1, 6));
        const bool late = i % 7 == 0; // some learn of their size when they are there already
        const auto shape = [&](Unit& unit) {
            if (i % 9 == 0) return;
            if (i % 5 == 0) unit.set_skirt(any(4, 14), any(4, 14), any(-5, 0), any(-5, 0));
            unit.set_collision_shape(i % 11 == 0
                ? CollisionShape{CollisionShapeType::SPHERE, 0, 1, 0, any(0.5f, 9), 0, 0}
                : CollisionShape{CollisionShapeType::BOX, any(-1, 1), 1, any(-1, 1),
                                 any(0.2f, 7), 1, any(0.2f, 7)});
        };
        if (!late) shape(*u);
        const u32 id = reg.register_entity(std::move(u));
        if (late) shape(static_cast<Unit&>(*reg.find(id)));
    }
    int touched = 0, taken = 0;
    for (int i = 0; i < 300; ++i) {
        const osc::f32 x = any(0, 256), z = any(0, 256), reach = any(0, 8);
        const auto found = reg.units_touching(x, z, reach);
        CHECK(std::is_sorted(found.begin(), found.end(), [](const Entity* a, const Entity* b) {
            return a->entity_id() < b->entity_id();
        }));
        const GroundRect site{x - 2, z - 3, x + 2, z + 3};
        bool any_there = false;
        for (u32 id : reg.ordered_unit_ids()) {
            auto& u = static_cast<Unit&>(*reg.find(id));
            const auto b = entity_collision_bounds(u);
            const osc::f32 dx = std::max(std::abs(b.centre.x - x) - b.half.x, 0.0f);
            const osc::f32 dz = std::max(std::abs(b.centre.z - z) - b.half.z, 0.0f);
            const osc::f32 px = u.position().x - x, pz = u.position().z - z;
            const osc::f32 margin = reach + reg.max_unit_collision_bound();
            const bool in = px * px + pz * pz <= margin * margin;
            if (!in) CHECK(std::find(found.begin(), found.end(), &u) == found.end());
            if (in && entity_has_collision_volume(u) && dx * dx + dz * dz <= reach * reach) {
                ++touched;
                CHECK(std::find(found.begin(), found.end(), &u) != found.end());
            }
            const auto s = Skirt{{u.footprint_size_x(), u.skirt_size_x(), u.skirt_offset_x()},
                                 {u.footprint_size_z(), u.skirt_size_z(), u.skirt_offset_z()}}
                               .at(u.position().x, u.position().z);
            any_there = any_there || (s.x0 < site.x1 && site.x0 < s.x1 && s.z0 < site.z1 &&
                                      site.z0 < s.z1);
        }
        taken += any_there;
        CHECK(any_there == reg.any_site_near(site.x0, site.z0, site.x1, site.z1,
                                             [&](const Entity& e) {
            const auto& u = static_cast<const Unit&>(e);
            const auto s = Skirt{{u.footprint_size_x(), u.skirt_size_x(), u.skirt_offset_x()},
                                 {u.footprint_size_z(), u.skirt_size_z(), u.skirt_offset_z()}}
                               .at(u.position().x, u.position().z);
            return s.x0 < site.x1 && site.x0 < s.x1 && s.z0 < site.z1 && site.z0 < s.z1;
        }));
    }
    CHECK(touched > 100);
    CHECK((taken > 30 && taken < 270));

    // One that is alone and learns of its size when it is there already.
    EntityRegistry lone;
    lone.init_spatial_grid(256, 256);
    const u32 id = lone.register_entity(std::make_unique<Unit>());
    auto& u = static_cast<Unit&>(*lone.find(id));
    u.set_position({100, 0, 100});
    const auto near = [&](osc::f32 x) {
        return lone.any_site_near(x, 99, x + 1, 101, [](const Entity&) { return true; });
    };
    CHECK_FALSE(near(130));
    u.set_footprint_size(40, 4);
    CHECK(near(130));
    CHECK_FALSE(near(200));
    u.set_skirt(120, 4, 0, 0);
    CHECK(near(200));
}

/// A tick passes over the trees that stand still, and nothing in the world can tell: beside a
/// registry whose every entity is looked at, with the same trees felled, sunk and moved by the
/// same units in the middle of the same ticks, all is the same.
TEST_CASE("what stands still is not looked at, and nobody can tell", "[determinism]") {
    using namespace osc::sim;
    constexpr int kEntities = 60, kTicks = 40;
    const auto build = [] {
        auto reg = std::make_unique<EntityRegistry>();
        reg->init_spatial_grid(256, 256);
        for (int i = 0; i < kEntities; ++i) {
            std::unique_ptr<Entity> e;
            if (i % 6 == 3) e = std::make_unique<Unit>();
            else e = std::make_unique<Prop>();
            e->set_position({static_cast<osc::f32>(i * 4), 20, static_cast<osc::f32>(i * 3)});
            reg->register_entity(std::move(e));
        }
        return reg;
    };
    // What the unit `by` does to the tree `to` in its turn.
    struct Deed { int tick; u32 by, to; int what; };
    std::vector<Deed> deeds;
    std::mt19937 random(812);
    for (int i = 0; i < 60; ++i)
        deeds.push_back({static_cast<int>(random() % kTicks), static_cast<u32>(4 + 6 * (random() % 10)),
                         static_cast<u32>(1 + random() % kEntities), static_cast<int>(random() % 5)});
    const auto turn = [&](EntityRegistry& reg, Entity& e, int tick) {
        e.tick_scroller();
        if (e.is_prop()) static_cast<Prop&>(e).tick_fall_motor();
        for (const Deed& deed : deeds) {
            if (deed.tick != tick || deed.by != e.entity_id()) continue;
            auto* to = reg.find(deed.to);
            if (!to || !to->is_prop()) continue;
            if (deed.what == 0) static_cast<Prop*>(to)->whack_fall_motor(1, 0.5f, 0.2f, true);
            if (deed.what == 1) to->add_sink_away_motor(-0.1f);
            if (deed.what == 2) to->set_position({10, 21, 200});
            if (deed.what == 3) reg.unregister_entity(deed.to);
            if (deed.what == 4) reg.register_entity(std::make_unique<Prop>());
        }
        e.tick_sink_away_motors();
    };
    auto reference = build(), ours = build();
    std::size_t looked_at = 0;
    for (int tick = 0; tick < kTicks; ++tick) {
        for (u32 id : reference->ordered_ids())
            if (auto* e = reference->find(id)) turn(*reference, *e, tick);
        for (u32 id : reference->ordered_ids()) reference->find(id)->publish_sim_position();

        const u32 born_now = ours->next_entity_id();
        std::size_t at = 0;
        u32 id = 0;
        while (auto* e = ours->next_awake(id, at)) {
            id = e->entity_id();
            if (id >= born_now) break;
            ++looked_at;
            turn(*ours, *e, tick);
        }
        ours->publish_positions();

        REQUIRE(ours->ordered_ids() == reference->ordered_ids());
        for (u32 each : ours->ordered_ids()) {
            INFO("tick " << tick << " entity " << each);
            const auto &a = *ours->find(each), &b = *reference->find(each);
            const auto same = [](const auto& p, const auto& q) {
                return p.x == q.x && p.y == q.y && p.z == q.z;
            };
            CHECK(same(a.position(), b.position()));
            CHECK(same(a.published_position(), b.published_position()));
            CHECK(same(a.previous_published_position(), b.previous_published_position()));
            CHECK((same(a.orientation(), b.orientation()) && a.orientation().w == b.orientation().w));
            if (a.is_prop())
                CHECK(static_cast<const Prop&>(a).fall_angle() ==
                      static_cast<const Prop&>(b).fall_angle());
        }
        ours->flush_destroyed();
        reference->flush_destroyed();
    }
    // Ten units, and the odd tree: far from sixty a tick.
    CHECK(looked_at >= 10u * kTicks);
    CHECK(looked_at < 40u * kTicks);
}

/// The sums of the economy do not depend on what has come and gone before: (a+b)+c is not
/// a+(b+c) with floats, so they are added in the order of ids. Two worlds with the same units
/// and another past have to agree to the last bit.
namespace {

/// Numbers that have no end in binary, or the order would not show.
void add_econ_unit(EntityRegistry& reg, int i) {
    auto u = std::make_unique<osc::sim::Unit>();
    u->set_army(0);
    auto& econ = u->economy();
    econ.production_active = true;
    econ.production_mass = 1.0 / static_cast<osc::f64>(i + 3);
    econ.production_energy = std::sqrt(static_cast<osc::f64>(i + 1));
    econ.consumption_active = true;
    econ.consumption_mass = 1.0 / static_cast<osc::f64>(i + 7);
    econ.consumption_energy = std::sqrt(static_cast<osc::f64>(i + 2)) * 0.5;
    econ.storage_mass = 1.0 / static_cast<osc::f64>(i + 11);
    econ.storage_energy = std::sqrt(static_cast<osc::f64>(i + 5));
    reg.register_entity(std::move(u));
}

/// One that goes again, so that the ids are the same in both.
void add_doomed_unit(EntityRegistry& reg) {
    auto u = std::make_unique<osc::sim::Unit>();
    u->set_army(0);
    reg.register_entity(std::move(u));
}

constexpr int kTotal = 150;
bool survives(int i) { return i % 3 != 0; }

/// `batched`: they all go at the end and not one by one.
void build_world(EntityRegistry& reg, bool batched) {
    std::vector<osc::u32> doomed;
    for (int i = 0; i < kTotal; ++i) {
        if (survives(i)) {
            add_econ_unit(reg, i);
        } else {
            add_doomed_unit(reg);
            doomed.push_back(static_cast<osc::u32>(reg.ordered_ids().back()));
            if (!batched) {
                reg.unregister_entity(doomed.back());
                reg.flush_destroyed();
            }
        }
    }
    if (batched) {
        for (auto it = doomed.rbegin(); it != doomed.rend(); ++it) {
            reg.unregister_entity(*it);
        }
        reg.flush_destroyed();
    }
}

std::vector<osc::u32> hash_order(const EntityRegistry& reg) {
    std::vector<osc::u32> ids;
    reg.for_each([&](const osc::sim::Entity& e) { ids.push_back(e.entity_id()); });
    return ids;
}

osc::sim::EconomyState run_economy(EntityRegistry& reg) {
    osc::sim::ArmyBrain brain;
    brain.set_index(0);
    brain.set_stored_resources(50.0, 50.0);
    brain.update_economy(reg, 0.1);
    return brain.economy();
}

} // namespace

TEST_CASE("economy is identical across registry histories", "[determinism]") {
    EntityRegistry immediate, batched;
    build_world(immediate, false);
    build_world(batched, true);

    // The same units,
    REQUIRE(immediate.ordered_ids() == batched.ordered_ids());
    REQUIRE_FALSE(immediate.ordered_ids().empty());

    // and another order in the table. If they agree there is nothing to test here.
    if (hash_order(immediate) == hash_order(batched)) {
        WARN("hash orders coincided; this run does not test the order");
    }

    const auto a = run_economy(immediate);
    const auto b = run_economy(batched);

    // To the last bit.
    REQUIRE(a.mass.income == b.mass.income);
    REQUIRE(a.energy.income == b.energy.income);
    REQUIRE(a.mass.requested == b.mass.requested);
    REQUIRE(a.energy.requested == b.energy.requested);
    REQUIRE(a.mass.stored == b.mass.stored);
    REQUIRE(a.energy.stored == b.energy.stored);
    REQUIRE(a.mass.max_storage == b.mass.max_storage);
    REQUIRE(a.energy.max_storage == b.energy.max_storage);
    REQUIRE(a.mass.overflow == b.mass.overflow);
    REQUIRE(a.energy.overflow == b.energy.overflow);
}

TEST_CASE("stall efficiency and produced-resource stats are history-invariant",
          "[determinism]") {
    // And what follows from it, which the scripts read.
    EntityRegistry immediate, batched;
    build_world(immediate, false);
    build_world(batched, true);

    auto run = [](EntityRegistry& reg) {
        osc::sim::ArmyBrain brain;
        brain.set_index(0);
        brain.set_stored_resources(0.0, 0.0); // force a stall
        for (int tick = 0; tick < 5; ++tick) {
            brain.update_economy(reg, 0.1);
        }
        return std::vector<osc::f64>{
            brain.mass_efficiency(),
            brain.energy_efficiency(),
            brain.get_stat("Economy_TotalProduced_Mass"),
            brain.get_stat("Economy_TotalProduced_Energy"),
        };
    };

    REQUIRE(run(immediate) == run(batched));
}
