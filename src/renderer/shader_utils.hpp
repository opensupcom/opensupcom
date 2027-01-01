#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <string>

namespace osc::renderer {

/// GLSL to SPIR-V, as a module. VK_NULL_HANDLE if it did not work.
VkShaderModule compile_glsl(VkDevice device, const char* source,
                            const char* name, bool is_vertex);

/// The same without a device, only to see whether it compiles; `error` says why not. The
/// programs are compiled when the engine starts, so a test has to find their mistakes.
bool validate_glsl(const char* source, const char* name, bool is_vertex,
                   std::string& error);

/// The programs.
namespace shaders {
extern const char* terrain_vert;
extern const char* terrain_frag;
extern const char* terrain_normal_vert;      // screen-space terrain-normal producer
extern const char* terrain_normal_frag;      // tangent normal RG + heightfield basis BA
extern const char* terrain_normal_decal_vert; // projected TDecalsNormals geometry
extern const char* terrain_normal_decal_frag; // A/G normal + R/mask blend into RG
extern const char* terrain_normal_basis_frag; // frame.fx TCreateBasis transform
extern const char* unit_vert;
extern const char* unit_frag;
extern const char* water_vert;
extern const char* water_frag;
extern const char* plain_water_frag;
extern const char* water_mask_frag;
extern const char* shoreline_mask_frag;
extern const char* mesh_vert;
extern const char* mesh_frag;
extern const char* decal_vert;
extern const char* decal_frag;
extern const char* decal_water_albedo_frag;
extern const char* decal_glow_frag;
extern const char* decal_glow_mask_frag;
extern const char* shadow_vert;       // terrain shadow (lightVP * position)
extern const char* shadow_mesh_vert;  // mesh shadow (blend-weight skinning + lightVP)
extern const char* shadow_mesh_frag;  // mesh alpha-cutout depth fragment
extern const char* shadow_unit_vert;  // cube shadow (instanced + lightVP)
extern const char* shadow_frag;       // terrain mask=1, depth written by rasterizer
extern const char* shadow_occluder_frag; // solid occluder mask=0
extern const char* shadow_blur_vert;  // fullscreen triangle
extern const char* shadow_blur_frag;  // retail horizontal/vertical mask filters
extern const char* ui_vert;           // 2D UI quad (pixel coords → NDC)
extern const char* ui_frag;           // 2D UI quad (texture * color)
extern const char* strategic_icon_frag; // retail primbatcher.fx StrategicIconPS
extern const char* resource_icon_vert;  // retail primbatcher.fx ResourceVS
extern const char* resource_icon_frag;  // TResourceIcon RGB pass
extern const char* resource_icon_glow_frag; // TResourceIcon alpha pulse pass
extern const char* command_glow_frag; // primbatcher.fx TCommandGlow, alpha only
extern const char* line_vert;         // screen-space line (extruded segment)
extern const char* line_frag;         // screen-space line (flat color)
extern const char* particle_vert;     // 3D billboard particle (instanced)
extern const char* particle_frag;     // textured particle with alpha/additive
extern const char* particle_bend_vert; // particle.fx *_REFRACT: bends the scene behind it
extern const char* particle_bend_frag;
extern const char* particle_trail_vert; // retail TPolyTrail connected ribbon
extern const char* beam_vert;
extern const char* beam_frag;
extern const char* particle_trail_frag; // RepeatTexture * RampTexture
extern const char* range_tube_vert;         // range.fx Cast: a ring, or one of its lines
extern const char* range_piece_vert;        // the same for a piece of one
extern const char* range_screen_vert;       // frame.fx Range*: the whole screen
extern const char* range_color_frag;        // frame.fx RangePS
extern const char* boundary_box_vert;       // vision.fx CastBoundary*: a box through the ground
extern const char* boundary_frag;           // frame.fx Boundary: black
extern const char* sky_dome_vert;           // sky.fx: the dome, the planets, the clouds
extern const char* sky_air_frag;
extern const char* sky_planet_vert;
extern const char* sky_planet_frag;
extern const char* sky_planet_glow_frag;
extern const char* sky_cloud_vert;
extern const char* sky_cloud_frag;
extern const char* square_vert;             // primbatcher.fx PrimBatcherVS, without a texture
extern const char* square_frag;             // primbatcher.fx PrimBatcherPS over white
extern const char* vision_volume_vert;      // vision.fx instanced vertical volume
extern const char* vision_null_frag;        // CastVision writes stencil only
extern const char* cartographic_map_vert;   // cartographic.fx Terrain_Stage0
extern const char* cartographic_map_frag;   // (the colours of the heights)
extern const char* cartographic_edge_frag;  // cartographic.fx Terrain_Stage1
extern const char* cartographic_line_vert;  // primbatcher.fx TYellow, TRed
extern const char* cartographic_line_frag;
extern const char* vision_overlay_vert;     // frame.fx fullscreen Vision quad
extern const char* vision_overlay_frag;     // black, alpha 0.33
extern const char* selection_vert;        // primbatcher.fx, world space
extern const char* selection_frag;        // TAlphaBlendLinearSample
extern const char* bloom_bright_vert;     // fullscreen triangle (no VBO)
extern const char* bloom_bright_frag;     // brightness extraction
extern const char* bloom_blur_frag;       // separable Gaussian blur
extern const char* bloom_composite_frag;  // additive composite
} // namespace shaders

} // namespace osc::renderer
