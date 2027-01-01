// What an army sees, and FogOfWar=none, which shows the whole map.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "drawn_match.hpp"
#include "map/visibility_grid.hpp"
#include "map/terrain.hpp"
#include "ui/input_handler.hpp"
#include "renderer/unit_renderer.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/manipulator.hpp"

#include <cmath>
#include <memory>
#include <set>
#include <utility>
#include <vector>

using osc::map::VisFlag;
using osc::map::VisibilityGrid;
using osc::sim::FogMode;

namespace {

/// Each tick one army looks around, so give every army its turn.
void tick_all(osc::sim::SimState& sim) {
    for (size_t i = 0; i < sim.army_count(); ++i) sim.tick();
}

} // namespace

TEST_CASE("parse_fog_mode maps FA keys", "[fow]") {
    CHECK(osc::sim::parse_fog_mode("explored") == FogMode::Explored);
    CHECK(osc::sim::parse_fog_mode("none") == FogMode::None);
    CHECK(osc::sim::parse_fog_mode("NONE") == FogMode::None);
    CHECK(osc::sim::parse_fog_mode("something") == FogMode::Explored);
}

TEST_CASE("without fog every place is in sight, but not on radar or omni",
          "[fow]") {
    VisibilityGrid grid(256, 256);
    CHECK_FALSE(grid.has_vision(8.0f, 8.0f, 0));

    grid.set_fog(false);
    for (osc::u32 gz = 0; gz < grid.grid_height(); ++gz) {
        for (osc::u32 gx = 0; gx < grid.grid_width(); ++gx) {
            const VisFlag f = grid.get(gx, gz, 0);
            CHECK(osc::map::has_flag(f, VisFlag::SurfaceVision));
            CHECK(osc::map::has_flag(f, VisFlag::WaterVision));
            CHECK(osc::map::has_flag(f, VisFlag::EverSeen));
            CHECK_FALSE(osc::map::has_flag(
                f, VisFlag::Radar | VisFlag::Sonar | VisFlag::Omni));
        }
    }
}

TEST_CASE("an intel circle covers retail's cells and leaves none behind",
          "[fow]") {
    // Retail's own loop (exe 0x0050e040), column by column.
    const int cell = 4, r = 50 / cell, cx = 20, cz = 30;
    std::set<std::pair<int, int>> want;
    for (int x = cx - r; x < cx + r; ++x) {
        const int h = static_cast<int>(
            std::sqrt(static_cast<float>(r * r - (x - cx) * (x - cx))));
        for (int z = cz - h; z < cz + h; ++z) want.emplace(x, z);
    }
    VisibilityGrid grid(256, 256);
    const auto covered = [&] {
        std::set<std::pair<int, int>> out;
        for (osc::u32 z = 0; z < grid.grid_height(); ++z)
            for (osc::u32 x = 0; x < grid.grid_width(); ++x)
                if (osc::map::has_flag(grid.get(x, z, 0), VisFlag::Radar))
                    out.emplace(x, z);
        return out;
    };
    const auto radar = [&](osc::f32 x, bool add) {
        grid.raster(0, osc::map::IntelLayer::Radar, x, cz * cell + 1.0f, 50,
                    add);
    };
    radar(cx * cell + 3.0f, true);
    CHECK(covered() == want);
    // Where two circles overlap, one going leaves the other's cells alone.
    radar(cx * cell + 33.0f, true);
    CHECK(covered().size() > want.size());
    radar(cx * cell + 33.0f, false);
    CHECK(covered() == want);
    radar(cx * cell + 3.0f, false);
    CHECK(covered().empty());
}

