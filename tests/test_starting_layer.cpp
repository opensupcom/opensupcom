// The layer a unit without a motion type is created on, and has when the ground under it changes.
#include <catch2/catch_test_macros.hpp>

#include "map/terrain.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/starting_layer.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"

#include <memory>

using namespace osc;
using map::Heightmap;
using map::Terrain;
using sim::LayerFootprint;
using sim::starting_layer;

namespace {

// Deep water for x < 16, dry ground beyond, a step of half an ogrid at z = 24.
Terrain shore(bool water = true) {
    constexpr u32 kSize = 32;
    std::vector<u16> raw;
    for (u32 z = 0; z <= kSize; ++z)
        for (u32 x = 0; x <= kSize; ++x)
            raw.push_back(static_cast<u16>(
                ((x < 16 ? 2.0f : 14.0f) + (z > 24 ? 0.5f : 0.0f)) * 128.0f));
    return Terrain(Heightmap(kSize, kSize, 1.0f / 128.0f, std::move(raw)), 10.0f,
                   water);
}

LayerFootprint built_on(const char* layers) {
    LayerFootprint fp;
    fp.size_x = fp.size_z = 2;
    fp.occupancy_caps = sim::parse_layer_caps(layers);
    return fp;
}

} // namespace

TEST_CASE("a structure starts on the layer its site has", "[layer]") {
    const Terrain t = shore();
    const f32 sea = 8, land = 24, z = 8;
    CHECK(starting_layer(built_on("Water"), 0, sea, z, t) == "Water");
    CHECK(starting_layer(built_on("Land|Water"), 0, sea, z, t) == "Water");
    CHECK(starting_layer(built_on("Land|Water"), 0, land, z, t) == "Land");
    CHECK(starting_layer(built_on("Land|Seabed"), 0, sea, z, t) == "Seabed");
    CHECK(starting_layer(built_on("Land|Seabed"), 0, land, z, t) == "Land");
    CHECK(starting_layer(built_on("Sub"), 0, sea, z, t) == "Sub");
    CHECK(starting_layer(built_on("Land"), 0, land, z, t) == "Land");
    // No water, no wet layer, whatever the height says.
    const Terrain dry = shore(false);
    CHECK(starting_layer(built_on("Land|Water"), 0, sea, z, dry) == "Land");
}

TEST_CASE("what drives starts on the layer of the ground under it", "[layer]") {
    const Terrain t = shore();
    const auto moves = [](const char* motion) {
        LayerFootprint fp;
        fp.occupancy_caps = sim::motion_type_layers(motion);
        return fp;
    };
    // A tank cannot stand at sea; the rule has the Seabed for all that neither floats nor dives.
    for (const char* walks : {"RULEUMT_Land", "RULEUMT_Biped", "RULEUMT_Amphibious"}) {
        CHECK(starting_layer(moves(walks), 0, 8, 8, t) == "Seabed");
        CHECK(starting_layer(moves(walks), 0, 24, 8, t) == "Land");
    }
    for (const char* floats : {"RULEUMT_Hover", "RULEUMT_AmphibiousFloating"}) {
        CHECK(starting_layer(moves(floats), 0, 8, 8, t) == "Water");
        CHECK(starting_layer(moves(floats), 0, 24, 8, t) == "Land");
    }
}

TEST_CASE("the builder's layer is taken where the footprint allows it",
          "[layer]") {
    const Terrain t = shore();
    const u8 on_land = sim::layer_to_bit("Land");
    const u8 on_seabed = sim::layer_to_bit("Seabed");
    // An extractor may stand on the sea floor from either side.
    CHECK(starting_layer(built_on("Land|Seabed"), on_seabed, 8, 8, t) == "Seabed");
    CHECK(starting_layer(built_on("Land|Seabed"), on_land, 8, 8, t) == "Land");
    // A launcher may not, so the request falls away.
    CHECK(starting_layer(built_on("Water"), on_land, 8, 8, t) == "Water");
    CHECK(starting_layer(built_on("Land|Water"), on_seabed, 24, 8, t) == "Land");
}

TEST_CASE("depth, slope and the map's edge limit the layers", "[layer]") {
    const Terrain t = shore();
    LayerFootprint fp = built_on("Land|Sub|Water");
    CHECK(sim::occupiable_layers(fp, 8, 8, t) == sim::parse_layer_caps("Sub|Water"));
    fp.min_water_depth = 9; // the water is 8 deep
    CHECK(sim::occupiable_layers(fp, 8, 8, t) == 0);
    fp = built_on("Land");
    CHECK(sim::occupiable_layers(fp, 24, 24, t) == fp.occupancy_caps);
    fp.max_slope = 0.25f;
    CHECK(sim::occupiable_layers(fp, 24, 24, t) == 0);
    CHECK(sim::occupiable_layers(fp, 24, 8, t) == fp.occupancy_caps);
    CHECK(sim::occupiable_layers(fp, 0, 8, t) == 0);
}

TEST_CASE("an air cap is Air, but an experimental one starts on the ground",
          "[layer]") {
    const Terrain t = shore();
    LayerFootprint fp = built_on("Air");
    CHECK(starting_layer(fp, 0, 8, 8, t) == "Air");
    fp.experimental = true;
    CHECK(starting_layer(fp, 0, 8, 8, t) == "Land");
    fp = built_on("Sub|Water");
    fp.experimental = true;
    CHECK(starting_layer(fp, 0, 8, 8, t) == "Water");
}

TEST_CASE("levelling the ground puts a building on it at once", "[layer]") {
    sim::SimState sim{nullptr, nullptr};
    sim.set_terrain(std::make_unique<Terrain>(shore()));
    const auto building = [&](const char* layer, const char* built_on, f32 x, f32 z, f32 y) -> sim::Unit& {
        auto made = std::make_unique<sim::Unit>();
        made->set_motion_type("RULEUMT_None");
        made->set_layer(layer);
        made->set_ground_needs(sim::parse_layer_caps(built_on), 0, 0, 0);
        made->set_position({x, y, z});
        made->snap_sim_position();
        const u32 id = sim.entity_registry().register_entity(std::move(made));
        return static_cast<sim::Unit&>(*sim.entity_registry().find(id));
    };
    auto& on_land = building("Land", "Land|Water", 24, 8, 14);
    auto& below = building("Seabed", "Land|Seabed", 8, 8, 2);
    auto& afloat = building("Water", "Water", 8, 16, 10);
    auto& carried = building("Land", "Land", 24, 18, 20);
    carried.set_parent(on_land.entity_id(), 0);
    const auto turn = sim::euler_to_quat(0, 0.1f, 0);
    REQUIRE(on_land.set_orientation(turn));

    // One corner of the map's grid, as FAF's scripts do it.
    sim.flatten_map_rect(24, 8, 0, 0, 15);
    CHECK(on_land.position().y == sim.terrain()->get_terrain_height(24, 8));
    CHECK(on_land.position().y == 15);
    CHECK(on_land.published_movement().y == 0); // it is no movement
    CHECK(on_land.orientation() == turn);

    sim.flatten_map_rect(0, 0, 16, 20, 3);
    CHECK(below.position().y == 3);
    CHECK(afloat.position().y == 10);
    sim.flatten_map_rect(18, 2, 12, 26, 4); // under the water
    CHECK(on_land.layer() == "Water");
    CHECK(on_land.position().y == 10);
    CHECK(carried.position().y == 20);
}
