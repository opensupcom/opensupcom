#include <catch2/catch_test_macros.hpp>

#include "drawn_match.hpp"
#include "blueprints/blueprint_store.hpp"
#include "lua/lua_state.hpp"
#include "renderer/camera.hpp"
#include "renderer/overlay_renderer.hpp"
#include "renderer/presentation_switches.hpp"
#include "renderer/texture_cache.hpp"
#include "sim/sim_state.hpp"
#include "sim/manipulator.hpp"
#include "sim/unit.hpp"
#include "sim/projectile.hpp"
#include "map/terrain.hpp"
#include "map/visibility_grid.hpp"
#include "one_font.hpp"
#include "real_window.hpp"
#include "ui/ui_control.hpp"
#include "ui/world_view.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <array>
#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <set>

namespace {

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

void set_bool(lua_State* L, int table, const char* key, bool value) {
    lua_pushstring(L, key);
    lua_pushboolean(L, value ? 1 : 0);
    lua_rawset(L, table);
}

void register_unit(osc::blueprints::BlueprintStore& store, lua_State* L,
                   const char* id, bool render) {
    lua_newtable(L);
    const int bp = lua_gettop(L);
    set_string(L, bp, "BlueprintId", id);
    set_bool(L, bp, "LifeBarRender", render);
    if (std::string_view(id) != "nameless") {
        lua_pushstring(L, "StrategicIconName");
        lua_pushstring(L, "icon_land_generic");
        lua_rawset(L, bp);
    }
    set_number(L, bp, "LifeBarOffset", 0.4);
    set_number(L, bp, "LifeBarSize", 1.5);
    set_number(L, bp, "LifeBarHeight", 0.075);
    store.register_blueprint(L, osc::blueprints::BlueprintType::Unit, bp);
    lua_pop(L, 1);
}

struct LifeBarWorld {
    static constexpr osc::u32 W = 1600;
    static constexpr osc::u32 H = 900;
    static constexpr osc::f32 ASPECT =
        static_cast<osc::f32>(W) / static_cast<osc::f32>(H);
    static constexpr osc::f32 X = 128.0f;
    static constexpr osc::f32 Z = 128.0f;

    osc::lua::LuaState lua;
    osc::blueprints::BlueprintStore store{lua.raw()};
    osc::sim::SimState sim{lua.raw(), &store};
    osc::renderer::OverlayRenderer overlay;
    osc::renderer::TextureCache textures;
    osc::renderer::Camera camera;

    LifeBarWorld() {
        register_unit(store, lua.raw(), "shown", true);
        register_unit(store, lua.raw(), "hidden", false);
        register_unit(store, lua.raw(), "nameless", true);
        sim.add_army("ARMY_1", "ARMY_1");
        overlay.build_life_bar_catalog(store, lua.raw());
        camera.init(512.0f, 512.0f);
        camera.set_target(X, Z);
    }

    osc::u32 spawn(const char* id, osc::f32 health = 100.0f) {
        auto unit = std::make_unique<osc::sim::Unit>();
        unit->set_blueprint_id(id);
        unit->set_army(0);
        unit->set_position({X, 0.0f, Z});
        unit->set_max_health(100.0f);
        unit->set_health(health);
        return sim.entity_registry().register_entity(std::move(unit));
    }

    void at_zoom(
        osc::f32 zoom, const osc::renderer::PresentationSwitches& switches = {},
        osc::u32 under_mouse = 0,
        int army = 0, osc::f32 pixel_scale = 1.0f) {
        camera.set_distance(zoom);
        overlay.update(*osc::picture::picture_of(sim, army), camera, camera.view_proj(ASPECT),
                       textures, W, H, 0.0f, nullptr, osc::test::sight_in(sim.visibility_grid(), army).get(), {},
                       switches, pixel_scale, under_mouse);
    }
};

} // namespace

