#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "drawn_match.hpp"
#include "blueprints/blueprint_store.hpp"
#include "core/color.hpp"
#include "lua/lua_state.hpp"
#include "map/terrain.hpp"
#include "renderer/camera.hpp"
#include "renderer/presentation_switches.hpp"
#include "renderer/shader_utils.hpp"
#include "renderer/strategic_icon_renderer.hpp"
#include "renderer/texture_cache.hpp"
#include "sim/entity_registry.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "ui/console_var.hpp"
#include "vfs/mount_point.hpp"
#include "vfs/virtual_file_system.hpp"

extern "C" {
#include <lua.h>
}

#include <array>
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

class MemoryMount final : public osc::vfs::MountPoint {
public:
    void add(std::string path) {
        files_.emplace(osc::vfs::VirtualFileSystem::normalize(path), "dds");
    }

    void add(std::string path, std::string bytes) {
        files_.insert_or_assign(osc::vfs::VirtualFileSystem::normalize(path),
                                std::move(bytes));
    }

    std::optional<std::vector<char>> read_file(
        std::string_view relative_path) const override {
        const auto it = files_.find(
            osc::vfs::VirtualFileSystem::normalize(relative_path));
        if (it == files_.end()) return std::nullopt;
        return std::vector<char>(it->second.begin(), it->second.end());
    }

    bool file_exists(std::string_view relative_path) const override {
        return files_.contains(
            osc::vfs::VirtualFileSystem::normalize(relative_path));
    }

    std::vector<std::string> find_files(std::string_view,
                                        std::string_view) const override {
        return {};
    }

    std::optional<osc::vfs::FileInfo> get_file_info(
        std::string_view relative_path) const override {
        const auto it = files_.find(
            osc::vfs::VirtualFileSystem::normalize(relative_path));
        if (it == files_.end()) return std::nullopt;
        osc::vfs::FileInfo info;
        info.size_bytes = static_cast<osc::u64>(it->second.size());
        return info;
    }

    std::string provider_id() const override { return "test:strategic-icons"; }

private:
    std::unordered_map<std::string, std::string> files_;
};

enum class FadeShape { DisplayMesh, Mesh, Direct };

void set_string(lua_State* L, int table, const char* key, const char* value) {
    lua_pushstring(L, key);
    lua_pushstring(L, value);
    lua_rawset(L, table);
}

void set_number(lua_State* L, int table, const char* key, double value) {
    lua_pushstring(L, key);
    lua_pushnumber(L, value);
    lua_rawset(L, table);
}

void register_unit(osc::blueprints::BlueprintStore& store, lua_State* L,
                   const char* id, const char* icon_name, double fade,
                   FadeShape fade_shape, bool structure) {
    lua_newtable(L);
    const int bp = lua_gettop(L);
    set_string(L, bp, "BlueprintId", id);
    if (icon_name) set_string(L, bp, "StrategicIconName", icon_name);

    lua_newtable(L);
    const int physics = lua_gettop(L);
    set_string(L, physics, "MotionType",
               structure ? "RULEUMT_None" : "RULEUMT_Land");
    lua_pushstring(L, "Physics");
    lua_pushvalue(L, physics);
    lua_rawset(L, bp);
    lua_pop(L, 1);

    if (fade_shape == FadeShape::Direct) {
        set_number(L, bp, "IconFadeInZoom", fade);
    } else {
        lua_newtable(L);
        const int mesh = lua_gettop(L);
        set_number(L, mesh, "IconFadeInZoom", fade);
        if (fade_shape == FadeShape::Mesh) {
            lua_pushstring(L, "Mesh");
            lua_pushvalue(L, mesh);
            lua_rawset(L, bp);
        } else {
            lua_newtable(L);
            const int display = lua_gettop(L);
            lua_pushstring(L, "Mesh");
            lua_pushvalue(L, mesh);
            lua_rawset(L, display);
            lua_pushstring(L, "Display");
            lua_pushvalue(L, display);
            lua_rawset(L, bp);
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }

    store.register_blueprint(L, osc::blueprints::BlueprintType::Unit, bp);
    lua_pop(L, 1);
}

/// A picture of 4x4 blocks, each with a row in white, one in black, and two in the greys that
/// take the team's colour.
std::string synthetic_dxt5_icon(osc::u32 width = 16,
                                osc::u32 height = 16) {
    REQUIRE(width > 0);
    REQUIRE(height > 0);
    REQUIRE(width % 4 == 0);
    REQUIRE(height % 4 == 0);
    const size_t blocks = static_cast<size_t>(width / 4) * (height / 4);
    std::string dds(128 + blocks * 16, '\0');
    auto put_u32 = [&](size_t offset, osc::u32 value) {
        dds[offset + 0] = static_cast<char>(value & 0xFF);
        dds[offset + 1] = static_cast<char>((value >> 8) & 0xFF);
        dds[offset + 2] = static_cast<char>((value >> 16) & 0xFF);
        dds[offset + 3] = static_cast<char>((value >> 24) & 0xFF);
    };
    put_u32(12, height);
    put_u32(16, width);
    dds[84] = 'D'; dds[85] = 'X'; dds[86] = 'T'; dds[87] = '5';
    for (size_t block = 0; block < blocks; ++block) {
        const size_t at = 128 + block * 16;
        dds[at + 0] = static_cast<char>(0xFF);
        dds[at + 1] = 0;
        put_u32(at + 8, 0x0000FFFFu);
        put_u32(at + 12, 0xFFAA5500u);
    }
    return dds;
}

void add_icon_states(MemoryMount& mount, std::string_view name,
                     std::array<std::array<osc::u32, 2>, 4> extents =
                         {{{16, 16}, {16, 16}, {20, 20}, {20, 20}}}) {
    constexpr std::array<std::string_view, 4> suffixes = {
        "rest", "over", "selected", "selectedover"};
    for (size_t i = 0; i < suffixes.size(); ++i) {
        mount.add("/textures/ui/common/game/strategicicons/" +
                      std::string(name) + "_" + std::string(suffixes[i]) +
                      ".dds",
                  synthetic_dxt5_icon(extents[i][0], extents[i][1]));
    }
}

} // namespace

