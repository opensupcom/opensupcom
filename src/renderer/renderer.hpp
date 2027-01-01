#pragma once

#include "map/decal_geometry.hpp"
#include "map/terrain_quadtree.hpp"
#include "picture/picture_source.hpp"
#include "renderer/camera.hpp"
#include "renderer/cartographic_renderer.hpp"
#include "renderer/mesh_cache.hpp"
#include "renderer/multisample.hpp"
#include "renderer/terrain_mesh.hpp"
#include "renderer/terrain_technique.hpp"
#include "renderer/texture_cache.hpp"
#include "renderer/font_cache.hpp"
#include "renderer/ui_renderer.hpp"
#include "renderer/overlay_renderer.hpp"
#include "renderer/command_renderer.hpp"
#include "renderer/strategic_icon_renderer.hpp"
#include "renderer/profile_overlay.hpp"
#include "renderer/performance_overlay.hpp"
#include "renderer/gpu_timer.hpp"
#include "ui/ui_dispatch.hpp"
#include "renderer/unit_renderer.hpp"
#include "renderer/water_renderer.hpp"
#include "renderer/vision_renderer.hpp"
#include "renderer/range_overlays.hpp"
#include "renderer/range_renderer.hpp"
#include "renderer/particle_system.hpp"
#include "renderer/particle_renderer.hpp"
#include "renderer/beam_renderer.hpp"
#include "renderer/boundary_renderer.hpp"
#include "renderer/sky_renderer.hpp"
#include "renderer/build_squares.hpp"
#include "renderer/bloom.hpp"
#include "renderer/emitter_blueprint.hpp"
#include "renderer/render_transform.hpp"
#include "renderer/selection_renderer.hpp"
#include "renderer/square_renderer.hpp"
#include "renderer/ui_viewport.hpp"
#include "renderer/vk_types.hpp"
#include "core/types.hpp"

#include <array>
#include <chrono>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <tuple>
#include <unordered_map>
#include <set>
#include <span>
#include <unordered_set>
#include <vector>

struct GLFWwindow;
struct lua_State;

namespace osc::vfs {
class VirtualFileSystem;
}

namespace osc::map {
class Terrain;
}

namespace osc::renderer {

/// The colour that the building at the mouse gets.
struct GhostTint {
    f32 r, g, b, a;
};

/// Green where it may stand, and red where not.
GhostTint build_ghost_tint(bool valid);

/// No window system at all, for the whole program: init() then returns false before glfwInit(),
/// which on macOS alone makes the program an app of the desktop. Global, because tests make
/// renderers of their own. Set once, in main().
void set_headless(bool headless);

/// A real window that is never shown, for pictures: nothing appears and nothing takes the
/// focus. Not the same as is_headless(), with which nothing can be drawn.
void set_hidden_window(bool hidden);
bool hidden_window();

/// So that a test can tell "without a window on purpose" from "Vulkan does not work".
bool is_headless();

class Renderer {
public:
    struct ShadowFitStats {
        f32 zoom = 0.0f;
        std::array<f32, 3> world_lo{};
        std::array<f32, 3> world_hi{};
        std::array<f32, 3> light_lo{};
        std::array<f32, 3> light_hi{};
        u32 accepted_cells = 0;
    };

    /// D3DFMT_A8R8G8B8 in retail, and as large as the picture.
    static constexpr VkFormat TERRAIN_NORMAL_FORMAT =
        VK_FORMAT_R8G8B8A8_UNORM;
    static constexpr VkExtent2D terrain_normal_extent(u32 width, u32 height) {
        return {width, height};
    }

    /// False without Vulkan; the match then goes on without a picture.
    bool init(u32 width, u32 height, const std::string& title);

    /// Everything a match needs once: ground, buffers, meshes. Meshes, icons and life bars are
    /// found in the interface's blueprints, `store` with `ui_L`: a registry reference is a
    /// number in one Lua state only, and a screen leaves the simulation's state alone.
    /// All that is drawn of the match afterwards comes from `pictures`, until clear_scene().
    void build_scene(std::unique_ptr<picture::PictureSource> pictures, vfs::VirtualFileSystem* vfs,
                     lua_State* ui_L, blueprints::BlueprintStore* store);

    void clear_scene();

    /// After each tick, also when several come in one frame: what is drawn from now on, and where
    /// everything has come from.
    void take_picture();
    /// Something else than a tick or a player has changed the match, such as a test.
    void look_again() { if (pictures_) pictures_->look_again(); }
    /// Those of the match of build_scene(), or null.
    picture::PictureSource* pictures() { return pictures_.get(); }
    /// The ground as it is drawn, or null.
    const map::Terrain* terrain() const { return ground_.get(); }
    const RenderTransformInterpolator& render_transforms() const {
        return render_transforms_;
    }

    /// Stage the meshes that scripts of the UI put in the world (rally points).
    void draw_ui_world_meshes(ui::UIControlRegistry& registry, lua_State* ui_L, f32 tick);

    /// Until there is an image to draw the next frame into: with vertical sync that is where a frame
    /// spends its time. render() does it by itself. False if this frame cannot be drawn.
    bool wait_for_image();

    /// One frame of the match of build_scene(). There is no way from here into the simulation. Without
    /// `scripts` none of the interface's runs, and clicks and keys wait for the next frame: they may
    /// ask the match, and somebody is calculating it. With them `let_go` is called as soon as nothing
    /// more of the frame asks the match, so that it can go on while the rest is drawn; not without a
    /// world to draw (ren_Oblivion).
    void render(lua_State* ui_L,
                ui::UIControlRegistry* ui_registry = nullptr,
                const std::set<u32>* selected_ids = nullptr,
                f32 sim_blend_fraction = 0.0f, bool scripts = true, const std::function<void()>& let_go = {});