TEST_CASE("ordinary projectile markers use authored pixel size above retail zoom",
          "[renderer][projectile-markers]") {
    LifeBarWorld world;
    auto* L = world.lua.raw();
    for (const char* id : {"small", "large", "named", "helper"}) {
        lua_newtable(L);
        const int bp = lua_gettop(L);
        set_string(L, bp, "BlueprintId", id);
        if (std::string_view(id) != "helper") {
            lua_pushstring(L, "Categories");
            lua_newtable(L);
            lua_pushstring(L, "PROJECTILE");
            lua_rawseti(L, -2, 1);
            lua_rawset(L, bp);
        }
        if (std::string_view(id) == "named")
            set_string(L, bp, "StrategicIconName", "/authored.dds");
        lua_pushstring(L, "Display");
        lua_newtable(L);
        if (std::string_view(id) == "large")
            set_number(L, lua_gettop(L), "StrategicIconSize", 4.0);
        lua_rawset(L, bp);
        world.store.register_blueprint(L, osc::blueprints::BlueprintType::Projectile, bp);
        lua_pop(L, 1);
        auto p = std::make_unique<osc::sim::Projectile>();
        p->set_blueprint_id(id);
        p->set_army(0);
        p->set_position({LifeBarWorld::X, 0.0f, LifeBarWorld::Z});
        world.sim.entity_registry().register_entity(std::move(p));
    }
    world.overlay.build_projectile_marker_catalog(world.store, L);
    REQUIRE(world.overlay.projectile_marker_style("small"));
    CHECK(world.overlay.projectile_marker_style("small")->size == 1.0f);
    CHECK(world.overlay.projectile_marker_style("large")->size == 4.0f);
    CHECK(world.overlay.projectile_marker_style("named")->named_icon);
    CHECK_FALSE(world.overlay.projectile_marker_style("helper")->projectile_category);
    world.at_zoom(127.0f);
    CHECK(world.overlay.projectile_marker_probes().empty());
    world.at_zoom(128.0f);
    REQUIRE(world.overlay.projectile_marker_probes().size() == 2);
    std::vector<float> sizes;
    for (const auto& probe : world.overlay.projectile_marker_probes()) sizes.push_back(probe.size);
    std::sort(sizes.begin(), sizes.end());
    CHECK(sizes == std::vector<float>{1.0f, 4.0f});
    world.at_zoom(500.0f);
    REQUIRE(world.overlay.projectile_marker_probes().size() == 2);
    sizes.clear();
    for (const auto& probe : world.overlay.projectile_marker_probes()) sizes.push_back(probe.size);
    std::sort(sizes.begin(), sizes.end());
    CHECK(sizes == std::vector<float>{1.0f, 4.0f}); // no world-distance shrinking
    osc::renderer::PresentationSwitches off;
    off.strategic_projectile_lod = 1000.0f;
    world.at_zoom(500.0f, off);
    CHECK(world.overlay.projectile_marker_probes().empty());
}

TEST_CASE("a shot's mark is as large beside the icons on a Retina screen as on another",
          "[renderer][projectile-markers]") {
    using osc::f32;
    using osc::renderer::OverlayRenderer;
    const auto pixels = [](const osc::renderer::ProjectileMarkerStyle& style, f32 scale,
                           f32 icon_scale = 1.0f) {
        return OverlayRenderer::projectile_marker_pixels(style, scale, icon_scale);
    };
    osc::renderer::ProjectileMarkerStyle dot, picture;
    picture.named_icon = true;
    picture.width = 13; // an odd one loses a pixel, as in the original
    picture.height = 24;
    for (const f32 size : {1.0f, 2.0f, 3.0f}) {
        CAPTURE(size);
        dot.size = size;
        CHECK(pixels(dot, 1.0f) == std::array<f32, 2>{size, size});
        CHECK(pixels(dot, 2.0f) == std::array<f32, 2>{size * 2, size * 2});
        for (const f32 scale : {0.5f, 1.25f, 1.5f, 1.75f, 3.0f}) {
            CAPTURE(scale);
            const f32 wide = pixels(dot, scale)[0];
            CHECK(wide == std::floor(wide)); // whole pixels
            CHECK(wide >= 1.0f);
            CHECK(std::abs(wide - size * scale) <= 0.5f);
        }
        // FAF's ui_ProjectileIconScale works on what there is without it.
        CHECK(pixels(dot, 2.0f, 1.5f)[0] == pixels(dot, 2.0f)[0] * 1.5f);
    }
    // The heavier weapon has the larger mark, in between too.
    dot.size = 1.0f;
    const f32 light = pixels(dot, 1.5f)[0];
    dot.size = 2.0f;
    CHECK(light < pixels(dot, 1.5f)[0]);
    CHECK(pixels(picture, 1.0f) == std::array<f32, 2>{12, 24});
    CHECK(pixels(picture, 2.0f) == std::array<f32, 2>{24, 48});

    // And what is drawn asks that rule, with the scale of the interface.
    LifeBarWorld world;
    auto* L = world.lua.raw();
    lua_newtable(L);
    set_string(L, lua_gettop(L), "BlueprintId", "shell");
    lua_pushstring(L, "Categories");
    lua_newtable(L);
    lua_pushstring(L, "PROJECTILE");
    lua_rawseti(L, -2, 1);
    lua_rawset(L, -3);
    world.store.register_blueprint(L, osc::blueprints::BlueprintType::Projectile, lua_gettop(L));
    lua_pop(L, 1);
    auto p = std::make_unique<osc::sim::Projectile>();
    p->set_blueprint_id("shell");
    p->set_army(0);
    p->set_position({LifeBarWorld::X, 0.0f, LifeBarWorld::Z});
    world.sim.entity_registry().register_entity(std::move(p));
    world.overlay.build_projectile_marker_catalog(world.store, L);
    const auto drawn = [&](f32 scale) {
        world.at_zoom(200.0f, {}, 0, 0, scale);
        const auto& probes = world.overlay.projectile_marker_probes();
        REQUIRE(probes.size() == 1);
        return probes[0].size;
    };
    CHECK(drawn(2.0f) == 2 * drawn(1.0f));
}