TEST_CASE("strategic icon catalog preserves per-unit role and zoom policy",
          "[renderer][strategic-icons]") {
    osc::lua::LuaState lua;
    osc::blueprints::BlueprintStore store(lua.raw());

    register_unit(store, lua.raw(), "eng0001", "icon_land1_engineer", 130,
                  FadeShape::DisplayMesh, false);
    register_unit(store, lua.raw(), "tank0001", "icon_land2_directfire", 200,
                  FadeShape::Mesh, false);
    register_unit(store, lua.raw(), "civilian", nullptr, 0,
                  FadeShape::Direct, true);
    register_unit(store, lua.raw(), "missing", "icon_land3_sniper", 105,
                  FadeShape::DisplayMesh, false);
    register_unit(store, lua.raw(), "sentinel", "icon_land1_engineer",
                  99999999, FadeShape::DisplayMesh, false);

    auto mount = std::make_unique<MemoryMount>();
    add_icon_states(*mount, "icon_land_generic");
    add_icon_states(*mount, "icon_structure_generic");
    add_icon_states(*mount, "icon_land1_engineer");
    add_icon_states(*mount, "icon_land2_directfire");
    osc::vfs::VirtualFileSystem vfs;
    vfs.mount("/", std::move(mount));

    osc::renderer::StrategicIconRenderer icons;
    icons.build_catalog(store, lua.raw(), &vfs);

    const auto& stats = icons.atlas_stats();
    CHECK(stats.unit_blueprints == 5);
    CHECK(stats.declared_blueprints == 4);
    CHECK(stats.no_name_blueprints == 1);
    CHECK(stats.distinct_declared_names == 3);
    CHECK(stats.distinct_texture_paths == 3);
    CHECK(stats.distinct_resolved_textures == 2);
    CHECK(stats.distinct_missing_textures == 1);
    CHECK(stats.missing_texture_blueprints == 1);
    for (size_t s = 0; s < 4; ++s) {
        CHECK(stats.state_texture_counts[s] == 3);
        CHECK(stats.state_distinct_extent_counts[s] == 1);
    }
    REQUIRE(icons.fade_zoom_counts().size() == 5);
    CHECK(icons.fade_zoom_counts().at(0.0f) == 1);
    CHECK(icons.fade_zoom_counts().at(105.0f) == 1);
    CHECK(icons.fade_zoom_counts().at(130.0f) == 1);
    CHECK(icons.fade_zoom_counts().at(200.0f) == 1);
    CHECK(icons.fade_zoom_counts().at(99999999.0f) == 1);

    const auto* engineer = icons.blueprint_icon("ENG0001");
    const auto* tank = icons.blueprint_icon("tank0001");
    const auto* civilian = icons.blueprint_icon("civilian");
    const auto* missing = icons.blueprint_icon("missing");
    REQUIRE(engineer);
    REQUIRE(tank);
    REQUIRE(civilian);
    REQUIRE(missing);

    // An engineer and a tank look different.
    CHECK(engineer->cell_index != tank->cell_index);
    CHECK(engineer->fade_in_zoom == 130.0f);
    CHECK(tank->fade_in_zoom == 200.0f);
    constexpr osc::f32 LARGE_MAP_MAX_ZOOM = 1000.0f;
    CHECK_FALSE(icons.catalog_wants_icon("eng0001", engineer->fade_in_zoom - 0.01f,
                                         LARGE_MAP_MAX_ZOOM));
    CHECK(icons.catalog_wants_icon("eng0001", engineer->fade_in_zoom,
                                   LARGE_MAP_MAX_ZOOM));
    CHECK_FALSE(icons.catalog_wants_icon("tank0001", tank->fade_in_zoom - 0.01f,
                                         LARGE_MAP_MAX_ZOOM));
    CHECK(icons.catalog_wants_icon("tank0001", tank->fade_in_zoom,
                                   LARGE_MAP_MAX_ZOOM));

    // One that names no icon is not one whose picture is missing.
    CHECK_FALSE(civilian->declared_name);
    CHECK(civilian->has_picture);
    CHECK(icons.catalog_wants_icon("civilian", 0.0f, LARGE_MAP_MAX_ZOOM));
    CHECK(missing->declared_name);
    CHECK_FALSE(missing->texture_exists);
    CHECK_FALSE(missing->has_picture);
    CHECK_FALSE(icons.catalog_wants_icon("missing", 2000.0f,
                                         LARGE_MAP_MAX_ZOOM));

    // The size of the map sets the greatest zoom at which it changes, whatever the blueprint
    // says. 0 is at once.
    CHECK(osc::renderer::StrategicIconRenderer::fade_threshold_reached(
        0.0f, 0.0f, 100.0f));
    CHECK_FALSE(osc::renderer::StrategicIconRenderer::fade_threshold_reached(
        88.99f, 99999999.0f, 100.0f));
    CHECK(osc::renderer::StrategicIconRenderer::fade_threshold_reached(
        89.0f, 99999999.0f, 100.0f));
    CHECK_FALSE(icons.catalog_wants_icon("sentinel", 88.99f, 100.0f));
    CHECK(icons.catalog_wants_icon("sentinel", 89.0f, 100.0f));
}

namespace {

/// Units all in one place, right where the camera looks, so that none can be out of the
/// picture.
struct IconWorld {
    static constexpr osc::u32 VIEWPORT_W = 1600;
    static constexpr osc::u32 VIEWPORT_H = 900;
    static constexpr osc::f32 ASPECT =
        static_cast<osc::f32>(VIEWPORT_W) / static_cast<osc::f32>(VIEWPORT_H);
    static constexpr osc::f32 SPOT_X = 128.0f;
    static constexpr osc::f32 SPOT_Z = 128.0f;

    osc::lua::LuaState lua;
    osc::blueprints::BlueprintStore store{lua.raw()};
    osc::vfs::VirtualFileSystem vfs;
    osc::sim::SimState sim{lua.raw(), &store};
    osc::renderer::StrategicIconRenderer icons;
    // Without a GPU: nothing is sent there.
    osc::renderer::TextureCache tex_cache;
    osc::renderer::Camera cam;
    osc::u32 units_spawned = 0;

    IconWorld() {
        auto mount = std::make_unique<MemoryMount>();
        add_icon_states(*mount, "icon_land_generic");
        add_icon_states(*mount, "icon_structure_generic");
        add_icon_states(*mount, "icon_land1_engineer",
                        {{{12, 16}, {16, 12}, {20, 16}, {20, 20}}});
        add_icon_states(*mount, "icon_land2_directfire");
        add_icon_states(*mount, "icon_structure1_energy");
        add_icon_states(*mount, "ship", {{{16, 12}, {16, 12}, {20, 20}, {20, 20}}});
        add_icon_states(*mount, "fighter");
        add_icon_states(*mount, "icon_objective_primary", {{{28, 28}, {28, 28}, {28, 28}, {28, 28}}});
        vfs.mount("/", std::move(mount));

        // They differ in IconFadeInZoom alone.
        register_unit(store, lua.raw(), "witness", "icon_land1_engineer", 50,
                      FadeShape::DisplayMesh, false);
        register_unit(store, lua.raw(), "gated", "icon_land2_directfire", 200,
                      FadeShape::Mesh, false);

        register_unit(store, lua.raw(), "nameless", nullptr, 50, FadeShape::DisplayMesh, false);
        register_unit(store, lua.raw(), "plant", "icon_structure1_energy", 50,
                      FadeShape::DisplayMesh, true);

        sim.add_army("ARMY_1", "ARMY_1");
        icons.build_catalog(store, lua.raw(), &vfs);
        icons.pretend_atlas();

        cam.init(512.0f, 512.0f);
        cam.set_target(SPOT_X, SPOT_Z);
    }

