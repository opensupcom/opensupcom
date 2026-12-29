#pragma once
/// Where the files of a mesh are. By the blueprint's Source and not its name, as in retail
/// (Moho 0x10106dd0): Blueprints.lua makes the meshes of wrecks and of units being built by
/// copying another one under a new name, and only the Source still says where the files are.
/// For the simulation and the renderer.
#include <string>

namespace osc::blueprints {

/// `mesh_bp_id` is only used when `source` is empty. Returns the path without an extension,
/// such as "/units/uab0101/uab0101", or "".
std::string derive_mesh_base_path(const std::string& mesh_bp_id,
                                  const std::string& source);

} // namespace osc::blueprints
