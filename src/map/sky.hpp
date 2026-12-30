#pragma once

#include "core/types.hpp"

#include <array>
#include <string>
#include <vector>

namespace osc::map {

/// The sky of a map, as its file has it from version 58 on (Moho 0x103dfec0): a flat cap over
/// the ground, seen from inside, with planets before it and clouds over all. The values here are
/// those of a map without one (0x103df120, 0x10464311).
struct Sky {
    std::array<f32, 3> center{}; ///< of its rim, but for the height
    f32 base = 0;                ///< the height of the rim
    f32 radius = 512;            ///< of the rim
    f32 angle = 1.2566370f;      ///< how far up the ball the cap begins; the whole is half a pi
    i32 columns = 16, rows = 6;
    f32 height = 44; ///< above the rim, where nothing of the horizon's colour is left
    std::array<f32, 3> horizon{0.5608f, 0.6706f, 0.8857f}, zenith{0.1804f, 0.4039f, 0.7245f};

    f32 planet_glow = 0.1f;
    std::string planet_picture, planet_glow_picture;
    /// A square that faces the viewer, as it stands in the file.
    struct Planet {
        std::array<f32, 3> position;
        f32 turn;
        std::array<f32, 2> size;  ///< from the middle to the sides
        std::array<f32, 2> part_at, part; ///< of the picture, from its lower left
    };
    std::vector<Planet> planets;

    f32 cloud_strength = 1.8f;
    std::array<f32, 3> cloud_color{1, 1, 1};
    std::string cloud_picture = "/textures/environment/cirrus000.dds";
    /// The clouds are the product of four layers, each a channel of the picture. In ogrids and
    /// ticks.
    struct CloudLayer {
        std::array<f32, 2> frequency;
        f32 speed;
        std::array<f32, 2> direction;
    };
    std::array<CloudLayer, 4> clouds{{{{0.00082f, 0.00807f}, 1.38f, {1, 0}},
                                      {{0.00092f, 0.00573f}, 5.23f, {0.9077f, 0.4195f}},
                                      {{0.00201f, 0.00219f}, 0.45f, {1, 0}},
                                      {{0.00546f, 0.00337f}, 0, {1, 0}}}};
};
static_assert(sizeof(Sky::Planet) == 40 && sizeof(Sky::CloudLayer) == 20, "as in the file");

} // namespace osc::map