namespace {

/// Blueprints of shots, each with a StrategicIconSize, and a camera over a whole map as the
/// minimap has it.
void register_shot(LifeBarWorld& world, const char* id, double size) {
    auto* L = world.lua.raw();
    lua_newtable(L);
    const int bp = lua_gettop(L);
    set_string(L, bp, "BlueprintId", id);
    lua_pushstring(L, "Categories");
    lua_newtable(L);
    lua_pushstring(L, "PROJECTILE");
    lua_rawseti(L, -2, 1);
    lua_rawset(L, bp);
    lua_pushstring(L, "Display");
    lua_newtable(L);
    set_number(L, lua_gettop(L), "StrategicIconSize", size);
    lua_rawset(L, bp);
    world.store.register_blueprint(L, osc::blueprints::BlueprintType::Projectile, bp);
    lua_pop(L, 1);
}

osc::u32 shoot(LifeBarWorld& world, const char* id, osc::f32 x, osc::f32 z, int army = 0) {
    auto p = std::make_unique<osc::sim::Projectile>();
    p->set_blueprint_id(id);
    p->set_army(army);
    p->set_position({x, 0.0f, z});
    return world.sim.entity_registry().register_entity(std::move(p));
}

osc::renderer::Camera whole_map(osc::f32 width, osc::f32 depth) {
    osc::renderer::Camera c;
    c.init(width, depth);
    c.set_ortho(true);
    c.set_viewport(200, 200);
    c.reset();
    return c;
}

} // namespace

TEST_CASE("Every view has the marks of shots, by its own zoom",
          "[renderer][projectile-markers][minimap]") {
    using namespace osc;
    LifeBarWorld world;
    register_shot(world, "shell", 1);
    register_shot(world, "bomb", 3);
    world.overlay.build_projectile_marker_catalog(world.store, world.lua.raw());
    const renderer::PresentationSwitches switches;
    const auto add = [&](const renderer::Camera& c, f32 scale = 1.0f) {
        return world.overlay.add_projectile_view(
            *picture::picture_of(world.sim, 0), c, c.view_proj(1.0f), 200, 200, scale, std::nullopt,
            test::sight_in(world.sim.visibility_grid(), 0).get(), {}, switches);
    };
    const auto of = [&](u32 view) {
        std::vector<renderer::ProjectileMarkerProbe> out;
        for (const auto& probe : world.overlay.projectile_marker_probes())
            if (probe.view == view) out.push_back(probe);
        return out;
    };
    const u32 shell = shoot(world, "shell", 40, 60);
    const u32 bomb = shoot(world, "bomb", 200, 100);

    // The main view is near the ground and has none of them. A map of any size shown whole
    // has them all, where they are.
    for (const f32 size : {256.0f, 512.0f, 1024.0f, 4096.0f}) {
        CAPTURE(size);
        world.at_zoom(switches.strategic_projectile_lod - 1);
        CHECK(of(0).empty());
        const auto map = whole_map(size, size);
        CHECK(map.distance() >= switches.strategic_projectile_lod);
        const u32 view = add(map, 2.0f);
        CHECK(view == 1);
        const auto marks = of(view);
        REQUIRE(marks.size() == 2);
        CHECK(marks[0].entity_id == shell);
        CHECK(marks[1].entity_id == bomb);
        const f32 pixel = map.distance() / 200;
        CHECK(std::abs((marks[1].x - marks[0].x) * pixel - 160) <= pixel);
        CHECK(std::abs((marks[1].y - marks[0].y) * pixel - 40) <= pixel);
        CHECK(marks[0].size == 2);
        CHECK(marks[1].size == 6);
        CHECK(world.overlay.projectile_draws(view) == 1); // and one draw call has them both
    }
    // Zoomed in it goes by the same number as the main view, and that is the player's.
    auto near = whole_map(512, 512);
    near.set_target(40, 60);
    near.set_distance(switches.strategic_projectile_lod - 1);
    world.at_zoom(50.0f);
    CHECK(of(add(near)).empty());
    near.set_distance(switches.strategic_projectile_lod);
    CHECK(of(add(near)).size() == 1); // the other one is outside

    // The main view and two others, all at once.
    world.at_zoom(500.0f);
    const auto map = whole_map(512, 512);
    CHECK(of(add(map)).size() == 2);
    CHECK(of(add(map)).size() == 2);
    CHECK(of(0).size() == 2);

    // Another army's is there if it is seen, and not else.
    world.sim.add_army("ARMY_2", "ARMY_2");
    map::Heightmap hm(512, 512, 0.1f, std::vector<u16>(513 * 513, 0));
    world.sim.set_terrain(std::make_unique<map::Terrain>(std::move(hm), 0, false));
    world.sim.build_visibility_grid();
    const u32 theirs = shoot(world, "shell", 300, 300, 1);
    const auto sees_it = [&] {
        world.at_zoom(50.0f);
        for (const auto& probe : of(add(map)))
            if (probe.entity_id == theirs) return true;
        return false;
    };
    *world.sim.visibility_grid() = map::VisibilityGrid(512, 512);
    CHECK_FALSE(sees_it());
    world.sim.visibility_grid()->paint_circle(0, 300, 300, 20, map::VisFlag::Radar);
    CHECK_FALSE(sees_it());
    world.sim.visibility_grid()->paint_circle(0, 300, 300, 20, map::VisFlag::SurfaceVision);
    CHECK(sees_it());
}

