#pragma once

#include "renderer/vk_types.hpp"
#include "renderer/ui_renderer.hpp" // UIInstance, UIDrawGroup
#include "renderer/ui_viewport.hpp"
#include "renderer/team_colors.hpp"
#include "core/types.hpp"

#include <array>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

struct lua_State;

namespace osc::blueprints {
class BlueprintStore;
}

namespace osc::picture {
struct Picture;
} // namespace osc::picture

namespace osc::vfs {
class VirtualFileSystem;
} // namespace osc::vfs

namespace osc::map {
class Terrain;
class VisibilityGrid;
} // namespace osc::map

namespace osc::renderer {

class RenderTransformInterpolator;

class Camera;
class TextureCache;

/// Our own shapes, for an icon whose file cannot be read, and for units without a name for one:
/// one for those that move and one for buildings.
enum class ProceduralIconShape : u8 {
    Mobile,
    Structure,
    Generic,
};

struct StrategicIconUV {
    f32 u0 = 0.0f;
    f32 v0 = 0.0f;
    f32 u1 = 1.0f;
    f32 v1 = 1.0f;
};

enum class StrategicIconState : u8 {
    Rest = 0,
    Over,
    Selected,
    SelectedOver,
    COUNT
};

/// What a contact nobody has looked at is shown as (exe 0x008627c0; GenericIcons in
/// strategicIcons.lua).
enum class UnknownKind : u8 { Structure = 0, Land, Naval, Air, COUNT };

struct StrategicIconImage {
    std::string texture_path;
    u32 cell_index = 0;
    u16 width = 0;
    u16 height = 0;
    bool texture_exists = false;
};

/// What a unit's blueprint says about its icon.
struct BlueprintStrategicIcon {
    std::string requested_name;
    /// The one at rest. For new code there is `states`.
    std::string texture_path;
    f32 fade_in_zoom = 0.0f;
    u32 cell_index = 0;
    bool declared_name = false;
    bool texture_exists = false;
    std::array<StrategicIconImage,
               static_cast<size_t>(StrategicIconState::COUNT)> states{};
    /// Not if the file that is named is missing. True for a unit that names none.
    bool has_picture = false;
    /// StrategicIconSortPriority below 65: commanders, experimentals and the like, before all
    /// others; and Air.CanFly.
    bool important = false;
    bool flies = false;
};

struct StrategicIconAtlasStats {
    u32 unit_blueprints = 0;
    u32 declared_blueprints = 0;
    u32 no_name_blueprints = 0;
    u32 missing_texture_blueprints = 0;
    u32 decode_fallback_cells = 0;
    u32 distinct_declared_names = 0;
    u32 distinct_texture_paths = 0;
    u32 distinct_resolved_textures = 0;
    u32 distinct_missing_textures = 0;
    u32 atlas_cells = 0;
    u32 resource_textures_resolved = 0;
    std::array<u32, static_cast<size_t>(StrategicIconState::COUNT)>
        state_texture_counts{};
    std::array<u32, static_cast<size_t>(StrategicIconState::COUNT)>
        state_distinct_extent_counts{};

    /// How many texels of all icons take the team's colour, are black, or white. For tests.
    u32 texels_keyed = 0;
    u32 texels_unkeyed_dark = 0;
    u32 texels_unkeyed_light = 0;
};

/// The icons of units, and whether a unit is shown as its icon or as its mesh, which the unit
/// renderer asks here.
class StrategicIconRenderer {
public:
    void init(VkDevice device, VmaAllocator allocator);

    /// Reads the blueprints. Without Vulkan, for tests.
    void build_catalog(const blueprints::BlueprintStore& store, lua_State* L,
                       vfs::VirtualFileSystem* vfs);