    osc::u32 spawn(const char* blueprint_id) {
        auto unit = std::make_unique<osc::sim::Unit>();
        unit->set_blueprint_id(blueprint_id);
        unit->set_army(0);
        unit->set_position(osc::Vector3{SPOT_X, 0.0f, SPOT_Z});
        units_spawned++;
        return sim.entity_registry().register_entity(std::move(unit));
    }

    /// At one zoom: how many, and whether it counts as far up.
    std::pair<osc::u32, bool> at_zoom(
        osc::f32 distance, const std::set<osc::u32>* selected = nullptr,
        osc::f32 mouse_x = std::numeric_limits<osc::f32>::quiet_NaN(),
        osc::f32 mouse_y = std::numeric_limits<osc::f32>::quiet_NaN()) {
        cam.set_distance(distance);
        const bool active =
            icons.update(*osc::picture::picture_of(sim, 0), sim.terrain(), cam, cam.view_proj(ASPECT), selected,
                         tex_cache, VIEWPORT_W, VIEWPORT_H, nullptr, {}, mouse_x, mouse_y);
        return {icons.quad_count(), active};
    }
};

} // namespace

// From min(IconFadeInZoom, 0.89 * maxZoom) on there is an icon. The mesh is under it for as long
// as its LODCutoff lets it, see test_lod.cpp.
TEST_CASE("strategic icons are there from each authored width of the view on",
          "[renderer][strategic-icons]") {
    IconWorld world;
    world.spawn("witness");
    world.spawn("witness");
    const osc::u32 gated_a = world.spawn("gated");
    const osc::u32 gated_b = world.spawn("gated");

    // Four, all where the camera looks.
    REQUIRE(world.units_spawned == 4);

    using Renderer = osc::renderer::StrategicIconRenderer;
    const osc::f32 max_zoom = world.cam.max_zoom();
    const osc::f32 map_cap = max_zoom * Renderer::MAX_ZOOM_SHARE;
    REQUIRE(max_zoom > 500.0f);
    REQUIRE(map_cap > 450.0f);
    REQUIRE(map_cap < max_zoom);
    constexpr osc::f32 BELOW_MARGIN = 8.0f;
    constexpr osc::f32 ABOVE_MARGIN = 8.0f;
    const osc::f32 below_all = 50.0f - BELOW_MARGIN;
    const osc::f32 witness_only = 50.0f + ABOVE_MARGIN;
    const osc::f32 above_all = 200.0f + ABOVE_MARGIN;

    CHECK_FALSE(
        world.icons.should_draw_icon("witness", below_all, max_zoom));
    CHECK(world.icons.should_draw_icon("witness", witness_only, max_zoom));
    CHECK_FALSE(
        world.icons.should_draw_icon("gated", witness_only, max_zoom));
    CHECK(world.icons.should_draw_icon("gated", above_all, max_zoom));

    SECTION("the same for a unit at either edge of a view that is tilted") {
        // Nearer to the eye and farther from it than where the camera looks.
        for (const auto [id, z] : {std::pair{gated_a, 40.0f}, std::pair{gated_b, -40.0f}})
            world.sim.entity_registry().find(id)->set_position(
                {IconWorld::SPOT_X, 0, IconWorld::SPOT_Z + z});
        world.cam.set_distance(200.0f);
        const auto plane = world.cam.lod_plane();
        const auto width_at = [&](osc::f32 z) {
            return osc::renderer::lod_metric(plane, IconWorld::SPOT_X, 0, IconWorld::SPOT_Z + z);
        };
        REQUIRE(std::abs(width_at(40.0f) - width_at(-40.0f)) > 10.0f);
        CHECK(world.at_zoom(199.0f).first == 2); // the two witnesses
        CHECK(world.at_zoom(201.0f).first == 4);
    }

    SECTION("the predicate and the emitted quads change together") {
        const osc::f32 authored = 200.0f;
        CHECK_FALSE(world.icons.should_draw_icon("gated", authored - 0.01f, max_zoom));
        CHECK(world.icons.should_draw_icon("gated", authored, max_zoom));
        CHECK(world.at_zoom(authored + ABOVE_MARGIN).first == 4);
        CHECK(world.at_zoom(authored - BELOW_MARGIN).first == 2);
        CHECK(world.at_zoom(50.0f - BELOW_MARGIN).first == 0);
        CHECK(Renderer::fade_threshold_reached(0, 0, max_zoom));
        CHECK_FALSE(Renderer::fade_threshold_reached(map_cap - 1, 1.0e8f, max_zoom));
        CHECK(Renderer::fade_threshold_reached(map_cap, 1.0e8f, max_zoom));
    }

    SECTION("ui_NisRenderIcons disables them all") {
        world.icons.set_unit_icons_enabled(false);
        CHECK_FALSE(
            world.icons.should_draw_icon("witness", above_all, max_zoom));
        CHECK_FALSE(world.icons.should_draw_icon("gated", above_all, max_zoom));
        const auto [quads, active] = world.at_zoom(above_all);
        CHECK_FALSE(active);
        CHECK(quads == 0);
    }

    SECTION("above both thresholds: one authored icon per unit") {
        const auto [quads, active] = world.at_zoom(above_all);
        CHECK(active);
        CHECK(quads == world.units_spawned);  // 4 of 4 — nothing culled
    }

    SECTION("between thresholds: only the two witnesses have one") {
        const auto [quads, active] = world.at_zoom(witness_only);
        CHECK(active);
        CHECK(quads == 2);
    }

    SECTION("below both thresholds: none") {
        // From further up there are four again.
        REQUIRE(world.at_zoom(above_all).first == 4);
        const auto [quads, active] = world.at_zoom(below_all);
        CHECK_FALSE(active);
        CHECK(quads == 0);
        CHECK(world.units_spawned == 4);
    }

    SECTION("a unit without a StrategicIconName contributes none") { // exe 0x008618dc
        world.spawn("nameless");
        CHECK(world.at_zoom(above_all).first == 4);
    }

    SECTION("nor does what is still being built") { // exe 0x00861cd1
        auto& site = static_cast<osc::sim::Unit&>(*world.sim.entity_registry().find(gated_a));
        site.set_is_being_built(true);
        CHECK(world.at_zoom(above_all).first == 3);
        site.set_is_being_built(false);
        CHECK(world.at_zoom(above_all).first == 4);
    }

    SECTION("nor does what hangs on a carrier") { // exe 0x00861aff
        auto& registry = world.sim.entity_registry();
        auto& plane = static_cast<osc::sim::Unit&>(*registry.find(gated_a));
        plane.set_parent(gated_b, 0);
        CHECK(world.at_zoom(above_all).first == 4);
        static_cast<osc::sim::Unit&>(*registry.find(gated_b)).add_category("CARRIER");
        CHECK(world.at_zoom(above_all).first == 3);
        plane.clear_parent();
        plane.set_transport_id(gated_b);
        CHECK(world.at_zoom(above_all).first == 3);
    }

    SECTION("a destroyed unit contributes no icon") {
        // First there are four, so it is not the camera.
        CHECK(world.at_zoom(above_all).first == 4);
        for (osc::u32 id : {gated_a, gated_b}) {
            auto* e = world.sim.entity_registry().find(id);
            REQUIRE(e != nullptr);
            e->mark_destroyed();
        }
        CHECK(world.at_zoom(above_all).first == 2);
    }

    SECTION("selection uses one authored-state quad, never an extra rectangle") {
        std::set<osc::u32> selected{gated_a};
        const auto [quads, active] = world.at_zoom(above_all, &selected);
        REQUIRE(active);
        // The one that is selected is as large as its picture says, and there is nothing extra
        // around it.
        CHECK(quads == world.units_spawned);
        REQUIRE(world.icons.icon_rects().size() == world.units_spawned);
        const auto selected_extent = std::count_if(
            world.icons.icon_rects().begin(), world.icons.icon_rects().end(),
            [](const auto& rect) {
                return rect[2] == 20.0f && rect[3] == 20.0f;
            });
        CHECK(selected_extent == 1);
    }
}