TEST_CASE("The minimap shows shots, and nothing of them beside it",
          "[renderer][projectile-markers][minimap][gpu]") {
    using namespace osc;
    if (!test::GpuProbe::instance()) SKIP(test::GpuProbe::reason());
    LifeBarWorld world;
    map::Heightmap hm(256, 256, 0.1f, std::vector<u16>(257 * 257, 0));
    world.sim.set_terrain(std::make_unique<map::Terrain>(std::move(hm), 0, false));
    register_shot(world, "bomb", 4);
    for (const int scale : {1, 2}) {
        CAPTURE(scale);
        test::RealWindow window(400, 300, scale);
        auto& renderer = window.renderer();
        renderer.set_player_army(0);
        renderer.build_scene(std::make_unique<picture::PictureSource>(world.sim), nullptr, world.lua.raw(), &world.store);
        renderer.camera().init(256, 256);
        renderer.camera().set_terrain(world.sim.terrain());
        renderer.camera().set_target(200, 200);
        renderer.camera().set_distance(30);
        ui::UIControlRegistry registry;
        ui::WorldView view;
        view.create_camera("Second", world.sim.terrain(), 256, 256);
        view.set_cartographic(true);
        lua_newtable(world.lua.raw()); // where the interface has it, asked every frame
        for (const auto& [side, at] : {std::pair{"Left", 50}, {"Top", 40}, {"Right", 250},
                                       {"Bottom", 240}})
            set_number(world.lua.raw(), lua_gettop(world.lua.raw()), side, at);
        view.set_lua_table_ref(luaL_ref(world.lua.raw(), LUA_REGISTRYINDEX));
        view.place(50, 40, 200, 200);
        view.camera()->reset();
        registry.add_world_view(&view);
        /// How many pixels are yellow, and the box round them.
        struct Yellow { int count = 0; u32 left = ~0u, top = ~0u, right = 0, bottom = 0; };
        const auto yellow = [&] {
            renderer.look_again();
            for (int frame = 0; frame < 20; ++frame) renderer.render(world.lua.raw(), &registry);
            const auto shot = window.picture();
            Yellow out;
            for (u32 y = 0; y < shot.height; ++y)
                for (u32 x = 0; x < shot.width; ++x)
                    if (shot.at(x, y) == 0xFFFF00) {
                        ++out.count;
                        out.left = std::min(out.left, x);
                        out.top = std::min(out.top, y);
                        out.right = std::max(out.right, x);
                        out.bottom = std::max(out.bottom, y);
                    }
            return out;
        };
        CHECK(yellow().count == 0);

        const u32 id = shoot(world, "bomb", 64, 100);
        auto* bomb = world.sim.entity_registry().find(id);
        f32 sx = 0, sy = 0;
        REQUIRE(view.project(64, 0, 100, sx, sy));
        const auto whole = yellow();
        CHECK(whole.count == 16 * scale * scale);
        CHECK(std::abs((whole.left + whole.right + 1) / 2.0f - sx * scale) <= 1.0f);
        CHECK(std::abs((whole.top + whole.bottom + 1) / 2.0f - sy * scale) <= 1.0f);

        // Half over the edge of the view: what is beyond is cut off.
        view.camera()->set_distance(160);
        view.camera()->set_target(64 + 80 - 0.2f, 128);
        const auto cut = yellow();
        CHECK(cut.count > 0);
        CHECK(cut.count < whole.count);
        CHECK(cut.left == static_cast<u32>(50 * scale));

        // Nearer than UI_StrategicProjectileLOD it is seen as what it is.
        view.camera()->set_target(64, 100);
        view.camera()->set_distance(100);
        CHECK(yellow().count == 0);
        bomb->mark_destroyed();
        renderer.clear_scene();
    }
}

TEST_CASE("named projectile glow advances per icon and quantizes the native triangle",
          "[renderer][projectile-markers]") {
    osc::renderer::PresentationSwitches switches;
    switches.projectile_glow_min = 0.1f;
    switches.projectile_glow_max = 0.9f;
    switches.projectile_glow_period = 4;
    float phase = 0;
    auto sample = [&](float dt) {
        return osc::renderer::OverlayRenderer::projectile_glow_alpha(phase, dt, switches);
    };
    auto quantize = [](float x) { return static_cast<osc::u8>(x*255)/255.0f; };
    CHECK(sample(1) == quantize(0.5f));
    CHECK(sample(1) == quantize(0.9f));
    CHECK(sample(1) == quantize(0.5f));
    CHECK(sample(1) == quantize(0.1f));
    sample(0.1f); // retail resets on the NEXT submitted icon after period
    CHECK(sample(1) == quantize(0.1f));
    CHECK(phase == 0);
}

