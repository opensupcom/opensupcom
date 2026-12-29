#pragma once

#include "core/types.hpp"
#include "sim/entity.hpp" // Vector3, Quaternion

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace osc::sim {

struct SCABoneFrame {
    Vector3 position;     // bone-local position
    Quaternion rotation;  // bone-local rotation (x,y,z,w)
};

struct SCAFrame {
    f32 time = 0.0f;                    // timestamp in seconds
    std::vector<SCABoneFrame> bones;    // num_bones entries
};

/// An animation (.sca, version 5).
struct SCAData {
    u32 num_frames = 0;
    u32 num_bones = 0;
    f32 duration = 0.0f;                       // total duration in seconds
    std::vector<std::string> bone_names;       // from NAME section
    std::vector<i32> parent_indices;           // from LINK section
    std::vector<SCAFrame> frames;              // num_frames entries
};

/// Nothing if it cannot be read, with one line in the log. `name` is the path of the file.
std::optional<SCAData> parse_sca(const std::vector<char>& file_data,
                                 std::string_view name = "(memory)");

} // namespace osc::sim
