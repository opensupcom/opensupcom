// Which range rings there are (Moho::RangeRenderer, exe 0x007f45a0), from the calls the
// interface makes to the rings that are drawn. How they look is up to range_renderer.cpp.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "core/game_profile.hpp"
#include "lua/blueprint_bindings.hpp"
#include "lua/engine_bindings.hpp"
#include "lua/lua_state.hpp"
#include "lua/lua_stubs.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "renderer/camera.hpp"
#include "renderer/presentation_switches.hpp"
#include "picture/picture_maker.hpp"
#include "renderer/range_overlays.hpp"
#include "renderer/range_renderer.hpp"
#include "sim/army_brain.hpp"
#include "sim/entity_registry.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"
#include "ui/console_var.hpp"
#include "ui/ui_control.hpp"

#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace osc;
using Catch::Approx;

namespace {

constexpr f32 X = 100.0f, Z = 60.0f;

struct World {
    lua::LuaState lua;
    sim::SimState sim{lua.raw(), nullptr};
    ui::UIControlRegistry registry;
    renderer::RangeOverlays overlays;
    picture::PictureMaker pictures;
    std::set<u32> selected;
    renderer::RangeOverlays::Request request;

    World() {
        lua::register_init_bindings(lua);
        lua::register_blueprint_bindings(lua);
        lua::register_blueprint_store_bindings(lua);
        lua::register_moho_bindings(lua, sim);
        lua::register_ui_bindings(lua, registry);
        lua::register_front_end_fallback_bindings(lua);
        run(R"(
            __blueprints = {
                tower = {
                    Categories = {'STRUCTURE', 'OVERLAYDIRECTFIRE', 'OVERLAYANTIAIR',
                                  'OVERLAYRADAR', 'OVERLAYCOUNTERINTEL'},
                    Weapon = {
                        {RangeCategory = 'UWRC_DirectFire', MinRadius = 5, MaxRadius = 50},
                        {RangeCategory = 'UWRC_DirectFire', MinRadius = 3, MaxRadius = 40},
                        {RangeCategory = 'UWRC_AntiAir', DummyWeapon = true,
                         MaxRadius = 90, EffectiveRadius = 70},
                        {RangeCategory = 'UWRC_AntiAir', MaxRadius = 60},
                    },
                    Intel = {RadarRadius = 115, JamRadius = {Min = 20, Max = 30}},
                },
                dome = {
                    Categories = {'STRUCTURE', 'OVERLAYDEFENSE', 'OVERLAYMISC'},
                    Defense = {Shield = {ShieldSize = 26}},
                    AI = {GuardScanRadius = 44},
                },
            }
            local function overlay(name, category, normal)
                SetOverlayFilter(name, category, '00' .. normal, '08' .. normal,
                                 '10' .. normal, 0.02, 2.0, 0.04, 4.0)
            end
            overlay('AllMilitary', categories.OVERLAYDIRECTFIRE + categories.OVERLAYANTIAIR
                                   + categories.OVERLAYMISC, 'ff2c2c')
            overlay('DirectFire', categories.OVERLAYDIRECTFIRE, 'ff0000')
            overlay('AntiAir', categories.OVERLAYANTIAIR, '0000ff')
            overlay('Radar', categories.OVERLAYRADAR, '00ff00')
            overlay('CounterIntel', categories.OVERLAYCOUNTERINTEL, 'ffff00')
            overlay('Defense', categories.OVERLAYDEFENSE, 'ff8a2c')
            overlay('Miscellaneous', categories.OVERLAYMISC, '832cff')
        )");
        request.army = 0;
        request.selected = &selected;
        request.position = [](const picture::Unit& unit) { return unit.place.position; };
        request.in_view = [](const picture::Unit& unit) { return unit.place.position.x < 500; };
    }

    void run(const std::string& code) {
        auto r = lua.do_string(code);
        INFO((r.ok() ? "" : r.error().message));
        REQUIRE(r.ok());
    }