    /// Only the interface, as in the menu.
    void render_ui_only(lua_State* L, ui::UIControlRegistry* ui_registry);

    /// A black picture with `message` in the middle while the game loads, so that there is a
    /// window. It needs neither files nor a match, and before init_ui_caches() it has no
    /// letters. Handles the window's events, too.
    void present_loading_frame(const char* message);

    /// A picture of the setup screen, which draws itself (bootstrap/shell_raster.hpp) because
    /// there may be no game and no font. Always into the same texture. False if it did not
    /// work: then nothing was shown.
    bool present_shell_frame(const unsigned char* rgba, int width, int height);

    /// The logo of the loading screen, from the disk, because the game's archives are not open
    /// yet. Only the first call reads it. Without it there is only text.
    void load_splash(const std::string& path);

    /// Textures and fonts without a match, for the menu.
    void init_ui_caches(vfs::VirtualFileSystem* vfs);

    /// The picture that was shown last, as RGBA8 with the top row first. False if there is
    /// none, and `out` stays. What a player would have seen, with the interface on it. It waits
    /// for the graphics card, so it is for tests and not for every frame.
    bool capture_frame(std::vector<u8>& out, u32& width, u32& height);

    /// What is allocated on the GPU through us.
    struct GpuMemory {
        u32 allocations = 0;
        u64 bytes = 0;
    };
    GpuMemory gpu_memory() const;

    /// Pictures of maps are put there.
    TextureCache& texture_cache() { return texture_cache_; }
    FontCache& font_cache() { return font_cache_; }

    bool should_close() const;
    /// As a click on the window's own button does.
    void ask_to_close();
    /// The graphics chip was reset while we used it, by us or by another program. Nothing more
    /// can be drawn: whoever runs the frames has to end.
    bool device_lost() const { return device_lost_; }

    /// Null without a window. For the setup screen, which has no interface in Lua and reads its
    /// own input.
    GLFWwindow* window() const { return window_; }

    /// What the system has for the window: clicks and keys for the interface's next frame, and options
    /// that change what is drawn into.
    void poll_events(f64 dt);
    /// After whatever a script of a beat has told it. `match_dt` is what has passed in the match, for a
    /// camera that goes by that.
    void move_camera(f64 dt, f64 match_dt = 0);

    void shutdown();

    /// From GLFW.
    void on_scroll(f64 y_offset);

    bool is_key_pressed(int glfw_key) const;

    void set_window_title(const char* title);

    Camera& camera() { return camera_; }
    const Camera& camera() const { return camera_; }
    void set_player_army(i32 army) { player_army_ = army; }
    i32 player_army() const { return player_army_; }
    /// Up to where the match is drawn. Behind it lies the beat before.
    u32 drawn_tick() const { return picture_ ? picture_->tick : 0; }
    void set_fog_enabled(bool enabled) { fog_enabled_ = enabled; }
    bool fog_enabled() const { return fog_enabled_; }
    const FowSubmissionCensus& fow_submission_census() const {
        return unit_renderer_.fow_submission_census();
    }
    u32 vision_circle_count() const { return vision_renderer_.circle_count(); }
    u32 vision_source_count() const { return vision_renderer_.source_count(); }
    f32 vision_min_radius() const { return vision_renderer_.min_radius(); }
    f32 vision_max_radius() const { return vision_renderer_.max_radius(); }
    void set_decals_enabled(bool enabled) { decals_enabled_ = enabled; }
    bool decals_enabled() const { return decals_enabled_; }
    void set_water_enabled(bool enabled) { water_enabled_ = enabled; }
    bool water_enabled() const { return water_enabled_; }

    /// Whether the last building at the mouse could stand there, for tests.
    bool last_ghost_valid() const { return last_ghost_valid_; }
    const GhostTint& last_ghost_tint() const { return last_ghost_tint_; }
    /// Where the last frame drew the building at the mouse, if it did.
    const std::optional<Vector3>& last_ghost_at() const { return last_ghost_at_; }
    u32 stored_decal_count() const { return static_cast<u32>(stored_decals_.size()); }
    u32 submitted_decal_count(u32 type) const {
        return type < submitted_decal_counts_.size()
            ? submitted_decal_counts_[type] : 0;
    }

    /// The marks that a match makes, counted apart from the map's own, or nobody would see that
    /// they are missing. Two sums hold:
    ///   records  = unseen + normal_only + undrawable + drawable
    ///   drawable = no_geometry + texture_missing + stored
    /// `post_scene` are those that were made after the map was loaded.
    struct RuntimeDecalCensus {
        u32 records = 0;         ///< live sim DECAL+SPLAT effects this frame
        u32 unseen = 0;          ///< the player has not found it (DecalSight)
        u32 normal_only = 0;     ///< types 2/7 — the normal-perturbation pass
        u32 normal_stored = 0;   ///< of those, held with geometry and a texture
        u32 normal_submitted = 0; ///< of those, drawn into the normal target
        u32 undrawable = 0;      ///< type 0 / unknown shader-type name
        u32 drawable = 0;        ///< types 1/4/6/8 — this pass draws these
        u32 no_geometry = 0;     ///< drawable but off-map or zero-sized
        u32 texture_missing = 0; ///< drawable but the albedo did not resolve
        u32 stored = 0;          ///< held with geometry and a texture
        u32 post_scene = 0;      ///< of `stored`, created after build_scene
        u32 submitted = 0;       ///< survived LOD, reached vkCmdDrawIndexed
        u32 post_scene_submitted = 0; ///< of `submitted`, post-build_scene
        u32 rebuilds = 0;        ///< how often the list was made
        u32 rebuild_us = 0;      ///< wall time of the last rebuild

