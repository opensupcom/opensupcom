#include "renderer/overlay_renderer.hpp"
#include "renderer/draw_counter.hpp"
#include "renderer/entity_presentation.hpp"
#include "renderer/army_colors.hpp"
#include "blueprints/blueprint_store.hpp"
#include "core/utf8.hpp"
#include "renderer/camera.hpp"
#include "renderer/font_cache.hpp"
#include "renderer/texture_cache.hpp"
#include "sim/sim_state.hpp"
#include "sim/entity.hpp"
#include "sim/unit.hpp"
#include "sim/projectile.hpp"
#include "sim/unit_command.hpp"
#include "sim/shield.hpp"
#include "sim/army_brain.hpp"
#include "sim/bone_data.hpp"
#include "renderer/unit_renderer.hpp"
#include "renderer/render_transform.hpp"
#include "map/visibility_grid.hpp"

#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
}

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <optional>

namespace osc::renderer {

namespace {

int absolute_index(lua_State* L, int index) {
    return index > 0 ? index : lua_gettop(L) + index + 1;
}

std::optional<f32> lua_number_field(lua_State* L, int table,
                                    const char* field) {
    table = absolute_index(L, table);
    lua_pushstring(L, field);
    lua_rawget(L, table);
    std::optional<f32> result;
    if (lua_isnumber(L, -1))
        result = static_cast<f32>(lua_tonumber(L, -1));
    lua_pop(L, 1);
    return result;
}

std::optional<bool> lua_bool_field(lua_State* L, int table,
                                   const char* field) {
    table = absolute_index(L, table);
    lua_pushstring(L, field);
    lua_rawget(L, table);
    std::optional<bool> result;
    if (lua_isboolean(L, -1)) result = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return result;
}

} // namespace

void OverlayRenderer::init(VkDevice /*device*/, VmaAllocator allocator) {
    instances_.init(allocator, "Overlay quads", sizeof(UIInstance), 4096);
    mark_buffer_.init(allocator, "Marks of shots", sizeof(UIInstance), 1024);
    solid_batch_.buffer.init(allocator, "Overlay lines", sizeof(LineInstance),
                             1024);
    dashed_batch_.buffer.init(allocator, "Overlay dashed lines",
                              sizeof(LineInstance), 256);
}

void OverlayRenderer::build_life_bar_catalog(
    const blueprints::BlueprintStore& store, lua_State* L) {
    life_bar_styles_.clear();
    if (!L) return;

    u32 explicit_render = 0;
    u32 disabled = 0;
    u32 explicit_size = 0;
    u32 explicit_height = 0;
    u32 explicit_offset = 0;
    const auto units = store.get_all(blueprints::BlueprintType::Unit);
    life_bar_styles_.reserve(units.size());
    for (const auto* entry : units) {
        store.push_lua_table(*entry, L);
        const int bp = lua_gettop(L);
        LifeBarStyle style;
        if (auto value = lua_bool_field(L, bp, "LifeBarRender")) {
            style.render = *value;
            explicit_render++;
            if (!*value) disabled++;
        }
        lua_pushstring(L, "Display");
        lua_rawget(L, bp);
        if (lua_istable(L, -1) && lua_bool_field(L, -1, "HideLifebars").value_or(false))
            style.render = false;
        lua_pop(L, 1);
        // What has no icon has no bar either: the two are drawn by one function, which passes
        // over a unit without a StrategicIconName (exe 0x008618dc).
        lua_pushstring(L, "StrategicIconName");
        lua_rawget(L, bp);
        if (!lua_isstring(L, -1) || lua_strlen(L, -1) == 0) style.render = false;
        lua_pop(L, 1);
        if (auto value = lua_number_field(L, bp, "LifeBarOffset")) {
            style.offset = *value;
            explicit_offset++;
        }
        if (auto value = lua_number_field(L, bp, "LifeBarSize")) {
            style.size = *value;
            explicit_size++;
        }
        if (auto value = lua_number_field(L, bp, "LifeBarHeight")) {
            style.height = *value;
            explicit_height++;
        }
        life_bar_styles_.emplace(entry->id, style);
        lua_pop(L, 1);
    }

    spdlog::info(
        "[LifeBar] corpus units={} render-authored={} disabled={} "
        "offset-authored={} size-authored={} height-authored={}",
        units.size(), explicit_render, disabled, explicit_offset,
        explicit_size, explicit_height);
}

std::vector<LowerBar> lower_bars(const sim::Unit& unit, f32 ticks) {
    // ui_ShieldBarColor, ui_FuelBarColor, ui_FuelWarningColor, ui_ProgressBarColor and
    // ui_FuelEmptyBlinkRate as both exes ship them.
    static constexpr std::array<f32, 4> kShield{0.0f, 195 / 255.0f, 247 / 255.0f, 1.0f};
    static constexpr std::array<f32, 4> kFuel{244 / 255.0f, 236 / 255.0f, 77 / 255.0f, 1.0f};
    static constexpr std::array<f32, 4> kWarning{1.0f, 0.0f, 0.0f, 1.0f};
    static constexpr std::array<f32, 4> kWork{1.0f, 0.6f, 0.0f, 1.0f};
    static constexpr f32 kBlinkRate = 0.1f;

    const f32 shield = unit.shield_ratio();
    const f32 fuel = unit.fuel_ratio(); // -1 for what needs none
    const f32 work = unit.work_progress();
    const LowerBar blinking{1.0f, kWarning};
    const bool blinks = fuel > -1.0f && fuel <= 0.0f &&
                        std::fmod(ticks * kBlinkRate, 1.0f) > 0.5f;
    const auto bar = [](f32 value, const std::array<f32, 4>& color) {
        return LowerBar{std::clamp(value, 0.0f, 1.0f), color};
    };
    if (shield > 0.0f)
        return {bar(shield, kShield),
                blinks ? blinking : fuel > -1.0f ? bar(fuel, kFuel) : bar(work, kWork)};
    return {blinks ? blinking : fuel > work ? bar(fuel, kFuel) : bar(work, kWork)};
}

const LifeBarStyle* OverlayRenderer::life_bar_style(
    std::string_view blueprint_id) const {
    std::string key(blueprint_id);
    std::transform(key.begin(), key.end(), key.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto it = life_bar_styles_.find(key);
    return it == life_bar_styles_.end() ? nullptr : &it->second;
}

void OverlayRenderer::build_projectile_marker_catalog(
    const blueprints::BlueprintStore& store, lua_State* L) {
    projectile_marker_styles_.clear();
    if (!L) return;
    const auto projectiles = store.get_all(blueprints::BlueprintType::Projectile);
    u32 named = 0, authored = 0, eligible = 0;
    for (const auto* entry : projectiles) {
        store.push_lua_table(*entry, L);
        ProjectileMarkerStyle style;
        // By the blueprint, because a projectile's own list of categories is not filled.
        lua_pushstring(L, "Categories");
        lua_rawget(L, -2);
        if (lua_istable(L, -1)) {
            lua_pushnil(L);
            while (lua_next(L, -2)) {
                if (lua_isstring(L, -1) &&
                    std::string_view(lua_tostring(L, -1)) == "PROJECTILE")
                    style.projectile_category = true;
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);
        lua_pushstring(L, "StrategicIconName");
        lua_rawget(L, -2);
        style.named_icon = lua_isstring(L, -1) && lua_strlen(L, -1) != 0;
        if (style.named_icon) style.texture_path = lua_tostring(L, -1);
        lua_pop(L, 1);
        lua_pushstring(L, "Display");
        lua_rawget(L, -2);
        if (lua_istable(L, -1)) {
            if (auto size = lua_number_field(L, -1, "StrategicIconSize")) {
                style.size = *size;
                ++authored;
            }
        }
        lua_pop(L, 2);
        eligible += style.projectile_category;
        named += style.projectile_category && style.named_icon;
        projectile_marker_styles_.emplace(entry->id, style);
    }
    spdlog::info("[ProjectileMarker] corpus projectiles={} category-eligible={} ordinary={} "
                 "size-authored={} named={}",
                 projectiles.size(), eligible, eligible - named, authored, named);
}

void OverlayRenderer::load_projectile_marker_textures(TextureCache& cache) {
    // Once for the scene. One that is missing is named and gets no other in its place. In
    // order, so that the log is always the same.
    std::map<std::string, const GPUTexture*> textures;
    for (const auto& [id, style] : projectile_marker_styles_)
        if (style.projectile_category && style.named_icon)
            textures.emplace(style.texture_path, nullptr);
    u32 resolved_files = 0, resolved_blueprints = 0, named = 0;
    for (auto& [path, texture] : textures) {
        texture = cache.get_blocking(path);
        if (texture && texture->width && texture->height) ++resolved_files;
        else spdlog::warn("[ProjectileMarker] unresolved named texture '{}'", path);
    }
    for (auto& [id, style] : projectile_marker_styles_) {
        if (!style.projectile_category || !style.named_icon) continue;
        ++named;
        const auto* t = textures.at(style.texture_path);
        if (!t || !t->width || !t->height) continue;
        style.texture = t->descriptor_set;
        style.width = t->width; style.height = t->height;
        ++resolved_blueprints;
    }
    spdlog::info("[ProjectileMarker] named-blueprints={}/{} distinct-textures={}/{} fallback=0",
        resolved_blueprints, named, resolved_files, textures.size());
}

f32 OverlayRenderer::projectile_glow_alpha(
    f32& phase, f32 dt, const PresentationSwitches& switches) {
    const f32 period = switches.projectile_glow_period;
    if (!std::isfinite(period) || period <= 0 || !std::isfinite(dt) ||
        !std::isfinite(switches.projectile_glow_min) ||
        !std::isfinite(switches.projectile_glow_max)) return 0;
    // The phase goes on by the icons that are drawn and not by the clock, and the alpha is a
    // whole byte, as in retail (Moho 0x104279a8).
    phase = phase > period ? 0.0f : phase + std::max(0.0f, dt);
    const f32 half = period * 0.5f;
    const bool descending = phase > half;
    const f32 start = descending ? switches.projectile_glow_max : switches.projectile_glow_min;
    const f32 end = descending ? switches.projectile_glow_min : switches.projectile_glow_max;
    const f32 value = start + (end-start) / half * (descending ? phase-half : phase);
    return static_cast<u8>(std::clamp(value, 0.0f, 1.0f) * 255.0f) / 255.0f;
}

std::array<f32, 2> OverlayRenderer::projectile_marker_pixels(
    const ProjectileMarkerStyle& style, f32 interface_scale, f32 icon_scale) {
    // The original's pixels are those its icons and its interface are made of, so a mark is
    // enlarged with them: in whole pixels, lest a small one be half there.
    const auto on_screen = [&](f32 size) {
        const f32 enlarged = interface_scale == 1.0f
                                 ? size : std::max(1.0f, std::round(size * interface_scale));
        return enlarged * icon_scale;
    };
    if (!style.named_icon) return {on_screen(style.size), on_screen(style.size)};
    // Half of a whole number, so a picture with an odd size loses a pixel, as in retail (exe
    // 0x00868181).
    return {on_screen((style.width >> 1) * 2.0f), on_screen((style.height >> 1) * 2.0f)};
}

const ProjectileMarkerStyle* OverlayRenderer::projectile_marker_style(
    std::string_view id) const {
    std::string key(id);
    std::transform(key.begin(), key.end(), key.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto it = projectile_marker_styles_.find(key);
    return it == projectile_marker_styles_.end() ? nullptr : &it->second;
}

void OverlayRenderer::destroy(VkDevice /*device*/, VmaAllocator /*allocator*/) {
    instances_.destroy();
    mark_buffer_.destroy();
    for (LineBatch* batch : {&solid_batch_, &dashed_batch_}) {
        batch->buffer.destroy();
        batch->lines.clear();
    }
}

bool OverlayRenderer::world_to_screen(f32 wx, f32 wy, f32 wz,
                                       const std::array<f32, 16>& vp,
                                       f32 sw, f32 sh,
                                       f32& out_x, f32& out_y) {
    f32 cx = vp[0]*wx + vp[4]*wy + vp[8]*wz  + vp[12];
    f32 cy = vp[1]*wx + vp[5]*wy + vp[9]*wz  + vp[13];
    // cz is not needed here
    f32 cw = vp[3]*wx + vp[7]*wy + vp[11]*wz + vp[15];

    if (cw <= 0.001f) return false; // behind camera

    f32 ndc_x = cx / cw;
    f32 ndc_y = cy / cw;

    // To pixels. The projection turns Y round, so -1 is the top.
    out_x = (ndc_x + 1.0f) * 0.5f * sw;
    out_y = (ndc_y + 1.0f) * 0.5f * sh;
    return true;
}

void OverlayRenderer::clear_map_paint_primitives() {
    map_paint_primitives_.clear();
    map_paint_segments_.clear();
}

void OverlayRenderer::queue_map_paint_line(
    const std::array<f32, 3>& from, const std::array<f32, 3>& to,
    const std::array<f32, 4>& color, f32 thickness) {
    map_paint_primitives_.push_back(
        {MapPaintKind::Line, from, to, 0.0f, thickness, color});
}

void OverlayRenderer::queue_map_paint_circle(
    const std::array<f32, 3>& center, f32 radius,
    const std::array<f32, 4>& color, f32 thickness) {
    map_paint_primitives_.push_back(
        {MapPaintKind::Circle, center, {}, radius, thickness, color});
}

void OverlayRenderer::queue_map_paint_rect(
    const std::array<f32, 3>& center, f32 size,
    const std::array<f32, 4>& color, f32 thickness) {
    map_paint_primitives_.push_back(
        {MapPaintKind::Rect, center, {}, size, thickness, color});
}

std::vector<LineInstance> OverlayRenderer::project_map_paint_primitives(
    const std::array<f32, 16>& vp, u32 viewport_w, u32 viewport_h) const {
    std::vector<LineInstance> result;
    result.reserve(map_paint_primitives_.size() * 4);
    const f32 sw = static_cast<f32>(viewport_w);
    const f32 sh = static_cast<f32>(viewport_h);

    // FAF paints on the ground, in ogrids, but never thinner than two pixels. Our lines are
    // made on the screen, so the width is brought there first.
    auto append = [&](const std::array<f32, 3>& a,
                      const std::array<f32, 3>& b,
                      f32 authored_thickness,
                      const std::array<f32, 4>& color) {
        f32 x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
        if (!world_to_screen(a[0], a[1], a[2], vp, sw, sh, x0, y0) ||
            !world_to_screen(b[0], b[1], b[2], vp, sw, sh, x1, y1))
            return;

        f32 thickness_px = 2.0f;
        const f32 dx = b[0] - a[0];
        const f32 dz = b[2] - a[2];
        const f32 length = std::sqrt(dx * dx + dz * dz);
        if (length > 1e-6f && authored_thickness > 0.0f) {
            const f32 nx = -dz / length;
            const f32 nz = dx / length;
            const std::array<f32, 3> mid{
                (a[0] + b[0]) * 0.5f,
                (a[1] + b[1]) * 0.5f,
                (a[2] + b[2]) * 0.5f};
            const f32 half = authored_thickness * 0.5f;
            f32 ax = 0.0f, ay = 0.0f, bx = 0.0f, by = 0.0f;
            if (world_to_screen(mid[0] + nx * half, mid[1],
                                mid[2] + nz * half, vp, sw, sh, ax, ay) &&
                world_to_screen(mid[0] - nx * half, mid[1],
                                mid[2] - nz * half, vp, sw, sh, bx, by)) {
                thickness_px = std::max(
                    2.0f, std::hypot(ax - bx, ay - by));
            }
        }
        result.push_back({x0, y0, x1, y1, thickness_px,
                          color[0], color[1], color[2], color[3], 0.0f});
    };

    constexpr u32 CIRCLE_SEGMENTS = 48;  // As many as FAF's _DrawCircle has.
    constexpr f32 TAU = 6.28318530717958647692f;
    for (const auto& primitive : map_paint_primitives_) {
        if (primitive.kind == MapPaintKind::Line) {
            append(primitive.p0, primitive.p1, primitive.thickness,
                   primitive.color);
            continue;
        }
        if (primitive.size <= 0.0f) continue;
        if (primitive.kind == MapPaintKind::Circle) {
            for (u32 i = 0; i < CIRCLE_SEGMENTS; ++i) {
                const f32 a0 = TAU * static_cast<f32>(i) /
                               static_cast<f32>(CIRCLE_SEGMENTS);
                const f32 a1 = TAU * static_cast<f32>(i + 1) /
                               static_cast<f32>(CIRCLE_SEGMENTS);
                std::array<f32, 3> p0{
                    primitive.p0[0] + std::cos(a0) * primitive.size,
                    primitive.p0[1],
                    primitive.p0[2] + std::sin(a0) * primitive.size};
                std::array<f32, 3> p1{
                    primitive.p0[0] + std::cos(a1) * primitive.size,
                    primitive.p0[1],
                    primitive.p0[2] + std::sin(a1) * primitive.size};
                append(p0, p1, primitive.thickness, primitive.color);
            }
            continue;
        }

        // `size` is from the middle to a side, as in retail's DrawRect.
        const f32 x = primitive.p0[0];
        const f32 y = primitive.p0[1];
        const f32 z = primitive.p0[2];
        const f32 s = primitive.size;
        const std::array<std::array<f32, 3>, 4> corners{{
            {x - s, y, z - s}, {x + s, y, z - s},
            {x + s, y, z + s}, {x - s, y, z + s}}};
        for (u32 i = 0; i < 4; ++i)
            append(corners[i], corners[(i + 1) % 4], primitive.thickness,
                   primitive.color);
    }
    return result;
}

void OverlayRenderer::emit_quad(f32 x, f32 y, f32 w, f32 h,
                                 f32 r, f32 g, f32 b, f32 a) {
    UIInstance inst{};
    inst.rect[0] = x; inst.rect[1] = y; inst.rect[2] = w; inst.rect[3] = h;
    inst.uv[0] = 0; inst.uv[1] = 0; inst.uv[2] = 1; inst.uv[3] = 1;
    inst.color[0] = r; inst.color[1] = g; inst.color[2] = b; inst.color[3] = a;
    add_quad(inst, white_ds_);
}

void OverlayRenderer::add_quad(const UIInstance& quad, VkDescriptorSet picture) {
    if (quad_runs_.empty() || quad_runs_.back().picture != picture)
        quad_runs_.push_back({picture, quad_count_, 0});
    ++quad_runs_.back().count;
    quads_.push_back(quad);
    ++quad_count_;
}

void OverlayRenderer::emit_text(FontAtlas& font, std::string_view text, f32 x, f32 baseline,
                                const std::array<f32, 4>& color) {
    for (size_t at = 0; at < text.size();) {
        const auto& glyph = font.glyph(utf8::next(text, at));
        if (glyph.page) // a space is in none
            add_quad({{x + glyph.x_offset, baseline + glyph.y_offset, glyph.width, glyph.height},
                      {glyph.u0, glyph.v0, glyph.u1, glyph.v1},
                      {color[0], color[1], color[2], color[3]}},
                     glyph.page);
        x += glyph.x_advance;
    }
}

void OverlayRenderer::emit_name(FontCache* fonts, std::string_view name, f32 middle, f32 bottom) {
    auto* font = fonts ? fonts->get(NAME_FONT, NAME_FONT_SIZE) : nullptr;
    if (!font) return;
    const f32 x = std::floor(middle - font->advance(name) * 0.5f);
    const f32 baseline = std::floor(bottom + font->metrics.ascent + font->metrics.descent);
    emit_text(*font, name, x + 1.0f, baseline + 1.0f, {0.0f, 0.0f, 0.0f, 1.0f});
    emit_text(*font, name, x, baseline, NAME_COLOR);
}

void OverlayRenderer::emit_to(LineBatch& batch, f32 x0, f32 y0, f32 x1, f32 y1,
                               f32 thickness, f32 r, f32 g, f32 b, f32 a,
                               f32 u_scale) {
    batch.lines.push_back({x0, y0, x1, y1, thickness, r, g, b, a, u_scale});
}

void OverlayRenderer::emit_line(f32 x0, f32 y0, f32 x1, f32 y1,
                                 f32 thickness,
                                 f32 r, f32 g, f32 b, f32 a) {
    emit_to(solid_batch_, x0, y0, x1, y1, thickness, r, g, b, a, 0.0f);
}

void OverlayRenderer::emit_dashed_line(f32 x0, f32 y0, f32 x1, f32 y1,
                                        f32 thickness,
                                        f32 r, f32 g, f32 b, f32 a,
                                        f32 u_scale) {
    emit_to(dashed_batch_, x0, y0, x1, y1, thickness, r, g, b, a, u_scale);
}

void OverlayRenderer::update(const sim::SimState& sim, const Camera& camera,
                              const std::array<f32, 16>& vp_matrix,
                              TextureCache& tex_cache,
                              u32 viewport_w, u32 viewport_h,
                              f32 dt,
                              const Frustum* frustum,
                              const map::VisibilityGrid* vis,
                              i32 player_army,
                              const RenderTransformInterpolator* render_transforms,
                              const PresentationSwitches& switches,
                              f32 framebuffer_scale, u32 under_mouse, FontCache* fonts) {
    vis = map::fog_of(vis, player_army);
    quads_.clear();
    quad_runs_.clear();
    life_bar_probes_.clear();
    quad_count_ = 0;
    solid_batch_.lines.clear();
    dashed_batch_.lines.clear();
    white_ds_ = tex_cache.fallback_descriptor();

    // The dashes move towards the goal.
    constexpr f32 DASH_SCROLL_TILES_PER_SEC = 1.5f;
    dash_scroll_ = std::fmod(dash_scroll_ + dt * DASH_SCROLL_TILES_PER_SEC, 1.0f);

    // Until its texture is there a line has no dashes.
    if (!dashed_tex_ds_) {
        if (!dashed_tex_requested_) {
            tex_cache.get(
                "/textures/ui/common/game/orderline/orderline_move.dds");
            dashed_tex_requested_ = true;
        } else {
            auto* tex = tex_cache.get(
                "/textures/ui/common/game/orderline/orderline_move.dds");
            if (tex) dashed_tex_ds_ = tex->descriptor_set;
        }
    }

    f32 sw = static_cast<f32>(viewport_w);
    f32 sh = static_cast<f32>(viewport_h);

    map_paint_segments_ = project_map_paint_primitives(
        vp_matrix, viewport_w, viewport_h);
    for (const auto& segment : map_paint_segments_) {
        emit_line(segment.x0, segment.y0, segment.x1, segment.y1,
                  segment.thickness, segment.r, segment.g, segment.b,
                  segment.a);
    }

    // Once for all units, as the icons (exe 0x00861be0).
    const bool near_enough_for_bars = target_width(camera) < switches.life_bar_lod;

    auto& registry = sim.entity_registry();
    auto presentation_position = [&](const sim::Entity& entity) {
        return render_transforms ? render_transforms->position(entity)
                                 : entity.position();
    };

    const f32 ticks = static_cast<f32>(sim.tick_count()) +
                      (render_transforms ? render_transforms->blend_fraction() : 0.0f);

    // Who has bars (exe 0x00861bcb, FAF 0x0085bfdb): the living, and not what is built inside
    // the one that is upgraded to it. Own units and allies always, others while they are in
    // sight and under the mouse, or forced. What is remembered or a blip has none, nor what its
    // carrier stands for (stowed).
    const auto may_have_bars = [&](const sim::Unit& unit) {
        if (unit.is_killed()) return false;
        const bool friendly = !map::has_fog(player_army) || unit.army() == player_army ||
                              (unit.army() >= 0 && sim.is_ally(unit.army(), player_army));
        if (!friendly) {
            const bool in_sight =
                !vis || (sim.recon_flags(&unit, static_cast<u32>(player_army)) & sim::kReconLosNow);
            if (!in_sight || !(switches.force_enemy_bars || unit.entity_id() == under_mouse))
                return false;
        }
        if (stowed(sim, unit, friendly) || (unit.carried() && !switches.attached_unit_bars)) // 0x00861c65
            return false;
        return !unit.has_unit_state("BeingUpgraded");
    };

    // The units' life bars. What joins two buildings is their scripts' beams alone (exe
    // 0x008749e0).
    registry.for_each_unit([&](const sim::Entity& entity) {
        if (entity.destroyed()) return;

        const u32 id = entity.entity_id();
        const i32 owner = entity.army();
        if (sim.recon_presentation_for(id, player_army)) return; // a blip, or remembered
        auto pos = presentation_position(entity);

        // Not in the picture.
        if (frustum && !frustum->is_sphere_visible(pos.x, pos.y, pos.z, 10.0f)) return;

        // Nothing for what the fog hides.
        if (vis) {
            const bool own_or_ally =
                owner == player_army ||
                (owner >= 0 && sim.is_ally(owner, player_army));
            const bool has_intel =
                own_or_ally
                    ? false
                    : sim.has_any_intel(&entity, static_cast<u32>(player_army));
            if (!fow_should_draw(vis, static_cast<u32>(player_army),
                                 pos.x, pos.z, own_or_ally,
                                 /*is_prop=*/false, has_intel))
                return;
        }

        // -- The life bar --
        // As in retail, all that is at a unit's bar together (exe 0x00862930, FAF 0x0085cd40).
        const f32 hp_frac = entity.max_health() > 0
            ? std::clamp(entity.health() / entity.max_health(), 0.0f, 1.0f) : 1.0f;
        const LifeBarStyle default_style;
        const LifeBarStyle* style = life_bar_style(entity.blueprint_id());
        if (!style) style = &default_style;
        if (switches.render_unit_bars && near_enough_for_bars && style->render &&
            may_have_bars(static_cast<const sim::Unit&>(entity))) {
            const f32 world_w = style->size > 0.0f
                                    ? style->size
                                    : DEFAULT_LIFE_BAR_WIDTH;
            const f32 world_h = style->height > 0.0f
                                    ? style->height
                                    : DEFAULT_LIFE_BAR_HEIGHT;
            // Below the unit as one sees it: retail takes the offset off the height in view
            // space (exe 0x00862ab6), so it goes along the camera's up.
            const f32 yaw = camera.yaw();
            const f32 pitch = camera.pitch();
            const sim::Vector3 right{std::cos(yaw), 0, -std::sin(yaw)};
            const sim::Vector3 up{-std::sin(yaw) * std::sin(pitch), std::cos(pitch),
                                  -std::cos(yaw) * std::sin(pitch)};
            const f32 drop = style->offset + GLOBAL_LIFE_BAR_OFFSET;
            const auto project = [&](f32 along, f32 above, f32& x, f32& y) {
                above -= drop;
                return world_to_screen(pos.x + right.x * along + up.x * above,
                                       pos.y + up.y * above,
                                       pos.z + right.z * along + up.z * above,
                                       vp_matrix, sw, sh, x, y);
            };
            f32 x, y, x0, y0, x1, y1, x2, y2, x3, y3;
            if (project(0, 0, x, y) && project(world_w * -0.5f, 0, x0, y0) &&
                project(world_w * 0.5f, 0, x1, y1) && project(0, world_h * -0.5f, x2, y2) &&
                project(0, world_h * 0.5f, x3, y3)) {
                const f32 bar_w = std::hypot(x1 - x0, y1 - y0);
                const f32 bar_h = std::hypot(x3 - x2, y3 - y2);
                const f32 bar_x = std::floor(x) - bar_w * 0.5f;
                const f32 bar_y = std::floor(y) - bar_h * 0.5f;
                // Black, and the value on it a pixel further in, of at least one in height (exe
                // 0x00862e07).
                const auto draw_bar = [&](f32 top, f32 value, const std::array<f32, 4>& color) {
                    emit_quad(bar_x, top, bar_w, bar_h, 0.0f, 0.0f, 0.0f, 1.0f);
                    const f32 filled = value * (bar_w - 1.0f) - 1.0f;
                    if (filled > 0.0f)
                        emit_quad(bar_x + 1.0f, top + 1.0f, filled,
                                  std::max(bar_h - 1.0f, 2.0f) - 1.0f,
                                  color[0], color[1], color[2], color[3]);
                };
                std::array<f32, 4> color{1.0f, 0.0f, 0.0f, 1.0f};
                if (hp_frac > GOOD_HEALTH_CUTOFF)
                    color = {0.0f, 1.0f, 0.0f, 1.0f};
                else if (hp_frac > BAD_HEALTH_CUTOFF)
                    color = {1.0f, 1.0f, 0.0f, 1.0f};
                draw_bar(bar_y, hp_frac, color);
                life_bar_probes_.push_back({entity.entity_id(), bar_x, bar_y,
                                            bar_w, bar_h, hp_frac, color});
                // The bars under it stand 2 pixels apart, and one that is empty is not drawn
                // (exe 0x00862e1f). Only of the viewer's own: of a stranger, and of an ally,
                // the interface has the blip, and a blip has no shield, fuel or work (exe
                // 0x005c5a80, 0x006b26c0). GetRolloverInfo says the same.
                auto lower = !map::has_fog(player_army) || owner == player_army
                                 ? lower_bars(static_cast<const sim::Unit&>(entity), ticks)
                                 : std::vector<LowerBar>{};
                f32 lowest = bar_y;
                for (const auto& bar : lower) {
                    if (bar.value <= 0) break;
                    lowest += bar_h + 2.0f;
                    draw_bar(lowest, bar.value, bar.color);
                }
                life_bar_probes_.back().lower = std::move(lower);
                // The name goes with the bars: whose have none, or from too far away, has no
                // name either (exe 0x00861c8f, 0x00862547).
                if (const auto& name = static_cast<const sim::Unit&>(entity).custom_name();
                    switches.custom_names && !name.empty()) {
                    life_bar_probes_.back().name = name;
                    emit_name(fonts, name, bar_x + bar_w * 0.5f, lowest + bar_h);
                }
            }
        }
    });

    // There are no lines or flashes of ours for work, shots or deaths. Beams, emitters and
    // explosions are made by the shipped scripts and drawn in the scene.

    // To the card.
    instances_.write(fi_, std::span<const UIInstance>(quads_));
    for (LineBatch* batch : {&solid_batch_, &dashed_batch_})
        batch->buffer.write(fi_, std::span<const LineInstance>(batch->lines));

    shots_found_ = false;
    marks_.clear();
    mark_runs_.clear();
    mark_views_.clear();
    projectile_marker_probes_.clear();
    add_projectile_view(sim, camera, vp_matrix, viewport_w, viewport_h, framebuffer_scale,
                        dt, vis, player_army, render_transforms, switches);
}

void OverlayRenderer::find_shots(const sim::SimState& sim, const map::VisibilityGrid* vis,
                                 i32 player_army, const RenderTransformInterpolator* transforms,
                                 const PresentationSwitches& switches) {
    vis = map::fog_of(vis, player_army);
    shots_found_ = true;
    shots_.clear();
    sim.entity_registry().for_each_other([&](const sim::Entity& entity) {
        if (!entity.is_projectile() || entity.destroyed() ||
            entity_presentation_hidden(entity)) return;
        const auto* style = projectile_marker_style(entity.blueprint_id());
        if (!style || !style->projectile_category) return;
        if (style->named_icon) {
            if (!switches.render_projectile_icons || !style->texture ||
                !style->width || !style->height) return;
        } else if (!std::isfinite(style->size) || style->size <= 0 || entity.army() < 0) return;
        const auto pos = transforms ? transforms->position(entity) : entity.position();
        const auto& projectile = static_cast<const sim::Projectile&>(entity);
        if (vis && entity.army() != player_army &&
            !vis->has_layer_vision(pos.x, pos.z, static_cast<u32>(player_army),
                                   projectile.in_water)) return;
        std::array<f32, 3> color{1, 1, 0};
        if (style->named_icon) {
            color = {1, 1, 1};
        } else if (!switches.force_weapons_yellow) {
            color = army_color(sim, entity.army(), 1.0f);
        }
        shots_.push_back({entity.entity_id(), pos, style, color});
    });
}

// The marks of shots, in every view there is, the minimap too, and nearly the last of all (exe
// 0x00867d90). They come on top of the shots themselves. All that is asked of the view is its
// zoom.
u32 OverlayRenderer::add_projectile_view(
    const sim::SimState& sim, const Camera& camera, const std::array<f32, 16>& vp_matrix,
    u32 viewport_w, u32 viewport_h, f32 pixel_scale, std::optional<f32> glow_dt,
    const map::VisibilityGrid* vis, i32 player_army,
    const RenderTransformInterpolator* transforms, const PresentationSwitches& switches) {
    MarkView view{static_cast<u32>(mark_runs_.size()), 0};
    const u32 index = static_cast<u32>(mark_views_.size());
    if (switches.draws_ui() && camera.distance() >= switches.strategic_projectile_lod) {
        // Where they are and who sees them is the same in every view.
        if (!shots_found_) find_shots(sim, vis, player_army, transforms, switches);
        const f32 sw = static_cast<f32>(viewport_w), sh = static_cast<f32>(viewport_h);
        const f32 scale = pixel_scale > 0 ? pixel_scale : 1.0f;
        for (const auto& shot : shots_) {
            f32 x = 0, y = 0;
            if (!world_to_screen(shot.at.x, shot.at.y, shot.at.z, vp_matrix, sw, sh, x, y) ||
                x < 0 || y < 0 || x >= sw || y >= sh) continue;
            // In the middle of a pixel of the screen, as retail has it (floor and a half, exe
            // 0x008682e7).
            x = (std::floor(x * scale) + 0.5f) / scale;
            y = (std::floor(y * scale) + 0.5f) / scale;
            const auto [pixels_w, pixels_h] = projectile_marker_pixels(
                *shot.style, scale, switches.projectile_icon_scale);
            const f32 w = pixels_w / scale, h = pixels_h / scale;
            const bool named = shot.style->named_icon;
            const bool glow = glow_dt && named && switches.render_projectile_glow;
            const VkDescriptorSet texture = named ? shot.style->texture : white_ds_;
            const u32 first = static_cast<u32>(marks_.size());
            const auto quad = [&](const std::array<f32, 3>& c, f32 a) {
                marks_.push_back({{x - w * 0.5f, y - h * 0.5f, w, h}, {0, 0, 1, 1},
                                  {c[0], c[1], c[2], a}});
            };
            quad(shot.color, 1.0f);
            const f32 alpha =
                glow ? projectile_glow_alpha(projectile_glow_phase_, *glow_dt, switches) : 0;
            if (glow) quad({0, 0, 0}, alpha);
            // Those of one picture that follow each other are drawn together.
            if (!glow && mark_runs_.size() > view.first && !mark_runs_.back().glow &&
                mark_runs_.back().texture == texture)
                ++mark_runs_.back().count;
            else
                mark_runs_.push_back({texture, first, 1, glow});
            projectile_marker_probes_.push_back(
                {shot.entity_id, x, y, pixels_w, pixels_h, alpha, named, index});
        }
    }
    view.count = static_cast<u32>(mark_runs_.size()) - view.first;
    mark_views_.push_back(view);
    if (view.count) mark_buffer_.write(fi_, std::span<const UIInstance>(marks_));
    return index;
}

void OverlayRenderer::render(VkCommandBuffer cmd, VkPipelineLayout layout,
                              const UIViewport& view) {
    if (quad_count_ == 0 || !white_ds_) return;

    // As in the interface's own pipeline.
    f32 push[2] = {view.push_w(), view.push_h()};
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT, 0,
                       sizeof(f32) * 2, push);

    VkRect2D scissor = view.full_scissor();
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    VkBuffer buf = instances_.buffer(fi_);
    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &buf, &offset);

    for (const auto& run : quad_runs_) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                layout, 0, 1, &run.picture, 0, nullptr);
        cmd_draw(cmd, 6, instances_.fitting(fi_, run.first, run.count), 0, run.first);
    }
}