    sim::Unit* spawn(const std::string& blueprint, i32 army = 0, f32 x = X) {
        auto u = std::make_unique<sim::Unit>();
        u->set_blueprint_id(blueprint);
        u->set_army(army);
        u->set_position({x, 0.0f, Z});
        return static_cast<sim::Unit*>(sim.entity_registry().find(
            sim.entity_registry().register_entity(std::move(u))));
    }

    const std::vector<renderer::RangeRingGroup>& collect() {
        return overlays.collect(lua.raw(), *pictures.make(sim, request.army), request);
    }
};

/// The one group of `rgb` (its alpha aside), or null.
const renderer::RangeRingGroup* of_color(const std::vector<renderer::RangeRingGroup>& groups,
                                   f32 r, f32 g, f32 b) {
    const renderer::RangeRingGroup* found = nullptr;
    for (const auto& group : groups)
        if (group.color[0] == r && group.color[1] == g && group.color[2] == b) {
            CHECK(found == nullptr);
            found = &group;
        }
    return found;
}

} // namespace

TEST_CASE("The building in hand shows the ranges of its blueprint", "[ranges]") {
    World w;
    w.request.building = "tower";
    w.request.building_x = 12.5f;
    w.request.building_z = 30.25f;
    CHECK(w.collect().empty()); // range_RenderBuild is off

    w.request.render_build = true;
    const auto groups = w.collect();
    CHECK(groups.size() == 4); // and no AllMilitary
    const auto* direct = of_color(groups, 1, 0, 0);
    REQUIRE(direct);
    REQUIRE(direct->rings.size() == 1);
    CHECK(direct->rings[0].x == 12.5f); // the mouse, not the place it snaps to
    CHECK(direct->rings[0].z == 30.25f);
    CHECK(direct->rings[0].inner == 3);
    CHECK(direct->rings[0].outer == 50);
    CHECK(direct->color[3] == 0); // NormalColor
    // A DummyWeapon counts, and EffectiveRadius goes before MaxRadius.
    const auto* air = of_color(groups, 0, 0, 1);
    REQUIRE(air);
    CHECK(air->rings[0].outer == 70);
    CHECK(of_color(groups, 0, 1, 0)->rings[0].outer == 115);
    CHECK(of_color(groups, 1, 1, 0)->rings[0].outer == 30); // the jammer

    w.request.building = "dome";
    const auto dome = w.collect();
    CHECK(dome.size() == 2);
    CHECK(of_color(dome, 1, 0x8a / 255.0f, 0x2c / 255.0f)->rings[0].outer == 13);
}

TEST_CASE("The selection and the unit under the mouse show theirs as they are",
          "[ranges]") {
    World w;
    auto* tower = w.spawn("tower");
    auto* enemy = w.spawn("tower", 1);
    for (int i = 0; i < 3; ++i) {
        auto gun = std::make_unique<sim::Weapon>();
        gun->weapon_index = i;
        gun->max_range = 10.0f * static_cast<f32>(i + 1);
        tower->add_weapon(std::move(gun));
    }
    tower->init_intel("Radar", 77.0f);
    w.selected = {tower->entity_id(), enemy->entity_id()};
    CHECK(w.collect().empty());

    w.request.render_selected = true;
    const auto selected = w.collect();
    const auto* direct = of_color(selected, 1, 0, 0);
    REQUIRE(direct);
    CHECK(direct->rings.size() == 1); // not the enemy's
    CHECK(direct->rings[0].x == X);
    CHECK(direct->rings[0].outer == 20); // the better of guns 0 and 1
    CHECK(direct->color[3] == Approx(8.0 / 255));
    CHECK(of_color(selected, 0, 1, 0)->rings[0].outer == 77);

    // Its radar switched off by its button: no ring (exe 0x008c5b37).
    tower->add_toggle_cap("RULEUTC_IntelToggle");
    tower->set_script_bit(3, true);
    CHECK(of_color(w.collect(), 0, 1, 0) == nullptr);

    w.request.render_selected = false;
    w.request.render_highlighted = true;
    w.request.hovered = enemy->entity_id();
    CHECK(w.collect().empty());
    w.request.hovered = tower->entity_id();
    const auto hovered = w.collect();
    REQUIRE(of_color(hovered, 1, 0, 0));
    CHECK(of_color(hovered, 1, 0, 0)->color[3] == Approx(16.0 / 255));
}

