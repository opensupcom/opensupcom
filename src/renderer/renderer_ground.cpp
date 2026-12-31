// The Renderer's part in the ground: what each frame draws of it, for the camera and for the
// light, and where on it the marks lie.
#include "renderer/renderer.hpp"

#include "map/terrain.hpp"
#include "renderer/presentation_switches.hpp"

namespace osc::renderer {

void Renderer::choose_ground(const map::Terrain& terrain, const Frustum& camera,
                             const Frustum* light,
                             const PresentationSwitches& switches, u32 fi) {
    if (!terrain_mesh_.ready()) return;
    GroundDetail::Look look;
    look.width = camera_.lod_plane();
    if (terrain.has_water()) look.water = terrain.water_elevation();
    look.error = switches.ground_error * ground_error_scale_;
    look.shore_error = switches.ground_shore_error;
    const f32 x = camera_.target_x(), z = camera_.target_z();
    look.least_width =
        lod_metric(look.width, x, terrain.get_terrain_height(x, z), z);
    terrain_mesh_.choose(look, camera, light);

    const auto lay = [&](auto&& decals) {
        for (auto& d : decals) {
            d.pieces = {};
            if (map::static_decal_lod(d.cut_off_lod, d.near_cut_off_lod,
                                      lod_metric(look.width, d.position_x,
                                                 d.position_y, d.position_z))
                    .visible)
                d.pieces = terrain_mesh_.under(d.place.bounds);
        }
    };
    if (decals_enabled_) {
        lay(stored_decals_);
        lay(stored_normal_decals_);
        lay(all_of(runtime_marks_, &MarkPiece::decals));
        lay(all_of(runtime_marks_, &MarkPiece::normals));
    }
    terrain_mesh_.write(fi);
}

} // namespace osc::renderer