TEST_CASE("the vision grid is twice as fine as the others", "[fow]") {
    VisibilityGrid grid(256, 256);
    const auto width = [&](osc::map::IntelLayer layer, auto&& lit) {
        grid.raster(0, layer, 128.0f, 128.0f, 7, true);
        int cells = 0;
        for (int x = 0; x < 256; ++x) cells += lit(x + 0.5f) ? 1 : 0;
        return cells;
    };
    const int vision = width(osc::map::IntelLayer::Vision, [&](osc::f32 x) {
        return grid.has_layer_vision(x, 128.5f, 0, false);
    });
    const int water = width(osc::map::IntelLayer::WaterVision, [&](osc::f32 x) {
        return grid.has_layer_vision(x, 128.5f, 0, true);
    });
    // 7 is three cells of two, and one cell of four: a cell in the middle, and
    // the row's half width to either side.
    CHECK(vision % 2 == 0);
    CHECK(vision > water);
    CHECK(water == 4);
}

TEST_CASE("SimState defaults to explored fog and honors FogOfWar=none", "[fow]") {
    osc::sim::SimState sim(nullptr, nullptr);
    CHECK(sim.fog_mode() == FogMode::Explored);
    sim.set_fog_of_war("none");
    CHECK(sim.fog_mode() == FogMode::None);
    sim.set_fog_of_war("explored");
    CHECK(sim.fog_mode() == FogMode::Explored);
}