    /// One picture with all icons that the loaded units have. A missing one is counted, and its
    /// unit keeps its mesh. `point_sampler`: retail's PointSampler (primbatcher.fx);
    /// VK_NULL_HANDLE for the cache's own.
    void build_atlas(TextureCache& tex_cache,
                     const blueprints::BlueprintStore& store,
                     lua_State* L, vfs::VirtualFileSystem* vfs,
                     VkSampler point_sampler = VK_NULL_HANDLE);

    /// The same without Vulkan, only the pixels, for tests.
    std::vector<u8> build_atlas_pixels(const blueprints::BlueprintStore& store,
                                       lua_State* L,
                                       vfs::VirtualFileSystem* vfs);

    /// Whether a texel of an icon is the plate that takes the team's colour: its colour is
    /// nearer to mid-grey than one half of the colour range, as a distance in three dimensions.
    /// Black and white are farther away and stay. shaders::strategic_icon_frag applies the same
    /// rule on the GPU; this copy lets a test measure the split without one.
    static bool texel_takes_team_colour(u8 r, u8 g, u8 b);

    /// Once a frame. True if any unit is shown as an icon. `vis`: the fog hides the same units
    /// as with meshes. `terrain`: how high the deposits lie; null for where they say.
    bool update(const picture::Picture& picture, const map::Terrain* terrain, const Camera& camera,
                const std::array<f32, 16>& vp_matrix,
                const std::set<u32>* selected_ids,
                TextureCache& tex_cache,
                u32 viewport_w, u32 viewport_h,
                const map::VisibilityGrid* vis,
                const RenderTransformInterpolator& transforms,
                f32 mouse_x = std::numeric_limits<f32>::quiet_NaN(),
                f32 mouse_y = std::numeric_limits<f32>::quiet_NaN(),
                /// `ui_StrategicIconScale`. Given and not asked for here, because only
                /// presentation_switches.cpp reads the console's variables.
                f32 icon_scale = 1.0f);

    /// The same for one more view of the same frame, after update(): a cartographic WorldView
    /// with a camera of its own. The mouse is in the view's coordinates, NaN when it is
    /// elsewhere. Returns the number render() and render_resources() take; update()'s own view
    /// is 0.
    u32 add_view(const picture::Picture& picture, const map::Terrain* terrain, const Camera& camera,
                 const std::array<f32, 16>& vp_matrix,
                 const std::set<u32>* selected_ids, u32 viewport_w,
                 u32 viewport_h, const map::VisibilityGrid* vis,
                 const RenderTransformInterpolator& transforms,
                 f32 mouse_x, f32 mouse_y, f32 icon_scale);

    /// With the program for icons.
    void render(VkCommandBuffer cmd, VkPipeline icon_pipeline,
                VkPipelineLayout layout,
                const UIViewport& view, u32 view_index = 0);

    /// The marks of deposits (primbatcher.fx, TResourceIcon): the colour, and then the alpha,
    /// by which they glow, so in the scene and before the glow. A null `glow_pipeline` leaves
    /// the second one out.
    void render_resources(VkCommandBuffer cmd, VkPipeline base_pipeline,
                          VkPipeline glow_pipeline,
                          VkPipelineLayout layout, const UIViewport& view,
                          f32 time, u32 view_index = 0);

    /// Where each icon of the last update() is, in the interface's pixels, in the order in
    /// which they are drawn. For tests.
    const std::vector<std::array<f32, 4>>& icon_rects() const {
        return icon_rects_;
    }

    /// Every icon of the frame, in draw order: whose it is, in which view, and the cell of the
    /// atlas and the colour it is drawn with.
    struct DrawnIcon {
        u32 view = 0;
        u32 entity_id = 0;
        u32 cell = 0;
        std::array<f32, 3> color{};
        u32 underlay = kNoCell; ///< the mark under it
    };
    static constexpr u32 kNoCell = std::numeric_limits<u32>::max();
    const std::vector<DrawnIcon>& drawn_icons() const { return drawn_icons_; }
    u32 unknown_cell(UnknownKind kind, StrategicIconState state) const;
    const std::array<f32, 3>& unknown_color() const { return unknown_color_; }