TEST_CASE("projectile intel chooses surface or water vision rather than radar or allied ownership",
          "[renderer][projectile-markers]") {
    using namespace osc;
    LifeBarWorld world;
    auto* L = world.lua.raw();
    lua_newtable(L);
    set_string(L, lua_gettop(L), "BlueprintId", "intel-shell");
    lua_pushstring(L, "Categories");
    lua_newtable(L);
    lua_pushstring(L, "PROJECTILE");
    lua_rawseti(L, -2, 1);
    lua_rawset(L, -3);
    world.store.register_blueprint(L, blueprints::BlueprintType::Projectile, lua_gettop(L));
    lua_pop(L, 1);
    world.overlay.build_projectile_marker_catalog(world.store, L);
    REQUIRE(world.overlay.projectile_marker_style("intel-shell"));
    world.sim.add_army("ARMY_2", "ARMY_2");
    world.sim.set_alliance(0, 1, sim::Alliance::Ally);
    map::Heightmap hm(256, 256, 0.1f, std::vector<u16>(257*257, 0));
    world.sim.set_terrain(std::make_unique<map::Terrain>(std::move(hm), 0, false));
    world.sim.build_visibility_grid();
    auto* grid = world.sim.visibility_grid();
    auto p = std::make_unique<sim::Projectile>();
    p->set_blueprint_id("intel-shell"); p->set_army(1);
    p->set_position({LifeBarWorld::X, 0, LifeBarWorld::Z});
    auto* projectile = p.get();
    world.sim.entity_registry().register_entity(std::move(p));
    auto check = [&](map::VisFlag flags, bool underwater, bool expected) {
        *grid = map::VisibilityGrid(256, 256);
        grid->paint_circle(0, LifeBarWorld::X, LifeBarWorld::Z, 20, flags);
        projectile->in_water = underwater;
        world.at_zoom(200);
        CHECK(world.overlay.projectile_marker_probes().size() == (expected ? 1 : 0));
    };
    check(map::VisFlag::Radar | map::VisFlag::Sonar | map::VisFlag::Omni, false, false);
    check(map::VisFlag::SurfaceVision, false, true);
    check(map::VisFlag::SurfaceVision, true, false);
    check(map::VisFlag::WaterVision, true, true);
    check(map::VisFlag::WaterVision, false, false);
    // Focus-owner bypass is independent of intel; ally-owner bypass is not.
    projectile->set_army(0);
    check(map::VisFlag::None, false, true);
}

TEST_CASE("retail life bars use blueprint world extents and ui_LifebarLOD",
          "[renderer][life-bar]") {
    LifeBarWorld world;
    const osc::u32 shown = world.spawn("shown");
    world.spawn("hidden");

    const auto* style = world.overlay.life_bar_style("SHOWN");
    REQUIRE(style != nullptr);
    CHECK(style->render);
    CHECK(style->offset == 0.4f);
    CHECK(style->size == 1.5f);
    CHECK(style->height == 0.075f);
    REQUIRE(world.overlay.life_bar_style("hidden") != nullptr);
    CHECK_FALSE(world.overlay.life_bar_style("hidden")->render);

    // Two units there, and only one that has a bar.
    world.at_zoom(130.0f);
    REQUIRE(world.overlay.life_bar_probes().size() == 1);
    const auto& probe = world.overlay.life_bar_probes().front();
    CHECK(probe.entity_id == shown);
    CHECK(probe.width_px > 1.0f);
    CHECK(probe.width_px < 20.0f);
    CHECK(probe.width_px != 40.0f); // the removed invented screen rectangle
    CHECK(probe.height_px > 0.1f);
    CHECK(probe.height_px < 2.0f);
    CHECK(probe.height_px != 4.0f);
    CHECK(probe.fill_color == std::array<osc::f32, 4>{0, 1, 0, 1});

    // Only the zoom is another. All units lose theirs at once, also in a view that is tilted,
    // where one of these is nearer to the eye and one farther away than where the camera looks.
    for (const float z : {25.0f, -25.0f})
        world.sim.entity_registry().find(world.spawn("shown"))->set_position(
            {LifeBarWorld::X, 0, LifeBarWorld::Z + z});
    osc::renderer::PresentationSwitches switches;
    for (const float limit : {switches.life_bar_lod, 150.0f}) {
        switches.life_bar_lod = limit;
        world.at_zoom(limit - 1, switches);
        CHECK(world.overlay.life_bar_probes().size() == 3);
        world.at_zoom(limit + 1, switches);
        CHECK(world.overlay.life_bar_probes().empty());
    }
}

TEST_CASE("the name of a unit goes with its bars", "[renderer][life-bar]") {
    LifeBarWorld world;
    auto& unit = static_cast<osc::sim::Unit&>(*world.sim.entity_registry().find(world.spawn("shown")));
    osc::renderer::PresentationSwitches switches;
    const auto name = [&](osc::f32 zoom) -> std::optional<std::string> {
        world.at_zoom(zoom, switches);
        const auto& bars = world.overlay.life_bar_probes();
        return bars.empty() ? std::nullopt : std::optional(bars.front().name);
    };
    CHECK(name(130) == "");
    unit.set_custom_name("Ann");
    CHECK(name(130) == "Ann"); // as the program begins; FAF's option switches it off
    CHECK_FALSE(name(switches.life_bar_lod + 1));
    switches.custom_names = false;
    CHECK(name(130) == "");
    switches.custom_names = true;
    switches.render_unit_bars = false;
    CHECK_FALSE(name(130));
}