TEST_CASE("FOW selection uses frozen direct-vision records", "[fow]") {
    osc::sim::SimState sim(nullptr, nullptr);
    sim.add_army("ARMY_1", "ARMY_1");
    sim.add_army("ARMY_2", "ARMY_2");
    sim.set_victory_condition("sandbox");
    sim.set_fog_of_war("unexplored");
    sim.set_fog_presentation_enabled(true);

    osc::map::Heightmap hm(256, 256, 0.1f,
                           std::vector<osc::u16>(257 * 257, 0));
    sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false));
    sim.build_visibility_grid();

    auto scout = std::make_unique<osc::sim::Unit>();
    scout->set_army(0);
    scout->set_position({64.0f, 0.0f, 64.0f});
    scout->init_intel("Vision", 24.0f);
    scout->enable_intel("Vision");
    const osc::u32 scout_id =
        sim.entity_registry().register_entity(std::move(scout));

    auto structure = std::make_unique<osc::sim::Unit>();
    structure->set_army(1);
    structure->add_category("VISIBLETORECON");
    structure->set_position({68.0f, 0.0f, 64.0f});
    structure->set_health(800.0f);
    structure->set_max_health(1000.0f);
    structure->add_category("STRUCTURE");
    const osc::u32 structure_id =
        sim.entity_registry().register_entity(std::move(structure));

    auto mobile = std::make_unique<osc::sim::Unit>();
    mobile->set_army(1);
    mobile->add_category("VISIBLETORECON");
    mobile->set_motion_type("RULEUMT_Land");
    mobile->set_position({72.0f, 0.0f, 64.0f});
    const osc::u32 mobile_id =
        sim.entity_registry().register_entity(std::move(mobile));

    auto radar_contact = std::make_unique<osc::sim::Unit>();
    radar_contact->set_army(1);
    radar_contact->add_category("VISIBLETORECON");
    radar_contact->set_position({180.0f, 0.0f, 180.0f});
    radar_contact->set_health(700.0f);
    radar_contact->set_max_health(1000.0f);
    radar_contact->add_category("STRUCTURE");
    const osc::u32 radar_contact_id =
        sim.entity_registry().register_entity(std::move(radar_contact));

    auto never_seen = std::make_unique<osc::sim::Unit>();
    never_seen->set_army(1);
    never_seen->add_category("VISIBLETORECON");
    never_seen->set_position({230.0f, 0.0f, 230.0f});
    never_seen->add_category("STRUCTURE");
    const osc::u32 never_seen_id =
        sim.entity_registry().register_entity(std::move(never_seen));

    // By radar only: it can be selected as a mark, and shows neither its health nor its mesh.
    auto radar = std::make_unique<osc::sim::Unit>();
    radar->set_army(0);
    radar->set_position({150.0f, 0.0f, 180.0f});
    radar->init_intel("Radar", 40.0f);
    radar->enable_intel("Radar");
    sim.entity_registry().register_entity(std::move(radar));

    tick_all(sim);
    auto* structure_e = sim.entity_registry().find(structure_id);
    auto* mobile_e = sim.entity_registry().find(mobile_id);
    auto* radar_e = sim.entity_registry().find(radar_contact_id);
    auto* never_e = sim.entity_registry().find(never_seen_id);
    REQUIRE(structure_e);
    REQUIRE(mobile_e);
    REQUIRE(radar_e);
    REQUIRE(never_e);
    CHECK(sim.selectable_by(*structure_e, 0));
    CHECK(sim.selectable_by(*mobile_e, 0));
    CHECK(sim.selectable_by(*radar_e, 0));
    CHECK_FALSE(sim.selectable_by(*never_e, 0));
    const auto* radar_snap = sim.interface_snapshot_for(*radar_e, 0);
    REQUIRE(radar_snap);
    CHECK_FALSE(radar_snap->seen_in_vision());
    CHECK(radar_snap->blueprint_id.empty());
    CHECK(radar_snap->health == 0.0f);
    CHECK(sim.frozen_presentation_for(*radar_e, 0) == nullptr);
    CHECK(radar_snap->presentation() ==
          osc::sim::BlipSnapshot::Presentation::GenericContact);
    auto presentations = sim.recon_presentations(0);
    REQUIRE(presentations.size() == 1);
    CHECK(presentations[0]->entity_id == radar_contact_id);
    CHECK(sim.recon_presentation_for(never_seen_id, 0) == nullptr);

    // Out of sight a building stays as it was last seen and can still be selected, whatever has
    // happened to it. One that moves cannot.
    sim.entity_registry().find(scout_id)->set_position({200.0f, 0.0f, 200.0f});
    tick_all(sim);
    structure_e->set_health(125.0f);

    const auto* snap = sim.get_blip_snapshot(structure_id, 0);
    REQUIRE(snap);
    CHECK(snap->seen_in_vision());
    CHECK_FALSE(snap->mobile);
    CHECK(snap->health == 800.0f);
    CHECK(structure_e->health() == 125.0f);
    CHECK(sim.frozen_presentation_for(*structure_e, 0) == snap);
    CHECK(sim.selectable_by(*structure_e, 0));
    CHECK_FALSE(sim.selectable_by(*mobile_e, 0));
    CHECK(sim.selectable_by(*radar_e, 0));
    CHECK_FALSE(sim.selectable_by(*never_e, 0));
    CHECK(sim.interface_snapshot_for(*radar_e, 0) == radar_snap);
    CHECK(radar_snap->health == 0.0f);
    presentations = sim.recon_presentations(0);
    REQUIRE(presentations.size() == 2);
    CHECK(presentations[0]->entity_id == structure_id);
    CHECK(presentations[0]->presentation() ==
          osc::sim::BlipSnapshot::Presentation::FrozenStructure);
    CHECK(presentations[1]->entity_id == radar_contact_id);
    CHECK(presentations[1]->presentation() ==
          osc::sim::BlipSnapshot::Presentation::GenericContact);

    osc::ui::InputHandler input;
    input.set_player_army(0);
    input.set_selected(
        {structure_id, mobile_id, radar_contact_id, never_seen_id});
    input.prune_hidden_selection(sim);
    CHECK(input.selected() ==
          std::set<osc::u32>{structure_id, radar_contact_id});
}