namespace {

} // namespace

// By the pixels: an icon has black and white in it, and grey that takes the team's colour
// (primbatcher.fx, StrategicIconPS).
TEST_CASE("strategic icon atlas keeps the shipped glyph, not a flat plate",
          "[renderer][strategic-icons]") {
    using Renderer = osc::renderer::StrategicIconRenderer;

    SECTION("retail's colour key, on the populations the shipped file holds") {
        // From the game's own icon of a tank.
        CHECK_FALSE(Renderer::texel_takes_team_colour(0, 0, 0));       // outline
        CHECK_FALSE(Renderer::texel_takes_team_colour(255, 255, 255)); // pin
        CHECK(Renderer::texel_takes_team_colour(123, 125, 123));       // plate
        CHECK(Renderer::texel_takes_team_colour(90, 87, 90));          // bevel
        // Grey means near the middle of all three colours, not only as bright.
        CHECK_FALSE(Renderer::texel_takes_team_colour(255, 0, 0));
    }

    SECTION("the built atlas carries all three populations") {
        osc::lua::LuaState lua;
        osc::blueprints::BlueprintStore store(lua.raw());
        register_unit(store, lua.raw(), "tank0001", "icon_land2_directfire", 0,
                      FadeShape::Mesh, false);

        auto mount = std::make_unique<MemoryMount>();
        mount->add("/textures/ui/common/game/strategicicons/"
                   "icon_land2_directfire_rest.dds", synthetic_dxt5_icon());
        osc::vfs::VirtualFileSystem vfs;
        vfs.mount("/", std::move(mount));

        Renderer icons;
        const std::vector<osc::u8> pixels =
            icons.build_atlas_pixels(store, lua.raw(), &vfs);

        // First: the picture was found and read.
        REQUIRE(icons.atlas_stats().distinct_resolved_textures == 1);
        REQUIRE(icons.atlas_stats().decode_fallback_cells == 8); // 2 generic x 4 states
        const auto* tank = icons.blueprint_icon("tank0001");
        REQUIRE(tank != nullptr);
        REQUIRE(tank->texture_exists);

        // Only this one's.
        const osc::u32 cell = tank->cell_index;
        const osc::u32 cx = (cell % Renderer::ATLAS_COLS) * Renderer::ICON_CELL_SIZE;
        const osc::u32 cy = (cell / Renderer::ATLAS_COLS) * Renderer::ICON_CELL_SIZE;
        osc::u32 keyed = 0, dark = 0, light = 0;
        for (osc::u32 y = 0; y < Renderer::ICON_CELL_SIZE; ++y) {
            for (osc::u32 x = 0; x < Renderer::ICON_CELL_SIZE; ++x) {
                const size_t i =
                    (static_cast<size_t>(cy + y) * icons.atlas_width()
                     + (cx + x)) * 4;
                REQUIRE(i + 3 < pixels.size());
                if (pixels[i + 3] == 0) continue;
                const osc::u8 r = pixels[i], g = pixels[i + 1], b = pixels[i + 2];
                if (Renderer::texel_takes_team_colour(r, g, b)) keyed++;
                else if (static_cast<osc::u32>(r) + g + b < 383) dark++;
                else light++;
            }
        }
        // A row of each in 16 blocks, at its own size.
        CHECK(light == 64);
        CHECK(dark == 64);
        CHECK(keyed == 128);
        // And all of them together.
        CHECK(icons.atlas_stats().texels_unkeyed_light == 64);
        CHECK(icons.atlas_stats().texels_unkeyed_dark == 64);
        CHECK(icons.atlas_stats().texels_keyed >= 128);
    }
}

TEST_CASE("who only looks on sees every icon: army -1 has no fog", "[renderer][strategic-icons]") {
    IconWorld world;
    world.sim.add_army("ARMY_2", "ARMY_2");
    world.sim.set_alliance(0, 1, osc::sim::Alliance::Enemy);
    osc::map::Heightmap flat(256, 256, 0.1f, std::vector<osc::u16>(257 * 257, 0));
    world.sim.set_terrain(std::make_unique<osc::map::Terrain>(std::move(flat), 0.0f, false));
    world.sim.set_fog_of_war("unexplored");
    world.sim.build_visibility_grid();
    world.sim.set_fog_presentation_enabled(true);
    world.spawn("witness");
    world.sim.entity_registry().find(world.spawn("witness"))->set_army(1);
    world.sim.tick();
    const auto icons = [&](int army) {
        world.cam.set_distance(400);
        world.icons.update(*osc::picture::picture_of(world.sim, army), world.sim.terrain(), world.cam,
                           world.cam.view_proj(IconWorld::ASPECT), nullptr,
                           world.tex_cache, IconWorld::VIEWPORT_W, IconWorld::VIEWPORT_H,
                           osc::test::sight_in(world.sim.visibility_grid(), army).get(), {});
        return world.icons.icon_rects().size();
    };
    CHECK(icons(0) == 1);
    CHECK(icons(-1) == 2);
}