        /// The counts of some more marks, but for the rebuilds.
        void add(const RuntimeDecalCensus& other) {
            records += other.records;
            unseen += other.unseen;
            normal_only += other.normal_only;
            normal_stored += other.normal_stored;
            undrawable += other.undrawable;
            drawable += other.drawable;
            no_geometry += other.no_geometry;
            texture_missing += other.texture_missing;
            stored += other.stored;
            post_scene += other.post_scene;
        }
    };
    const RuntimeDecalCensus& runtime_decal_census() const {
        return runtime_decal_census_;
    }

    /// How often the match has changed the heights, in how many of these the mesh has changed,
    /// and how many of its points. A place can be level already.
    u32 terrain_revision_events() const { return terrain_revision_events_; }
    u32 terrain_refresh_count() const { return terrain_refresh_count_; }
    u32 terrain_refresh_vertices() const { return terrain_refresh_vertices_; }
    const TerrainMesh& ground() const { return terrain_mesh_; }

    u32 width() const { return window_width_; }
    u32 height() const { return window_height_; }
    /// Units in the reflection of the last frame. 0 without one near the water.
    u32 reflection_draw_count() const { return reflection_draws_; }
    /// Corners of the shore in the last frame, for tests.
    u32 shoreline_draw_vertex_count() const {
        return shoreline_draw_vertices_;
    }
    const ShadowFitStats& shadow_fit_stats() const {
        return shadow_fit_stats_;
    }
    u32 particle_emitter_count() const {
        return particle_system_.emitter_count();
    }
    const DrawStats& unit_draw_stats() const { return unit_renderer_.draw_stats(); }
    /// How many units had an icon in the main view, beside their mesh or without it.
    size_t strategic_icon_count() const { return strategic_icon_renderer_.icon_rects().size(); }
    u32 particle_active_emitter_count() const {
        return particle_system_.active_emitter_count();
    }
    u32 particle_count() const { return particle_system_.particle_count(); }
    void log_effect_capture_stats() const;
    const BeamStats& beam_stats() const { return beam_renderer_.stats(); }
    u32 light_particle_count() const {
        return particle_system_.light_particle_count();
    }
    const ParticleTextureStats& particle_texture_stats() const {
        return particle_renderer_.texture_stats();
    }
    /// For tests: which meshes were not found.
    const MeshCache& mesh_cache() const { return mesh_cache_; }
    /// How many meshes of each ShaderName the last frame had, for tests.
    std::string mesh_material_census() const;
    u32 unimplemented_mesh_instance_count() const;

    /// Takes away what the setup screen has left here, once, before the menu is made. It has a
    /// Lua state and sound of its own, but draws through this renderer.
    void reset_after_setup_shell();

    ui::UIDispatch& ui_dispatch() { return ui_dispatch_; }

    /// Calls OnRenderWorld of each WorldView and keeps what FAF's UI_Draw* give. Public for the
    /// tests.
    void collect_custom_world_render(lua_State* L,
                                     ui::UIControlRegistry& registry,
                                     f64 delta);
    bool custom_world_render_active() const {
        return custom_world_render_active_;
    }
    void queue_map_paint_line(const std::array<f32, 3>& from,
                              const std::array<f32, 3>& to,
                              const std::array<f32, 4>& color,
                              f32 thickness) {
        overlay_renderer_.queue_map_paint_line(from, to, color, thickness);
    }
    void queue_map_paint_circle(const std::array<f32, 3>& center, f32 radius,
                                const std::array<f32, 4>& color,
                                f32 thickness) {
        overlay_renderer_.queue_map_paint_circle(center, radius, color,
                                                 thickness);
    }
    void queue_map_paint_rect(const std::array<f32, 3>& center, f32 size,
                              const std::array<f32, 4>& color,
                              f32 thickness) {
        overlay_renderer_.queue_map_paint_rect(center, size, color,
                                               thickness);
    }
    const OverlayRenderer& overlay_renderer() const { return overlay_renderer_; }
    PerformanceOverlay& performance_overlay() { return performance_overlay_; }
    /// What draws: "Apple M1 Max".
    std::string chip_name() const;
    /// How many samples a pixel can have on this chip, 1 first.
    std::vector<u32> sample_counts() const {
        return renderer::sample_counts(physical_device_);
    }
    /// How large the picture is, how often the screen shows one, and which of the options that
    /// cost most are on. Only options that have an effect.
    std::vector<std::string> picture_facts() const;

    /// Pixels a point for the interface. Above 0 it replaces the window's own, which is 2.0 on
    /// Retina.
    void set_ui_scale(f32 s) { ui_scale_override_ = s; }
    f32 ui_scale() const { return ui_scale_override_ > 0.0f
                                     ? ui_scale_override_ : content_scale_; }
    /// The size of the interface in points.
    u32 ui_width() const {
        f32 s = ui_scale();
        return s > 0.0f ? static_cast<u32>(window_width_ / s + 0.5f)
                        : window_width_;
    }
    u32 ui_height() const {
        f32 s = ui_scale();
        return s > 0.0f ? static_cast<u32>(window_height_ / s + 0.5f)
                        : window_height_;
    }
    /// Window content scale (framebuffer/window ratio) of the screen it is on.
    f32 content_scale() const { return content_scale_; }

    bool is_mouse_pressed(int glfw_button) const;

    /// Our own setting, the detail of the ground: this times as far from its heights as
    /// `ren_ViewError` lets it be, whatever a script sets that to.
    void set_ground_error_scale(f32 scale) { ground_error_scale_ = scale; }