    /// Forget the atlas descriptor before the texture cache frees its image at the end of a
    /// scene. build_atlas() makes the next one.
    void release_atlas();

    void destroy(VkDevice device, VmaAllocator allocator);

    void set_frame_index(u32 fi) { fi_ = fi; }

    u32 quad_count() const { return quad_count_; }
    u32 icon_quad_count(u32 view = 0) const {
        return view < views_.size() ? views_[view].icons : 0;
    }
    u32 resource_quad_count(u32 view = 0) const {
        return view < views_.size() ? views_[view].resources : 0;
    }
    bool is_strategic_zoom() const { return strategic_zoom_active_; }
    VkDescriptorSet atlas_descriptor() const { return atlas_ds_; }

    const StrategicIconAtlasStats& atlas_stats() const { return atlas_stats_; }
    const std::map<f32, u32>& fade_zoom_counts() const {
        return fade_zoom_counts_;
    }
    const BlueprintStrategicIcon* blueprint_icon(std::string_view id) const;
    StrategicIconUV icon_uv(
        std::string_view blueprint_id,
        StrategicIconState state = StrategicIconState::Rest) const;
    std::array<u16, 2> icon_extent(
        std::string_view blueprint_id,
        StrategicIconState state = StrategicIconState::Rest) const;
    u32 atlas_width() const { return atlas_w_; }
    u32 atlas_height() const { return atlas_h_; }

    /// From min(IconFadeInZoom, maxZoom * 0.89) on there is an icon (exe 0x00861d5c), at once
    /// and whole. The mesh is drawn under it until mesh_in_reach() ends it.
    static bool fade_threshold_reached(f32 lod_metric, f32 fade_in_zoom,
                                       f32 camera_max_zoom);

    /// Above UI_ResourceLODCutoff, 75, and not at it.
    static bool resource_threshold_reached(f32 lod_metric);

    /// The rule alone, for tests.
    bool catalog_wants_icon(std::string_view blueprint_id,
                            f32 lod_metric,
                            f32 camera_max_zoom) const;

    /// For tests only: icons although there is no picture of them, because without a graphics
    /// card there is none.
    void pretend_atlas() { atlas_ready_ = true; }

    /// Has a unit so far away an icon? Without asking whether the player sees it.
    bool should_draw_icon(std::string_view blueprint_id,
                          f32 lod_metric, f32 camera_max_zoom) const;

    /// ui_NisRenderIcons: none at all. `ui_AlwaysRenderStrategicIcons`: an icon however near.
    /// The parallel view of a minimap always has them (exe 0x00861d38, 0x007d7390).
    void set_always_icons(bool on) { always_icons_ = on; }
    void set_team_colors(TeamColors colors) { team_colors_ = std::move(colors); }
    void set_unit_icons_enabled(bool enabled) {
        unit_icons_enabled_ = enabled;
    }

    static std::string resolve_texture_path(
        std::string_view icon_name,
        StrategicIconState state = StrategicIconState::Rest);

    // 0 without a value in the blueprint. Most have 130.
    static constexpr f32 DEFAULT_UNIT_FADE_IN_ZOOM = 0.0f;
    static constexpr f32 MAX_SUPPORTED_ZOOM = 2000.0f;
    static constexpr f32 MAX_ZOOM_SHARE = 0.89f;
    static constexpr f32 RESOURCE_LOD_CUTOFF = 75.0f;
    static constexpr u32 ICON_CELL_SIZE = 32;
    static constexpr u32 ATLAS_COLS = 16;

private:
    struct AtlasCell {
        std::string texture_path;
        ProceduralIconShape procedural_shape = ProceduralIconShape::Generic;
        u16 width = 0;
        u16 height = 0;
    };