namespace {

/// Two armies in the fog. Mine has eyes and a radar, both out of the way until they are
/// moved; what the interface's scripts say of unknown contacts is there to be read.
struct ContactWorld : IconWorld {
    osc::sim::Unit* eyes = nullptr;
    osc::sim::Unit* radar = nullptr;

    ContactWorld() {
        const char* const scripts =
            "local kind = '/textures/ui/common/game/strategicicons/%s_%s.dds' "
            "local function of(name, hl) return string.format(kind, name, hl and 'over' or 'rest') end "
            "local modules = { "
            "['/lua/ui/game/strategicIcons.lua'] = { GenericIcons = { "
            "Structure = of('icon_structure_generic'), StructureHL = of('icon_structure_generic', true), "
            "Land = of('icon_land_generic'), LandHL = of('icon_land_generic', true), "
            "Naval = of('ship'), NavalHL = of('ship', true), "
            "Air = of('fighter'), AirHL = of('fighter', true) } }, "
            "['/lua/GameColors.lua'] = { GameColors = { PlayerColors = {}, UnidentifiedColor = 'FF405060', "
            "TeamColorMode = { Self = 'FF010000', Ally = 'FF020000', Enemy = 'FF030000', Neutral = 'FF040000' } } } } "
            "import = function(path) return modules[path] end";
        REQUIRE(lua.do_string(scripts));
        register_unit(store, lua.raw(), "no_picture", "icon_land3_sniper", 50,
                      FadeShape::DisplayMesh, false);
        icons.build_catalog(store, lua.raw(), &vfs);
        icons.pretend_atlas(); // a new catalogue has none
        sim.add_army("ARMY_2", "ARMY_2");
        sim.set_alliance(0, 1, osc::sim::Alliance::Enemy);
        sim.set_victory_condition("sandbox");
        osc::map::Heightmap flat(256, 256, 0.1f, std::vector<osc::u16>(257 * 257, 0));
        sim.set_terrain(std::make_unique<osc::map::Terrain>(std::move(flat), 0.0f, false));
        sim.set_fog_of_war("unexplored");
        sim.build_visibility_grid();
        sim.set_fog_presentation_enabled(true);
        eyes = &unit("nobody", 0);
        eyes->init_intel("Vision", 30);
        eyes->enable_intel("Vision");
        radar = &unit("nobody", 0);
        radar->init_intel("Radar", 30);
        radar->enable_intel("Radar");
        away(*eyes);
        away(*radar);
    }
    osc::sim::Unit& unit(const char* blueprint, int army, const char* moves = nullptr,
                         const char* layer = "Land") {
        // Whose it is has to be settled first: the registry keeps a list for each army.
        auto own = std::make_unique<osc::sim::Unit>();
        auto& u = *own;
        u.set_blueprint_id(blueprint);
        u.set_army(army);
        u.set_position({SPOT_X, 0, SPOT_Z});
        u.add_category("VISIBLETORECON");
        if (moves) u.set_motion_type(moves);
        u.set_layer(layer);
        sim.entity_registry().register_entity(std::move(own));
        return u;
    }
    void here(osc::sim::Unit& u) { u.set_position({SPOT_X + 4, 0, SPOT_Z}); }
    void away(osc::sim::Unit& u) { u.set_position({30, 0, 30}); }
    /// Every army looks round once.
    void look() {
        for (size_t i = 0; i < sim.army_count(); ++i) sim.tick();
    }
    std::optional<osc::renderer::StrategicIconRenderer::DrawnIcon> icon(osc::u32 id,
                                                                        osc::f32 zoom = 400) {
        cam.set_distance(zoom);
        const auto vp = cam.view_proj(ASPECT);
        const auto picture = osc::picture::picture_of(sim, 0);
        icons.update(*picture, sim.terrain(), cam, vp, nullptr, tex_cache, VIEWPORT_W, VIEWPORT_H,
                     osc::test::sight_in(sim.visibility_grid(), 0).get(), {});
        // A minimap goes by the same rules, but for the zoom (one function, exe 0x00874a49).
        const osc::u32 other = icons.add_view(*picture, sim.terrain(), cam, vp, nullptr, VIEWPORT_W, VIEWPORT_H,
                                              osc::test::sight_in(sim.visibility_grid(), 0).get(), {}, NAN, NAN, 1);
        std::array<std::optional<osc::renderer::StrategicIconRenderer::DrawnIcon>, 2> found;
        for (const auto& drawn : icons.drawn_icons()) {
            REQUIRE(drawn.view <= other);
            if (drawn.entity_id == id) found[drawn.view] = drawn;
        }
        REQUIRE(found[0].has_value() == found[1].has_value());
        if (found[0]) {
            CHECK(found[0]->cell == found[1]->cell);
            CHECK(found[0]->color == found[1]->color);
        }
        return found[0];
    }
    bool blip(osc::u32 id) const { return sim.get_blip_snapshot(id, 0) != nullptr; }
};

using osc::renderer::StrategicIconState;
using osc::renderer::UnknownKind;

} // namespace

TEST_CASE("a unit that has been seen keeps its icon on radar", "[renderer][strategic-icons]") {
    ContactWorld world;
    auto& tank = world.unit("witness", 1, "RULEUMT_Land");
    auto& plant = world.unit("plant", 1);
    const osc::u32 tank_id = tank.entity_id(), plant_id = plant.entity_id();
    world.here(*world.eyes);
    world.here(*world.radar);
    world.look();
    const auto tank_seen = world.icon(tank_id), plant_seen = world.icon(plant_id);
    REQUIRE((tank_seen && plant_seen));
    REQUIRE(tank_seen->cell == world.icons.blueprint_icon("witness")->cell_index);
    REQUIRE(plant_seen->cell == world.icons.blueprint_icon("plant")->cell_index);
    constexpr osc::f32 near_by = 10; // where a mesh is drawn
    CHECK_FALSE(world.icon(tank_id, near_by));

    world.away(*world.eyes);
    world.look();
    REQUIRE((world.blip(tank_id) && world.blip(plant_id)));
    for (const auto& [id, seen] : {std::pair{tank_id, tank_seen}, std::pair{plant_id, plant_seen}}) {
        const auto now = world.icon(id);
        REQUIRE(now);
        CHECK(now->cell == seen->cell);
        CHECK(now->color == seen->color);
    }
    // The tank has no mesh now, the building is drawn as it was last seen.
    CHECK(world.icon(tank_id, near_by));
    CHECK_FALSE(world.icon(plant_id, near_by));

    // Lost and found again it is somebody else; the building stays.
    world.away(*world.radar);
    world.look();
    CHECK_FALSE(world.icon(tank_id));
    REQUIRE(world.icon(plant_id));
    CHECK(world.icon(plant_id)->color == plant_seen->color);
    world.here(*world.radar);
    world.look();
    const auto again = world.icon(tank_id);
    REQUIRE(again);
    CHECK(again->cell == world.icons.unknown_cell(UnknownKind::Land, StrategicIconState::Rest));
}