    static constexpr u32 FRAMES_IN_FLIGHT = 2;

private:
    void render_ui_only_with_switch(lua_State* L,
                                    ui::UIControlRegistry* ui_registry,
                                    bool draw_ui, bool in_match = false, bool scripts = true);
    /// Before quads are staged outside render() or render_ui_only().
    void begin_ui_overlay();
    bool create_swapchain(u32 width, u32 height);
    void select_depth_format();
    void create_depth_image();
    void create_render_pass();
    void create_framebuffers();
    void destroy_framebuffers();
    void create_pipelines();
    void destroy_pipelines();
    void recreate_swapchain();
    /// The option Anti-Aliasing: another number of samples a pixel, which every picture and
    /// every pipeline of the scene has to be made for.
    void change_samples(VkSampleCountFlagBits samples);
    /// The option Texture Detail.
    void follow_texture_detail();
    void measure_content_scale();
    void create_shadow_resources();
    /// The part of them that is as large as `ren_ShadowSize` says.
    void create_shadow_maps();
    void destroy_shadow_maps();
    void create_shadow_pipelines();
    std::array<f32, 16> compute_light_vp(const map::Terrain& terrain) const;

    GLFWwindow* window_ = nullptr;
    u32 window_width_ = 0;
    u32 window_height_ = 0;
    u32 asked_width_ = 0; ///< the size the swapchain was asked to have
    u32 asked_height_ = 0;
    // The window's own, and what replaces it
    f32 content_scale_ = 1.0f;
    int screenless_scale_ = 0; ///< OSC_NO_SCREEN: pixels a point, 0 with a screen
    f32 ui_scale_override_ = 0.0f;

    // Vulkan
    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT debug_messenger_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    bool device_lost_ = false;
    /// Hand the commands of frame `fi` to the queue, which draw to this image of the swapchain,
    /// and see whether there still is a device.
    void submit_frame(u32 fi, u32 image);
    /// Show it once it is drawn.
    VkResult present(u32 image);
    VkQueue graphics_queue_ = VK_NULL_HANDLE;
    u32 graphics_queue_family_ = 0;
    GpuTimer gpu_timer_;
    VmaAllocator allocator_ = VK_NULL_HANDLE;

    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat swapchain_format_ = VK_FORMAT_B8G8R8A8_UNORM;
    std::vector<VkImage> swapchain_images_;
    std::vector<VkImageView> swapchain_image_views_;

    // The logo, or null.
    const GPUTexture* splash_ = nullptr;

    // The setup screen's picture. The cache owns it.
    const GPUTexture* shell_frame_tex_ = nullptr;
    bool splash_tried_ = false;
    u32 splash_w_ = 0, splash_h_ = 0;

    // The picture that was shown last, or -1. Every way of showing one sets it, so
    // capture_frame() works in the menu as well.
    int last_presented_image_ = -1;

    AllocatedImage depth_image_{};
    // D32S8, or D24S8 where there is no other. The lines need the stencil.
    VkFormat depth_format_ = VK_FORMAT_D32_SFLOAT_S8_UINT;

    VkRenderPass render_pass_ = VK_NULL_HANDLE;
    std::vector<VkFramebuffer> framebuffers_;
    /// For each image of the swapchain, not for each frame: nothing says when showing one is
    /// done with its semaphore, except that the same image is handed out again.
    std::vector<VkSemaphore> image_drawn_;

    VkCommandPool cmd_pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_buf_[FRAMES_IN_FLIGHT] = {};

    VkFence render_fence_[FRAMES_IN_FLIGHT] = {};
    VkSemaphore present_semaphore_[FRAMES_IN_FLIGHT] = {};

    VkPipeline terrain_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout terrain_layout_ = VK_NULL_HANDLE;
    VkPipeline terrain_normal_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout terrain_normal_layout_ = VK_NULL_HANDLE;
    VkPipeline terrain_normal_decal_pipeline_ = VK_NULL_HANDLE;
    VkPipeline terrain_normal_decal_alpha_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout terrain_normal_decal_layout_ = VK_NULL_HANDLE;
    VkPipeline terrain_normal_basis_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout terrain_normal_basis_layout_ = VK_NULL_HANDLE;
    VkPipeline unit_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout unit_layout_ = VK_NULL_HANDLE;
    VkPipeline water_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout water_layout_ = VK_NULL_HANDLE;
    VkPipeline plain_water_pipeline_ = VK_NULL_HANDLE;
    VkPipeline water_mask_pipeline_ = VK_NULL_HANDLE;
    VkPipeline shoreline_mask_pipeline_ = VK_NULL_HANDLE;
    /// One pipeline per device state among the passes of the technique table, whose program
    /// asks for the family of the draw. The families that fill a battle have their own as well.
    using MeshPassState =
        std::tuple<blueprints::PassBlend, u8, blueprints::PassDepth,
                   blueprints::PassCull, f32>;
    static MeshPassState mesh_pass_state(const blueprints::TechniquePass& pass);
    VkPipeline mesh_pipeline(const blueprints::TechniquePass& pass) const;
    /// For the picture itself, not for the one that the water mirrors: the programs of a single
    /// family do not cut the mesh off at the surface.
    VkPipeline mesh_pipeline(const blueprints::TechniquePass& pass,
                             blueprints::MeshMaterial family) const;
    std::map<MeshPassState, VkPipeline> mesh_pipelines_;
    std::map<std::pair<MeshPassState, blueprints::MeshMaterial>, VkPipeline>
        family_pipelines_;
    VkPipelineLayout mesh_layout_ = VK_NULL_HANDLE;      // shared by all of them
    VkPipeline decal_pipeline_ = VK_NULL_HANDLE;
    VkPipeline decal_water_albedo_pipeline_ = VK_NULL_HANDLE;
    VkPipeline decal_glow_pipeline_ = VK_NULL_HANDLE;
    VkPipeline decal_glow_mask_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout decal_layout_ = VK_NULL_HANDLE;