TEST_CASE("a name is black and then green, a quad for each letter", "[renderer][life-bar][gpu]") {
    if (!osc::test::GpuProbe::instance()) SKIP(osc::test::GpuProbe::reason());
    LifeBarWorld world;
    osc::test::SomeFonts game;
    osc::test::RealWindow window(320, 200);
    window.renderer().init_ui_caches(&game.files);
    auto& unit = static_cast<osc::sim::Unit&>(*world.sim.entity_registry().find(world.spawn("shown")));
    const auto quads = [&](const char* name) {
        unit.set_custom_name(name);
        world.camera.set_distance(130);
        world.overlay.update(*osc::picture::picture_of(world.sim, 0), world.camera,
                             world.camera.view_proj(LifeBarWorld::ASPECT), world.textures,
                             LifeBarWorld::W, LifeBarWorld::H, 0, nullptr, nullptr, {}, {}, 1, 0,
                             &window.renderer().font_cache());
        return world.overlay.quad_count();
    };
    const auto bars = quads("");
    CHECK(quads("Ann") == bars + 2 * 3);
    CHECK(quads("A n") == bars + 2 * 2); // a space has no picture
    window.renderer().font_cache().set_vfs(nullptr);
}

TEST_CASE("a building out of sight has no bar, and that does not tell whether it is gone", "[renderer][life-bar]") {
    LifeBarWorld world;
    auto& sim = world.sim;
    sim.add_army("ARMY_2", "ARMY_2");
    sim.set_alliance(0, 1, osc::sim::Alliance::Enemy);
    osc::map::Heightmap flat(256, 256, 0.1f, std::vector<osc::u16>(257 * 257, 0));
    sim.set_terrain(std::make_unique<osc::map::Terrain>(std::move(flat), 0.0f, false));
    sim.set_fog_of_war("unexplored");
    sim.build_visibility_grid();
    sim.set_fog_presentation_enabled(true);
    auto building = std::make_unique<osc::sim::Unit>();
    building->set_blueprint_id("shown");
    building->set_army(1);
    building->set_position({LifeBarWorld::X, 0, LifeBarWorld::Z});
    building->set_max_health(100);
    building->set_health(50);
    building->add_category("VISIBLETORECON");
    const osc::u32 id = sim.entity_registry().register_entity(std::move(building));
    auto scout = std::make_unique<osc::sim::Unit>();
    scout->set_army(0);
    scout->set_position({LifeBarWorld::X, 0, LifeBarWorld::Z});
    scout->init_intel("Vision", 24);
    scout->enable_intel("Vision");
    auto* eyes = scout.get();
    sim.entity_registry().register_entity(std::move(scout));
    const auto bar = [&] {
        for (int i = 0; i < 2; ++i) sim.tick();
        world.at_zoom(130, {}, id); // the mouse is on it
        const auto& bars = world.overlay.life_bar_probes();
        return std::any_of(bars.begin(), bars.end(), [&](const auto& p) { return p.entity_id == id; });
    };
    REQUIRE(bar());
    eyes->set_position({20, 0, 20});
    REQUIRE_FALSE(bar());
    REQUIRE(sim.recon_presentation_for(id, 0));
    sim.entity_registry().unregister_entity(id);
    CHECK_FALSE(bar());
    CHECK(sim.recon_presentation_for(id, 0));
}

TEST_CASE("who only looks on sees every bar: army -1 has no fog", "[renderer][life-bar]") {
    LifeBarWorld world;
    world.sim.add_army("ARMY_2", "ARMY_2");
    world.sim.set_alliance(0, 1, osc::sim::Alliance::Enemy);
    osc::map::Heightmap flat(256, 256, 0.1f, std::vector<osc::u16>(257 * 257, 0));
    world.sim.set_terrain(std::make_unique<osc::map::Terrain>(std::move(flat), 0.0f, false));
    world.sim.set_fog_of_war("unexplored");
    world.sim.build_visibility_grid();
    world.sim.set_fog_presentation_enabled(true);
    const osc::u32 mine = world.spawn("shown", 50), theirs = world.spawn("shown", 50);
    world.sim.entity_registry().find(theirs)->set_army(1);
    world.sim.tick();
    const auto bars = [&](int army) {
        world.at_zoom(130, {}, 0, army);
        std::set<osc::u32> out;
        for (const auto& p : world.overlay.life_bar_probes()) out.insert(p.entity_id);
        return out;
    };
    CHECK(bars(0) == std::set<osc::u32>{mine});
    CHECK(bars(-1) == std::set<osc::u32>{mine, theirs});
}

