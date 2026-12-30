#include "renderer/strategic_icon_renderer.hpp"
#include "renderer/draw_counter.hpp"

#include "blueprints/blueprint_store.hpp"
#include "core/color.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "renderer/army_colors.hpp"
#include "renderer/camera.hpp"
#include "renderer/dds_decode.hpp"
#include "renderer/texture_cache.hpp"
#include "renderer/unit_renderer.hpp"
#include "renderer/render_transform.hpp"
#include "sim/entity.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "vfs/virtual_file_system.hpp"

#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
}

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <set>
#include <unordered_map>

namespace osc::renderer {

namespace {

constexpr const char* STRATEGIC_ICON_DIR =
    "/textures/ui/common/game/strategicicons/";

// The pictures for mass and hydrocarbon, in the order of sim::ResourceDeposit::Type.
constexpr std::array<std::string_view, 2> RESOURCE_ICON_PATHS = {
    "/env/common/splats/mass_strategic.dds",
    "/env/common/splats/hydrocarbon_strategic.dds",
};

int absolute_index(lua_State* L, int index) {
    return index > 0 ? index : lua_gettop(L) + index + 1;
}

std::optional<std::string> lua_string_field(lua_State* L, int table,
                                            const char* field) {
    table = absolute_index(L, table);
    lua_pushstring(L, field);
    lua_rawget(L, table);
    std::optional<std::string> result;
    if (lua_type(L, -1) == LUA_TSTRING && lua_strlen(L, -1) > 0)
        result = lua_tostring(L, -1);
    lua_pop(L, 1);
    return result;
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

/// Under Display.Mesh, under Mesh or at the top, as the loader has left it.
f32 read_icon_fade(lua_State* L, int bp) {
    bp = absolute_index(L, bp);

    auto from_mesh = [&](int owner) -> std::optional<f32> {
        owner = absolute_index(L, owner);
        lua_pushstring(L, "Mesh");
        lua_rawget(L, owner);
        std::optional<f32> result;
        if (lua_istable(L, -1))
            result = lua_number_field(L, -1, "IconFadeInZoom");
        lua_pop(L, 1);
        return result;
    };

    lua_pushstring(L, "Display");
    lua_rawget(L, bp);
    if (lua_istable(L, -1)) {
        if (auto value = from_mesh(-1)) {
            lua_pop(L, 1);
            return *value;
        }
    }
    lua_pop(L, 1);

    if (auto value = from_mesh(bp)) return *value;
    if (auto value = lua_number_field(L, bp, "IconFadeInZoom")) return *value;

    // 0 without a value (Moho 0x101063c9).
    return StrategicIconRenderer::DEFAULT_UNIT_FADE_IN_ZOOM;
}

/// The strings in table `name` of a shipped module, or in table `inner` of that one, by their
/// keys. Empty, and said so in the log, where there is no such module or table.
std::unordered_map<std::string, std::string> module_strings(lua_State* L, const char* module,
                                                            const char* name,
                                                            const char* inner = nullptr) {
    std::unordered_map<std::string, std::string> out;
    if (!L) return out;
    const int top = lua_gettop(L);
    lua_pushstring(L, "import");
    lua_rawget(L, LUA_GLOBALSINDEX);
    lua_pushstring(L, module);
    const char* why = "it has no such table";
    if (!lua_isfunction(L, -2)) {
        why = "there is no import";
    } else if (lua_pcall(L, 1, 1, 0) != 0) {
        why = lua_isstring(L, -1) ? lua_tostring(L, -1) : "it failed";
    } else if (lua_istable(L, -1)) {
        lua_pushstring(L, name);
        lua_rawget(L, -2); // a module looks among the globals for what it has not
        if (inner && lua_istable(L, -1)) {
            lua_pushstring(L, inner);
            lua_rawget(L, -2);
        }
        if (lua_istable(L, -1)) {
            const int table = lua_gettop(L);
            for (lua_pushnil(L); lua_next(L, table) != 0; lua_pop(L, 1))
                if (lua_type(L, -2) == LUA_TSTRING && lua_type(L, -1) == LUA_TSTRING)
                    out.emplace(lua_tostring(L, -2), lua_tostring(L, -1));
        }
    }
    if (out.empty())
        spdlog::warn("[StrategicIcon] nothing read of {} in {}: {}", inner ? inner : name, module, why);
    lua_settop(L, top);
    return out;
}

/// By whether it can move and the layer it is on (exe 0x008627c0).
UnknownKind unknown_kind(const sim::BlipSnapshot& blip) {
    if (!blip.mobile) return UnknownKind::Structure;
    if (blip.layer & 0x0E) return UnknownKind::Naval; // Seabed, Sub, Water
    return blip.layer & 0x10 ? UnknownKind::Air : UnknownKind::Land;
}

bool blueprint_is_structure(lua_State* L, int bp) {
    bp = absolute_index(L, bp);
    bool structure = true;
    lua_pushstring(L, "Physics");
    lua_rawget(L, bp);
    if (lua_istable(L, -1)) {
        if (auto motion = lua_string_field(L, -1, "MotionType"))
            structure = motion->empty() || *motion == "RULEUMT_None";
    }
    lua_pop(L, 1);
    return structure;
}

bool blueprint_flies(lua_State* L, int bp) {
    const int top = lua_gettop(L);
    lua_pushstring(L, "Air");
    lua_rawget(L, bp);
    bool flies = false;
    if (lua_istable(L, -1)) {
        lua_pushstring(L, "CanFly");
        lua_rawget(L, -2);
        flies = lua_toboolean(L, -1) != 0;
    }
    lua_settop(L, top);
    return flies;
}

/// Our own simple shapes are in middle grey, because that is what takes the team's colour.
constexpr u8 PROCEDURAL_PLATE = 128;

void draw_circle(u8* pixels, u32 atlas_w, u32 atlas_h,
                 u32 cx, u32 cy, u32 radius) {
    const i32 r2 = static_cast<i32>(radius * radius);
    const i32 icx = static_cast<i32>(cx);
    const i32 icy = static_cast<i32>(cy);
    for (i32 dy = -static_cast<i32>(radius);
         dy <= static_cast<i32>(radius); ++dy) {
        for (i32 dx = -static_cast<i32>(radius);
             dx <= static_cast<i32>(radius); ++dx) {
            if (dx * dx + dy * dy > r2) continue;
            const i32 px = icx + dx;
            const i32 py = icy + dy;
            if (px < 0 || py < 0 || static_cast<u32>(px) >= atlas_w ||
                static_cast<u32>(py) >= atlas_h)
                continue;
            const u32 index =
                (static_cast<u32>(py) * atlas_w + static_cast<u32>(px)) * 4;
            pixels[index + 0] = PROCEDURAL_PLATE;
            pixels[index + 1] = PROCEDURAL_PLATE;
            pixels[index + 2] = PROCEDURAL_PLATE;
            pixels[index + 3] = 255;
        }
    }
}

void draw_polygon(u8* pixels, u32 atlas_w, u32 atlas_h,
                  const f32 vertices[][2], u32 count) {
    f32 min_y = vertices[0][1];
    f32 max_y = vertices[0][1];
    for (u32 i = 1; i < count; ++i) {
        min_y = std::min(min_y, vertices[i][1]);
        max_y = std::max(max_y, vertices[i][1]);
    }
    const i32 y0 = std::max(0, static_cast<i32>(min_y));
    const i32 y1 = std::min(static_cast<i32>(atlas_h) - 1,
                            static_cast<i32>(max_y));
    for (i32 y = y0; y <= y1; ++y) {
        const f32 fy = static_cast<f32>(y) + 0.5f;
        f32 min_x = 1e6f;
        f32 max_x = -1e6f;
        for (u32 i = 0; i < count; ++i) {
            const u32 j = (i + 1) % count;
            const f32 ay = vertices[i][1];
            const f32 by = vertices[j][1];
            if ((ay <= fy && by > fy) || (by <= fy && ay > fy)) {
                const f32 t = (fy - ay) / (by - ay);
                const f32 x = vertices[i][0] +
                              t * (vertices[j][0] - vertices[i][0]);
                min_x = std::min(min_x, x);
                max_x = std::max(max_x, x);
            }
        }
        const i32 x0 = std::max(0, static_cast<i32>(min_x));
        const i32 x1 = std::min(static_cast<i32>(atlas_w) - 1,
                                static_cast<i32>(max_x));
        for (i32 x = x0; x <= x1; ++x) {
            const u32 index =
                (static_cast<u32>(y) * atlas_w + static_cast<u32>(x)) * 4;
            pixels[index + 0] = PROCEDURAL_PLATE;
            pixels[index + 1] = PROCEDURAL_PLATE;
            pixels[index + 2] = PROCEDURAL_PLATE;
            pixels[index + 3] = 255;
        }
    }
}

/// One icon into its cell. The colours are needed: black for the outline and the sign, grey for
/// the plate, white for the pin, and by them the shader knows what takes the team's colour. The
/// alpha is only the outline.
bool blit_retail_icon(u8* pixels, u32 atlas_w, u32 atlas_h,
                      u32 cell_x, u32 cell_y, u32 cell_size,
                      vfs::VirtualFileSystem* vfs, const std::string& path) {
    if (!vfs) return false;
    auto data = vfs->read_file(path);
    if (!data || data->size() < 128) return false;
    const u8* d = reinterpret_cast<const u8*>(data->data());
    auto read_u32 = [](const u8* p) -> u32 {
        return u32(p[0]) | (u32(p[1]) << 8) | (u32(p[2]) << 16) |
               (u32(p[3]) << 24);
    };
    const u32 height = read_u32(d + 12);
    const u32 width = read_u32(d + 16);
    if (width == 0 || height == 0 || width > 256 || height > 256)
        return false;

    std::vector<u8> rgba;
    if (std::memcmp(d + 84, "DXT5", 4) == 0) {
        if ((width % 4) || (height % 4)) return false;
        const size_t mip0 =
            static_cast<size_t>(width / 4) * (height / 4) * 16;
        if (data->size() < 128 + mip0) return false;
        rgba = decode_bc3_to_rgba(d + 128, width, height);
    } else {
        // FAF has three icons without compression (A1R5G5B5).
        const u32 pixel_flags = read_u32(d + 80);
        const u32 bits = read_u32(d + 88);
        const u32 alpha_mask = read_u32(d + 104);
        const bool argb1555 = (pixel_flags & 0x40u) != 0 && bits == 16 &&
                              alpha_mask == 0x8000u;
        const size_t mip0 = static_cast<size_t>(width) * height * 2;
        if (!argb1555 || data->size() < 128 + mip0) return false;
        rgba.resize(static_cast<size_t>(width) * height * 4);
        for (size_t i = 0; i < static_cast<size_t>(width) * height; ++i) {
            const u16 pixel = static_cast<u16>(d[128 + i * 2]) |
                              (static_cast<u16>(d[128 + i * 2 + 1]) << 8);
            // 5 bits a colour, brought to 8.
            rgba[i * 4 + 0] = static_cast<u8>(((pixel >> 10) & 31) * 255 / 31);
            rgba[i * 4 + 1] = static_cast<u8>(((pixel >> 5) & 31) * 255 / 31);
            rgba[i * 4 + 2] = static_cast<u8>((pixel & 31) * 255 / 31);
            rgba[i * 4 + 3] = (pixel & alpha_mask) ? 255 : 0;
        }
    }
    if (rgba.size() < static_cast<size_t>(width) * height * 4) return false;

    // As large as the file is, because icons are drawn so.
    if (width > cell_size || height > cell_size) return false;
    const u32 draw_w = width;
    const u32 draw_h = height;
    const u32 off_x = (cell_size - draw_w) / 2;
    const u32 off_y = (cell_size - draw_h) / 2;

    for (u32 y = 0; y < cell_size; ++y) {
        for (u32 x = 0; x < cell_size; ++x) {
            u8 rgb[3] = {0, 0, 0};
            u8 alpha = 0;
            if (x >= off_x && x < off_x + draw_w &&
                y >= off_y && y < off_y + draw_h) {
                const u32 sx = x - off_x;
                const u32 sy = y - off_y;
                const size_t src = (static_cast<size_t>(sy) * width + sx) * 4;
                rgb[0] = rgba[src + 0];
                rgb[1] = rgba[src + 1];
                rgb[2] = rgba[src + 2];
                alpha = rgba[src + 3];
            }
            const u32 dx = cell_x + x;
            const u32 dy = cell_y + y;
            if (dx >= atlas_w || dy >= atlas_h) continue;
            const u32 dst = (dy * atlas_w + dx) * 4;
            pixels[dst + 0] = rgb[0];
            pixels[dst + 1] = rgb[1];
            pixels[dst + 2] = rgb[2];
            pixels[dst + 3] = alpha;
        }
    }
    return true;
}

std::optional<std::array<u16, 2>> dds_extent(
    vfs::VirtualFileSystem* vfs, const std::string& path) {
    if (!vfs) return std::nullopt;
    const auto data = vfs->read_file(path);
    if (!data || data->size() < 128) return std::nullopt;
    const auto* d = reinterpret_cast<const u8*>(data->data());
    const auto read_u32 = [](const u8* p) -> u32 {
        return u32(p[0]) | (u32(p[1]) << 8) | (u32(p[2]) << 16) |
               (u32(p[3]) << 24);
    };
    const u32 height = read_u32(d + 12);
    const u32 width = read_u32(d + 16);
    if (width == 0 || height == 0 || width > 65535 || height > 65535)
        return std::nullopt;
    return std::array<u16, 2>{static_cast<u16>(width),
                              static_cast<u16>(height)};
}

constexpr size_t state_index(StrategicIconState state) {
    return static_cast<size_t>(state);
}

constexpr std::array<std::string_view,
                     static_cast<size_t>(StrategicIconState::COUNT)>
    STATE_SUFFIXES{"rest", "over", "selected", "selectedover"};

} // namespace

void StrategicIconRenderer::init(VkDevice /*device*/, VmaAllocator allocator) {
    instances_.init(allocator, "Strategic icons", sizeof(UIInstance), 8192);
}

void StrategicIconRenderer::destroy(VkDevice /*device*/, VmaAllocator /*allocator*/) {
    instances_.destroy();
    atlas_ready_ = false;
}

std::string StrategicIconRenderer::normalize_blueprint_id(std::string_view id) {
    std::string result(id);
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return result;
}

std::string StrategicIconRenderer::resolve_texture_path(
    std::string_view icon_name, StrategicIconState state) {
    if (icon_name.empty()) return {};
    std::string name(icon_name);
    const bool literal_path = name.find('/') != std::string::npos ||
                              name.find('\\') != std::string::npos;
    if (literal_path) {
        std::string path = vfs::VirtualFileSystem::normalize(name);
        if (state != StrategicIconState::Rest) {
            constexpr std::string_view REST = "_rest.dds";
            if (path.size() >= REST.size() &&
                path.compare(path.size() - REST.size(), REST.size(), REST) == 0) {
                path.replace(path.size() - REST.size(), REST.size(),
                             "_" + std::string(STATE_SUFFIXES[state_index(state)]) +
                                 ".dds");
            }
        }
        return path;
    }
    return vfs::VirtualFileSystem::normalize(
        std::string(STRATEGIC_ICON_DIR) + name + "_" +
        std::string(STATE_SUFFIXES[state_index(state)]) + ".dds");
}

bool StrategicIconRenderer::fade_threshold_reached(f32 lod_metric,
                                                    f32 fade_in_zoom,
                                                    f32 camera_max_zoom) {
    if (!std::isfinite(lod_metric) || !std::isfinite(fade_in_zoom) ||
        !std::isfinite(camera_max_zoom))
        return false;
    // Both are widths of the view.
    const f32 threshold = std::min(fade_in_zoom, camera_max_zoom * MAX_ZOOM_SHARE);
    return lod_metric >= threshold;
}

bool StrategicIconRenderer::resource_threshold_reached(f32 lod_metric) {
    return std::isfinite(lod_metric) && lod_metric > RESOURCE_LOD_CUTOFF;
}

void StrategicIconRenderer::build_catalog(
    const blueprints::BlueprintStore& store, lua_State* L,
    vfs::VirtualFileSystem* vfs) {
    blueprint_icons_.clear();
    atlas_cells_.clear();
    atlas_stats_ = {};
    fade_zoom_counts_.clear();
    atlas_ready_ = false;
    resource_cells_.fill(std::numeric_limits<u32>::max());
    resource_cells_ready_.fill(false);

    std::unordered_map<std::string, u32> cells_by_path;
    const auto add_cell = [&](const std::string& path,
                              ProceduralIconShape procedural) -> u32 {
        if (const auto it = cells_by_path.find(path); it != cells_by_path.end())
            return it->second;
        u16 width = 16;
        u16 height = 16;
        if (const auto extent = dds_extent(vfs, path)) {
            width = (*extent)[0];
            height = (*extent)[1];
        }
        const u32 cell = static_cast<u32>(atlas_cells_.size());
        atlas_cells_.push_back({path, procedural, width, height});
        cells_by_path.emplace(path, cell);
        return cell;
    };

    // A unit without a name for its icon has one of the general ones. If one for a state is
    // missing, that at rest is used.
    for (size_t s = 0; s < state_index(StrategicIconState::COUNT); ++s) {
        const auto state = static_cast<StrategicIconState>(s);
        const std::string land =
            resolve_texture_path("icon_land_generic", state);
        const std::string structure =
            resolve_texture_path("icon_structure_generic", state);
        land_fallback_cells_[s] =
            add_cell(land, ProceduralIconShape::Mobile);
        structure_fallback_cells_[s] =
            add_cell(structure, ProceduralIconShape::Structure);
    }

    // The pictures and the colour of what nobody has looked at are the scripts' (exe
    // 0x008643e0, 0x0050d740). Without them: the generic family above, and grey.
    const auto generic = module_strings(L, "/lua/ui/game/strategicIcons.lua", "GenericIcons");
    static constexpr std::array<std::string_view, static_cast<size_t>(UnknownKind::COUNT)>
        KINDS{"Structure", "Land", "Naval", "Air"};
    for (size_t kind = 0; kind < KINDS.size(); ++kind)
        for (size_t over = 0; over < 2; ++over) {
            const auto it = generic.find(std::string(KINDS[kind]) + (over ? "HL" : ""));
            const bool structure = kind == 0;
            unknown_cells_[kind][over] =
                it != generic.end()
                    ? add_cell(vfs::VirtualFileSystem::normalize(it->second),
                               structure ? ProceduralIconShape::Structure
                                         : ProceduralIconShape::Mobile)
                    : (structure ? structure_fallback_cells_ : land_fallback_cells_)[over];
        }
    const auto colors = module_strings(L, "/lua/GameColors.lua", "GameColors");
    const auto color = colors.find("UnidentifiedColor");
    const auto rgba = core::color_components(
        (color != colors.end() ? core::decode_color(color->second) : std::nullopt)
            .value_or(0xFF808080));
    unknown_color_ = {rgba[0], rgba[1], rgba[2]};

    // Friend and foe, exe 0x00861012.
    const auto relations = module_strings(L, "/lua/GameColors.lua", "GameColors", "TeamColorMode");
    static constexpr std::array<const char*, RelationCount> RELATIONS{"Self", "Neutral", "Ally", "Enemy"};
    for (size_t i = 0; i < RELATIONS.size(); ++i) {
        const auto named = relations.find(RELATIONS[i]);
        const auto argb = named != relations.end() ? core::decode_color(named->second) : std::nullopt;
        relation_colors_[i].reset();
        if (!argb) continue;
        const auto c = core::color_components(*argb);
        relation_colors_[i] = {c[0], c[1], c[2]};
    }

    // If the picture of a deposit is missing nothing is drawn for it.
    for (size_t i = 0; i < RESOURCE_ICON_PATHS.size(); ++i) {
        const std::string path = vfs::VirtualFileSystem::normalize(
            RESOURCE_ICON_PATHS[i]);
        const auto extent = dds_extent(vfs, path);
        if (!extent || (*extent)[0] > ICON_CELL_SIZE ||
            (*extent)[1] > ICON_CELL_SIZE) {
            spdlog::warn("[ResourceIcon] missing/invalid authored texture '{}'",
                         path);
            continue;
        }
        resource_cells_[i] = add_cell(path, ProceduralIconShape::Generic);
        resource_cells_ready_[i] = true;
        atlas_stats_.resource_textures_resolved++;
    }

    // The marks under what a mission's objective is about, as SimObjectives.lua names them.
    underlay_cells_.clear();
    for (const char* name : {"icon_objective_primary", "icon_objective_secondary"}) {
        const std::string path = resolve_texture_path(name, StrategicIconState::Rest);
        const auto extent = dds_extent(vfs, path);
        if (extent && (*extent)[0] <= ICON_CELL_SIZE && (*extent)[1] <= ICON_CELL_SIZE)
            underlay_cells_.emplace(name, add_cell(path, ProceduralIconShape::Generic));
    }

    struct Pending {
        std::string id;
        std::string name;
        std::array<std::string,
                   static_cast<size_t>(StrategicIconState::COUNT)> paths{};
        std::array<bool, static_cast<size_t>(StrategicIconState::COUNT)>
            exists{};
        std::array<std::array<u16, 2>,
                   static_cast<size_t>(StrategicIconState::COUNT)> extents{};
        f32 fade = 0.0f;
        bool declared = false;
        bool structure = false;
        bool important = false;
        bool flies = false;
    };
    std::vector<Pending> pending;
    std::set<std::string> declared_names;
    std::set<std::string> declared_rest_paths;
    std::set<std::string> existing_rest_paths;
    std::set<std::string> missing_rest_paths;
    std::array<std::set<std::array<u16, 2>>,
               static_cast<size_t>(StrategicIconState::COUNT)> state_extents;

    const auto entries = store.get_all(blueprints::BlueprintType::Unit);
    pending.reserve(entries.size());
    atlas_stats_.unit_blueprints = static_cast<u32>(entries.size());

    for (const blueprints::BlueprintEntry* entry : entries) {
        if (!entry || !L) continue;
        const int base = lua_gettop(L);
        store.push_lua_table(*entry, L);
        if (!lua_istable(L, -1)) {
            lua_settop(L, base);
            continue;
        }
        const int bp = lua_gettop(L);
        Pending item;
        item.id = entry->id;
        item.fade = read_icon_fade(L, bp);
        fade_zoom_counts_[item.fade]++;
        item.structure = blueprint_is_structure(L, bp);
        // A byte in the original, 0 where the blueprint says nothing (exe 0x00518910).
        item.important = lua_number_field(L, bp, "StrategicIconSortPriority").value_or(0) < 65;
        item.flies = blueprint_flies(L, bp);
        if (auto name = lua_string_field(L, bp, "StrategicIconName")) {
            item.name = *name;
            item.declared = true;
            declared_names.insert(item.name);
            for (size_t s = 0; s < state_index(StrategicIconState::COUNT); ++s) {
                const auto state = static_cast<StrategicIconState>(s);
                item.paths[s] = resolve_texture_path(*name, state);
                const auto extent = dds_extent(vfs, item.paths[s]);
                item.exists[s] = extent.has_value() && (*extent)[0] <= ICON_CELL_SIZE &&
                                 (*extent)[1] <= ICON_CELL_SIZE;
                if (extent) item.extents[s] = *extent;
                if (item.exists[s]) {
                    atlas_stats_.state_texture_counts[s]++;
                    state_extents[s].insert(item.extents[s]);
                }
            }
            declared_rest_paths.insert(item.paths[state_index(
                StrategicIconState::Rest)]);
            (item.exists[state_index(StrategicIconState::Rest)]
                 ? existing_rest_paths
                 : missing_rest_paths)
                .insert(item.paths[state_index(StrategicIconState::Rest)]);
            atlas_stats_.declared_blueprints++;
            if (!item.exists[state_index(StrategicIconState::Rest)])
                atlas_stats_.missing_texture_blueprints++;
        } else {
            atlas_stats_.no_name_blueprints++;
        }
        pending.push_back(std::move(item));
        lua_settop(L, base);
    }

    atlas_stats_.distinct_declared_names =
        static_cast<u32>(declared_names.size());
    atlas_stats_.distinct_texture_paths =
        static_cast<u32>(declared_rest_paths.size());
    atlas_stats_.distinct_resolved_textures =
        static_cast<u32>(existing_rest_paths.size());
    atlas_stats_.distinct_missing_textures =
        static_cast<u32>(missing_rest_paths.size());
    for (size_t s = 0; s < state_extents.size(); ++s)
        atlas_stats_.state_distinct_extent_counts[s] =
            static_cast<u32>(state_extents[s].size());

    for (const Pending& item : pending) {
        if (!item.declared) continue;
        for (size_t s = 0; s < item.paths.size(); ++s) {
            if (item.exists[s])
                add_cell(item.paths[s], ProceduralIconShape::Generic);
        }
    }

    for (const Pending& item : pending) {
        BlueprintStrategicIcon icon;
        icon.requested_name = item.name;
        icon.fade_in_zoom = item.fade;
        icon.important = item.important;
        icon.flies = item.flies;
        icon.declared_name = item.declared;
        if (!item.declared) {
            for (size_t s = 0; s < icon.states.size(); ++s) {
                const u32 cell = item.structure ? structure_fallback_cells_[s]
                                                : land_fallback_cells_[s];
                const AtlasCell& atlas_cell = atlas_cells_[cell];
                icon.states[s] = {atlas_cell.texture_path, cell,
                                  atlas_cell.width, atlas_cell.height,
                                  vfs && vfs->file_exists(atlas_cell.texture_path)};
            }
            icon.has_picture = true;
        } else {
            const size_t rest = state_index(StrategicIconState::Rest);
            for (size_t s = 0; s < icon.states.size(); ++s) {
                const size_t source = item.exists[s] ? s : rest;
                if (item.exists[source]) {
                    icon.states[s] = {item.paths[source],
                                      cells_by_path.at(item.paths[source]),
                                      item.extents[source][0],
                                      item.extents[source][1], true};
                } else {
                    const u32 cell = item.structure
                                         ? structure_fallback_cells_[s]
                                         : land_fallback_cells_[s];
                    const AtlasCell& atlas_cell = atlas_cells_[cell];
                    icon.states[s] = {atlas_cell.texture_path, cell,
                                      atlas_cell.width, atlas_cell.height,
                                      false};
                }
            }
            icon.has_picture = item.exists[rest];
        }
        const auto& rest_image = icon.states[state_index(StrategicIconState::Rest)];
        icon.texture_path = rest_image.texture_path;
        icon.cell_index = rest_image.cell_index;
        icon.texture_exists = rest_image.texture_exists;
        blueprint_icons_.emplace(normalize_blueprint_id(item.id),
                                 std::move(icon));
    }

    atlas_stats_.atlas_cells = static_cast<u32>(atlas_cells_.size());
    const u32 rows = std::max<u32>(1, (atlas_stats_.atlas_cells + ATLAS_COLS - 1) /
                                         ATLAS_COLS);
    atlas_w_ = ATLAS_COLS * ICON_CELL_SIZE;
    atlas_h_ = rows * ICON_CELL_SIZE;

    spdlog::info(
        "[StrategicIcon] corpus units={} declared={} no-name={} distinct "
        "names={} paths={} resolved={} missing={} missing-blueprints={}",
        atlas_stats_.unit_blueprints, atlas_stats_.declared_blueprints,
        atlas_stats_.no_name_blueprints,
        atlas_stats_.distinct_declared_names,
        atlas_stats_.distinct_texture_paths,
        atlas_stats_.distinct_resolved_textures,
        atlas_stats_.distinct_missing_textures,
        atlas_stats_.missing_texture_blueprints);
    for (const auto& [zoom, count] : fade_zoom_counts_)
        spdlog::info("[StrategicIcon] fade zoom {}: {} unit blueprints",
                     zoom, count);
    for (const std::string& path : missing_rest_paths)
        spdlog::warn("[StrategicIcon] missing authored texture '{}' — its "
                     "units have no icon", path);
}

void StrategicIconRenderer::draw_icon_shape(
    u8* pixels, u32 atlas_w, u32 atlas_h, u32 cell_x, u32 cell_y,
    u32 cell_size, ProceduralIconShape shape) {
    const f32 cx = static_cast<f32>(cell_x) + cell_size * 0.5f;
    const f32 cy = static_cast<f32>(cell_y) + cell_size * 0.5f;
    const f32 half = cell_size * 0.4f;
    switch (shape) {
    case ProceduralIconShape::Mobile: {
        const f32 vertices[4][2] = {
            {cx, cy - half}, {cx + half, cy},
            {cx, cy + half}, {cx - half, cy}};
        draw_polygon(pixels, atlas_w, atlas_h, vertices, 4);
        break;
    }
    case ProceduralIconShape::Structure: {
        const f32 side = half * 0.8f;
        const f32 square[4][2] = {
            {cx - side, cy - side}, {cx + side, cy - side},
            {cx + side, cy + side}, {cx - side, cy + side}};
        draw_polygon(pixels, atlas_w, atlas_h, square, 4);
        break;
    }
    case ProceduralIconShape::Generic:
    default:
        draw_circle(pixels, atlas_w, atlas_h, static_cast<u32>(cx),
                    static_cast<u32>(cy), static_cast<u32>(half * 0.7f));
        break;
    }
}

bool StrategicIconRenderer::texel_takes_team_colour(u8 r, u8 g, u8 b) {
    const f32 dr = r / 255.0f - 0.5f;
    const f32 dg = g / 255.0f - 0.5f;
    const f32 db = b / 255.0f - 0.5f;
    return dr * dr + dg * dg + db * db < 0.25f;
}

std::vector<u8> StrategicIconRenderer::build_atlas_pixels(
    const blueprints::BlueprintStore& store, lua_State* L,
    vfs::VirtualFileSystem* vfs) {
    build_catalog(store, L, vfs);
    std::vector<u8> pixels(static_cast<size_t>(atlas_w_) * atlas_h_ * 4, 0);

    std::set<u32> failed_named_cells;
    for (u32 i = 0; i < atlas_cells_.size(); ++i) {
        const u32 cell_x = (i % ATLAS_COLS) * ICON_CELL_SIZE;
        const u32 cell_y = (i / ATLAS_COLS) * ICON_CELL_SIZE;
        const AtlasCell& cell = atlas_cells_[i];
        const bool decoded = blit_retail_icon(
            pixels.data(), atlas_w_, atlas_h_, cell_x, cell_y, ICON_CELL_SIZE,
            vfs, cell.texture_path);
        if (!decoded) {
            bool resource_cell = false;
            for (size_t resource = 0; resource < resource_cells_.size();
                 ++resource) {
                if (resource_cells_ready_[resource] &&
                    resource_cells_[resource] == i) {
                    resource_cells_ready_[resource] = false;
                    resource_cell = true;
                }
            }
            if (resource_cell) {
                spdlog::warn(
                    "[ResourceIcon] authored texture '{}' did not decode — "
                    "that marker type remains disabled",
                    cell.texture_path);
                continue;
            }
            draw_icon_shape(pixels.data(), atlas_w_, atlas_h_, cell_x, cell_y,
                            ICON_CELL_SIZE, cell.procedural_shape);
            atlas_stats_.decode_fallback_cells++;
            const bool generic_fallback =
                std::find(land_fallback_cells_.begin(),
                          land_fallback_cells_.end(), i) !=
                    land_fallback_cells_.end() ||
                std::find(structure_fallback_cells_.begin(),
                          structure_fallback_cells_.end(), i) !=
                    structure_fallback_cells_.end() ||
                std::any_of(unknown_cells_.begin(), unknown_cells_.end(), [&](const auto& cells) {
                    return cells[0] == i || cells[1] == i;
                });
            if (!generic_fallback)
                failed_named_cells.insert(i);
        }
    }

    if (!failed_named_cells.empty()) {
        for (auto& [id, icon] : blueprint_icons_) {
            if (!icon.declared_name) continue;
            const size_t rest = state_index(StrategicIconState::Rest);
            if (failed_named_cells.contains(icon.states[rest].cell_index)) {
                icon.has_picture = false;
                continue;
            }
            for (size_t s = 1; s < icon.states.size(); ++s) {
                if (failed_named_cells.contains(icon.states[s].cell_index))
                    icon.states[s] = icon.states[rest];
            }
        }
        for (u32 cell : failed_named_cells) {
            spdlog::warn(
                "[StrategicIcon] texture '{}' exists but did not decode — "
                "its units have no icon",
                atlas_cells_[cell].texture_path);
        }
    }

    // For tests: how many texels are of each kind, over all icons.
    atlas_stats_.texels_keyed = 0;
    atlas_stats_.texels_unkeyed_dark = 0;
    atlas_stats_.texels_unkeyed_light = 0;
    for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
        if (pixels[i + 3] == 0) continue;
        if (texel_takes_team_colour(pixels[i], pixels[i + 1], pixels[i + 2])) {
            atlas_stats_.texels_keyed++;
        } else if (static_cast<u32>(pixels[i]) + pixels[i + 1] +
                       pixels[i + 2] < 383) {
            atlas_stats_.texels_unkeyed_dark++;
        } else {
            atlas_stats_.texels_unkeyed_light++;
        }
    }
    return pixels;
}

void StrategicIconRenderer::build_atlas(
    TextureCache& texture_cache, const blueprints::BlueprintStore& store,
    lua_State* L, vfs::VirtualFileSystem* vfs, VkSampler point_sampler) {
    std::vector<u8> pixels = build_atlas_pixels(store, L, vfs);

    spdlog::info("[StrategicIcon] atlas texels keyed={} outline-dark={} "
                 "pin-light={} (retail primbatcher.fx StrategicIconPS key)",
                 atlas_stats_.texels_keyed, atlas_stats_.texels_unkeyed_dark,
                 atlas_stats_.texels_unkeyed_light);

    auto* texture = texture_cache.upload_rgba(
        "__strategic_icon_atlas", pixels.data(), atlas_w_, atlas_h_,
        point_sampler, TextureLife::Scene);
    if (texture) {
        atlas_ds_ = texture->descriptor_set;
        atlas_ready_ = true;
        spdlog::info(
            "[StrategicIcon] atlas {}x{} cells={} decoded-fallbacks={} ds={}",
            atlas_w_, atlas_h_, atlas_cells_.size(),
            atlas_stats_.decode_fallback_cells,
            static_cast<void*>(atlas_ds_));
    } else {
        atlas_ds_ = texture_cache.fallback_descriptor();
        atlas_ready_ = false;
        spdlog::warn("[StrategicIcon] atlas upload failed — no unit has an "
                     "icon");
    }
}

void StrategicIconRenderer::release_atlas() {
    atlas_ds_ = VK_NULL_HANDLE;
    atlas_ready_ = false;
}

const BlueprintStrategicIcon* StrategicIconRenderer::blueprint_icon(
    std::string_view id) const {
    // Ids are lower case but for what a script writes by hand.
    auto it = blueprint_icons_.find(id);
    if (it == blueprint_icons_.end() &&
        std::any_of(id.begin(), id.end(), [](unsigned char c) { return std::isupper(c); }))
        it = blueprint_icons_.find(normalize_blueprint_id(id));
    return it == blueprint_icons_.end() ? nullptr : &it->second;
}

u32 StrategicIconRenderer::unknown_cell(UnknownKind kind, StrategicIconState state) const {
    const bool over = state == StrategicIconState::Over || state == StrategicIconState::SelectedOver;
    return unknown_cells_[static_cast<size_t>(kind)][over];
}

std::array<u16, 2> StrategicIconRenderer::cell_extent(u32 cell) const {
    if (cell >= atlas_cells_.size()) return {16, 16};
    return {atlas_cells_[cell].width, atlas_cells_[cell].height};
}

StrategicIconUV StrategicIconRenderer::icon_uv(
    std::string_view blueprint_id, StrategicIconState state) const {
    const size_t s = state_index(state);
    const auto* icon = blueprint_icon(blueprint_id);
    return cell_uv(icon ? icon->states[s].cell_index : land_fallback_cells_[s]);
}

StrategicIconUV StrategicIconRenderer::cell_uv(u32 cell) const {
    const auto [width, height] = cell_extent(cell);
    const u32 column = cell % ATLAS_COLS;
    const u32 row = cell / ATLAS_COLS;
    const u32 x = column * ICON_CELL_SIZE + (ICON_CELL_SIZE - width) / 2;
    const u32 y = row * ICON_CELL_SIZE + (ICON_CELL_SIZE - height) / 2;
    return {
        static_cast<f32>(x) / atlas_w_,
        static_cast<f32>(y) / atlas_h_,
        static_cast<f32>(x + width) / atlas_w_,
        static_cast<f32>(y + height) / atlas_h_,
    };
}

std::array<u16, 2> StrategicIconRenderer::icon_extent(
    std::string_view blueprint_id, StrategicIconState state) const {
    const size_t s = state_index(state);
    if (const auto* icon = blueprint_icon(blueprint_id))
        return {icon->states[s].width, icon->states[s].height};
    return cell_extent(land_fallback_cells_[s]);
}

bool StrategicIconRenderer::catalog_wants_icon(
    std::string_view blueprint_id, f32 lod_metric,
    f32 camera_max_zoom) const {
    const auto* icon = blueprint_icon(blueprint_id);
    return icon && icon->has_picture &&
           fade_threshold_reached(lod_metric, icon->fade_in_zoom,
                                  camera_max_zoom);
}

bool StrategicIconRenderer::should_draw_icon(
    std::string_view blueprint_id, f32 lod_metric,
    f32 camera_max_zoom) const {
    return unit_icons_enabled_ && atlas_ready_ &&
           catalog_wants_icon(blueprint_id, lod_metric, camera_max_zoom);
}

bool StrategicIconRenderer::world_to_screen(
    f32 wx, f32 wy, f32 wz, const std::array<f32, 16>& vp,
    f32 screen_w, f32 screen_h, f32& out_x, f32& out_y) {
    const f32 cx = vp[0] * wx + vp[4] * wy + vp[8] * wz + vp[12];
    const f32 cy = vp[1] * wx + vp[5] * wy + vp[9] * wz + vp[13];
    const f32 cw = vp[3] * wx + vp[7] * wy + vp[11] * wz + vp[15];
    if (cw <= 0.001f) return false;
    out_x = (cx / cw + 1.0f) * 0.5f * screen_w;
    out_y = (cy / cw + 1.0f) * 0.5f * screen_h;
    return true;
}

void StrategicIconRenderer::emit_quad(
    f32 x, f32 y, f32 w, f32 h, f32 u0, f32 v0, f32 u1, f32 v1,
    f32 r, f32 g, f32 b, f32 a) {
    UIInstance instance{};
    instance.rect[0] = x;
    instance.rect[1] = y;
    instance.rect[2] = w;
    instance.rect[3] = h;
    instance.uv[0] = u0;
    instance.uv[1] = v0;
    instance.uv[2] = u1;
    instance.uv[3] = v1;
    instance.color[0] = r;
    instance.color[1] = g;
    instance.color[2] = b;
    instance.color[3] = a;
    quads_.push_back(instance);
    quad_count_++;
}

bool StrategicIconRenderer::update(
    const sim::SimState& sim, const Camera& camera,
    const std::array<f32, 16>& vp_matrix,
    const std::set<u32>* selected_ids, TextureCache& texture_cache,
    u32 viewport_w, u32 viewport_h, const map::VisibilityGrid* vis,
    i32 player_army,
    const RenderTransformInterpolator* render_transforms,
    f32 mouse_x, f32 mouse_y,
    f32 icon_scale) {
    (void)texture_cache;
    quads_.clear();
    icon_rects_.clear();
    drawn_icons_.clear();
    views_.clear();
    quad_count_ = 0;
    strategic_zoom_active_ = false;
    collect_view(sim, camera, vp_matrix, selected_ids, viewport_w, viewport_h,
                 vis, player_army, render_transforms, mouse_x, mouse_y,
                 icon_scale);
    return strategic_zoom_active_;
}

std::array<f32, 3> StrategicIconRenderer::icon_color(const sim::SimState& sim, i32 army,
                                                     i32 viewer) const {
    if (team_colors_.on && army >= 0 && viewer >= 0) {
        if (static_cast<size_t>(army) < team_colors_.by_army.size())
            return team_colors_.by_army[static_cast<size_t>(army)];
        const Relation relation = army == viewer              ? Self
                                  : sim.is_ally(viewer, army)  ? Ally
                                  : sim.is_enemy(viewer, army) ? Enemy
                                                               : Neutral;
        if (relation_colors_[relation]) return *relation_colors_[relation];
    }
    return army_color(sim, army, 0.7f);
}

u32 StrategicIconRenderer::add_view(
    const sim::SimState& sim, const Camera& camera,
    const std::array<f32, 16>& vp_matrix, const std::set<u32>* selected_ids,
    u32 viewport_w, u32 viewport_h, const map::VisibilityGrid* vis,
    i32 player_army, const RenderTransformInterpolator* render_transforms,
    f32 mouse_x, f32 mouse_y, f32 icon_scale) {
    const bool main_view_zoomed_out = strategic_zoom_active_;
    collect_view(sim, camera, vp_matrix, selected_ids, viewport_w, viewport_h,
                 vis, player_army, render_transforms, mouse_x, mouse_y,
                 icon_scale);
    strategic_zoom_active_ = main_view_zoomed_out;
    return static_cast<u32>(views_.size() - 1);
}

void StrategicIconRenderer::collect_view(
    const sim::SimState& sim, const Camera& camera,
    const std::array<f32, 16>& vp_matrix, const std::set<u32>* selected_ids,
    u32 viewport_w, u32 viewport_h, const map::VisibilityGrid* vis,
    i32 player_army, const RenderTransformInterpolator* render_transforms,
    f32 mouse_x, f32 mouse_y, f32 icon_scale) {
    vis = map::fog_of(vis, player_army);
    View out;
    out.first_icon = quad_count_;
    const bool main_view = views_.empty();

    const f32 camera_zoom = camera.distance();
    const auto lod_plane = camera.lod_plane();
    const f32 camera_max_zoom = camera.max_zoom();
    // One width for all units of the view, where the camera looks and not where each of them is,
    // so that they get their icons at once (exe 0x00861622).
    const f32 view_width = target_width(camera);
    const f32 screen_w = static_cast<f32>(viewport_w);
    const f32 screen_h = static_cast<f32>(viewport_h);
    u32 total_units = 0;
    u32 below_threshold = 0;
    u32 without_picture = 0;
    u32 fog_culled = 0;
    u32 projection_culled = 0;
    u32 screen_culled = 0;

    struct VisibleUnit {
        u32 entity_id = 0;
        u32 cell = 0;
        f32 screen_x = 0.0f;
        f32 screen_y = 0.0f;
        f32 r = 1.0f;
        f32 g = 1.0f;
        f32 b = 1.0f;
        f32 width = 16.0f;
        f32 height = 16.0f;
        u32 underlay = kNoCell;
        u8 layer = 0;
    };
    std::vector<VisibleUnit> visible;
    visible.reserve(256);

    // `blip`: what the army knows of it, when it is not in sight (exe 0x00863470, 0x00863590).
    const auto admit_icon = [&](u32 entity_id, std::string_view blueprint_id,
                                const sim::Vector3& position, i32 army,
                                const sim::BlipSnapshot* blip, const sim::Entity* live) {
        if (!unit_icons_enabled_) return;
        const bool unknown = blip && !blip->seen_in_vision();
        // A contact has no mesh, so it has an icon however near (exe 0x00861d05).
        const bool contact = blip && blip->presentation() !=
                                         sim::BlipSnapshot::Presentation::FrozenStructure;
        const auto* metadata = blueprint_icon(blueprint_id);
        // A unit without a StrategicIconName is passed over (exe 0x008618dc): the drones that
        // build for a Cybran engineer, the factory FAF hangs on a Fatboy.
        if (metadata && !metadata->declared_name) return;
        // Nor has one whose picture is not there, also as a contact without a mesh (exe
        // 0x00861e47).
        if (!unknown && (!metadata || !metadata->has_picture || !atlas_ready_)) {
            without_picture++;
            return;
        }
        const bool far_enough =
            contact || fade_threshold_reached(view_width, metadata->fade_in_zoom, camera_max_zoom);
        if (!far_enough && !always_icons_ && !camera.ortho()) {
            below_threshold++;
            return;
        }
        strategic_zoom_active_ = strategic_zoom_active_ || far_enough;
        f32 screen_x = 0.0f;
        f32 screen_y = 0.0f;
        if (!world_to_screen(position.x, position.y, position.z, vp_matrix,
                             screen_w, screen_h, screen_x, screen_y)) {
            projection_culled++;
            return;
        }
        // Nor does its colour tell whose it is, until somebody has looked (exe 0x0086370a).
        auto [r, g, b] = unknown ? unknown_color_ : icon_color(sim, army, player_army);
        if (blip && (blip->flags & sim::kReconMaybeDead)) // half as bright (0x008637c9)
            for (f32* channel : {&r, &g, &b})
                *channel = std::floor(std::round(*channel * 255.0f) * 0.5f) / 255.0f;
        const auto cell_of = [&](StrategicIconState state) {
            return unknown ? unknown_cell(unknown_kind(*blip), state)
                           : metadata->states[state_index(state)].cell_index;
        };
        const bool selected = selected_ids && selected_ids->contains(entity_id);
        auto extent = cell_extent(cell_of(selected ? StrategicIconState::Selected
                                                   : StrategicIconState::Rest));
        // As large as it is drawn, because the mouse goes by this box.
        const f32 base_w = static_cast<f32>(extent[0]) * icon_scale;
        const f32 base_h = static_cast<f32>(extent[1]) * icon_scale;
        const bool over = std::isfinite(mouse_x) && std::isfinite(mouse_y) &&
            mouse_x >= screen_x - base_w * 0.5f &&
            mouse_x <= screen_x + base_w * 0.5f &&
            mouse_y >= screen_y - base_h * 0.5f &&
            mouse_y <= screen_y + base_h * 0.5f;
        const u32 cell = cell_of(
            selected ? (over ? StrategicIconState::SelectedOver
                             : StrategicIconState::Selected)
                     : (over ? StrategicIconState::Over : StrategicIconState::Rest));
        extent = cell_extent(cell);
        const f32 width = static_cast<f32>(extent[0]) * icon_scale;
        const f32 height = static_cast<f32>(extent[1]) * icon_scale;
        if (screen_x < -width || screen_x > screen_w + width ||
            screen_y < -height || screen_y > screen_h + height) {
            screen_culled++;
            return;
        }
        const auto mark = live ? underlay_cells_.find(live->strategic_underlay()) : underlay_cells_.end();
        // What lies over what (exe 0x00861e52): what is on the ground or in the water, aircraft,
        // the important and what has a mark under it, the selected, the one under the mouse.
        const u8 layer = over ? 4
                         : selected ? 3
                         : !metadata || metadata->important || mark != underlay_cells_.end() ? 2
                         : metadata->flies ? 1
                                           : 0;
        visible.push_back({entity_id, cell, screen_x, screen_y, r, g, b, width, height,
                           mark == underlay_cells_.end() ? kNoCell : mark->second, layer});
    };

    sim.entity_registry().for_each_unit([&](const sim::Entity& entity) {
        // What dies has no icon any more, whoever's it is (exe 0x008616ec).
        if (entity.destroyed() || entity.is_killed()) return;
        total_units++;
        // Nor has what is still being built (exe 0x00861cd1).
        if (static_cast<const sim::Unit&>(entity).is_being_built()) return;
        if (stowed(sim, static_cast<const sim::Unit&>(entity),
                   !vis || entity.army() == player_army ||
                       (entity.army() >= 0 && sim.is_ally(entity.army(), player_army))))
            return;
        if (vis) {
            if (sim.recon_presentation_for(entity.entity_id(), player_army)) {
                fog_culled++;
                return;
            }
            const auto position = render_transforms
                                      ? render_transforms->position(entity)
                                      : entity.position();
            const bool own_or_ally =
                entity.army() == player_army ||
                (entity.army() >= 0 &&
                 sim.is_ally(entity.army(), player_army));
            const bool has_intel =
                own_or_ally
                    ? false
                    : sim.has_any_intel(&entity,
                                        static_cast<u32>(player_army));
            if (!fow_should_draw(vis, static_cast<u32>(player_army),
                                 position.x, position.z, own_or_ally,
                                 false, has_intel)) {
                fog_culled++;
                return;
            }
        }
        const auto position = render_transforms
                                  ? render_transforms->position(entity)
                                  : entity.position();
        admit_icon(entity.entity_id(), entity.blueprint_id(), position,
                   entity.army(), nullptr, &entity);
    });

    // What the army has only a blip of: contacts, and the buildings it remembers. One that was
    // killed while something detected it has no icon, though its blip stays until somebody
    // looks (exe 0x005c8790, 0x008616ec).
    if (vis) {
        for (const auto* snap :
             sim.recon_presentations(static_cast<u32>(player_army))) {
            if (!snap || snap->dead) continue;
            const auto* live = sim.entity_registry().find(snap->entity_id);
            if (live && live->destroyed()) live = nullptr;
            if (live && live->is_unit() &&
                stowed(sim, static_cast<const sim::Unit&>(*live), /*own_or_ally=*/false))
                continue;
            // A contact moves evenly between its places of the last two ticks, which the player
            // knows already. A building that is remembered stays where it was seen.
            const bool current_contact =
                snap->presentation() != sim::BlipSnapshot::Presentation::FrozenStructure;
            const auto blip_position = current_contact && live && render_transforms
                                           ? render_transforms->position(*live)
                                           : snap->last_known_position;
            // OSC_BLIP_TRACE=1 writes where the icon was drawn and where the contact was in the
            // last tick, for a test.
            static const bool trace = std::getenv("OSC_BLIP_TRACE") != nullptr;
            if (trace)
                spdlog::info("[BlipIcon] id={} current={} blend={:.3f} "
                             "admitted=({:.4f},{:.4f}) tick=({:.4f},{:.4f})",
                             snap->entity_id, current_contact ? 1 : 0,
                             render_transforms
                                 ? render_transforms->blend_fraction() : -1.0f,
                             blip_position.x, blip_position.z,
                             snap->last_known_position.x,
                             snap->last_known_position.z);
            admit_icon(snap->entity_id,
                       snap->seen_in_vision() ? snap->blueprint_id : snap->source_blueprint,
                       blip_position, snap->entity_army, snap, live);
        }
    }

    std::stable_sort(visible.begin(), visible.end(),
                     [](const VisibleUnit& a, const VisibleUnit& b) { return a.layer < b.layer; });
    // Each state has a picture of its own, so nothing is added for a selected one.
    for (const VisibleUnit& unit : visible) {
        const f32 rx = unit.screen_x - unit.width * 0.5f;
        const f32 ry = unit.screen_y - unit.height * 0.5f;
        if (unit.underlay != kNoCell) {
            const auto extent = cell_extent(unit.underlay);
            const f32 w = static_cast<f32>(extent[0]) * icon_scale;
            const f32 h = static_cast<f32>(extent[1]) * icon_scale;
            const StrategicIconUV of = cell_uv(unit.underlay);
            emit_quad(unit.screen_x - w * 0.5f, unit.screen_y - h * 0.5f, w, h, of.u0, of.v0,
                      of.u1, of.v1, 1.0f, 1.0f, 1.0f, 1.0f);
        }
        const StrategicIconUV uv = cell_uv(unit.cell);
        emit_quad(rx, ry, unit.width, unit.height, uv.u0, uv.v0, uv.u1, uv.v1,
                  unit.r, unit.g, unit.b, 1.0f);
        drawn_icons_.push_back({static_cast<u32>(views_.size()), unit.entity_id, unit.cell,
                                {unit.r, unit.g, unit.b}, unit.underlay});
        if (main_view)
            icon_rects_.push_back({rx, ry, unit.width, unit.height});
    }

    out.icons = quad_count_ - out.first_icon;
    out.first_resource = quad_count_;

    // The marks of deposits: the fog does not hide them, and they have a limit of their own
    // (UI_ResourceLODCutoff, 75). They are there whether units are icons or not.
    u32 resource_total = 0;
    u32 resource_below_threshold = 0;
    u32 resource_projection_culled = 0;
    u32 resource_screen_culled = 0;
    std::array<u32, 2> resource_emitted{};
    const auto play = camera.playable_rect();
    for (const sim::ResourceDeposit& deposit : sim.resource_deposits()) {
        resource_total++;
        const size_t type = static_cast<size_t>(deposit.type);
        if (type >= resource_cells_ready_.size() ||
            !resource_cells_ready_[type])
            continue;
        // All of it has to be on the ground in play (exe 0x00868991).
        const f32 half = deposit.size * 0.5f;
        if (deposit.x - half < play[0] || deposit.z - half < play[1] ||
            deposit.x + half > play[2] || deposit.z + half > play[3])
            continue;

        const f32 terrain_y = sim.terrain()
            ? sim.terrain()->get_terrain_height(deposit.x, deposit.z)
            : deposit.y;
        const f32 lod_metric =
            renderer::lod_metric(lod_plane, deposit.x, terrain_y, deposit.z);
        if (!resource_threshold_reached(lod_metric)) {
            resource_below_threshold++;
            continue;
        }

        f32 screen_x = 0.0f;
        f32 screen_y = 0.0f;
        if (!world_to_screen(deposit.x, terrain_y, deposit.z, vp_matrix,
                             screen_w, screen_h, screen_x, screen_y)) {
            resource_projection_culled++;
            continue;
        }
        // Whole pixels, and half as large as the picture: 32x32 is drawn as 16x16, as in
        // retail.
        screen_x = std::floor(screen_x);
        screen_y = std::floor(screen_y);
        const u32 cell_index = resource_cells_[type];
        const AtlasCell& cell = atlas_cells_[cell_index];
        const f32 width = static_cast<f32>(cell.width) * 0.5f;
        const f32 height = static_cast<f32>(cell.height) * 0.5f;
        if (screen_x < -width || screen_x > screen_w + width ||
            screen_y < -height || screen_y > screen_h + height) {
            resource_screen_culled++;
            continue;
        }

        const u32 column = cell_index % ATLAS_COLS;
        const u32 row = cell_index / ATLAS_COLS;
        const u32 x = column * ICON_CELL_SIZE +
                      (ICON_CELL_SIZE - cell.width) / 2;
        const u32 y = row * ICON_CELL_SIZE +
                      (ICON_CELL_SIZE - cell.height) / 2;
        emit_quad(screen_x - width * 0.5f, screen_y - height * 0.5f,
                  width, height,
                  static_cast<f32>(x) / atlas_w_,
                  static_cast<f32>(y) / atlas_h_,
                  static_cast<f32>(x + cell.width) / atlas_w_,
                  static_cast<f32>(y + cell.height) / atlas_h_,
                  1.0f, 1.0f, 1.0f, 1.0f);
        resource_emitted[type]++;
    }
    out.resources = quad_count_ - out.first_resource;
    views_.push_back(out);

    // Behind what an earlier view of this frame has written.
    if (instances_.reserve(fi_, quad_count_) > out.first_icon) {
        std::memcpy(static_cast<UIInstance*>(instances_.data(fi_)) +
                        out.first_icon,
                    quads_.data() + out.first_icon,
                    instances_.fitting(fi_, out.first_icon,
                                       quad_count_ - out.first_icon) *
                        sizeof(UIInstance));
    }

    static u32 log_counter = 0;
    if (main_view && (log_counter++ % 300) == 0) {
        spdlog::debug(
            "[StrategicIcon] zoom={:.1f} units={} below-threshold={} "
            "unsafe={} cull(fog={} projection={} screen={}) visible={} "
            "quads={} icons={} resources(total={} below={} projection={} "
            "screen={} mass={} hydro={})",
            camera_zoom, total_units, below_threshold, without_picture,
            fog_culled, projection_culled, screen_culled, visible.size(),
            quad_count_, out.icons, resource_total,
            resource_below_threshold, resource_projection_culled,
            resource_screen_culled, resource_emitted[0], resource_emitted[1]);
    }
}

void StrategicIconRenderer::render(VkCommandBuffer command,
                                   VkPipeline icon_pipeline,
                                   VkPipelineLayout layout,
                                   const UIViewport& view, u32 view_index) {
    if (icon_quad_count(view_index) == 0) return;
    const View& range = views_[view_index];
    const f32 push[2] = {view.push_w(), view.push_h()};
    const VkRect2D scissor = view.full_scissor();
    const VkBuffer buffer = instances_.buffer(fi_);
    const VkDeviceSize offset = 0;

    auto begin = [&](VkPipeline pipeline) {
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdPushConstants(command, layout, VK_SHADER_STAGE_VERTEX_BIT, 0,
                           sizeof(f32) * 2, push);
        vkCmdSetScissor(command, 0, 1, &scissor);
        vkCmdBindVertexBuffers(command, 0, 1, &buffer, &offset);
    };

    if (atlas_ds_ && icon_pipeline) {
        begin(icon_pipeline);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                layout, 0, 1, &atlas_ds_, 0, nullptr);
        cmd_draw(command, 6,
                  instances_.fitting(fi_, range.first_icon, range.icons), 0,
                  range.first_icon);
    }
}

void StrategicIconRenderer::render_resources(
    VkCommandBuffer command, VkPipeline base_pipeline,
    VkPipeline glow_pipeline, VkPipelineLayout layout,
    const UIViewport& view, f32 time, u32 view_index) {
    if (resource_quad_count(view_index) == 0 || !atlas_ds_ || !base_pipeline)
        return;
    const View& range = views_[view_index];

    const f32 push[3] = {view.push_w(), view.push_h(), time};
    const VkRect2D scissor = view.full_scissor();
    const VkBuffer buffer = instances_.buffer(fi_);
    const VkDeviceSize offset = 0;
    vkCmdSetScissor(command, 0, 1, &scissor);
    vkCmdBindVertexBuffers(command, 0, 1, &buffer, &offset);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            layout, 0, 1, &atlas_ds_, 0, nullptr);

    const auto draw_pass = [&](VkPipeline pipeline) {
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdPushConstants(command, layout,
                           VK_SHADER_STAGE_VERTEX_BIT |
                               VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(push), push);
        cmd_draw(command, 6, range.resources, 0, range.first_resource);
    };
    draw_pass(base_pipeline);
    if (glow_pipeline) draw_pass(glow_pipeline);
}

} // namespace osc::renderer