TEST_CASE("An overlay that is switched on is for one's own units",
          "[ranges]") {
    World w;
    w.spawn("tower");
    w.spawn("tower", 0, 900.0f); // out of the main camera's view
    w.spawn("tower")->set_is_being_built(true);
    w.spawn("dome");
    w.spawn("tower", 1); // however well it is seen (EXE 0x7aede8)
    CHECK(w.collect().empty());

    w.run("SetOverlayFilters({'DirectFire'})");
    const auto direct = w.collect();
    REQUIRE(direct.size() == 1);
    CHECK(direct[0].rings.size() == 2);
    CHECK(direct[0].in_view == 1);
    CHECK(direct[0].rings[0].x == X);

    // The combination takes every weapon, and a dome's scan radius.
    w.run("SetOverlayFilters({'AllMilitary'})");
    const auto all = w.collect();
    REQUIRE(all.size() == 1);
    REQUIRE(all[0].rings.size() == 3);
    std::multiset<f32> radii;
    for (const auto& ring : all[0].rings) radii.insert(ring.outer);
    CHECK(radii == std::multiset<f32>{44, 70, 70});

    // The category of a filter can be changed (multifunction.lua's combos).
    w.run("SetOverlayFilter('AllMilitary', categories.OVERLAYMISC, '00ffffff',"
          " '00ffffff', '00ffffff', 1, 1, 1, 1)");
    CHECK(w.collect()[0].rings.size() == 1);

    w.run("SetOverlayFilters({})");
    CHECK(w.collect().empty());
}

TEST_CASE("No Rush has a circle for one's own army while it lasts", "[ranges]") {
    World w;
    w.sim.add_army("ARMY_1", "ARMY_1");
    w.sim.add_army("ARMY_2", "ARMY_2");
    w.sim.get_army(1)->set_start_position({200, 0, 80});
    w.sim.get_army(1)->set_no_rush_offset(-20, 10);
    w.request.army = 1;
    CHECK(w.collect().empty());

    w.sim.set_no_rush(1.0f, 60.0f); // a second
    const auto groups = w.collect();
    REQUIRE(groups.size() == 1); // with no overlay on
    REQUIRE(groups[0].rings.size() == 1);
    CHECK(groups[0].in_view == 1);
    CHECK(groups[0].rings[0].x == 180);
    CHECK(groups[0].rings[0].z == 90);
    CHECK(groups[0].rings[0].inner == 0);
    CHECK(groups[0].rings[0].outer == w.sim.no_rush_radius());

    w.request.army = -1; // who watches has none
    CHECK(w.collect().empty());
    w.request.army = 1;
    for (int i = 0; i < 12; ++i) w.sim.tick();
    CHECK(w.collect().empty());
}

TEST_CASE("In FAF a selected unit that shows its ranges has them once",
          "[ranges]") {
    const auto profile = game_profile();
    for (const auto game : {GameProfile::FafExe, GameProfile::VanillaExe}) {
        set_game_profile(game);
        World w;
        auto* one = w.spawn("tower");
        w.spawn("tower", 0, 200.0f);
        w.selected = {one->entity_id()};
        w.run("SetOverlayFilters({'DirectFire'})");
        const auto rings = [&](f32 alpha) {
            size_t count = 0;
            for (const auto& group : w.collect())
                if (group.color[0] == 1 && group.color[1] == 0 && group.color[2] == 0 &&
                    group.color[3] == Approx(alpha))
                    count += group.rings.size();
            return count;
        };
        CHECK(rings(0) == 2); // range_RenderSelected is off
        w.request.render_selected = true;
        CHECK(rings(8.0f / 255) == 1);
        CHECK(rings(0) == (game == GameProfile::FafExe ? 1 : 2));
    }
    set_game_profile(profile);
}