TEST_CASE("FOW remembers structures until their location is re-observed",
          "[fow]") {
    osc::sim::SimState sim(nullptr, nullptr);
    sim.add_army("ARMY_1", "ARMY_1");
    sim.add_army("ARMY_2", "ARMY_2");
    sim.set_victory_condition("sandbox");
    sim.set_fog_of_war("unexplored");
    sim.set_fog_presentation_enabled(true);

    osc::map::Heightmap hm(256, 256, 0.1f,
                           std::vector<osc::u16>(257 * 257, 0));
    sim.set_terrain(
        std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false));
    sim.build_visibility_grid();

    auto scout = std::make_unique<osc::sim::Unit>();
    scout->set_army(0);
    scout->set_position({64.0f, 0.0f, 64.0f});
    scout->init_intel("Vision", 24.0f);
    scout->enable_intel("Vision");
    const osc::u32 scout_id =
        sim.entity_registry().register_entity(std::move(scout));

    auto seen_structure = std::make_unique<osc::sim::Unit>();
    seen_structure->set_army(1);
    seen_structure->add_category("VISIBLETORECON");
    seen_structure->set_blueprint_id("seen-structure");
    seen_structure->set_position({68.0f, 0.0f, 64.0f});
    seen_structure->set_health(900.0f);
    seen_structure->set_max_health(1000.0f);
    seen_structure->add_category("STRUCTURE");
    const osc::u32 seen_id = sim.entity_registry().register_entity(
        std::move(seen_structure));

    auto seen_mobile = std::make_unique<osc::sim::Unit>();
    seen_mobile->set_army(1);
    seen_mobile->add_category("VISIBLETORECON");
    seen_mobile->set_motion_type("RULEUMT_Land");
    seen_mobile->set_position({72.0f, 0.0f, 64.0f});
    const osc::u32 mobile_id = sim.entity_registry().register_entity(
        std::move(seen_mobile));

    auto never_structure = std::make_unique<osc::sim::Unit>();
    never_structure->set_army(1);
    never_structure->add_category("VISIBLETORECON");
    never_structure->set_position({180.0f, 0.0f, 180.0f});
    never_structure->add_category("STRUCTURE");
    const osc::u32 never_id = sim.entity_registry().register_entity(
        std::move(never_structure));

    tick_all(sim);
    sim.entity_registry().find(scout_id)->set_position(
        {200.0f, 0.0f, 200.0f});
    tick_all(sim);

    // What happens to it now does not show.
    auto* live = sim.entity_registry().find(seen_id);
    REQUIRE(live);
    live->set_position({120.0f, 0.0f, 120.0f});
    live->set_health(100.0f);
    tick_all(sim);

    auto remembered = sim.remembered_structures(0);
    REQUIRE(remembered.size() == 1);
    CHECK(remembered[0]->entity_id == seen_id);
    CHECK(remembered[0]->last_known_position.x == 68.0f);
    CHECK(remembered[0]->last_known_position.z == 64.0f);
    CHECK(remembered[0]->health == 900.0f);
    CHECK(remembered[0]->entity_id != mobile_id);
    CHECK(remembered[0]->entity_id != never_id);

    // Nor that it is destroyed, until somebody looks there again.
    live->mark_destroyed();
    tick_all(sim);
    remembered = sim.remembered_structures(0);
    REQUIRE(remembered.size() == 1);
    CHECK(remembered[0]->entity_id == seen_id);
    CHECK(sim.selectable_by_id(seen_id, 0));
    CHECK(remembered[0]->health == 900.0f);
    CHECK(remembered[0]->last_known_position.x == 68.0f);
    CHECK(remembered[0]->last_known_position.z == 64.0f);

    // The selection has the id and no pointer.
    osc::ui::InputHandler input;
    input.set_player_army(0);
    input.set_selected({seen_id});
    input.prune_hidden_selection(sim);
    CHECK(input.selected() == std::set<osc::u32>{seen_id});

    sim.entity_registry().find(scout_id)->set_position(
        {64.0f, 0.0f, 64.0f});
    tick_all(sim);
    CHECK(sim.remembered_structures(0).empty());
    input.prune_hidden_selection(sim);
    CHECK(input.selected().empty());
}

