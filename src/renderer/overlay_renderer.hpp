#pragma once

#include "renderer/vk_types.hpp"
#include "renderer/ui_renderer.hpp" // UIInstance, UIDrawGroup, ClipRect
#include "renderer/frustum.hpp"
#include "renderer/presentation_switches.hpp"
#include "core/math_types.hpp"
#include "core/types.hpp"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct lua_State;

namespace osc::blueprints {
class BlueprintStore;
}

namespace osc::sim {
class SimState;
class Unit;
}

namespace osc::map {
class VisibilityGrid;
}

namespace osc::renderer {

class Camera;
class FontCache;
class TextureCache;
class RenderTransformInterpolator;
struct FontAtlas;

/// A line on the screen: its ends in pixels, its width and its colour.
struct LineInstance {
    f32 x0, y0, x1, y1;   // segment endpoints in pixels
    f32 thickness;        // total line width in pixels
    f32 r, g, b;
    f32 a;
    f32 u_scale;          // pixels per dash-texture tile; 0 = solid
};
// The pipeline reads it with this stride.
static_assert(sizeof(LineInstance) == sizeof(f32) * 10,
              "LineInstance layout must match line.vert attributes");

/// What FAF's scripts paint on the map (UI_Draw*), kept until the world is drawn. In ogrids;
/// the camera of each frame makes pixels of it.
enum class MapPaintKind : u8 { Line, Circle, Rect };

struct MapPaintPrimitive {
    MapPaintKind kind = MapPaintKind::Line;
    std::array<f32, 3> p0{};
    std::array<f32, 3> p1{};
    f32 size = 0.0f;
    f32 thickness = 0.15f;
    std::array<f32, 4> color{};
};

/// What the life bar takes from the unit's blueprint.
struct LifeBarStyle {
    bool render = true;
    f32 offset = 0.0f;
    f32 size = 1.0f;    // (exe 0x0051888a, 0x0051886c)
    f32 height = 0.1f;
};

/// A bar under the life bar.
struct LowerBar {
    f32 value = 0.0f; ///< 0 to 1
    std::array<f32, 4> color{};
};

/// The bars under a unit's life bar (exe 0x00862ca2): its shield, and under it its fuel or, for
/// what needs none, its work; without a shield the larger of the two. Fuel that is gone blinks
/// red, by the game's clock. The viewer's own units have them.
std::vector<LowerBar> lower_bars(const sim::Unit& unit, f32 ticks);

/// One for each life bar that is drawn, for tests, also without a graphics card.
struct LifeBarProbe {
    u32 entity_id = 0;
    f32 x = 0.0f, y = 0.0f; ///< its upper left corner
    f32 width_px = 0.0f;
    f32 height_px = 0.0f;
    f32 health_fraction = 0.0f;
    std::array<f32, 4> fill_color{};
    std::vector<LowerBar> lower;
    std::string name; ///< that is written under it, if any
};

struct ProjectileMarkerStyle {
    f32 size = 1.0f;
    bool named_icon = false;
    bool projectile_category = false;
    std::string texture_path;
    VkDescriptorSet texture = VK_NULL_HANDLE;
    u32 width = 0, height = 0;
};

struct ProjectileMarkerProbe {
    u32 entity_id = 0;
    f32 x = 0, y = 0, size = 0;
    f32 height = 0, glow_alpha = 0;
    bool named = false;
    u32 view = 0; ///< 0 is the main one, the others what add_projectile_view() returned
};

/// What lies over the world: life bars, the marks of shots and FAF's lines. Drawn as the
/// interface is, in pixels.
class OverlayRenderer {
public:
    void init(VkDevice device, VmaAllocator allocator);

    /// Reads the blueprints, once for a scene. update() asks no Lua.
    void build_life_bar_catalog(const blueprints::BlueprintStore& store,
                                lua_State* L);
    void build_projectile_marker_catalog(const blueprints::BlueprintStore& store,
                                         lua_State* L);
    void load_projectile_marker_textures(TextureCache& cache);
    static f32 projectile_glow_alpha(f32& phase, f32 dt,
                                     const PresentationSwitches& switches);
    /// Width and height of a mark in pixels of the screen: its own (StrategicIconSize, or its
    /// picture's) at the scale of the interface (UIViewport::pixel_scale), and FAF's
    /// ui_ProjectileIconScale on top.
    static std::array<f32, 2> projectile_marker_pixels(const ProjectileMarkerStyle& style,
                                                       f32 interface_scale, f32 icon_scale);
    const ProjectileMarkerStyle* projectile_marker_style(std::string_view id) const;
    const std::vector<ProjectileMarkerProbe>& projectile_marker_probes() const {
        return projectile_marker_probes_;
    }