TEST_CASE("A ring's line is wide by the ground in play, not by the window",
          "[ranges]") {
    // The camera of a map of 512 by 512 of which (4, 120) to (508, 396) is in play.
    // What it shows of a line of {0.04, 4} is so many of the pixels across.
    const renderer::RangeThickness line{0.04f, 4.0f};
    const auto width = [&](f32 x0, f32 z0, f32 x1, f32 z1, f32 w, f32 h, f32 zoom) {
        renderer::Camera camera;
        camera.init(512, 512);
        camera.set_viewport(w, h);
        REQUIRE(camera.set_playable_rect(x0, z0, x1, z1));
        camera.set_distance(zoom);
        const auto view = renderer::RangeRenderer::View::of(camera, VK_NULL_HANDLE);
        CHECK(view.inner_width(line) == view.outer_width(line));
        // near + (far * coeff * longer side - near) * zoom / largest zoom (exe 0x007f5223).
        const f32 side = std::max(x1 - x0, z1 - z0);
        CHECK(view.outer_width(line) ==
              Approx(line.near_ + (line.far_ * side / 1024 - line.near_) *
                                      zoom / camera.max_zoom()));
        return view.outer_width(line);
    };
    const f32 here = width(4, 120, 508, 396, 1600, 900, 76);
    CHECK(width(4, 120, 508, 396, 800, 450, 76) == Approx(here));
    CHECK(width(4, 120, 508, 396, 3200, 1800, 76) == Approx(here));
    // Of the whole map it is less: the zoom goes further out, and by the height of
    // the window that is more than the ground is wider.
    CHECK(width(0, 0, 512, 512, 1600, 900, 76) < here);
    // At the zoom's two ends, and with the console's coefficients.
    CHECK(line.at(0, 504, 0.5f) == line.near_);
    CHECK(line.at(1, 504, 0.5f) == Approx(line.far_ * 252));
}

TEST_CASE("The range switches reach the renderer", "[ranges][console]") {
    ui::console_vars_reset();
    const auto set = [](const char* name) {
        const auto* def = ui::find_console_var(name);
        REQUIRE(def != nullptr);
        REQUIRE(ui::console_var_apply(*def, "true") == ui::ConsoleResult::Ran);
        CHECK(ui::console_var_has_consumer(name));
    };
    const auto before = renderer::PresentationSwitches::current();
    CHECK(before.render_ranges);
    CHECK(before.range_inner_coeff == 1.0f / 1024);
    CHECK(before.range_outer_coeff == 1.0f / 1024);
    CHECK_FALSE(before.render_build_ranges);
    CHECK_FALSE(before.render_highlighted_ranges);
    CHECK_FALSE(before.fill_ranges);
    set("range_RenderBuild");
    set("range_RenderHighlighted");
    set("range_Fill");
    const auto after = renderer::PresentationSwitches::current();
    CHECK(after.render_build_ranges);
    CHECK(after.render_highlighted_ranges);
    CHECK(after.fill_ranges);
    for (const char* name : {"range_InnerThicknessCoeff", "range_OuterThicknessCoeff"}) {
        REQUIRE(ui::console_var_apply(*ui::find_console_var(name), "0.25") ==
                ui::ConsoleResult::Ran);
        CHECK(ui::console_var_has_consumer(name));
    }
    CHECK(renderer::PresentationSwitches::current().range_inner_coeff == 0.25f);
    CHECK(renderer::PresentationSwitches::current().range_outer_coeff == 0.25f);
    ui::console_vars_reset();
}