TEST_CASE("who has a life bar", "[renderer][life-bar]") {
    using namespace osc;
    LifeBarWorld world;
    world.sim.add_army("ARMY_2", "ARMY_2");
    map::Heightmap hm(256, 256, 0.1f, std::vector<u16>(257 * 257, 0));
    world.sim.set_terrain(std::make_unique<map::Terrain>(std::move(hm), 0, false));
    world.sim.build_visibility_grid();
    world.sim.visibility_grid()->paint_circle(0, LifeBarWorld::X, LifeBarWorld::Z, 20,
                                              map::VisFlag::SurfaceVision);
    const u32 id = world.spawn("shown");
    auto& unit = static_cast<sim::Unit&>(*world.sim.entity_registry().find(id));
    renderer::PresentationSwitches switches;
    u32 under_mouse = 0;
    const auto bars = [&] {
        world.at_zoom(100, switches, under_mouse);
        return world.overlay.life_bar_probes().size();
    };

    SECTION("an own unit, until it is dead") {
        CHECK(bars() == 1);
        unit.mark_killed();
        CHECK(bars() == 0);
    }
    SECTION("one that is carried, unless the player wants none") {
        unit.set_transport_id(77);
        CHECK(bars() == 1);
        switches.attached_unit_bars = false;
        CHECK(bars() == 0);
        switches.attached_unit_bars = true;
        unit.set_motion_type("RULEUMT_Air"); // on a pad, say
        CHECK(bars() == 1);
        unit.set_army(1);
        unit.set_recon(0, sim::kReconBlip | sim::kReconLosNow | sim::kReconLosEver);
        under_mouse = id;
        CHECK(bars() == 0); // another's (exe 0x00861b8f)
        unit.set_transport_id(0);
        CHECK(bars() == 1);
    }
    SECTION("none without a StrategicIconName") { // exe 0x008618dc
        world.spawn("nameless");
        CHECK(bars() == 1);
    }
    SECTION("one on a transport, but none on a carrier") {
        const u32 ship = world.spawn("hidden");
        unit.set_transport_id(ship);
        CHECK(bars() == 1);
        static_cast<sim::Unit&>(*world.sim.entity_registry().find(ship)).add_category("CARRIER");
        CHECK(bars() == 0);
        unit.set_transport_id(0);
        CHECK(bars() == 1);
        unit.set_parent(ship, 0); // built there
        CHECK(bars() == 0);
    }
    SECTION("an enemy in sight, under the mouse or by FAF's option") {
        unit.set_army(1);
        unit.set_recon(0, sim::kReconBlip | sim::kReconLosNow | sim::kReconLosEver);
        CHECK(bars() == 0);
        under_mouse = id;
        CHECK(bars() == 1);
        under_mouse = 0;
        switches.force_enemy_bars = true;
        CHECK(bars() == 1);
        unit.set_recon(0, sim::kReconBlip | sim::kReconRadar);
        under_mouse = id;
        CHECK(bars() == 0);
        world.sim.set_alliance(0, 1, sim::Alliance::Ally);
        switches.force_enemy_bars = false;
        under_mouse = 0;
        CHECK(bars() == 1);
    }
    SECTION("the bars under it are for the owner, and for who only looks on") {
        unit.set_work_progress(0.4f);
        const auto lower = [&](int army) {
            world.at_zoom(100, switches, id, army);
            REQUIRE(world.overlay.life_bar_probes().size() == 1);
            return world.overlay.life_bar_probes().front().lower.size();
        };
        CHECK(lower(0) == 1);
        unit.set_army(1);
        unit.set_recon(0, sim::kReconBlip | sim::kReconLosNow | sim::kReconLosEver);
        CHECK(lower(0) == 0);
        CHECK(lower(-1) == 1);
        world.sim.set_alliance(0, 1, sim::Alliance::Ally);
        CHECK(lower(0) == 0);
    }
    SECTION("what is built inside the one it replaces has none") {
        unit.set_is_being_built(true);
        CHECK(bars() == 1);
        unit.set_unit_state("BeingUpgraded", true); // as Unit::start_build does
        CHECK(bars() == 0);
    }
}

TEST_CASE("a life bar lies below its unit on the screen", "[renderer][life-bar]") {
    LifeBarWorld world;
    world.spawn("shown"); // LifeBarOffset 0.4, LifeBarSize 1.5, where the camera looks
    for (const osc::f32 zoom : {60.0f, 130.0f}) {
        world.at_zoom(zoom);
        REQUIRE(world.overlay.life_bar_probes().size() == 1);
        const auto& bar = world.overlay.life_bar_probes().front();
        const osc::f32 ogrid = bar.width_px / 1.5f;
        const osc::f32 middle = bar.y + bar.height_px * 0.5f;
        CHECK(std::abs(middle - (LifeBarWorld::H * 0.5f + 0.5f * ogrid)) <= 1.0f);
        CHECK(std::abs(bar.x + bar.width_px * 0.5f - LifeBarWorld::W * 0.5f) <= 1.0f);
    }
}

TEST_CASE("a unit's work has a bar under its life bar", "[renderer][life-bar]") {
    using namespace osc;
    LifeBarWorld world;
    auto& unit = static_cast<sim::Unit&>(
        *world.sim.entity_registry().find(world.spawn("shown")));
    world.at_zoom(60);
    const u32 idle = world.overlay.quad_count();
    unit.set_work_progress(0.4f);
    world.at_zoom(60);
    CHECK(world.overlay.quad_count() == idle + 2); // the black and the value
    REQUIRE(world.overlay.life_bar_probes().size() == 1);
    const auto& lower = world.overlay.life_bar_probes().front().lower;
    REQUIRE(lower.size() == 1);
    CHECK(lower[0].value == 0.4f);
}

