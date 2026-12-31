// The lines round the room of a building: round what is ordered, what is being placed and what
// stands (exe 0x008607c0 and its four callers).
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "ground_probe.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "map/heightmap.hpp"
#include "map/terrain.hpp"
#include "picture/picture_source.hpp"
#include "real_window.hpp"
#include "renderer/build_squares.hpp"
#include "renderer/camera.hpp"
#include "ui/input_handler.hpp"
#include "renderer/square_renderer.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "ui/build_in_hand.hpp"
#include "ui/ui_control.hpp"

#include <algorithm>
#include <cmath>

extern "C" {
#include <lua.h>
}

using namespace osc;
using Catch::Approx;
using test::GpuProbe;
using renderer::BuildSquare;

namespace {

/// Flat ground, two armies, buildings of two sizes, and a gamemain.lua that says whether
/// one helps the other.
struct Field {
    lua::LuaState lua;
    lua_State* L = lua.raw();
    sim::SimState sim{lua.raw(), nullptr};
    ui::UIControlRegistry registry;
    std::vector<ui::PlannedBuilding> planned;
    std::vector<renderer::OrderedSite> sites;

    Field() {
        map::Heightmap hm(128, 128, 0.1f, std::vector<u16>(129 * 129, 0));
        sim.set_terrain(std::make_unique<map::Terrain>(std::move(hm), 0.0f, false));
        sim.build_pathfinding_grid();
        sim.build_visibility_grid();
        sim.add_army("ARMY_1", "ARMY_1");
        sim.add_army("ARMY_2", "ARMY_2");
        lua::register_moho_bindings(lua, sim);
        lua::register_ui_bindings(lua, registry);
        REQUIRE(lua.do_string(R"(
            local function building(foot, skirt, shift)
                return { Categories = {'STRUCTURE', 'DRAGBUILD'}, Footprint = { SizeX = foot, SizeZ = foot },
                         Physics = { SkirtSizeX = skirt, SkirtSizeZ = skirt, SkirtOffsetX = shift, SkirtOffsetZ = shift } }
            end
            rawset(_G, '__blueprints', { small = building(1, 2, -0.5), large = building(5, 8, -1.5),
                                         tank = { Footprint = { SizeX = 1, SizeZ = 1 } } })
            helps, asked = true, 0
            rawset(_G, '__modules', { ['/lua/ui/game/gamemain.lua'] = {
                OnDetectAdjacencyBonus = function(unit, bp)
                    asked = asked + (bp == __blueprints.small and 1 or 100)
                    return helps
                end } })
        )").ok());
    }
    sim::Unit& unit(const char* blueprint, i32 army, f32 x, f32 z, const char* moves = "RULEUMT_None") {
        auto made = std::make_unique<sim::Unit>();
        made->set_army(army);
        made->set_blueprint_id(blueprint);
        made->set_motion_type(moves);
        if (made->is_mobile()) made->add_category("ENGINEER");
        made->set_position({x, 0, z});
        const u32 id = sim.entity_registry().register_entity(std::move(made));
        return static_cast<sim::Unit&>(*sim.entity_registry().find(id));
    }
    void order(std::vector<u32> ids, const char* blueprint, f32 x, f32 z) {
        sim::UnitCommand cmd;
        cmd.type = sim::CommandType::BuildMobile;
        cmd.blueprint_id = blueprint;
        cmd.command_id = sim.next_command_id();
        cmd.target_pos = {x, 0, z};
        sim.route_command(ids, cmd, false);
    }
    std::vector<BuildSquare> squares(bool ordered, bool placing,
                                     const ui::UIDispatch::MarkDrag* drag = nullptr, i32 army = 0) {
        const auto picture = picture::picture_of(sim, army);
        sites = renderer::ordered_sites(*picture, army);
        return renderer::build_squares(L, *picture, {army, ordered ? &sites : nullptr, drag,
                                          placing ? &planned : nullptr,
                                          [this](const picture::Unit& u) { return near(u); }});
    }
    std::function<bool(const picture::Unit&)> near = [](const picture::Unit&) { return true; };
};

bool same(const sim::GroundRect& a, const sim::GroundRect& b) {
    return a.x0 == b.x0 && a.z0 == b.z0 && a.x1 == b.x1 && a.z1 == b.z1;
}
size_t count(const std::vector<BuildSquare>& all, u32 colour) {
    return static_cast<size_t>(std::count_if(all.begin(), all.end(),
                                             [&](const auto& s) { return s.colour == colour; }));
}

} // namespace

TEST_CASE("Every order to build has its square, once however many have the order", "[squares]") {
    Field f;
    auto& one = f.unit("tank", 0, 20, 20, "RULEUMT_Land");
    auto& two = f.unit("tank", 0, 22, 20, "RULEUMT_Land");
    auto& other = f.unit("tank", 1, 60, 60, "RULEUMT_Land");
    f.order({one.entity_id(), two.entity_id()}, "small", 30.5f, 30.5f);
    f.order({one.entity_id()}, "large", 40.5f, 30.5f);
    f.order({other.entity_id()}, "small", 60.5f, 70.5f);

    const auto mine = f.squares(true, false);
    REQUIRE(mine.size() == 2);
    CHECK(count(mine, BuildSquare::ORDERED) == 2);
    for (size_t i = 0; i < 2; ++i) {
        CHECK(same(mine[i].room, sim::read_skirt(f.L, f.sites[i].blueprint).at(f.sites[i].at.x, f.sites[i].at.z)));
        CHECK_FALSE(mine[i].on_ground); // as high as the order is given
        CHECK(mine[i].at.y == f.sites[i].at.y);
    }
    // Without Shift and without a mode there are none, and an observer sees everybody's.
    CHECK(f.squares(false, false).empty());
    CHECK(f.squares(true, false, nullptr, -1).size() == 3);

    // Begun is what the first in a queue is being built of; it keeps its square.
    CHECK(std::none_of(f.sites.begin(), f.sites.end(), [](const auto& s) { return s.begun; }));
    two.set_build_target_id(one.entity_id());
    CHECK(f.squares(true, false).size() == 2);
    CHECK((f.sites[0].begun && !f.sites[1].begun));
    // Its ghost goes then, but for the time that the lines are shown.
    CHECK((!f.sites[0].has_ghost(false) && f.sites[1].has_ghost(false)));
    CHECK((f.sites[0].has_ghost(true) && f.sites[1].has_ghost(true)));
}

TEST_CASE("An order to build that is dragged has a square under the mouse too", "[squares]") {
    Field f;
    auto& one = f.unit("tank", 0, 20, 20, "RULEUMT_Land");
    f.order({one.entity_id()}, "small", 30.5f, 30.5f);
    f.order({one.entity_id()}, "small", 34.5f, 30.5f);
    f.squares(true, false);
    ui::UIDispatch::MarkDrag drag;
    drag.order = f.sites[1].order;
    drag.moved = true;
    drag.x = 50.2f, drag.z = 44.9f;
    for (const bool allowed : {true, false}) {
        drag.allowed = allowed;
        const auto seen = f.squares(true, false, &drag);
        REQUIRE(seen.size() == 3);
        CHECK(count(seen, BuildSquare::ORDERED) == 2); // where they still are to be built
        CHECK(seen[0].colour == (allowed ? BuildSquare::FREE : BuildSquare::REFUSED));
        CHECK(same(seen[0].room, sim::read_skirt(f.L, "small").at(drag.x, drag.z)));
        CHECK(seen[0].on_ground);
    }
}

TEST_CASE("A row that is being placed shows that it leaves no room between", "[squares]") {
    Field f;
    for (const auto& [what, step] : {std::pair{"small", 2.0f}, {"large", 8.0f}}) {
        f.planned.clear();
        for (int i = 0; i < 4; ++i)
            f.planned.push_back({what, {20.5f + step * static_cast<f32>(i), 0, 50.5f}, i != 2, {}});
        const auto row = f.squares(false, true);
        REQUIRE(row.size() == 4);
        for (size_t i = 0; i < 4; ++i) {
            if (i) CHECK(row[i].room.x0 == row[i - 1].room.x1);
            CHECK(row[i].colour == (i == 2 ? BuildSquare::REFUSED : BuildSquare::FREE));
            CHECK(row[i].on_ground);
        }
    }
}

TEST_CASE("While a building is placed the player's own have squares, and a neighbour lights up",
          "[squares]") {
    Field f;
    f.unit("small", 0, 30.5f, 30.5f);
    f.unit("small", 0, 34.5f, 30.5f);
    auto& far = f.unit("small", 0, 60.5f, 30.5f);
    f.unit("small", 1, 40.5f, 30.5f);
    f.unit("tank", 0, 20, 20, "RULEUMT_Land");
    f.near = [&](const picture::Unit& u) { return u.id != far.entity_id(); };

    CHECK(f.squares(true, false).empty()); // Shift alone shows none of these
    const auto alone = f.squares(false, true);
    CHECK((alone.size() == 2 && count(alone, BuildSquare::FREE) == 2));

    // Between the two of them: it lights up, and one of its neighbours, not both.
    f.planned.push_back({"small", {32.5f, 0, 30.5f}, true, {}});
    const auto beside = f.squares(false, true);
    CHECK((beside.size() == 3 && count(beside, BuildSquare::HELPED) == 2));
    CHECK(beside.back().colour == BuildSquare::HELPED);
    // The script decides, asked with the building that is to come.
    REQUIRE(f.lua.do_string("assert(asked == 1) helps = false").ok());
    CHECK(count(f.squares(false, true), BuildSquare::HELPED) == 0);
    REQUIRE(f.lua.do_string("assert(asked == 3) helps = true").ok());
    // One that may not be built there helps nobody, nor does one that stands apart.
    f.planned[0].allowed = false;
    CHECK(count(f.squares(false, true), BuildSquare::HELPED) == 0);
    f.planned[0] = {"small", {32.5f, 0, 36.5f}, true, {}};
    CHECK(count(f.squares(false, true), BuildSquare::HELPED) == 0);
}

TEST_CASE("Buildings are neighbours where one lies along all of the other's side", "[squares]") {
    const sim::GroundRect big{10, 10, 18, 18};
    const auto beside = [&](sim::GroundRect r) {
        const bool found = renderer::side_by_side(big, r);
        CHECK(found == renderer::side_by_side(r, big));
        return found;
    };
    CHECK(beside({18, 10, 20, 12}));
    CHECK(beside({8, 16, 10, 18}));
    CHECK(beside({12, 18, 14, 20}));
    CHECK(beside({12, 8, 14, 10}));
    CHECK(beside({18.75f, 10, 20.75f, 12}));  // less than an ogrid between them
    CHECK_FALSE(beside({19, 10, 21, 12}));    // one
    CHECK_FALSE(beside({18, 17, 20, 19}));    // past the corner
    CHECK_FALSE(beside({18, 18, 20, 20}));    // corner to corner
}

TEST_CASE("The line of a square follows the ground, or is level", "[squares]") {
    std::vector<u16> heights(33 * 33);
    for (size_t i = 0; i < heights.size(); ++i) heights[i] = static_cast<u16>(i % 33 * 4);
    const map::Terrain slope(map::Heightmap(32, 32, 0.1f, heights), 5.0f, true);
    BuildSquare square{{4, 8, 24, 18}, {14, 3, 13}, true, BuildSquare::FREE};
    const f32 width = 0.5f;
    std::vector<renderer::SquareVertex> on, level;
    renderer::add_square(on, square, width, slope);
    square.on_ground = false;
    renderer::add_square(level, square, width, slope);
    REQUIRE((!on.empty() && on.size() % 6 == 0 && level.size() == 4 * 6));

    // Its corners are half the width off the square's, along the diagonal.
    const f32 diagonal = std::hypot(20.0f, 10.0f);
    const f32 dx = 20 / diagonal * width / 2, dz = 10 / diagonal * width / 2;
    for (const auto* part : {&on, &level}) {
        const auto [w, e] = std::minmax_element(part->begin(), part->end(),
                                                [](auto& a, auto& b) { return a.x < b.x; });
        const auto [n, s] = std::minmax_element(part->begin(), part->end(),
                                                [](auto& a, auto& b) { return a.z < b.z; });
        CHECK((w->x == Approx(4 - dx) && e->x == Approx(24 + dx)));
        CHECK((n->z == Approx(8 - dz) && s->z == Approx(18 + dz)));
        for (const auto& v : *part) {
            // Nothing is drawn within the line.
            const bool within = v.x > 4 + dx + 0.001f && v.x < 24 - dx - 0.001f &&
                                v.z > 8 + dz + 0.001f && v.z < 18 - dz - 0.001f;
            CHECK_FALSE(within);
            CHECK(v.colour == square.colour);
        }
    }
    for (const auto& v : level) CHECK(v.y == square.at.y);
    // A hand over the ground at the corners, and over the water where that is higher.
    const auto over = [&](f32 x, f32 z) { return slope.get_surface_height(x, z) + 0.1f; };
    int wet = 0, dry = 0;
    for (const auto& v : on) {
        const bool corner = (v.x < 4.5f || v.x > 23.5f) && (v.z < 8.5f || v.z > 17.5f);
        if (!corner) continue;
        CHECK(v.y == Approx(over(v.x, v.z)).margin(0.01));
        ++(slope.get_terrain_height(v.x, v.z) < 5 ? wet : dry);
    }
    CHECK((wet > 0 && dry > 0));
}

TEST_CASE("Squares are drawn over everything, and leave what glows as it is", "[squares][gpu]") {
    GpuProbe* gpu = GpuProbe::instance();
    if (!gpu) SKIP(GpuProbe::reason());
    test::GroundProbe ground(*gpu);
    renderer::SquareRenderer squares;
    squares.init(gpu->device(), gpu->allocator(), ground.render_pass(), ground.scene_layout());
    const map::Terrain flat(map::Heightmap(64, 64, 0.1f, std::vector<u16>(65 * 65, 0)), 0.0f, false);
    renderer::Camera camera;
    camera.init(64, 64);

    // Far under the ground, which would hide it. The line is four ogrids wide.
    const BuildSquare square{{16, 16, 48, 48}, {32, -200, 32}, false, BuildSquare::ORDERED};
    const f32 width = 4 * std::sqrt(2.0f);
    const auto pixels = camera.pixel_plane(64);
    const f32 pixel = renderer::lod_metric(pixels, 32, -200, 32);
    const auto draw = [&](const std::vector<BuildSquare>& all) {
        squares.update(all, flat, camera, 64, width / pixel, 0);
        ground.draw([&](VkCommandBuffer cmd, VkDescriptorSet scene) { squares.render(cmd, scene, 0); },
                    {0, 1, 0, 0.2f});
    };
    draw({square});
    const f32 a = 0xC0 / 255.0f;
    const std::array<f32, 3> mixed{0, 1 - a + a * 0x80 / 255.0f, a};
    int wrong = 0;
    for (u32 z = 0; z < 64; ++z)
        for (u32 x = 0; x < 64; ++x) {
            const auto out = [](u32 v) { return v < 14 || v >= 50; };
            const auto in = [](u32 v) { return v >= 18 && v < 46; };
            const bool line = !out(x) && !out(z) && !(in(x) && in(z));
            const auto p = ground.at(static_cast<f32>(x) + 0.5f, static_cast<f32>(z) + 0.5f);
            const std::array<f32, 3> want = line ? mixed : std::array<f32, 3>{0, 1, 0};
            for (size_t c = 0; c < 3; ++c) wrong += std::abs(p[c] - want[c] * 255) > 1.5f;
            wrong += p[3] != 51;
        }
    CHECK(wrong == 0);
    draw({});
    CHECK(ground.at(16.5f, 30.5f) == std::array<u8, 4>{0, 255, 0, 51});
    squares.destroy();
}

TEST_CASE("A frame shows the squares of what is ordered while a building is placed",
          "[squares][gpu]") {
    if (!GpuProbe::instance()) SKIP(GpuProbe::reason());
    test::RealWindow window(800, 600);
    auto& renderer = window.renderer();
    Field f;
    auto& builder = f.unit("tank", 0, 20, 20, "RULEUMT_Land");
    f.order({builder.entity_id()}, "large", 60.5f, 60.5f);
    renderer.set_player_army(0);
    renderer.build_scene(std::make_unique<picture::PictureSource>(f.sim), nullptr, f.L, nullptr);
    auto& camera = renderer.camera();
    camera.init(128, 128);
    camera.set_terrain(f.sim.terrain());
    camera.set_target(60.5f, 60.5f);
    camera.set_distance(30);
    window.point_at(60, 60);

    /// How many pixels are as blue as the line.
    const auto blue = [&] {
        renderer.look_again();
        for (int frame = 0; frame < 20; ++frame) renderer.render(f.L);
        const auto shot = window.picture();
        int found = 0;
        for (u32 y = 0; y < shot.height; ++y)
            for (u32 x = 0; x < shot.width; ++x) {
                const u32 c = shot.at(x, y);
                found += static_cast<int>(c & 0xFF) > static_cast<int>(c >> 16 & 0xFF) + 100;
            }
        return found;
    };
    CHECK(blue() == 0); // no mode, and Shift is up
    ui::build_in_hand(f.L).blueprint = "small";
    CHECK(blue() > 500);
    ui::build_in_hand(f.L).blueprint.clear();
    CHECK(blue() == 0);
    renderer.clear_scene();
}