    static bool world_to_screen(f32 wx, f32 wy, f32 wz,
                                const std::array<f32, 16>& vp,
                                f32 screen_w, f32 screen_h,
                                f32& out_x, f32& out_y);

    /// Append one view's quads and remember which they are.
    void collect_view(const picture::Picture& picture, const map::Terrain* terrain, const Camera& camera,
                      const std::array<f32, 16>& vp_matrix,
                      const std::set<u32>* selected_ids, u32 viewport_w,
                      u32 viewport_h, const map::VisibilityGrid* vis,
                      const RenderTransformInterpolator& transforms,
                      f32 mouse_x, f32 mouse_y, f32 icon_scale);
    void emit_quad(f32 x, f32 y, f32 w, f32 h,
                   f32 u0, f32 v0, f32 u1, f32 v1,
                   f32 r, f32 g, f32 b, f32 a);

    static void draw_icon_shape(u8* pixels, u32 atlas_w, u32 atlas_h,
                                u32 cell_x, u32 cell_y, u32 cell_size,
                                ProceduralIconShape shape);

    /// The army's own, or by friend and foe as the viewer sees it. Who only looks on, -1, has no
    /// friends, and sees the armies' own (exe 0x0086371e).
    std::array<f32, 3> icon_color(const picture::Picture& picture, i32 army) const;

    static std::string normalize_blueprint_id(std::string_view id);
    StrategicIconUV cell_uv(u32 cell) const;
    std::array<u16, 2> cell_extent(u32 cell) const;

    GrowingBuffer instances_;
    u32 fi_ = 0;

    std::vector<UIInstance> quads_;
    std::vector<std::array<f32, 4>> icon_rects_;
    std::vector<DrawnIcon> drawn_icons_;
    u32 quad_count_ = 0;
    struct View {
        u32 first_icon = 0, icons = 0;
        u32 first_resource = 0, resources = 0;
    };
    std::vector<View> views_;

    VkDescriptorSet atlas_ds_ = VK_NULL_HANDLE;
    bool strategic_zoom_active_ = false;
    bool always_icons_ = false;
    TeamColors team_colors_;
    bool atlas_ready_ = false;
    bool unit_icons_enabled_ = true;

    /// Found by a string_view: every unit asks several times in every frame.
    struct IdHash {
        using is_transparent = void;
        size_t operator()(std::string_view id) const {
            return std::hash<std::string_view>{}(id);
        }
    };
    std::unordered_map<std::string, BlueprintStrategicIcon, IdHash, std::equal_to<>>
        blueprint_icons_;
    std::vector<AtlasCell> atlas_cells_;
    StrategicIconAtlasStats atlas_stats_{};
    std::map<f32, u32> fade_zoom_counts_;
    u32 atlas_w_ = ICON_CELL_SIZE;
    u32 atlas_h_ = ICON_CELL_SIZE;
    std::array<u32, static_cast<size_t>(StrategicIconState::COUNT)>
        land_fallback_cells_{};
    std::array<u32, static_cast<size_t>(StrategicIconState::COUNT)>
        structure_fallback_cells_{};
    /// At rest and under the mouse; there is no picture of a selected one.
    std::array<std::array<u32, 2>, static_cast<size_t>(UnknownKind::COUNT)> unknown_cells_{};
    std::array<f32, 3> unknown_color_{}; // GameColors.UnidentifiedColor
    enum Relation : u8 { Self, Neutral, Ally, Enemy, RelationCount };
    /// GameColors.TeamColorMode; empty where the game has none.
    std::array<std::optional<std::array<f32, 3>>, RelationCount> relation_colors_{};
    std::array<u32, 2> resource_cells_ = {
        std::numeric_limits<u32>::max(), std::numeric_limits<u32>::max()};
    std::array<bool, 2> resource_cells_ready_{};
    std::map<std::string, u32> underlay_cells_; ///< by the name that scripts give
};

} // namespace osc::renderer