TEST_CASE("what an objective is about has a mark under its icon", "[renderer][strategic-icons][mission]") {
    ContactWorld world;
    constexpr auto kNone = osc::renderer::StrategicIconRenderer::kNoCell;
    auto& tank = world.unit("witness", 1, "RULEUMT_Land");
    world.here(*world.eyes);
    world.here(*world.radar);
    world.look();
    const auto quads = [&] { return world.icons.icon_quad_count(); };
    REQUIRE(world.icon(tank.entity_id()));
    CHECK(world.icon(tank.entity_id())->underlay == kNone);
    const auto bare = quads();

    tank.set_strategic_underlay("icon_objective_primary");
    const auto marked = world.icon(tank.entity_id());
    REQUIRE(marked);
    CHECK(marked->underlay != kNone);
    CHECK(marked->underlay != marked->cell);
    CHECK(quads() == bare + 1);

    world.away(*world.eyes); // on radar it is marked as well
    world.look();
    CHECK(world.icon(tank.entity_id())->underlay == marked->underlay);
    tank.set_strategic_underlay("icon_nobody_has_drawn");
    CHECK(world.icon(tank.entity_id())->underlay == kNone);
    tank.set_strategic_underlay("");
    CHECK(world.icon(tank.entity_id())->underlay == kNone);
}

TEST_CASE("a contact nobody has looked at is grey, and one of four kinds",
          "[renderer][strategic-icons]") {
    ContactWorld world;
    const bool omni = GENERATE(false, true);
    if (omni) {
        world.radar->init_intel("Omni", 30);
        world.radar->enable_intel("Omni");
        world.radar->disable_intel("Radar");
    }
    const std::array<std::pair<osc::u32, UnknownKind>, 4> contacts{{
        {world.unit("plant", 1).entity_id(), UnknownKind::Structure},
        {world.unit("witness", 1, "RULEUMT_Land").entity_id(), UnknownKind::Land},
        {world.unit("witness", 1, "RULEUMT_Water", "Water").entity_id(), UnknownKind::Naval},
        {world.unit("witness", 1, "RULEUMT_Air", "Air").entity_id(), UnknownKind::Air},
    }};
    const osc::u32 nameless = world.unit("nameless", 1, "RULEUMT_Land").entity_id();
    world.here(*world.radar);
    world.look();
    const auto grey = osc::core::color_components(*osc::core::decode_color("FF405060"));
    std::set<osc::u32> cells;
    for (const auto& [id, kind] : contacts) {
        CAPTURE(static_cast<int>(kind));
        const auto drawn = world.icon(id);
        REQUIRE(drawn);
        CHECK(drawn->cell == world.icons.unknown_cell(kind, StrategicIconState::Rest));
        CHECK(drawn->color == std::array<osc::f32, 3>{grey[0], grey[1], grey[2]});
        CHECK(world.icon(id, 10)); // there is no mesh, however near
        cells.insert(drawn->cell);
    }
    CHECK(cells.size() == contacts.size());
    REQUIRE(world.blip(nameless));
    CHECK_FALSE(world.icon(nameless)); // a unit without an icon has none on radar either
}

TEST_CASE("by friend and foe an icon has the colour of what its army is to the viewer", "[renderer][strategic-icons]") {
    ContactWorld world;
    world.sim.army_at(0)->set_color({0, 7, 0});
    world.sim.army_at(1)->set_color({0, 8, 0});
    const auto mine = world.unit("witness", 0).entity_id();
    const auto theirs = world.unit("witness", 1, "RULEUMT_Land").entity_id();
    world.here(*world.eyes);
    world.here(*world.radar);
    world.look();
    const auto red = [&](osc::u32 id) {
        const auto drawn = world.icon(id);
        REQUIRE(drawn);
        return std::lround(drawn->color[0] * 255.0f);
    };
    const auto own = world.icon(mine)->color, other = world.icon(theirs)->color;
    REQUIRE(own != other);

    osc::renderer::TeamColors colors{.on = true};
    world.icons.set_team_colors(colors);
    CHECK(red(mine) == 1);
    CHECK(red(theirs) == 3);
    // An alliance that changes meanwhile, as this army sees it.
    world.sim.set_alliance(0, 1, osc::sim::Alliance::Ally);
    CHECK(red(theirs) == 2);
    world.sim.set_alliance(0, 1, osc::sim::Alliance::Neutral);
    CHECK(red(theirs) == 4);

    // FAF: a colour for each army, whoever is whose friend.
    colors.by_army = {{5 / 255.0f, 0, 0}, {6 / 255.0f, 0, 0}};
    world.icons.set_team_colors(colors);
    CHECK(red(mine) == 5);
    CHECK(red(theirs) == 6);

    // Who only looks on has no friends.
    world.icons.update(*osc::picture::picture_of(world.sim, -1), world.sim.terrain(), world.cam,
                       world.cam.view_proj(IconWorld::ASPECT), nullptr, world.tex_cache,
                       IconWorld::VIEWPORT_W, IconWorld::VIEWPORT_H, nullptr, {});
    for (const auto& drawn : world.icons.drawn_icons())
        if (drawn.entity_id == mine) CHECK(drawn.color == own);

    // And what nobody has looked at is not given away by a colour.
    world.away(*world.eyes);
    world.away(*world.radar);
    world.look();
    world.here(*world.radar);
    world.look();
    REQUIRE(world.icon(theirs));
    CHECK(world.icon(theirs)->color == world.icons.unknown_color());

    world.icons.set_team_colors({});
    CHECK(world.icon(mine)->color == own);
}