// The order of the end of a tick: an army looks around, then all new places are published, and only then
// the circles of sight go along (exe 0x0075154f, 0x00751615, 0x0067fb5b).
TEST_CASE("Who looks around sees where everybody was when the tick began", "[fow]") {
    osc::sim::SimState sim(nullptr, nullptr);
    sim.add_army("ARMY_1", "ARMY_1");
    sim.add_army("ARMY_2", "ARMY_2");
    sim.set_victory_condition("sandbox");
    osc::map::Heightmap hm(256, 256, 0.1f, std::vector<osc::u16>(257 * 257, 0));
    sim.set_terrain(std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false));
    sim.build_visibility_grid();
    constexpr float kSight = 24, kHere = 64, kThere = kHere + 3 * kSight;
    const auto unit = [&](int army, float x) -> osc::sim::Unit& {
        auto u = std::make_unique<osc::sim::Unit>();
        u->set_army(army);
        u->set_position({x, 0.0f, 64.0f});
        u->add_category("VISIBLETORECON");
        if (army == 0) u->init_intel("Vision", kSight);
        const auto id = sim.entity_registry().register_entity(std::move(u));
        return static_cast<osc::sim::Unit&>(*sim.entity_registry().find(id));
    };
    auto& eyes = unit(0, kHere);
    auto& foe = unit(1, kHere);
    const auto go = [](osc::sim::Unit& u, float x) { u.set_position({x, 0.0f, 64.0f}); };
    const auto warp = [&](osc::sim::Unit& u, float x) {
        go(u, x);
        u.snap_sim_position();
        u.note_warp();
    };
    // The next tick is the one in which the first army looks around.
    const auto wait = [&] {
        do sim.tick();
        while (sim.tick_count() % 2 == 0);
    };
    const auto looks = [&] {
        wait();
        sim.tick();
        return (foe.recon(0) & osc::sim::kReconLosNow) != 0;
    };
    const auto sees_at_once = [&](auto&& what_happens) {
        wait();
        what_happens();
        sim.tick();
        return (foe.recon(0) & osc::sim::kReconLosNow) != 0;
    };

    eyes.enable_intel("Vision");
    REQUIRE(looks());
    SECTION("somebody walks out of sight, and in again") {
        CHECK(sees_at_once([&] { go(foe, kThere); }));
        CHECK_FALSE(looks());
        CHECK_FALSE(sees_at_once([&] { go(foe, kHere); }));
        CHECK(looks());
    }
    SECTION("the eyes go away, and come back") {
        CHECK(sees_at_once([&] { go(eyes, kThere); }));
        CHECK_FALSE(looks());
        CHECK_FALSE(sees_at_once([&] { go(eyes, kHere); }));
        CHECK(looks());
    }
    SECTION("a warp counts at once") {
        CHECK_FALSE(sees_at_once([&] { warp(foe, kThere); }));
        CHECK(sees_at_once([&] { warp(eyes, kThere); }));
    }
    SECTION("a sensor that is switched counts at once, where its unit was") {
        CHECK_FALSE(sees_at_once([&] { eyes.disable_intel("Vision"); }));
        CHECK(sees_at_once([&] {
            go(eyes, kThere);
            eyes.enable_intel("Vision");
        }));
        CHECK_FALSE(looks());
    }
    SECTION("what is born is seen at once, and what dies sees to the end of the tick") {
        osc::sim::Unit* born = nullptr;
        CHECK(sees_at_once([&] {
            born = &unit(1, kHere + 4);
            sim.queue_destroy(eyes);
        }));
        CHECK((born->recon(0) & osc::sim::kReconLosNow) != 0);
        CHECK_FALSE(looks());
    }
}