    VkDescriptorSetLayout texture_ds_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout mesh_auxiliary_ds_layout_ = VK_NULL_HANDLE;
    VkSampler texture_sampler_ = VK_NULL_HANDLE;

    // The bones, set 1 for meshes
    VkDescriptorSetLayout bone_ds_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool bone_ds_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet bone_ds_[FRAMES_IN_FLIGHT] = {};

    // View, light, fog and water of a frame, for all that draws the scene: set 2 for the
    // ground, 6 for meshes, 0 for water, 1 for cubes and particles.
    VkDescriptorSetLayout scene_ubo_ds_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool scene_ubo_ds_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet scene_ubo_ds_[FRAMES_IN_FLIGHT] = {};
    AllocatedBuffer scene_ubo_buf_[FRAMES_IN_FLIGHT] = {};
    void* scene_ubo_mapped_[FRAMES_IN_FLIGHT] = {};
    VkDescriptorSet reflection_scene_ubo_ds_[FRAMES_IN_FLIGHT] = {};
    AllocatedBuffer reflection_scene_ubo_buf_[FRAMES_IN_FLIGHT] = {};
    void* reflection_scene_ubo_mapped_[FRAMES_IN_FLIGHT] = {};

    // The textures of the ground, set 0.
    VkDescriptorSetLayout terrain_tex_ds_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool terrain_tex_ds_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet terrain_tex_ds_ = VK_NULL_HANDLE;
    f32 terrain_map_width_ = 0;
    f32 terrain_map_height_ = 0;
    f32 terrain_min_height_ = 0;
    f32 terrain_max_height_ = 0;
    // The heights as boxes in a tree, to find the ground that the camera sees (Moho
    // 0x10074960). Made again when the heights change.
    mutable map::TerrainQuadtree shadow_heightfield_;
    mutable std::vector<f32> shadow_height_samples_;
    mutable const map::Terrain* shadow_heightfield_source_ = nullptr;
    mutable u64 shadow_heightfield_revision_ =
        std::numeric_limits<u64>::max();
    // The scale of each stratum; [9] is the upper one.
    f32 terrain_strata_scales_[10] = {};
    // That of their normals, which has its own number in the map. The upper one has none.
    f32 terrain_strata_normal_scales_[9] = {};
    TerrainTechnique terrain_technique_ = TerrainTechnique::TTerrain;
    // Is there an upper stratum?
    bool terrain_upper_defined_ = false;
    // The map's light and fog.
    f32 terrain_sun_[4] = {0.616f, 0.559f, 0.555f, 1.54f}; // dir.xyz, multiplier
    f32 terrain_sun_color_[4] = {1.38f, 1.29f, 1.14f, 0.0f}; // rgb, fogEnd
    f32 terrain_sun_ambience_[3] = {0.0f, 0.0f, 0.0f};
    f32 terrain_shadow_fill_[3] = {0.54f, 0.54f, 0.70f};
    f32 terrain_specular_color_[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    f32 terrain_fog_color_[3] = {0.55f, 0.62f, 0.72f};
    f32 terrain_fog_start_ = 0.0f;
    f32 terrain_fog_end_ = 0.0f; // 0 = the map has no fog block
    // The heights of the surface and of the abyss, and whether there are colours for the shore
    f32 terrain_water_surface_ = 0.0f;
    f32 terrain_water_abyss_ = 0.0f;
    bool terrain_water_ramp_ = false;
    // What units reflect
    VkDescriptorSet env_cube_ds_ = VK_NULL_HANDLE;
    std::unordered_map<std::string, VkDescriptorSet> env_cube_ds_by_name_;
    bool env_cube_enabled_ = false;

    // The four textures of the waves (water2.fx, NormalSampler0-3), from the map or the
    // engine's own.
    VkDescriptorSetLayout water_tex_ds_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool water_tex_ds_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet water_tex_ds_ = VK_NULL_HANDLE;
    VkDescriptorSet water_mask_tex_ds_ = VK_NULL_HANDLE;
    VkSampler water_clamp_sampler_ = VK_NULL_HANDLE;
    VkSampler water_point_sampler_ = VK_NULL_HANDLE;

    TerrainMesh terrain_mesh_;
    f32 ground_error_scale_ = 1.0f;
    UnitRenderer unit_renderer_;
    WaterRenderer water_renderer_;
    VisionRenderer vision_renderer_;
    UIRenderer ui_renderer_;
    OverlayRenderer overlay_renderer_;
    CommandRenderer command_renderer_;
    bool custom_world_render_active_ = false;
    StrategicIconRenderer strategic_icon_renderer_;
    ProfileOverlay profile_overlay_;
    PerformanceOverlay performance_overlay_;
    bool counts_draws_ = false; ///< count_draws() is on
    /// The overlay has been opened or closed since the last frame.
    void follow_meter();
    ui::UIDispatch ui_dispatch_;
    /// When the last frame was shown, of a match, a menu or a loading screen.
    f64 last_shown_ = 0.0;
    f32 scripts_dt_ = 0.0f; ///< since the interface's scripts had their last frame
    u32 image_index_ = 0;
    bool image_waits_ = false; ///< wait_for_image() has got one, and nothing is in it yet
    bool vertical_sync_ = true; // what the swapchain was made with
    std::chrono::steady_clock::time_point last_poll_{};
    void pace_frame(f32 at_least_ms);
    // How many pictures at the beginning of a match are still black, so that nobody sees it
    // half loaded.
    int black_present_frames_ = 0;
    // By the computer's clock, for the interface, which goes on in a pause. Not for the world.
    f32 frame_dt_ = 0.0f;
    // By the match's clock, tick and part of a tick, for all that moves in the world.
    f32 presentation_dt_ = 0.0f;
    // That clock in the frame before, in seconds. Below 0 before the first one. A new match
    // goes back to 0, and then no time has passed.
    f64 last_presentation_seconds_ = -1.0;
    MeshCache mesh_cache_;
    TextureCache texture_cache_;
    FontCache font_cache_;
    Camera camera_;
    i32 player_army_ = 0;
    // Off here; main() switches it on unless --no-fow says otherwise.
    bool fog_enabled_ = false;
    bool decals_enabled_ = true;
    bool water_enabled_ = true;
    bool last_ghost_valid_ = true;
    GhostTint last_ghost_tint_ = build_ghost_tint(true);
    std::optional<Vector3> last_ghost_at_;

    VkDescriptorSet decal_mask_ds_ = VK_NULL_HANDLE;

    struct StoredDecal {
        std::string texture_path;
        VkDescriptorSet texture_ds = VK_NULL_HANDLE;
        /// Some techniques read the alpha of DecalSpecTexture and others the red.
        std::string texture2_path;
        VkDescriptorSet texture2_ds = VK_NULL_HANDLE;
        u32 decal_type = 0;
        map::DecalPlace place;
        TerrainMesh::Pieces pieces; ///< of the ground, in this frame
        f32 position_x, position_y, position_z;
        f32 cut_off_lod = 1000.0f;
        f32 near_cut_off_lod = 0.0f;
    };
    std::vector<StoredDecal> stored_decals_;
    std::array<u32, 9> submitted_decal_counts_{};
    struct StoredNormalDecal {
        VkDescriptorSet texture_ds = VK_NULL_HANDLE;
        u32 decal_type = 2;
        map::DecalPlace place;
        TerrainMesh::Pieces pieces; ///< of the ground, in this frame
        f32 position_x = 0.0f;
        f32 position_y = 0.0f;
        f32 position_z = 0.0f;
        f32 rotation_y = 0.0f;
        f32 cut_off_lod = 1000.0f;
        f32 near_cut_off_lod = 0.0f;
    };
    std::vector<StoredNormalDecal> stored_normal_decals_;
    /// Which pieces of ground this frame draws, for the camera and for the light, and which of
    /// them lie under each mark.
    void choose_ground(const map::Terrain& terrain, const Frustum& camera,
                       const Frustum* light,
                       const PresentationSwitches& switches, u32 fi);

    // -- The marks that a match makes --
    // Tarmacs, scorch marks, craters (CreateDecal, CreateSplat). Listed anew when there are
    // others.
    struct RuntimeDecal {
        u32 effect_id = 0;
        u32 decal_type = 1;
        VkDescriptorSet texture_ds = VK_NULL_HANDLE;
        VkDescriptorSet texture2_ds = VK_NULL_HANDLE;
        map::DecalPlace place;
        TerrainMesh::Pieces pieces; ///< of the ground, in this frame
        bool post_scene = false;
        f32 rotation_y = 0.0f; ///< normal decals turn their normals with it
        f32 position_x = 0.0f;
        f32 position_y = 0.0f;
        f32 position_z = 0.0f;
        f32 cut_off_lod = 1000.0f;
        f32 near_cut_off_lod = 0.0f;
    };
    /// What there is to draw of a piece of the picture's effects. A battle leaves hundreds of thousands
    /// of marks, so only those pieces are made anew that are other ones than before.
    struct MarkPiece {
        std::shared_ptr<const picture::Effects::Piece> of;
        u32 seen = 0;  ///< which the player has found, by the bits of picture::MarksFound,
        u32 shown = 0; ///< and which of them are there
        std::vector<RuntimeDecal> decals, normals; ///< these of types 2 and 7
        RuntimeDecalCensus census;                 ///< of these marks alone
    };
    std::vector<MarkPiece> runtime_marks_; ///< by rising number
    void make_mark(MarkPiece& piece, const picture::Effect& mark);
    /// All of them, one after the other in the order of their numbers.
    static auto all_of(auto& marks, std::vector<RuntimeDecal> MarkPiece::*list) {
        return marks | std::views::transform(list) | std::views::join;
    }
    /// By path. They stay for the next match, as the textures do, because each call would make
    /// a new set.
    std::unordered_map<std::string, VkDescriptorSet> runtime_decal_texture_sets_;
    /// What the set of decals to draw follows from.
    struct DecalInputs {
        picture::Picture::Match match;
        u32 tick = 0, newest = 0;
        i32 army = 0;
        bool fog = false;
        bool operator==(const DecalInputs&) const = default;
    } runtime_decal_inputs_;
    /// The highest number of an effect when the map was loaded. Those above it were made by the
    /// match.
    u32 runtime_decal_id_watermark_ = 0;
    RuntimeDecalCensus runtime_decal_census_{};

    /// The heights that the mesh was made from.
    u64 terrain_revision_ = 0;
    u32 terrain_revision_events_ = 0;
    u32 terrain_refresh_count_ = 0;
    u32 terrain_refresh_vertices_ = 0;

    /// Only when there are others, or the player knows of others.
    void update_runtime_decals(const picture::Picture& picture);
    /// Retail looks in /env/common/decals/ and /env/common/splats/.
    VkDescriptorSet runtime_decal_texture(const std::string& name,
                                          bool is_splat);

    VkPipeline ui_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout ui_layout_ = VK_NULL_HANDLE;
    // As the interface, with another program (primbatcher.fx, TStrategicIcon).
    VkPipeline strategic_icon_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout strategic_icon_layout_ = VK_NULL_HANDLE;
    // The icons of deposits: first the colour, then the alpha, by which they glow
    // (TResourceIcon).
    VkPipeline resource_icon_pipeline_ = VK_NULL_HANDLE;
    VkPipeline resource_icon_glow_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout resource_icon_layout_ = VK_NULL_HANDLE;
    VkPipeline projectile_icon_pipeline_ = VK_NULL_HANDLE;
    VkPipeline projectile_glow_pipeline_ = VK_NULL_HANDLE;
    // and its sampler.
    VkSampler icon_point_sampler_ = VK_NULL_HANDLE;
    VkPipeline line_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout line_layout_ = VK_NULL_HANDLE;

    // Shadows
    AllocatedImage shadow_image_[FRAMES_IN_FLIGHT]{};
    AllocatedImage shadow_mask_image_[FRAMES_IN_FLIGHT]{};
    AllocatedImage shadow_mask_h_image_[FRAMES_IN_FLIGHT]{};
    AllocatedImage shadow_mask_v_image_[FRAMES_IN_FLIGHT]{};
    VkSampler shadow_sampler_ = VK_NULL_HANDLE;
    VkSampler shadow_mask_point_sampler_ = VK_NULL_HANDLE;
    VkSampler shadow_mask_linear_sampler_ = VK_NULL_HANDLE;
    u32 shadow_map_size_ = PresentationSwitches{}.shadow_size;
    u32 most_shadow_map_size_ = 0; ///< that the graphics chip can have
    std::array<bool, FRAMES_IN_FLIGHT> shadow_maps_begun_{}; ///< drawn to since they were made
    bool shadows_drawn_ = false; ///< whether the last frame drew to them
    VkRenderPass shadow_render_pass_ = VK_NULL_HANDLE;
    VkRenderPass shadow_blur_render_pass_ = VK_NULL_HANDLE;
    VkFramebuffer shadow_framebuffer_[FRAMES_IN_FLIGHT]{};
    VkFramebuffer shadow_blur_h_framebuffer_[FRAMES_IN_FLIGHT]{};
    VkFramebuffer shadow_blur_v_framebuffer_[FRAMES_IN_FLIGHT]{};

    VkPipeline shadow_terrain_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout shadow_terrain_layout_ = VK_NULL_HANDLE;
    VkPipeline shadow_mesh_pipeline_ = VK_NULL_HANDLE;       ///< with holes in its texture
    VkPipeline shadow_solid_mesh_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout shadow_mesh_layout_ = VK_NULL_HANDLE;
    VkPipeline shadow_unit_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout shadow_unit_layout_ = VK_NULL_HANDLE;
    VkPipeline shadow_blur_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout shadow_blur_layout_ = VK_NULL_HANDLE;

    VkDescriptorSetLayout shadow_ds_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool shadow_ds_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet shadow_ds_[FRAMES_IN_FLIGHT] = {};
    VkDescriptorSetLayout shadow_blur_ds_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool shadow_blur_ds_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet shadow_blur_h_ds_[FRAMES_IN_FLIGHT]{};
    VkDescriptorSet shadow_blur_v_ds_[FRAMES_IN_FLIGHT]{};

    AllocatedBuffer light_ubo_[FRAMES_IN_FLIGHT] = {};
    void* light_ubo_mapped_[FRAMES_IN_FLIGHT] = {};

    // The normals of the ground: first in its own directions (RG) with its slope (BA), and then
    // turned for the world (TCreateBasis).
    AllocatedImage terrain_normal_source_image_{};
    AllocatedImage terrain_normal_final_image_{};
    AllocatedImage terrain_normal_depth_image_{};
    VkRenderPass terrain_normal_render_pass_ = VK_NULL_HANDLE;
    VkRenderPass terrain_normal_basis_render_pass_ = VK_NULL_HANDLE;
    VkFramebuffer terrain_normal_framebuffer_ = VK_NULL_HANDLE;
    VkFramebuffer terrain_normal_basis_framebuffer_ = VK_NULL_HANDLE;
    VkDescriptorPool terrain_normal_ds_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet terrain_normal_source_ds_ = VK_NULL_HANDLE;

    void create_terrain_normal_resources();
    void destroy_terrain_normal_resources();
    void update_terrain_normal_descriptors();

    EmitterBlueprintCache emitter_blueprints_; ///< see match_emitter_blueprints()
    ParticleSystem particle_system_;
    ParticleRenderer particle_renderer_;
    BeamRenderer beam_renderer_;
    SelectionRenderer selection_renderer_;

    /// What hides things from the player now, or null.
    const picture::Sight* fog(const picture::Picture& picture) const;

    // The WorldViews that are drawn as a map: the minimap, and any other whose "Cartographic"
    // box is ticked.
    struct CartographicView {
        const ui::WorldView* view = nullptr;
        VkRect2D pixels{};
        UIViewport ui{};
        u32 icons = 0;  ///< its number in the strategic icon renderer
        u32 marks = 0;  ///< in the overlay renderer, for the marks of shots
        u32 target = 0; ///< and in the cartographic one
    };
    static constexpr size_t MAX_CARTOGRAPHIC_VIEWS = 2;
    std::vector<CartographicView> cartographic_views_;
    CartographicRenderer cartographic_renderer_;
    RangeRenderer range_renderer_;
    BoundaryRenderer boundary_renderer_;
    SkyRenderer sky_renderer_;
    SquareRenderer square_renderer_;
    RangeOverlays range_overlays_;
    // What the interface's scripts have said last, for a frame without them.
    std::optional<std::vector<ui::PlannedBuilding>> planned_;
    std::vector<BuildSquare> squares_;
    size_t scripts_paint_ = 0; ///< so many of the map's painted lines are theirs
    void update_range_rings(lua_State* L, const picture::Picture& picture,
                            const ui::UIControlRegistry* registry,
                            const std::set<u32>* selected, u32 hovered,
                            const PresentationSwitches& switches,
                            const Frustum& frustum);
    /// The squares round buildings, among them what is being placed (planned_).
    void choose_squares(lua_State* L, const picture::Picture& picture, const std::vector<OrderedSite>& sites,
                        const PresentationSwitches& switches, const Frustum& frustum);
    bool in_view(const picture::Unit& unit, const Frustum& frustum) const;
    std::array<SelectionRenderer, MAX_CARTOGRAPHIC_VIEWS>
        cartographic_selection_;
    VkPipeline resource_icon_screen_pipeline_ = VK_NULL_HANDLE;
    void init_cartographic();
    void collect_cartographic_views(const ui::UIControlRegistry* registry,
                                    const UIViewport& window);
    void draw_cartographic_view(VkCommandBuffer cmd, size_t index,
                                const ui::UIControlRegistry& registry,
                                bool draw_ui, f32 time);

    // Where everything is between two ticks. Only for drawing.
    RenderTransformInterpolator render_transforms_;
    std::unique_ptr<picture::PictureSource> pictures_;
    std::shared_ptr<const picture::Picture> picture_;      ///< the last one
    std::shared_ptr<const picture::Picture> places_taken_; ///< the one that render_transforms_ goes by
    /// picture_ is the present one after it, and ground_ as it is there.
    void look();
    /// A copy, for the match may level its own at any time; it has these heights.
    std::unique_ptr<map::Terrain> ground_;
    std::shared_ptr<const picture::Heights> heights_;
    std::vector<picture::Shake> shakes_; ///< since the last frame
    u32 shakes_tick_ = ~0u; ///< of which the first shakes_seen_ are in it
    size_t shakes_seen_ = 0;

    // this frame's
    BloomSettings bloom_; // this frame's
    bool bloom_drawn_ = false;

    // The scene, before it goes to the screen
    AllocatedImage scene_color_image_{};
    VkRenderPass scene_render_pass_ = VK_NULL_HANDLE;
    VkRenderPass scene_resume_render_pass_ = VK_NULL_HANDLE;
    /// With several samples a pixel: the same pass for a picture that no other pass goes on
    /// with, so that its samples need not be stored.
    VkRenderPass scene_once_render_pass_ = VK_NULL_HANDLE;
    VkRenderPass whole_scene_pass() const {
        return scene_once_render_pass_ ? scene_once_render_pass_ : scene_render_pass_;
    }
    /// And the same of the pass that goes on.
    VkRenderPass scene_last_render_pass_ = VK_NULL_HANDLE;
    /// Ends the pass of the scene, copies what is drawn so far into water_refraction_image_ and
    /// goes on with the pass, for the last time or not.
    void copy_scene_and_go_on(VkCommandBuffer cmd, bool last);
    u32 scene_copies_ = 0; ///< in this frame
    VkSampleCountFlagBits samples_ = VK_SAMPLE_COUNT_1_BIT;
    SampledPictures scene_sampled_{};
    SampledPictures water_reflection_sampled_{};
    VkFramebuffer scene_framebuffer_ = VK_NULL_HANDLE;
    AllocatedImage water_refraction_image_{}; ///< what shimmering air bends, too
    AllocatedImage water_reflection_image_{};
    AllocatedImage water_reflection_depth_image_{};
    VkFramebuffer water_reflection_framebuffer_ = VK_NULL_HANDLE;
    bool water_refraction_initialized_ = false;
    // Units in the reflection of this frame.
    u32 reflection_draws_ = 0;
    u32 shoreline_draw_vertices_ = 0;
    mutable ShadowFitStats shadow_fit_stats_{};

    AllocatedImage bloom_bright_image_{};
    AllocatedImage bloom_blur_h_image_{};
    AllocatedImage bloom_blur_v_image_{};

    VkRenderPass bloom_render_pass_ = VK_NULL_HANDLE;  // single-color-attachment pass
    VkFramebuffer bloom_bright_fb_ = VK_NULL_HANDLE;
    VkFramebuffer bloom_blur_h_fb_ = VK_NULL_HANDLE;
    VkFramebuffer bloom_blur_v_fb_ = VK_NULL_HANDLE;

    VkPipeline bloom_bright_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout bloom_bright_layout_ = VK_NULL_HANDLE;
    VkPipeline bloom_blur_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout bloom_blur_layout_ = VK_NULL_HANDLE;
    VkPipeline bloom_composite_pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout bloom_composite_layout_ = VK_NULL_HANDLE;

    VkDescriptorPool bloom_ds_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet scene_ds_ = VK_NULL_HANDLE;        // samples scene_color_image_
    VkDescriptorSet scene_behind_ds_ = VK_NULL_HANDLE; // samples water_refraction_image_
    VkDescriptorSet bloom_bright_ds_ = VK_NULL_HANDLE;  // samples bloom_bright_image_
    VkDescriptorSet bloom_blur_h_ds_ = VK_NULL_HANDLE;  // samples bloom_blur_h_image_
    VkDescriptorSet bloom_blur_v_ds_ = VK_NULL_HANDLE;  // samples bloom_blur_v_image_

    void create_bloom_resources();
    void create_bloom_pipelines();
    void destroy_bloom_resources();
    void update_water_target_descriptors();

    u32 frame_index_ = 0;

    DeletionQueue deletion_queue_;
    bool initialized_ = false;
    bool caches_initialized_ = false;
    bool mesh_cache_initialized_ = false;
};

} // namespace osc::renderer