TEST_CASE("the icon of what is killed where something detects it goes at once",
          "[renderer][strategic-icons]") {
    ContactWorld world;
    const bool seen = GENERATE(false, true), building = GENERATE(false, true);
    CAPTURE(seen, building);
    auto& target = building ? world.unit("plant", 1) : world.unit("witness", 1, "RULEUMT_Land");
    const osc::u32 id = target.entity_id();
    world.here(*world.radar);
    if (seen) world.here(*world.eyes);
    world.look();
    world.away(*world.eyes);
    world.look();
    REQUIRE(world.icon(id));
    target.mark_killed(); // it dies for a while yet
    world.sim.tick();
    world.sim.tick();
    REQUIRE(world.blip(id));
    CHECK_FALSE(world.icon(id));
    CHECK_FALSE(world.sim.selectable_by_id(id, 0));
    world.sim.entity_registry().unregister_entity(id);
    world.look();
    CHECK(world.blip(id) == building); // until somebody has looked
    CHECK_FALSE(world.icon(id));

    // One's own has none either.
    auto& mine = world.unit("witness", 0, "RULEUMT_Land");
    REQUIRE(world.icon(mine.entity_id()));
    mine.mark_killed();
    CHECK_FALSE(world.icon(mine.entity_id()));
}

TEST_CASE("a jammer's false contacts stay until the army looks round",
          "[renderer][strategic-icons]") {
    ContactWorld world;
    auto& jammer = world.unit("witness", 1, "RULEUMT_Land");
    jammer.set_jammer({2, 5, 10});
    jammer.init_intel("Jammer", 1);
    jammer.enable_intel("Jammer");
    const osc::u32 id = jammer.entity_id();
    world.here(*world.radar);
    const auto fakes = [&] {
        std::vector<osc::u32> found;
        world.sim.entity_registry().for_each([&](const osc::sim::Entity& e) {
            if (e.is_decoy() && world.blip(e.entity_id())) found.push_back(e.entity_id());
        });
        return found;
    };
    // They come when my army looks round, so the next tick is the other army's.
    for (int i = 0; i < 20 && fakes().empty(); ++i) world.sim.tick();
    const auto given = fakes();
    REQUIRE(given.size() == 2);
    const auto real = world.icon(id);
    REQUIRE(real);
    for (const osc::u32 fake : given) {
        REQUIRE(world.icon(fake));
        CHECK(world.icon(fake)->cell == real->cell);
        CHECK(world.icon(fake)->color == real->color);
    }

    // In the original the dead byte is copied for the real one alone.
    jammer.mark_killed();
    jammer.disable_intel("Jammer"); // as its script does
    world.sim.tick();
    CHECK_FALSE(world.icon(id));
    for (const osc::u32 fake : given) CHECK(world.icon(fake));
    world.look();
    CHECK(fakes().empty());
    for (const osc::u32 fake : given) CHECK_FALSE(world.icon(fake));
}

TEST_CASE("a contact whose picture is missing has an icon only while it is unknown",
          "[renderer][strategic-icons]") {
    ContactWorld world;
    const osc::u32 id = world.unit("no_picture", 1, "RULEUMT_Land").entity_id();
    REQUIRE_FALSE(world.icons.blueprint_icon("no_picture")->texture_exists);
    world.here(*world.radar);
    world.look();
    const auto unknown = world.icon(id);
    REQUIRE(unknown);
    CHECK(unknown->cell == world.icons.unknown_cell(UnknownKind::Land, StrategicIconState::Rest));
    world.here(*world.eyes);
    world.look();
    world.away(*world.eyes);
    world.look();
    REQUIRE(world.blip(id));
    CHECK_FALSE(world.icon(id));
}

TEST_CASE("a building that went unnoticed is half as bright until its place is seen",
          "[renderer][strategic-icons]") {
    ContactWorld world;
    auto& plant = world.unit("plant", 1);
    const osc::u32 id = plant.entity_id();
    world.here(*world.eyes);
    world.look();
    const auto bright = world.icon(id);
    REQUIRE(bright);
    world.away(*world.eyes);
    // Killed where nothing detects it, or gone without being killed, as by an upgrade.
    const bool killed = GENERATE(true, false);
    if (!killed) world.here(*world.radar);
    world.look();
    if (killed) plant.mark_killed();
    world.look();
    REQUIRE(world.icon(id));
    CHECK(world.icon(id)->color == bright->color); // it still stands, or is about to go
    world.sim.entity_registry().unregister_entity(id);
    world.look();
    const auto dark = world.icon(id);
    REQUIRE(dark);
    CHECK(dark->cell == bright->cell);
    for (size_t channel = 0; channel < 3; ++channel) {
        const int was = static_cast<int>(std::lround(bright->color[channel] * 255));
        CHECK(std::lround(dark->color[channel] * 255) == was / 2);
    }
    CHECK(world.sim.selectable_by_id(id, 0));
    world.here(*world.eyes);
    world.look();
    CHECK_FALSE(world.icon(id));
    CHECK_FALSE(world.blip(id));
}

TEST_CASE("aircraft lie over the ground's icons, then the important, the selected, the one under the mouse",
          "[renderer][strategic-icons]") { // exe 0x00861e52
    IconWorld world;
    lua_State* L = world.lua.raw();
    const auto make = [&](const char* id, double priority, bool flies) {
        register_unit(world.store, L, id, "icon_land1_engineer", 50, FadeShape::DisplayMesh, false);
        world.store.push_lua_table(*world.store.find(id), L);
        set_number(L, lua_gettop(L), "StrategicIconSortPriority", priority);
        lua_pushstring(L, "Air");
        lua_newtable(L);
        lua_pushstring(L, "CanFly");
        lua_pushboolean(L, flies);
        lua_rawset(L, -3);
        lua_rawset(L, -3);
        lua_pop(L, 1);
    };
    make("chief", 0, false);
    make("wing", 100, true);
    make("tank", 100, false);
    world.icons.build_catalog(world.store, L, &world.vfs);
    world.icons.pretend_atlas();
    const osc::u32 chief = world.spawn("chief"), wing = world.spawn("wing"),
                   tank = world.spawn("tank");
    // Side by side, so that the mouse is on one of them only.
    float x = IconWorld::SPOT_X - 20;
    for (const osc::u32 id : {chief, wing, tank}) {
        world.sim.entity_registry().find(id)->set_position({x, 0, IconWorld::SPOT_Z});
        x += 20;
    }
    const auto order = [&] {
        std::vector<osc::u32> ids;
        for (const auto& icon : world.icons.drawn_icons()) ids.push_back(icon.entity_id);
        return ids;
    };
    using Order = std::vector<osc::u32>;
    world.at_zoom(300.0f);
    CHECK(order() == Order{tank, wing, chief});
    const std::set<osc::u32> selected{tank};
    world.at_zoom(300.0f, &selected);
    CHECK(order() == Order{wing, chief, tank});
    // In the middle is the aircraft.
    world.at_zoom(300.0f, &selected, IconWorld::VIEWPORT_W / 2.0f, IconWorld::VIEWPORT_H / 2.0f);
    CHECK(order() == Order{chief, tank, wing});
}