    /// Once a frame. What is selected has its marks from the brackets, the range rings and the
    /// command graph, not from here.
    void update(const sim::SimState& sim, const Camera& camera,
                const std::array<f32, 16>& vp_matrix,
                TextureCache& tex_cache,
                u32 viewport_w, u32 viewport_h,
                f32 dt = 0.0f,
                const Frustum* frustum = nullptr,
                const map::VisibilityGrid* vis = nullptr,
                i32 player_army = 0,
                const RenderTransformInterpolator* render_transforms = nullptr,
                const PresentationSwitches& switches = {},
                f32 framebuffer_scale = 1.0f,
                u32 under_mouse = 0,
                FontCache* fonts = nullptr);

    /// The marks of shots in one more view of this frame, after update(), which does it for the
    /// main one: `pixel_scale` pixels of the screen for one of the interface, the size in the
    /// latter. With `glow_dt`, the time since the last frame, those with a picture get what the
    /// glow is made of. Returns the number of the view.
    u32 add_projectile_view(const sim::SimState& sim, const Camera& camera,
                            const std::array<f32, 16>& vp_matrix, u32 viewport_w,
                            u32 viewport_h, f32 pixel_scale, std::optional<f32> glow_dt,
                            const map::VisibilityGrid* vis, i32 player_army,
                            const RenderTransformInterpolator* transforms,
                            const PresentationSwitches& switches);

    /// The interface's pipeline has to be bound.
    void render(VkCommandBuffer cmd, VkPipelineLayout layout,
                const UIViewport& view);
    /// The marks of shots of a view. `glow` may be null.
    void render_projectiles(VkCommandBuffer cmd, VkPipeline base,
                            VkPipeline glow, VkPipelineLayout layout,
                            const UIViewport& view, u32 index = 0);
    /// How many draw calls those take without the glow.
    u32 projectile_draws(u32 index) const { return mark_views_[index].count; }

    /// The pipeline for lines has to be bound.
    void render_lines(VkCommandBuffer cmd, VkPipelineLayout layout,
                      const UIViewport& view);

    void destroy(VkDevice device, VmaAllocator allocator);

    void set_frame_index(u32 fi) { fi_ = fi; }

    void clear_map_paint_primitives();
    void queue_map_paint_line(const std::array<f32, 3>& from,
                              const std::array<f32, 3>& to,
                              const std::array<f32, 4>& color,
                              f32 thickness);
    void queue_map_paint_circle(const std::array<f32, 3>& center, f32 radius,
                                const std::array<f32, 4>& color,
                                f32 thickness);
    void queue_map_paint_rect(const std::array<f32, 3>& center, f32 size,
                              const std::array<f32, 4>& color,
                              f32 thickness);

    /// From ogrids to lines on the screen. Public for the tests.
    std::vector<LineInstance> project_map_paint_primitives(
        const std::array<f32, 16>& vp_matrix,
        u32 viewport_w, u32 viewport_h) const;
    const std::vector<MapPaintPrimitive>& map_paint_primitives() const {
        return map_paint_primitives_;
    }
    const std::vector<LineInstance>& map_paint_segments() const {
        return map_paint_segments_;
    }

    u32 quad_count() const { return quad_count_; }
    u32 line_count() const {
        return static_cast<u32>(solid_batch_.lines.size());
    }
    u32 dashed_count() const {
        return static_cast<u32>(dashed_batch_.lines.size());
    }
    const LifeBarStyle* life_bar_style(std::string_view blueprint_id) const;
    const std::vector<LifeBarProbe>& life_bar_probes() const {
        return life_bar_probes_;
    }