TEST_CASE("the blip knows who has been seen, and who died while it was detected", "[fow]") {
    using Presentation = osc::sim::BlipSnapshot::Presentation;
    osc::sim::SimState sim(nullptr, nullptr);
    sim.add_army("ARMY_1", "ARMY_1");
    sim.add_army("ARMY_2", "ARMY_2");
    sim.set_victory_condition("sandbox");
    sim.set_fog_of_war("unexplored");
    sim.set_fog_presentation_enabled(true);
    osc::map::Heightmap hm(256, 256, 0.1f, std::vector<osc::u16>(257 * 257, 0));
    sim.set_terrain(std::make_unique<osc::map::Terrain>(std::move(hm), 0.0f, false));
    sim.build_visibility_grid();
    const auto unit = [&](int army, float x, const char* intel) -> osc::sim::Unit& {
        auto u = std::make_unique<osc::sim::Unit>();
        u->set_army(army);
        u->set_position({x, 0.0f, 64.0f});
        u->add_category("VISIBLETORECON");
        if (intel) u->init_intel(intel, 24.0f);
        const auto id = sim.entity_registry().register_entity(std::move(u));
        return static_cast<osc::sim::Unit&>(*sim.entity_registry().find(id));
    };
    auto& eyes = unit(0, 64, "Vision");
    auto& ears = unit(0, 60, "Radar");
    auto& omni = unit(0, 60, "Omni");
    auto& tank = unit(1, 66, nullptr);
    tank.set_motion_type("RULEUMT_Land");
    auto& hall = unit(1, 70, nullptr);
    const auto look = [&](bool see, bool hear) {
        see ? eyes.enable_intel("Vision") : eyes.disable_intel("Vision");
        hear ? ears.enable_intel("Radar") : ears.disable_intel("Radar");
        tick_all(sim);
    };
    const auto shown = [&](const osc::sim::Unit& u) {
        const auto* blip = sim.get_blip_snapshot(u.entity_id(), 0);
        REQUIRE(blip);
        return blip->presentation();
    };

    look(true, true);
    CHECK(shown(tank) == Presentation::None); // in sight
    CHECK(shown(hall) == Presentation::None);
    look(false, true);
    CHECK(shown(tank) == Presentation::KnownContact);
    CHECK(shown(hall) == Presentation::FrozenStructure);
    CHECK(sim.frozen_presentation_for(hall, 0));
    CHECK_FALSE(sim.frozen_presentation_for(tank, 0));
    look(false, false);
    CHECK_FALSE(sim.get_blip_snapshot(tank.entity_id(), 0));
    CHECK(shown(hall) == Presentation::FrozenStructure);
    look(false, true); // a new blip
    CHECK(shown(tank) == Presentation::GenericContact);
    look(false, false);
    omni.enable_intel("Omni");
    tick_all(sim);
    CHECK(shown(tank) == Presentation::GenericContact);

    // Killed: known at once where something detects it, and not where nothing does.
    const bool detected = GENERATE(true, false);
    if (!detected) omni.disable_intel("Omni");
    tick_all(sim);
    hall.mark_killed();
    tick_all(sim);
    const auto* blip = sim.get_blip_snapshot(hall.entity_id(), 0);
    REQUIRE(blip);
    CHECK(blip->dead == detected);
    CHECK(sim.selectable_by(hall, 0) == !detected);
    CHECK(sim.selectable_by_id(hall.entity_id(), 0) == !detected);
}

TEST_CASE("What the fog hides from the picture", "[fow]") {
    // -- What is drawn --
    VisibilityGrid seen(64, 64);
    const auto drawn = [&](const VisibilityGrid* grid, osc::u32 army, bool own, bool prop, bool intel) {
        const auto sight = osc::test::sight_in(grid, static_cast<osc::i32>(army));
        return osc::renderer::fow_should_draw(sight.get(), 48, 48, own, prop, intel);
    };
    CHECK(drawn(nullptr, 0, false, false, false)); // no grid: no fog
    CHECK_FALSE(drawn(&seen, 0, false, false, false));
    CHECK(drawn(&seen, 0, true, false, false));  // the army's own
    CHECK(drawn(&seen, 0, false, false, true));  // or one it knows of
    // A tree stands where the army has once looked, for that army.
    CHECK_FALSE(drawn(&seen, 0, false, true, false));
    seen.paint_circle(0, 48, 48, 24, VisFlag::Vision);
    CHECK(drawn(&seen, 0, false, true, false));
    CHECK_FALSE(drawn(&seen, 1, false, true, false));
}