TEST_CASE("icons always on are drawn over the meshes, and on a minimap they always are",
          "[renderer][strategic-icons]") {
    IconWorld world;
    world.spawn("witness");
    const osc::f32 near_by = 10.0f;
    REQUIRE(world.at_zoom(near_by) == std::pair<osc::u32, bool>{0, false});
    REQUIRE(world.at_zoom(400.0f) == std::pair<osc::u32, bool>{1, true});

    const auto* option = osc::ui::find_console_var("ui_AlwaysRenderStrategicIcons");
    REQUIRE(option);
    osc::ui::console_var_apply(*option, "1");
    world.icons.set_always_icons(osc::renderer::PresentationSwitches::current().always_icons);
    osc::ui::console_vars_reset();
    CHECK(world.at_zoom(near_by) == std::pair<osc::u32, bool>{1, false});
    CHECK_FALSE(world.icons.should_draw_icon("witness", near_by, world.cam.max_zoom()));

    world.icons.set_always_icons(false);
    CHECK(world.at_zoom(near_by).first == 0);
    world.cam.set_ortho(true);
    CHECK(world.at_zoom(near_by).first == 1);
}

TEST_CASE("strategic icon texture resolver accepts names and literal paths",
          "[renderer][strategic-icons]") {
    using Renderer = osc::renderer::StrategicIconRenderer;
    CHECK(Renderer::resolve_texture_path("icon_bot3_directfire") ==
          "/textures/ui/common/game/strategicicons/"
          "icon_bot3_directfire_rest.dds");
    CHECK(Renderer::resolve_texture_path(
              "\\textures\\ui\\common\\game\\icon-nuke_bmp.dds") ==
          "/textures/ui/common/game/icon-nuke_bmp.dds");
}

TEST_CASE("resource markers use retail textures cutoff and two-pass shader",
          "[renderer][strategic-icons][resource-icons]") {
    using Renderer = osc::renderer::StrategicIconRenderer;

    osc::lua::LuaState lua;
    osc::blueprints::BlueprintStore store(lua.raw());
    auto mount = std::make_unique<MemoryMount>();
    add_icon_states(*mount, "icon_land_generic");
    add_icon_states(*mount, "icon_structure_generic");
    mount->add("/env/common/splats/mass_strategic.dds",
               synthetic_dxt5_icon(32, 32));
    mount->add("/env/common/splats/hydrocarbon_strategic.dds",
               synthetic_dxt5_icon(32, 32));
    osc::vfs::VirtualFileSystem vfs;
    vfs.mount("/", std::move(mount));

    osc::sim::SimState sim(lua.raw(), &store);
    sim.add_resource_deposit({128.0f, 0.0f, 128.0f, 2.0f,
                              osc::sim::ResourceDeposit::Mass});
    sim.add_resource_deposit({128.0f, 0.0f, 128.0f, 3.0f,
                              osc::sim::ResourceDeposit::Hydrocarbon});

    Renderer icons;
    const auto atlas = icons.build_atlas_pixels(store, lua.raw(), &vfs);
    REQUIRE_FALSE(atlas.empty());
    REQUIRE(icons.atlas_stats().resource_textures_resolved == 2);
    icons.pretend_atlas();

    osc::renderer::Camera camera;
    camera.init(512.0f, 512.0f);
    camera.set_target(128.0f, 128.0f);
    osc::renderer::TextureCache texture_cache;
    constexpr osc::u32 W = 1600;
    constexpr osc::u32 H = 900;
    constexpr osc::f32 ASPECT = static_cast<osc::f32>(W) / H;

    CHECK_FALSE(Renderer::resource_threshold_reached(75.0f));
    CHECK(Renderer::resource_threshold_reached(75.01f));
    CHECK_FALSE(Renderer::resource_threshold_reached(
        std::numeric_limits<osc::f32>::quiet_NaN()));

    camera.set_distance(50.0f);
    REQUIRE(osc::renderer::lod_metric(camera.lod_plane(), 128.0f, 0.0f, 128.0f) <
            Renderer::RESOURCE_LOD_CUTOFF);
    icons.update(*osc::picture::picture_of(sim, 0), sim.terrain(), camera, camera.view_proj(ASPECT), nullptr,
                 texture_cache, W, H, nullptr, {});
    CHECK(icons.icon_quad_count() == 0);
    CHECK(icons.resource_quad_count() == 0);
    CHECK(icons.quad_count() == 0);

    camera.set_distance(100.0f);
    REQUIRE(osc::renderer::lod_metric(camera.lod_plane(), 128.0f, 0.0f, 128.0f) >
            Renderer::RESOURCE_LOD_CUTOFF);
    icons.update(*osc::picture::picture_of(sim, 0), sim.terrain(), camera, camera.view_proj(ASPECT), nullptr,
                 texture_cache, W, H, nullptr, {});
    // Two deposits, one of each kind, where the camera looks.
    REQUIRE(sim.resource_deposits().size() == 2);
    CHECK(icons.icon_quad_count() == 0);
    CHECK(icons.resource_quad_count() == 2);
    CHECK(icons.quad_count() == 2);

    // Of the ground in play it has to be all of the deposit (exe 0x00868991): the mass here is
    // two wide and the hydrocarbon three.
    const auto shown_when_in_play_from = [&](osc::f32 x0) {
        REQUIRE(camera.set_playable_rect(x0, 0, 512, 512));
        icons.update(*osc::picture::picture_of(sim, 0), sim.terrain(), camera, camera.view_proj(ASPECT), nullptr,
                     texture_cache, W, H, nullptr, {});
        return icons.resource_quad_count();
    };
    CHECK(shown_when_in_play_from(126) == 2);
    CHECK(shown_when_in_play_from(127) == 1);
    CHECK(shown_when_in_play_from(128) == 0);
    CHECK(shown_when_in_play_from(200) == 0);

    struct Shader {
        const char* source;
        const char* name;
        bool vertex;
    };
    const std::array shaders{
        Shader{osc::renderer::shaders::resource_icon_vert,
               "resource_icon.vert", true},
        Shader{osc::renderer::shaders::resource_icon_frag,
               "resource_icon.frag", false},
        Shader{osc::renderer::shaders::resource_icon_glow_frag,
               "resource_icon_glow.frag", false},
    };
    for (const auto& shader : shaders) {
        std::string error;
        INFO(shader.name);
        REQUIRE(osc::renderer::validate_glsl(
            shader.source, shader.name, shader.vertex, error));
        INFO(error);
    }

    const std::string_view vertex =
        osc::renderer::shaders::resource_icon_vert;
    const std::string_view glow =
        osc::renderer::shaders::resource_icon_glow_frag;
    CHECK(vertex.find("0.0277 * length(pixel)") != std::string_view::npos);
    CHECK(glow.find("0.6 * height * height") != std::string_view::npos);
}