TEST_CASE("which bars lie under a life bar", "[renderer][life-bar]") {
    using osc::renderer::lower_bars;
    using Bars = std::vector<osc::renderer::LowerBar>;
    using Color = std::array<osc::f32, 4>;
    osc::picture::Unit unit;
    unit.work = 0.3f;
    const Color work = lower_bars(unit, 0)[0].color;
    unit.fuel = 0.8f;
    const Color fuel = lower_bars(unit, 0)[0].color;
    unit.shield = 0.5f;
    const Color shield = lower_bars(unit, 0)[0].color;
    CHECK((work != fuel && fuel != shield && shield != work));
    const auto same = [](const Bars& bars, const Bars& expected) {
        return std::equal(bars.begin(), bars.end(), expected.begin(), expected.end(),
                          [](const auto& a, const auto& b) {
                              return a.value == b.value && a.color == b.color;
                          });
    };

    CHECK(same(lower_bars(unit, 0), {{0.5f, shield}, {0.8f, fuel}}));
    unit.fuel = -1.0f; // it needs none
    CHECK(same(lower_bars(unit, 0), {{0.5f, shield}, {0.3f, work}}));
    unit.shield = 0.0f;
    CHECK(same(lower_bars(unit, 0), {{0.3f, work}}));
    unit.fuel = 0.2f;
    CHECK(same(lower_bars(unit, 0), {{0.3f, work}}));

    // An empty tank: a full red bar for the second half of every ten ticks.
    unit.fuel = 0.0f;
    const Color red{1, 0, 0, 1};
    CHECK(same(lower_bars(unit, 12), {{0.3f, work}}));
    CHECK(same(lower_bars(unit, 17), {{1.0f, red}}));
    unit.shield = 0.5f;
    CHECK(same(lower_bars(unit, 12), {{0.5f, shield}, {0.0f, fuel}}));
    CHECK(same(lower_bars(unit, 17), {{0.5f, shield}, {1.0f, red}}));
}

TEST_CASE("a unit without a shield has none of it left", "[sim][shield]") {
    // The game's scripts ask for this before they show a shield bar (unitview.lua).
    CHECK(osc::sim::Unit{}.shield_ratio() == 0.0f);
}

TEST_CASE("retail life bar health colours use discrete 0.75 and 0.25 cutoffs",
          "[renderer][life-bar]") {
    SECTION("exactly 0.75 is medium, because retail compares greater-than") {
        LifeBarWorld world;
        world.spawn("shown", 75.0f);
        world.at_zoom(100.0f);
        REQUIRE(world.overlay.life_bar_probes().size() == 1);
        CHECK(world.overlay.life_bar_probes().front().fill_color ==
              std::array<osc::f32, 4>{1, 1, 0, 1});
    }
    SECTION("exactly 0.25 is bad") {
        LifeBarWorld world;
        world.spawn("shown", 25.0f);
        world.at_zoom(100.0f);
        REQUIRE(world.overlay.life_bar_probes().size() == 1);
        CHECK(world.overlay.life_bar_probes().front().fill_color ==
              std::array<osc::f32, 4>{1, 0, 0, 1});
    }
}

TEST_CASE("the overlay switch gates the bars",
          "[renderer][overlay]") {
    LifeBarWorld world;
    world.spawn("shown");

    osc::renderer::PresentationSwitches defaults;
    world.at_zoom(100.0f, defaults);
    CHECK(world.overlay.life_bar_probes().size() == 1);

    auto disabled = defaults;
    disabled.render_unit_bars = false;
    world.at_zoom(100.0f, disabled);
    CHECK(world.overlay.life_bar_probes().empty());
}

TEST_CASE("Nothing of ours joins two buildings that stand side by side",
          "[renderer][overlay]") {
    // Their scripts make the beams (neighbours.lua), and the original's program adds none
    // (CUIWorldView::Render, exe 0x008749e0).
    LifeBarWorld world;
    const osc::u32 ids[] = {world.spawn("shown"), world.spawn("shown")};
    for (int i : {0, 1}) {
        auto* unit = static_cast<osc::sim::Unit*>(world.sim.entity_registry().find(ids[i]));
        unit->set_position({LifeBarWorld::X + 6.0f * static_cast<osc::f32>(i), 0, LifeBarWorld::Z});
        unit->add_adjacent(ids[1 - i]);
    }
    world.at_zoom(60);
    CHECK(world.overlay.life_bar_probes().size() == 2); // both are in view
    CHECK(world.overlay.line_count() == 0);
    CHECK(world.overlay.dashed_count() == 0);
}

TEST_CASE("Nothing of ours marks who reclaims, who captures and who died",
          "[renderer][overlay]") {
    // The scripts make beams and explosions; the original's program draws none.
    LifeBarWorld world;
    const osc::u32 worker = world.spawn("hidden"), thief = world.spawn("hidden"),
                   prey = world.spawn("hidden");
    const auto unit = [&](osc::u32 id) {
        return static_cast<osc::sim::Unit*>(world.sim.entity_registry().find(id));
    };
    unit(prey)->set_position({LifeBarWorld::X + 8, 0, LifeBarWorld::Z});
    unit(worker)->set_reclaim_target_id(prey);
    unit(thief)->set_capture_target_id(prey);
    REQUIRE(unit(worker)->is_reclaiming());
    REQUIRE(unit(thief)->is_capturing());
    world.sim.add_death_event(LifeBarWorld::X, 0, LifeBarWorld::Z, 4, 0);
    world.at_zoom(60);
    CHECK(world.overlay.line_count() == 0);
    CHECK(world.overlay.dashed_count() == 0);
    CHECK(world.overlay.quad_count() == 0);
}