void OverlayRenderer::render_projectiles(VkCommandBuffer cmd, VkPipeline base,
    VkPipeline glow, VkPipelineLayout layout, const UIViewport& view, u32 index) {
    if (index >= mark_views_.size() || !mark_views_[index].count || !base) return;
    const f32 push[] = {view.push_w(), view.push_h()};
    const auto scissor = view.full_scissor();
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    const VkBuffer buffer = mark_buffer_.buffer(fi_);
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &buffer, &offset);
    const auto draw = [&](VkPipeline pipeline, u32 first, u32 count) {
        count = mark_buffer_.fitting(fi_, first, count);
        if (!count) return;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(push), push);
        cmd_draw(cmd, 6, count, 0, first);
    };
    const auto runs = std::span(mark_runs_)
                          .subspan(mark_views_[index].first, mark_views_[index].count);
    for (const auto& run : runs) {
        if (!run.texture) continue;
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout,
                                0, 1, &run.texture, 0, nullptr);
        draw(base, run.first, run.count);
        if (run.glow && glow) draw(glow, run.first + 1, 1);
    }
}

void OverlayRenderer::render_lines(VkCommandBuffer cmd,
                                    VkPipelineLayout layout,
                                    const UIViewport& view) {
    const u32 solid =
        solid_batch_.buffer.fitting(fi_, 0, line_count());
    const u32 dashed =
        dashed_batch_.buffer.fitting(fi_, 0, dashed_count());
    if (solid == 0 && dashed == 0) return;

    // The same, and how far the dashes have moved.
    f32 push[3] = {view.push_w(), view.push_h(), dash_scroll_};
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT, 0,
                       sizeof(f32) * 3, push);

    VkRect2D scissor = view.full_scissor();
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    // Lines of one kind that lie over each other must not be drawn twice, so each pixel is
    // marked in the stencil. Each kind has a number of its own, or one would cut holes into the
    // other.

    // 1. Without dashes.
    if (solid > 0 && white_ds_) {
        vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 1);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                layout, 0, 1, &white_ds_, 0, nullptr);
        VkBuffer buf = solid_batch_.buffer.buffer(fi_);
        VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &buf, &offset);
        cmd_draw(cmd, 6, solid, 0, 0);
    }

    // 2. With dashes.
    if (dashed > 0) {
        VkDescriptorSet ds = dashed_tex_ds_ ? dashed_tex_ds_ : white_ds_;
        if (ds) {
            vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 2);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    layout, 0, 1, &ds, 0, nullptr);
            VkBuffer buf = dashed_batch_.buffer.buffer(fi_);
            VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &buf, &offset);
            cmd_draw(cmd, 6, dashed, 0, 0);
        }
    }
}

} // namespace osc::renderer