    static constexpr f32 DEFAULT_LIFE_BAR_WIDTH = 1.5f;
    static constexpr f32 DEFAULT_LIFE_BAR_HEIGHT = 0.125f;
    static constexpr f32 GLOBAL_LIFE_BAR_OFFSET = 0.1f;
    static constexpr f32 GOOD_HEALTH_CUTOFF = 0.75f;
    static constexpr f32 BAD_HEALTH_CUTOFF = 0.25f;
    // ui_CutsomNameFont, ui_CustomNameFontSize, ui_CustomNameColor (exe 0x00e95c4c, 0x00fb7a48,
    // 0x00fb7a44), which no script sets.
    static constexpr const char* NAME_FONT = "Arial";
    static constexpr i32 NAME_FONT_SIZE = 12;
    static constexpr std::array<f32, 4> NAME_COLOR{0.0f, 170 / 255.0f, 0.0f, 1.0f};

private:
    std::unordered_map<std::string, ProjectileMarkerStyle> projectile_marker_styles_;
    std::vector<ProjectileMarkerProbe> projectile_marker_probes_;
    /// A shot that has a mark and that the player sees.
    struct Shot {
        u32 entity_id;
        Vector3 at;
        const ProjectileMarkerStyle* style;
        std::array<f32, 3> color;
    };
    void find_shots(const sim::SimState& sim, const map::VisibilityGrid* vis,
                    i32 player_army, const RenderTransformInterpolator* transforms,
                    const PresentationSwitches& switches);
    std::vector<Shot> shots_; // of this frame, once a view asked
    bool shots_found_ = false;
    struct MarkRun { VkDescriptorSet texture; u32 first, count; bool glow; };
    struct MarkView { u32 first, count; }; // of the runs
    std::vector<UIInstance> marks_;
    std::vector<MarkRun> mark_runs_;
    std::vector<MarkView> mark_views_;
    GrowingBuffer mark_buffer_;
    f32 projectile_glow_phase_ = 0;
    /// To pixels. False behind the camera.
    static bool world_to_screen(f32 wx, f32 wy, f32 wz,
                                const std::array<f32, 16>& vp,
                                f32 screen_w, f32 screen_h,
                                f32& out_x, f32& out_y);

    void emit_quad(f32 x, f32 y, f32 w, f32 h,
                   f32 r, f32 g, f32 b, f32 a);
    /// A quad with a picture; those of one picture that follow each other are drawn together.
    void add_quad(const UIInstance& quad, VkDescriptorSet picture);
    /// From `x` on and standing on `baseline`, both in the interface's pixels.
    void emit_text(FontAtlas& font, std::string_view text, f32 x, f32 baseline,
                   const std::array<f32, 4>& color);
    /// A unit's name in the middle under its bars (exe 0x00863c90).
    void emit_name(FontCache* fonts, std::string_view name, f32 middle, f32 bottom);
    void emit_line(f32 x0, f32 y0, f32 x1, f32 y1, f32 thickness,
                   f32 r, f32 g, f32 b, f32 a);
    /// A line with dashes; u_scale: pixels for one tile of its texture.
    void emit_dashed_line(f32 x0, f32 y0, f32 x1, f32 y1, f32 thickness,
                          f32 r, f32 g, f32 b, f32 a, f32 u_scale);

    /// Lines with one texture and one number in the stencil, see render_lines().
    struct LineBatch {
        std::vector<LineInstance> lines;
        GrowingBuffer buffer;
    };
    /// One line more.
    void emit_to(LineBatch& batch, f32 x0, f32 y0, f32 x1, f32 y1,
                 f32 thickness, f32 r, f32 g, f32 b, f32 a, f32 u_scale);

    GrowingBuffer instances_;
    u32 fi_ = 0;

    std::vector<UIInstance> quads_;
    struct QuadRun { VkDescriptorSet picture; u32 first, count; };
    std::vector<QuadRun> quad_runs_;
    std::unordered_map<std::string, LifeBarStyle> life_bar_styles_;
    std::vector<LifeBarProbe> life_bar_probes_;
    u32 quad_count_ = 0;

    std::vector<MapPaintPrimitive> map_paint_primitives_;
    std::vector<LineInstance> map_paint_segments_;

    // `solid` has what FAF's scripts paint. `dashed` is empty, because orders have a renderer
    // of their own.
    LineBatch solid_batch_;
    LineBatch dashed_batch_;
    VkDescriptorSet dashed_tex_ds_ = VK_NULL_HANDLE;
    bool dashed_tex_requested_ = false;
    // How far the dashes have moved, 0..1.
    f32 dash_scroll_ = 0.0f;

    VkDescriptorSet white_ds_ = VK_NULL_HANDLE;
};

} // namespace osc::renderer
