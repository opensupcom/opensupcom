#pragma once

#include "sim/bone_data.hpp"

#include <optional>
#include <string_view>
#include <vector>

namespace osc::sim {

/// The bones of a model (.scm, version 5). Nothing if it cannot be read, with one line in the
/// log. `name` is the path of the file.
std::optional<BoneData> parse_scm_bones(const std::vector<char>& file_data,
                                        std::string_view name = "(memory)");

struct SCMMesh {
    struct Vertex {
        f32 px, py, pz;       // position
        f32 nx, ny, nz;       // normal
        f32 u, v;              // TEXCOORD0.xy: albedo/specular coordinates
        f32 u2, v2;            // TEXCOORD0.zw: normal/secondary coordinates
        u8  bone_indices[4];   // blend-weight skinning: up to 4 bone indices
        f32 bone_weights[4];   // blend weights (equal 0.25 each for SCM)
        f32 tx, ty, tz;        // tangent (for normal mapping TBN matrix)
        f32 bx, by, bz;        // authored binormal; handedness cannot be reconstructed
    };
    std::vector<Vertex> vertices;
    std::vector<u32> indices;  // converted from u16 to u32
};

/// The mesh of a model. Nothing if it cannot be read, with one line in the log.
std::optional<SCMMesh> parse_scm_mesh(const std::vector<char>& file_data,
                                      std::string_view name = "(memory)");

} // namespace osc::sim
