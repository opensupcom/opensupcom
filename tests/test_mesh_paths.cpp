/// Where the file of a mesh is: by the blueprint's Source and not by its name, because
/// Blueprints.lua makes the meshes of wrecks and others by copying one under a new name.
#include <catch2/catch_test_macros.hpp>

#include "blueprints/mesh_paths.hpp"

using osc::blueprints::derive_mesh_base_path;

TEST_CASE("Source wins over BlueprintId for deepcopy meshes",
          "[blueprints][mesh_paths]") {
    // A wreck: only the name has changed.
    const std::string wreck_id = "/units/uab0101/uab0101_mesh_wreck";
    const std::string source = "/units/uab0101/uab0101_unit.bp";

    CHECK(derive_mesh_base_path(wreck_id, source) == "/units/uab0101/uab0101");

    // Without a Source nothing is guessed.
    CHECK(derive_mesh_base_path(wreck_id, "").empty());

    // FAF's for cloaked units.
    CHECK(derive_mesh_base_path("/units/uab0101/uab0101_mesh_cloak", source)
          == "/units/uab0101/uab0101");
}

TEST_CASE("the no-Source fallback still resolves plain and build meshes",
          "[blueprints][mesh_paths]") {
    // Some names have no blueprint at all, and there the name counts.
    CHECK(derive_mesh_base_path("/units/uel0001/uel0001_mesh", "")
          == "/units/uel0001/uel0001");

    // "_mesh" and "_build" go, in either order.
    CHECK(derive_mesh_base_path("/units/uel0001/uel0001_mesh_build", "")
          == "/units/uel0001/uel0001");
    CHECK(derive_mesh_base_path("/units/uel0001/uel0001_build_mesh", "")
          == "/units/uel0001/uel0001");

    // Without either it is empty.
    CHECK(derive_mesh_base_path("/units/uel0001/uel0001", "").empty());
}

TEST_CASE("a Source with no underscore is returned unchanged",
          "[blueprints][mesh_paths]") {
    // A Source that is no file is taken whole, as in retail.
    CHECK(derive_mesh_base_path("/x/y_mesh", "/effects/entities/plain")
          == "/effects/entities/plain");
}
