/// What the mouse is on: retail's one hit test, exe 0x00875100, and what a click makes of its
/// answer.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "drawn_match.hpp"
#include "real_window.hpp"

#include "blueprints/blueprint_store.hpp"
#include "core/game_profile.hpp"
#include "core/frame_meter.hpp"
#include "core/match_thread.hpp"
#include "lua/lua_state.hpp"
#include "map/terrain.hpp"
#include "renderer/camera.hpp"
#include "ui/input_handler.hpp"
#include "renderer/render_transform.hpp"
#include "renderer/selection_renderer.hpp"
#include "sim/bone_cache.hpp"
#include "sim/bone_data.hpp"
#include "sim/command_codec.hpp"
#include "sim/manipulator.hpp"
#include "sim/prop.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"
#include "ui/command_mode.hpp"
#include "ui/ui_control.hpp"
#include "ui/ui_dispatch.hpp"
#include "ui/world_view.hpp"
#include "vfs/virtual_file_system.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

using osc::f32;
using osc::u32;
using osc::sim::BoneData;
using osc::sim::CommandType;
using osc::ui::TargetWant;

namespace {

constexpr f32 TOLERANCE = osc::ui::UI_SELECT_TOLERANCE_DEFAULT;

/// A mesh of this size, standing on its origin or reaching `below` it.
BoneData mesh(f32 w, f32 h, f32 d, f32 below = 0) {
    BoneData m;
    m.has_mesh_bounds = true;
    m.mesh_min = {-w / 2, -below, -d / 2};
    m.mesh_max = {w / 2, h - below, d / 2};
    return m;
}

struct MemoryFiles final : osc::vfs::MountPoint {
    std::map<std::string, std::vector<char>> files;
    explicit MemoryFiles(std::map<std::string, std::vector<char>> given) {
        for (auto& [path, bytes] : given)
            files[osc::vfs::VirtualFileSystem::normalize(path)] = std::move(bytes);
    }
    std::optional<std::vector<char>> read_file(std::string_view path) const override {
        const auto it = files.find(osc::vfs::VirtualFileSystem::normalize(path));
        return it == files.end() ? std::nullopt : std::optional(it->second);
    }
    bool file_exists(std::string_view path) const override { return read_file(path).has_value(); }
    std::vector<std::string> find_files(std::string_view, std::string_view) const override {
        return {};
    }
    std::optional<osc::vfs::FileInfo> get_file_info(std::string_view path) const override {
        const auto bytes = read_file(path);
        if (!bytes) return std::nullopt;
        osc::vfs::FileInfo info;
        info.size_bytes = bytes->size();
        return info;
    }
    std::string provider_id() const override { return "memory"; }
};

/// A .scm with one bone and one triangle, which fills a box of this size.
std::vector<char> model(f32 w, f32 h) {
    constexpr u32 bones = 72, vertices = bones + 108, indices = vertices + 3 * 68;
    std::vector<char> file(indices + 6, 0);
    const auto put = [&](size_t at, auto value) { std::memcpy(&file[at], &value, sizeof value); };
    std::memcpy(&file[0], "MODL", 4);
    const std::pair<size_t, u32> header[] = {{4, 5}, {8, bones}, {12, 1}, {16, vertices},
                                             {24, 3}, {28, indices}, {32, 3}, {44, 1}};
    for (const auto& [at, value] : header) put(at, value);
    std::memcpy(&file[48], "\xC5\xC5\xC5\xC5\xC5\xC5\xC5\xC5\xC5\xC5\xC5\xC5NAMEhub", 19);
    put(bones + 96, std::int32_t{-1});
    const f32 corners[3][3] = {{-w / 2, 0, -w / 2}, {w / 2, 0, w / 2}, {0, h, 0}};
    for (size_t i = 0; i < 3; ++i) {
        std::memcpy(&file[vertices + i * 68], corners[i], sizeof corners[i]);
        put(indices + i * 2, static_cast<std::uint16_t>(i));
    }
    return file;
}

/// A building whose blueprint names its mesh, as the loader leaves it in one Lua state.
void register_building(osc::blueprints::BlueprintStore& store, lua_State* L, const std::string& id) {
    const std::string text =
        "__blueprints = __blueprints or {} "
        "__blueprints['" + id + "_mesh'] = {LODs = {{MeshName = '/" + id + ".scm'}}} "
        "__blueprints['" + id + "'] = {BlueprintId = '" + id +
        "', Display = {MeshBlueprint = '" + id + "_mesh'}} "
        "return __blueprints['" + id + "']";
    REQUIRE(luaL_loadbuffer(L, text.data(), text.size(), "building") == 0);
    REQUIRE(lua_pcall(L, 0, 1, 0) == 0);
    store.register_blueprint(L, osc::blueprints::BlueprintType::Unit, lua_gettop(L));
    lua_pop(L, 1);
}

struct Scene {
    osc::lua::LuaState lua;
    lua_State* L = lua.raw();
    osc::sim::SimState sim{L, nullptr};
    osc::ui::InputHandler input;
    osc::renderer::Camera camera;
    osc::ui::WorldView view;
    osc::ui::UIDispatch dispatch;

    /// The first army plays; the second is its enemy.
    explicit Scene(f32 zoom = 60) {
        sim.add_army("ARMY_1", "ARMY_1");
        sim.add_army("ARMY_2", "ARMY_2");
        sim.set_alliance(0, 1, osc::sim::Alliance::Enemy);
        sim.set_victory_condition("sandbox");
        sim.set_fog_of_war("unexplored");
        osc::map::Heightmap flat(512, 512, 0.1f, std::vector<osc::u16>(513 * 513, 0));
        sim.set_terrain(std::make_unique<osc::map::Terrain>(std::move(flat), 0.0f, false));
        sim.build_visibility_grid();
        sim.entity_registry().init_spatial_grid(512, 512); // as a match has
        camera.init(512, 512);
        camera.set_distance(zoom);
        view.register_camera("WorldCamera", &camera);
        view.set_terrain(sim.terrain());
        view.set_viewport(1600, 900);
        view.set_lua(L, nullptr);
        input.set_player_army(0);
        registry("__osc_input_handler", &input);
        registry("osc_sim_state", &sim);
    }
    void registry(const char* key, void* p) {
        lua_pushstring(L, key);
        lua_pushlightuserdata(L, p);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }

    /// A mesh, and a footprint as large as that.
    static void give(osc::sim::Unit& u, const BoneData* shape) {
        u.set_bone_data(shape);
        if (!shape) return;
        const f32 w = shape->mesh_max.x * 2, d = shape->mesh_max.z * 2;
        u.set_footprint_size(w, d);
        u.set_mesh_extents(w, shape->mesh_max.y, d);
    }
    osc::sim::Unit& unit(const BoneData* shape, f32 x, f32 z, int army = 0,
                         const char* blueprint = "plain") {
        auto u = std::make_unique<osc::sim::Unit>();
        u->set_army(army);
        u->set_position({x, 0, z});
        u->set_blueprint_id(blueprint);
        give(*u, shape);
        u->add_category("SELECTABLE");
        u->add_category("VISIBLETORECON");
        const u32 id = sim.entity_registry().register_entity(std::move(u));
        return static_cast<osc::sim::Unit&>(*sim.entity_registry().find(id));
    }
    u32 prop(const BoneData* shape, f32 x, f32 z) {
        auto p = std::make_unique<osc::sim::Prop>();
        p->set_army(-1);
        p->set_position({x, 0, z});
        p->set_bone_data(shape);
        p->set_reclaimable(true);
        return sim.entity_registry().register_entity(std::move(p));
    }

    struct Pixel {
        f32 x = 0, y = 0;
        bool shown = false;
    };
    Pixel at(f32 x, f32 y, f32 z) const {
        Pixel p;
        p.shown = view.project(x, y, z, p.x, p.y) && p.x >= 0 && p.y >= 0 && p.x < 1600 &&
                  p.y < 900;
        return p;
    }
    u32 under(Pixel p, f32 tolerance = TOLERANCE) const {
        return osc::ui::entity_under_mouse(view, sim, input.player_army(), p.x, p.y, tolerance);
    }
    u32 under(f32 x, f32 y, f32 z) const { return under(at(x, y, z)); }

    void mouse(int button, Pixel p, int mods = 0) {
        osc::ui::UIEvent e;
        e.key_code = button;
        e.mouse_x = p.x;
        e.mouse_y = p.y;
        e.modifiers = mods;
        e.type = osc::ui::UIEventType::BUTTON_PRESS;
        dispatch.handle_world_view_click(L, &view, e);
        e.type = osc::ui::UIEventType::BUTTON_RELEASE;
        dispatch.handle_world_view_click(L, &view, e);
    }
    std::set<u32> click(Pixel p, int mods = 0) {
        mouse(0, p, mods);
        return input.selected();
    }
    /// Somebody who can drive and shoot.
    static void arm(osc::sim::Unit& u, f32 reach = 40) {
        u.set_motion_type("RULEUMT_Land");
        u.set_max_speed(10);
        u.set_max_acceleration(10);
        u.set_max_brake(10);
        u.set_turn_rate_rad(10);
        for (const char* cap : {"RULEUCC_Move", "RULEUCC_Attack"}) u.add_command_cap(cap);
        auto weapon = std::make_unique<osc::sim::Weapon>();
        weapon->max_range = reach;
        u.add_weapon(std::move(weapon));
    }
    /// A tick that publishes what a test has moved, and one for every army, so that each has looked round.
    void look_round() {
        for (size_t i = 0; i <= sim.army_count(); ++i) sim.tick();
    }
};

} // namespace

TEST_CASE("a click on each building of a row picks that building, all over the screen",
          "[pick]") {
    // About a land factory, a wall, a power generator and a tower.
    const BoneData factory = mesh(5, 5.6f, 5.4f, 1.7f), wall = mesh(1.2f, 0.4f, 1.2f),
                   generator = mesh(0.8f, 0.7f, 0.8f), tower = mesh(1, 0.8f, 1);
    struct Site {
        const BoneData* shape;
        f32 along;
    };
    const std::vector<Site> rows[] = {
        {{&factory, 0}, {&wall, 4.5f}, {&generator, 5.5f}, {&tower, 6.5f}},
        {{&generator, -5}, {&factory, 0}, {&wall, 5}, {&tower, 6}}};
    const std::vector<std::pair<f32, f32>> places = {
        {.5f, .5f}, {.08f, .5f}, {.92f, .5f}, {.5f, .1f}, {.5f, .9f},
        {.08f, .1f}, {.92f, .1f}, {.08f, .9f}, {.92f, .9f}};
    const std::vector<std::pair<f32, f32>> directions = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    int clicks = 0, wrong = 0;
    for (const f32 zoom : {30.0f, 60.0f, 120.0f})
        for (const f32 pitch : {0.0f, 1.2f}) { // the zoom's own, and one the player spun to
            Scene s(zoom);
            if (pitch > 0) s.camera.set_pitch(pitch);
            std::vector<osc::sim::Unit*> units;
            for (int i = 0; i < 4; ++i) units.push_back(&s.unit(nullptr, 10, 10));
            for (const auto& [across, down] : places) {
                f32 x = 0, y = 0, z = 0;
                REQUIRE(s.view.get_mouse_world_pos(1600 * across, 900 * down, x, y, z));
                for (const auto& row : rows)
                    for (const auto& [dx, dz] : directions) {
                        for (int i = 0; i < 4; ++i) {
                            s.give(*units[i], row[i].shape);
                            units[i]->set_position(
                                {x + dx * row[i].along, 0, z + dz * row[i].along});
                        }
                        for (int i = 0; i < 4; ++i) {
                            const auto& p = units[i]->position();
                            // Not on its foot, but on what is seen of it.
                            const auto on = s.at(p.x, row[i].shape->mesh_max.y / 4, p.z);
                            if (!on.shown) continue;
                            ++clicks;
                            wrong += s.click(on) != std::set<u32>{units[i]->entity_id()};
                        }
                    }
            }
        }
    INFO(wrong << " of " << clicks << " clicks picked another building");
    CHECK(clicks > 1000);
    CHECK(wrong == 0);
}

TEST_CASE("the nearest to the cursor is picked, not the nearest to the camera",
          "[pick]") {
    const BoneData factory = mesh(5, 5.6f, 5.4f, 1.7f), small = mesh(1, 1, 1);
    Scene s;
    const f32 x = 256, z = 256;
    const u32 behind = s.unit(&small, x, z).entity_id();
    const u32 front = s.unit(&factory, x, z + 4).entity_id();
    const auto on = s.at(x, 0.2f, z);
    // The factory's upright rectangle covers the small one, and it is nearer.
    f32 x0 = 1e9f, x1 = 0, y0 = 1e9f, y1 = 0;
    for (int c = 0; c < 8; ++c) {
        const auto corner = s.at(x + ((c & 1) ? 2.5f : -2.5f), (c & 2) ? 3.9f : -1.7f,
                                 z + 4 + ((c & 4) ? 2.7f : -2.7f));
        x0 = std::min(x0, corner.x), x1 = std::max(x1, corner.x);
        y0 = std::min(y0, corner.y), y1 = std::max(y1, corner.y);
    }
    REQUIRE((on.x > x0 && on.x < x1 && on.y > y0 && on.y < y1));
    REQUIRE(s.view.camera_depth(x, 0, z + 4) < s.view.camera_depth(x, 0, z));

    CHECK(s.click(on) == std::set<u32>{behind});
    CHECK(s.click(s.at(x, 0.2f, z + 4)) == std::set<u32>{front});
}

TEST_CASE("the blueprint says which part of the mesh counts", "[pick]") {
    Scene s;
    REQUIRE(s.lua.do_string("__blueprints = {plain = {}, all = {SelectionYOffset = 0},\n"
                            "  top = {SelectionMeshUseTopAmount = 0.15},\n"
                            "  thin = {SelectionMeshScaleX = 0.3, SelectionMeshScaleZ = 0.4}}")
                .ok());
    const BoneData tower = mesh(2, 12, 2), hall = mesh(10, 2, 10);
    const f32 x = 256, z = 256;
    const auto hit = [&](const BoneData& shape, const char* blueprint, f32 dx, f32 y, f32 dz) {
        const u32 id = s.unit(&shape, x, z, 0, blueprint).entity_id();
        const bool on = s.under(x + dx, y, z + dz) == id;
        s.sim.entity_registry().unregister_entity(id);
        return on;
    };
    // The lower half, unless it says how much of the top to leave out.
    CHECK(hit(tower, "plain", 0, 1, 0));
    CHECK_FALSE(hit(tower, "plain", 0, 11, 0));
    CHECK(hit(tower, "all", 0, 11, 0));
    // Only so much of the top: a naval factory stands deep in the water.
    CHECK(hit(tower, "top", 0, 11, 0));
    CHECK_FALSE(hit(tower, "top", 0, 1, 0));
    // The sides.
    CHECK(hit(hall, "plain", 4.5f, 0, 0));
    CHECK(hit(hall, "plain", 0, 0, 4.5f));
    CHECK_FALSE(hit(hall, "thin", 4.5f, 0, 0));
    CHECK_FALSE(hit(hall, "thin", 0, 0, 4.5f));
    CHECK(hit(hall, "thin", 1, 0, 0));
}

TEST_CASE("aircraft are hit by the turned box from nearby", "[pick]") {
    Scene s;
    REQUIRE(s.lua.do_string("__blueprints = {plain = {}, near = {UseOOBTestZoom = 200},\n"
                            "  nearer = {UseOOBTestZoom = 40}}").ok());
    const BoneData arrow = mesh(2, 1, 20);
    const f32 x = 256, z = 256;
    const auto hit = [&](const char* blueprint, const char* motion, f32 dx, f32 dz) {
        auto& u = s.unit(&arrow, x, z, 0, blueprint);
        u.set_motion_type(motion);
        u.set_orientation(osc::sim::euler_to_quat(0.7853982f, 0, 0));
        const bool on = s.under(x + dx, 0.5f, z + dz) == u.entity_id();
        s.sim.entity_registry().unregister_entity(u.entity_id());
        return on;
    };
    // It points at (+, +): along that it is, across it there is nothing of it, but
    // the upright box around it reaches there too.
    CHECK(hit("plain", "RULEUMT_Air", 6, 6));
    CHECK(hit("plain", "RULEUMT_Air", 6, -6));
    CHECK(hit("near", "RULEUMT_Air", 6, 6));
    CHECK_FALSE(hit("near", "RULEUMT_Air", 6, -6));
    CHECK(hit("nearer", "RULEUMT_Air", 6, -6)); // the camera is at 60
    CHECK(hit("near", "RULEUMT_None", 6, -6));  // only what moves
}

TEST_CASE("one tolerance, and it is the console's", "[pick]") {
    Scene s;
    const BoneData box = mesh(1, 1, 1);
    const u32 id = s.unit(&box, 256, 256).entity_id();
    auto beside = s.at(256.5f, 0, 256); // the middle of its side, on the ground
    beside.x += 6;
    CHECK(s.under(beside, 7) == id);
    CHECK(s.under(beside, 3) == 0);
    beside.x += 14; // the 28 pixels a click had of its own
    CHECK(s.under(beside, 7) == 0);
    CHECK(s.click(beside).empty());
    CHECK(s.under(s.at(256, 0.2f, 256), 0) == id);
    CHECK(s.under(s.at(256, 0.2f, 256), -1000) == 0); // FAF's way to have nothing hit
}

TEST_CASE("a unit beats a prop, and props are for the near view", "[pick]") {
    Scene s(60);
    const BoneData wreck = mesh(6, 2, 6), tank = mesh(1, 1, 1);
    const u32 prop = s.prop(&wreck, 256, 256);
    CHECK(s.under(258.5f, 0, 256) == prop); // anywhere on it
    const u32 unit = s.unit(&tank, 257, 256).entity_id();
    const auto between = s.at(256.4f, 0.1f, 256); // nearer to the wreck's middle
    CHECK(s.under(between) == unit);
    CHECK(osc::ui::pick_command_target(s.view, s.sim, 0, between.x, between.y, TOLERANCE,
                                       TargetWant::Friendly) == unit);
    s.sim.entity_registry().unregister_entity(unit);
    s.camera.set_distance(150);
    CHECK(s.under(256, 0, 256) == prop);
    s.camera.set_distance(151);
    CHECK(s.under(256, 0, 256) == 0);
}

TEST_CASE("what the mouse never hits", "[pick]") {
    Scene s;
    s.sim.set_fog_presentation_enabled(false);
    const BoneData box = mesh(2, 1, 2);
    const f32 x = 256, z = 256;
    const auto here = [&] { return s.under(x, 0.2f, z); };

    SECTION("UNTARGETABLE, unless it can be selected or is a ferry's beacon") {
        // FAF's build bots are nobody to the mouse.
        auto bot = std::make_unique<osc::sim::Unit>();
        bot->set_army(0);
        bot->set_position({x, 0, z});
        bot->set_bone_data(&box);
        bot->add_category("UNSELECTABLE");
        const auto id = s.sim.entity_registry().register_entity(std::move(bot));
        auto* e = s.sim.entity_registry().find(id);
        CHECK(here() == id); // it can be hovered, and still not be selected
        CHECK(s.click(s.at(x, 0.2f, z)).empty());
        e->add_category("UNTARGETABLE");
        CHECK(here() == 0);
        SECTION("selectable") { e->add_category("SELECTABLE"); CHECK(here() == id); }
        SECTION("a beacon") { e->add_category("FERRYBEACON"); CHECK(here() == id); }
    }
    SECTION("the dead") {
        auto& u = s.unit(&box, x, z);
        CHECK(here() == u.entity_id());
        u.mark_killed();
        CHECK(here() == 0);
    }
    SECTION("another army's while something holds it, but not while it is busy") {
        auto& mine = s.unit(&box, x, z);
        auto& tower = s.unit(&box, x + 50, z);
        mine.set_parent(tower.entity_id(), 0);
        CHECK(here() == mine.entity_id());
        mine.set_army(1);
        CHECK(here() == 0);
        mine.clear_parent();
        mine.set_busy(true); // a weapon that unpacks
        CHECK(here() == mine.entity_id());
    }
    SECTION("another army's beyond the playable ground") {
        auto& u = s.unit(&box, x, z, 1);
        CHECK(here() == u.entity_id());
        REQUIRE(s.sim.set_playable_rect(0, 0, 200, 200));
        CHECK(here() == 0);
        u.set_army(0);
        CHECK(here() == u.entity_id());
    }
    SECTION("nothing in a view that shows no highlights") {
        s.unit(&box, x, z);
        s.view.set_highlight_enabled(false);
        CHECK(here() == 0);
    }
}

TEST_CASE("what is carried or built stands for what holds it", "[pick]") {
    Scene s;
    REQUIRE(s.lua.do_string("__blueprints = {plain = {}, first = {General = {UpgradesTo = 'second'}},\n"
                            "  second = {General = {UpgradesFrom = 'First'}}}").ok());
    const BoneData small = mesh(1, 1, 1), large = mesh(6, 2, 6);
    const f32 x = 256, z = 256;
    // Made first and nearest to the cursor: without a rule it is the one.
    auto& inside = s.unit(&small, x, z);
    auto& holder = s.unit(&large, x, z + 1);
    const auto here = [&] { return s.under(x, 0.2f, z); };
    REQUIRE(here() == inside.entity_id());

    SECTION("in a transport") {
        holder.add_category("TRANSPORTATION");
        inside.set_transport_id(holder.entity_id());
        CHECK(here() == holder.entity_id());
    }
    SECTION("in a carrier it cannot be hit at all") {
        holder.add_category("CARRIER");
        inside.set_transport_id(holder.entity_id());
        CHECK(here() == holder.entity_id());
        holder.set_position({x + 50, 0, z});
        CHECK(here() == 0);
    }
    SECTION("in a factory") {
        holder.add_category("FACTORY");
        inside.set_is_being_built(true);
        inside.set_parent(holder.entity_id(), 0);
        CHECK(here() == holder.entity_id());
        CHECK(s.click(s.at(x, 0.2f, z)) == std::set<u32>{holder.entity_id()});
    }
    SECTION("on something else that holds it") {
        inside.set_parent(holder.entity_id(), 0);
        CHECK(here() == inside.entity_id());
    }
    SECTION("an upgrade") {
        auto& old = s.unit(&small, x + 30, z, 0, "first");
        auto& next = s.unit(&large, x + 30, z, 0, "second");
        next.set_is_being_built(true);
        const auto edge = s.at(x + 32.5f, 0, z); // where only the new one is
        CHECK(s.under(edge) == next.entity_id());
        old.set_build_target_id(next.entity_id());
        CHECK(s.under(edge) == next.entity_id()); // a builder that helps it
        old.set_unit_state("Upgrading", true);
        CHECK(s.under(edge) == old.entity_id());
        old.set_blueprint_id("plain"); // it builds this, and is not replaced by it
        CHECK(s.under(edge) == next.entity_id());
    }
}

TEST_CASE("a click selects what can be selected", "[pick]") {
    Scene s;
    const BoneData box = mesh(2, 1, 2);
    auto& kept = s.unit(&box, 240, 256);
    auto& site = s.unit(&box, 256, 256);
    site.set_is_being_built(true);
    const auto on_site = s.at(256, 0.2f, 256), nowhere = s.at(270, 0, 256);
    const std::set<u32> both{kept.entity_id(), site.entity_id()}, one{kept.entity_id()};

    s.input.set_selected(one);
    CHECK(s.click(on_site).empty()); // unfinished (EXE 0x0086b617)
    site.set_is_being_built(false);
    CHECK(s.click(on_site) == std::set<u32>{site.entity_id()}); // it is, once done
    // Beside everything: Shift and Ctrl keep what there is (EXE 0x0086b620).
    s.input.set_selected(one);
    CHECK(s.click(nowhere, 1) == one);
    CHECK(s.click(nowhere, 2) == one);
    CHECK(s.click(nowhere).empty());
}

TEST_CASE("a double click takes walls in FAF only", "[pick]") {
    struct RestoreProfile {
        osc::GameProfile saved = osc::game_profile();
        ~RestoreProfile() { osc::set_game_profile(saved); }
    } restore;
    Scene s;
    const BoneData box = mesh(1, 1, 1);
    auto& a = s.unit(&box, 256, 256, 0, "wall");
    auto& b = s.unit(&box, 258, 256, 0, "wall");
    a.add_category("WALL");
    b.add_category("WALL");
    osc::set_game_profile(osc::GameProfile::VanillaExe);
    CHECK(osc::ui::same_type_selection(s.view, s.sim, 0, a.entity_id(), true).empty());
    osc::set_game_profile(osc::GameProfile::FafExe);
    CHECK(osc::ui::same_type_selection(s.view, s.sim, 0, a.entity_id(), true) ==
          std::vector<u32>{b.entity_id()});
}

TEST_CASE("every click respects the fog, and does not tell what became of a building",
          "[pick][fog]") {
    Scene s;
    s.sim.set_fog_presentation_enabled(true);
    const BoneData box = mesh(4, 1, 4);
    const f32 x = 256, z = 256;
    auto& mine = s.unit(&box, 40, 40);
    s.arm(mine);
    mine.add_command_cap("RULEUCC_Reclaim");
    auto& enemy = s.unit(&box, x, z, 1);
    enemy.add_category("RECLAIMABLE");
    const u32 id = enemy.entity_id();
    auto& scout = s.unit(nullptr, 100, 100);
    scout.init_intel("Vision", 24);
    scout.enable_intel("Vision");
    const auto on = s.at(x + 0.1f, 0.1f, z); // near its origin: once it is gone it has no mesh here

    /// What each way to point at it finds: 0 for nothing, 1 for it, -1 for else.
    const auto found = [&] {
        std::vector<int> out;
        const auto add = [&](u32 it) { out.push_back(it == 0 ? 0 : it == id ? 1 : -1); };
        add(s.under(on));
        for (auto want : {TargetWant::Enemy, TargetWant::Friendly, TargetWant::Reclaimable})
            add(osc::ui::pick_command_target(s.view, s.sim, 0, on.x, on.y, TOLERANCE, want));
        const auto order = osc::ui::resolve_right_mouse_order(
            s.sim, s.view, 0, {mine.entity_id()}, on.x, on.y, TOLERANCE);
        add(order.target_id);
        s.input.set_selected({});
        const auto selected = s.click(on);
        add(selected.empty() ? 0 : *selected.begin());
        return out;
    };
    const std::vector<int> nothing{0, 0, 0, 0, 0, 0}, all{1, 1, 0, 1, 1, 1};
    const auto attack = [&] {
        s.input.set_selected({mine.entity_id()});
        mine.clear_commands();
        s.mouse(1, on);
        REQUIRE(mine.command_queue().size() == 1);
        return mine.command_queue().front();
    };

    s.look_round();
    CHECK(found() == nothing); // never seen
    CHECK(attack().type == CommandType::Move);

    scout.set_position({x + 10, 0, z});
    s.look_round();
    CHECK(found() == all);
    CHECK((attack().type == CommandType::Attack && attack().target_id == id));

    scout.set_position({100, 0, 100});
    s.look_round();
    REQUIRE(s.sim.recon_presentation_for(id, 0));
    CHECK(found() == all); // remembered
    CHECK((attack().type == CommandType::Attack && attack().target_id == id));

    // It is gone, and nobody has seen that. The attack goes to where it was.
    s.sim.entity_registry().unregister_entity(id);
    s.look_round();
    REQUIRE(s.sim.recon_presentation_for(id, 0));
    CHECK(found() == all);
    CHECK(osc::ui::resolve_right_mouse_order(s.sim, s.view, 0, {mine.entity_id()}, on.x, on.y,
                                             TOLERANCE).name == "RULEUCC_Attack");
    const auto order = attack();
    CHECK(order.type == CommandType::Attack);
    CHECK(order.blip == id);
    CHECK((order.target_pos.x == x && order.target_pos.z == z));

    scout.set_position({x + 10, 0, z});
    s.look_round();
    CHECK(found() == nothing); // somebody looked
}

TEST_CASE("the mouse finds nothing of what was killed where the army detects it", "[pick][fog]") {
    Scene s;
    s.sim.set_fog_presentation_enabled(true);
    const BoneData box = mesh(4, 1, 4);
    constexpr f32 x = 256, z = 256;
    auto& target = s.unit(&box, x, z, 1);
    const u32 id = target.entity_id();
    if (GENERATE(false, true)) target.set_motion_type("RULEUMT_Land");
    auto& scout = s.unit(nullptr, x + 10, z);
    scout.init_intel("Vision", 24);
    scout.init_intel("Radar", 24);
    scout.enable_intel("Radar");
    if (GENERATE(false, true)) { // it has been seen, too
        scout.enable_intel("Vision");
        s.look_round();
        scout.disable_intel("Vision");
    }
    const auto on = s.at(x + 0.1f, 0.1f, z);
    s.look_round();
    REQUIRE(s.under(on) == id); // a contact, known or not
    s.input.set_selected({id});
    s.input.prune_hidden_selection(s.sim);
    REQUIRE(s.input.selected() == std::set<u32>{id});

    target.mark_killed();
    s.look_round();
    REQUIRE(s.sim.get_blip_snapshot(id, 0));
    CHECK(s.under(on) == 0);
    s.input.set_selected({});
    CHECK(s.click(on).empty());
    s.input.set_selected({id});
    s.input.prune_hidden_selection(s.sim);
    CHECK(s.input.selected().empty());

    // What nothing detects and nobody has seen is not found at all.
    auto& hidden = s.unit(&box, x - 26, z, 1);
    s.look_round();
    REQUIRE_FALSE(s.sim.get_blip_snapshot(hidden.entity_id(), 0));
    REQUIRE(s.at(x - 26, 0.1f, z).shown);
    CHECK(s.under(s.at(x - 26, 0.1f, z)) == 0);
}

// The blip is the same one for all armies and goes with its unit, not when the army loses it
// (exe 0x005c61c0).
TEST_CASE("a player's order lasts as long as the blip it was given for", "[pick][fog]") {
    Scene s;
    s.sim.set_fog_presentation_enabled(true);
    const BoneData box = mesh(4, 1, 4);
    constexpr f32 x = 256, z = 256, reach = 40;
    auto& mine = s.unit(&box, x - 100, z);
    s.arm(mine, reach);
    auto& scout = s.unit(nullptr, 100, 100);
    auto& target = s.unit(&box, x, z, 1);
    const u32 id = target.entity_id();
    const auto on = s.at(x + 0.1f, 0.1f, z); // near its origin: once it is gone it has no mesh here
    const auto gone = [&] { s.sim.entity_registry().unregister_entity(id); };
    const auto look = [&](bool there) {
        scout.set_position(there ? osc::sim::Vector3{x + 10, 0, z} : osc::sim::Vector3{100, 0, 100});
        s.look_round();
    };
    const auto wait = [&](int ticks) {
        while (ticks-- > 0) s.sim.tick();
    };
    const auto attack = [&](int mods = 0) {
        s.input.set_selected({mine.entity_id()});
        s.mouse(1, on, mods);
        REQUIRE_FALSE(mine.command_queue().empty());
    };
    const auto attacks = [&] {
        return !mine.command_queue().empty() &&
               mine.command_queue().front().type == CommandType::Attack;
    };
    auto& weapon = *mine.weapons().front();

    SECTION("a building that is gone is not shot at") {
        scout.init_intel("Vision", 24);
        scout.enable_intel("Vision");
        look(true);
        look(false);
        const bool direct = GENERATE(true, false);
        const bool before = GENERATE(true, false); // before the order, or after it
        CAPTURE(direct, before);
        if (direct) mine.add_category("DIRECTFIRE");
        if (before) gone();
        attack();
        REQUIRE(attacks());
        s.mouse(1, s.at(x - 30, 0, z + 20), 1); // with Shift: a move waits
        REQUIRE(mine.command_queue().size() == 2);
        if (!before) {
            wait(5);
            REQUIRE(attacks());
            gone();
        }
        // What is DIRECTFIRE goes there until it could shoot, all else gives up at once.
        const auto away = [&] { return std::abs(x - mine.position().x); };
        bool shoots = false;
        int ticks = 0;
        for (; ticks < 400 && attacks(); ++ticks) {
            s.sim.tick();
            shoots = shoots || weapon.target_ground || weapon.target_entity_id != 0;
        }
        CHECK_FALSE(shoots);
        REQUIRE_FALSE(attacks());
        REQUIRE(s.sim.get_blip_snapshot(id, 0)); // nobody has seen the place
        if (direct) {
            CHECK(away() < reach);
            CHECK(away() > reach - 5);
        } else {
            CHECK(ticks <= 2);
            CHECK(away() > reach * 2);
        }
        REQUIRE(mine.command_queue().size() == 1);
        CHECK(mine.command_queue().front().type == CommandType::Move);
    }
    SECTION("nor is one that dies while it is shot at") {
        scout.init_intel("Vision", 24);
        scout.enable_intel("Vision");
        look(true);
        look(false);
        mine.add_category("DIRECTFIRE");
        mine.set_position({x - reach + 10, 0, z});
        if (GENERATE(false, true)) { // a tower
            mine.set_motion_type("RULEUMT_None");
            mine.set_max_speed(0);
        }
        attack();
        for (int i = 0; i < 60 && weapon.target_entity_id != id; ++i) s.sim.tick();
        REQUIRE(weapon.target_entity_id == id);
        REQUIRE(attacks());
        if (GENERATE(false, true)) target.mark_killed(); // and about to go
        else gone();
        wait(2);
        CHECK_FALSE(attacks());
        CHECK_FALSE(weapon.target_ground);
        CHECK(weapon.target_entity_id == 0);
        CHECK(s.sim.get_blip_snapshot(id, 0));
    }
    SECTION("the same click again says nothing new") {
        scout.init_intel("Vision", 24);
        scout.enable_intel("Vision");
        look(true);
        look(false);
        mine.add_category("DIRECTFIRE"); // or it gives up at once
        if (GENERATE(true, false)) gone();
        attack();
        const auto given = mine.command_queue().front().queue_serial;
        wait(3);
        attack();
        CHECK(mine.command_queue().front().queue_serial == given);
    }
    SECTION("a contact that is lost") {
        target.set_motion_type("RULEUMT_Land");
        scout.init_intel("Radar", 24);
        scout.enable_intel("Radar");
        look(true);
        attack();
        wait(3);
        REQUIRE(attacks());
        CHECK(mine.command_queue().front().target_id == id);
        const auto away = [&] { return std::abs(x - mine.position().x); };

        SECTION("and the unit lives: who can walk goes after it, and shoots") {
            look(false);
            REQUIRE_FALSE(s.sim.get_blip_snapshot(id, 0));
            REQUIRE(attacks());
            target.set_position({x + 30, 0, z}); // it goes on, and nobody sees where
            for (int i = 0; i < 600 && weapon.target_entity_id != id; ++i) s.sim.tick();
            CHECK(weapon.target_entity_id == id);
            CHECK(std::abs(x + 30 - mine.position().x) < reach);
            CHECK(attacks());
            look(true); // found again, and nothing is new
            CHECK(attacks());
            CHECK(mine.command_queue().front().target_id == id);
        }
        SECTION("a tower gives it up, and only once it is its turn") {
            mine.set_position({x - reach + 10, 0, z});
            mine.set_motion_type("RULEUMT_None");
            mine.set_max_speed(0);
            look(false);
            CHECK_FALSE(attacks());
        }
        SECTION("one that waits is at the unit when its turn comes") {
            s.mouse(1, s.at(x - 90, 0, z + 5));
            attack(1);
            REQUIRE(mine.command_queue().size() == 2);
            look(false);
            CHECK(mine.command_queue().back().target_id == id);
            for (int i = 0; i < 200 && mine.command_queue().size() == 2; ++i) s.sim.tick();
            CHECK(attacks());
        }
        SECTION("and the unit dies there: it goes to where that was, till it could shoot") {
            mine.add_category("DIRECTFIRE");
            look(false);
            REQUIRE(attacks());
            const bool falls = GENERATE(false, true); // it takes a while to go, or goes at once
            if (falls) {
                target.mark_killed();
                wait(2);
                CHECK(mine.command_queue().front().target_id == 0);
            }
            gone();
            bool shoots = false;
            for (int i = 0; i < 600 && attacks(); ++i) {
                s.sim.tick();
                shoots = shoots || weapon.target_ground || weapon.target_entity_id != 0;
            }
            CHECK_FALSE(attacks());
            CHECK_FALSE(shoots);
            CHECK(away() < reach);
            CHECK(away() > reach - 5);
        }
        SECTION("and it dies on the radar: that is over, seen or not") {
            gone();
            wait(3);
            CHECK_FALSE(attacks());
        }
    }
    SECTION("what is done by hand goes there to look") {
        scout.init_intel("Vision", 24);
        scout.enable_intel("Vision");
        look(true);
        look(false);
        const bool dying = GENERATE(false, true); // gone, or killed and about to go
        if (dying) target.mark_killed();
        else gone();
        constexpr f32 sight = 20;
        mine.init_intel("Vision", sight);
        mine.enable_intel("Vision");
        mine.add_category("RECLAIM");
        mine.add_category("CAPTURE");
        osc::sim::UnitCommand order;
        order.type = GENERATE(CommandType::Reclaim, CommandType::Capture);
        order.target_id = order.blip = id;
        s.sim.route_command({mine.entity_id()}, order, true);
        wait(5);
        REQUIRE(mine.command_queue().size() == 1);
        if (dying) return;
        for (int i = 0; i < 400 && !mine.command_queue().empty(); ++i) s.sim.tick();
        CHECK(mine.command_queue().empty());
        CHECK(std::abs(x - mine.position().x) <= sight);
        // Its circle has cells of 2 and follows a third of the sight behind; and it goes 1 a tick, looks every
        // other one, and what it sees then is as the tick before left it.
        CHECK(std::abs(x - mine.position().x) > sight - 2 - sight / 3 - 3);
        CHECK_FALSE(s.sim.get_blip_snapshot(id, 0));
    }
}

TEST_CASE("the brackets do not tell what became of a building, nor how large a contact is",
          "[pick][fog]") {
    Scene s;
    s.sim.set_fog_presentation_enabled(true);
    osc::test::DrawnMatch still{0};
    const BoneData box = mesh(4, 1, 4);
    auto& building = s.unit(&box, 256, 256, 1, "hall");
    building.set_scale(2, 1, 2);
    const u32 id = building.entity_id();
    auto& scout = s.unit(nullptr, 262, 256);
    scout.init_intel("Vision", 24);
    scout.init_intel("Radar", 24);
    const auto round = [&](u32 of) {
        still.capture_sim_tick(s.sim);
        return osc::renderer::marked(*still.picture, of, still);
    };
    const auto same = [](const osc::renderer::Marked& a, const osc::renderer::Marked& b) {
        return a.blueprint == b.blueprint && a.mesh == b.mesh && a.scale == b.scale &&
               a.army == b.army && a.at.position.x == b.at.position.x &&
               a.at.position.z == b.at.position.z;
    };
    s.look_round();
    REQUIRE_FALSE(s.sim.selectable_by_id(id, 0));

    scout.enable_intel("Radar");
    s.look_round();
    REQUIRE(s.under(256, 0, 256) == id);
    CHECK_FALSE(round(id)); // a contact

    scout.enable_intel("Vision");
    s.look_round();
    const auto seen = round(id);
    REQUIRE(seen);
    CHECK((seen->blueprint.str() == "hall" && seen->scale[0] == 2 && seen->army == 1));

    scout.set_position({100, 0, 100});
    s.look_round();
    REQUIRE(round(id));
    CHECK(same(*round(id), *seen));
    s.sim.entity_registry().unregister_entity(id);
    s.look_round();
    REQUIRE(round(id));
    CHECK(same(*round(id), *seen));

    scout.set_position({262, 0, 256});
    s.look_round();
    CHECK_FALSE(round(id));
}

TEST_CASE("who cannot shoot at it goes there", "[pick][fog]") {
    Scene s;
    s.sim.set_fog_presentation_enabled(true);
    const BoneData box = mesh(4, 1, 4);
    constexpr f32 x = 256, z = 256;
    auto& enemy = s.unit(&box, x, z, 1);
    const u32 id = enemy.entity_id();
    auto& scout = s.unit(nullptr, 262, 256);
    scout.init_intel("Radar", 24);
    scout.init_intel("Vision", 24);
    auto& plane = s.unit(nullptr, 100, 100); // no order to attack
    Scene::arm(plane);
    plane.remove_command_cap("RULEUCC_Attack");
    auto& tank = s.unit(nullptr, 120, 100);
    Scene::arm(tank);
    auto& factory = s.unit(nullptr, 40, 40);
    factory.add_category("FACTORY");
    factory.add_category("RALLYPOINT");
    factory.add_command_cap("RULEUCC_Move");

    const auto click_with = [&](osc::sim::Unit& u) {
        u.clear_commands();
        u.clear_factory_orders();
        s.input.set_selected({u.entity_id()});
        s.mouse(1, s.at(x, 0, z));
    };
    const auto goes_there = [&](const osc::sim::Unit& u) {
        const auto there = [&](const auto& orders) {
            return !orders.empty() && orders.front().type == CommandType::Move &&
                   std::hypot(orders.front().target_pos.x - x, orders.front().target_pos.z - z) < 1;
        };
        return u.has_category("FACTORY") ? there(u.factory_orders()) : there(u.command_queue());
    };
    const auto check_all = [&] {
        for (auto* u : {&plane, &factory}) {
            click_with(*u);
            CHECK(goes_there(*u));
        }
        click_with(tank);
        REQUIRE_FALSE(tank.command_queue().empty());
        CHECK((tank.command_queue().front().type == CommandType::Attack &&
               tank.command_queue().front().blip == id));
    };
    scout.enable_intel("Radar"); // a contact
    s.look_round();
    REQUIRE(s.under(x, 0, z) == id);
    check_all();
    scout.enable_intel("Vision");
    s.look_round();
    scout.set_position({100, 0, 200}); // remembered
    s.look_round();
    REQUIRE(s.under(x, 0, z) == id);
    check_all();
    s.sim.entity_registry().unregister_entity(id); // and gone
    s.look_round();
    check_all();
}

TEST_CASE("a stranger is selected to be looked at", "[pick]") {
    Scene s;
    const BoneData box = mesh(2, 1, 2);
    auto& theirs = s.unit(&box, 256, 256, 1);
    auto& mine = s.unit(&box, 246, 256);
    for (auto* u : {&theirs, &mine}) Scene::arm(*u);
    const auto on = s.at(256, 0.2f, 256), ground = s.at(250, 0, 270);
    CHECK(s.click(on) == std::set<u32>{theirs.entity_id()});
    CHECK(s.input.commanded(s.sim).empty());
    s.mouse(1, ground);
    CHECK(theirs.command_queue().empty());

    s.input.set_selected({theirs.entity_id(), mine.entity_id()});
    CHECK(s.input.commanded(s.sim) == std::vector<u32>{mine.entity_id()});
    s.mouse(1, ground);
    CHECK(theirs.command_queue().empty());
    CHECK(mine.command_queue().size() == 1);
}

TEST_CASE("the mouse sees with the eyes of the focus army", "[pick][fog]") {
    Scene s;
    s.sim.set_fog_presentation_enabled(true);
    const BoneData box = mesh(4, 1, 4);
    const u32 theirs = s.unit(&box, 256, 256, 1).entity_id();
    const u32 mine = s.unit(&box, 246, 256, 0).entity_id();
    s.look_round();
    const auto frame = [&] { s.input.prune_hidden_selection(s.sim); };
    frame();
    CHECK(s.under(256, 0.2f, 256) == 0);
    CHECK(s.click(s.at(246, 0.2f, 256)) == std::set<u32>{mine});

    s.sim.set_focus_army(-1); // the player is beaten and looks on
    frame();
    CHECK(s.under(256, 0.2f, 256) == theirs);
    CHECK(s.under(246, 0.2f, 256) == mine);
    CHECK(s.input.commanded(s.sim).empty());

    s.sim.set_focus_army(1); // a replay, through the other's eyes
    frame();
    CHECK(s.under(256, 0.2f, 256) == theirs);
    CHECK(s.under(246, 0.2f, 256) == 0);
    CHECK(s.input.selected().empty());
}

TEST_CASE("the pick asks the interface's blueprints and leaves the sim's Lua alone",
          "[pick]") {
    Scene s;
    osc::lua::LuaState own;
    const BoneData tower = mesh(2, 12, 2);
    // By the sim's copy only the very top counts, by the interface's the lower half.
    REQUIRE(s.lua.do_string("__blueprints = {tower = {SelectionMeshUseTopAmount = 0.01}}").ok());
    REQUIRE(own.do_string("__blueprints = {tower = {}}").ok());
    s.view.set_lua(own.raw(), nullptr);
    const u32 id = s.unit(&tower, 256, 256, 0, "tower").entity_id();
    CHECK(s.under(256, 1, 256) == id);
    // And once is enough.
    REQUIRE(own.do_string("__blueprints = nil").ok());
    CHECK(s.under(256, 1, 256) == id);
}

TEST_CASE("the mesh of a gone building is looked up by the interface's own numbers",
          "[pick][fog]") {
    Scene s;
    osc::lua::LuaState own;
    osc::vfs::VirtualFileSystem vfs;
    vfs.mount("/", std::make_unique<MemoryFiles>(std::map<std::string, std::vector<char>>{
        {"/tower.scm", model(2, 12)}, {"/hut.scm", model(2, 1)}}));
    // The two states have read the same blueprints, but not in the same order.
    osc::blueprints::BlueprintStore sims{s.L}, its{own.raw()};
    for (const char* id : {"tower", "hut"}) register_building(sims, s.L, id);
    for (const char* id : {"hut", "tower"}) register_building(its, own.raw(), id);
    s.sim.set_bone_cache(std::make_unique<osc::sim::BoneCache>(&vfs, &sims));
    s.sim.set_fog_presentation_enabled(true);
    s.view.set_lua(own.raw(), &its);

    const u32 id = s.unit(nullptr, 256, 256, 1, "tower").entity_id();
    auto& scout = s.unit(nullptr, 250, 256);
    scout.init_intel("Vision", 24);
    scout.enable_intel("Vision");
    s.look_round();
    scout.set_position({100, 0, 100});
    s.look_round();
    s.sim.entity_registry().unregister_entity(id);
    CHECK(s.under(256, 4, 256) == id);
}

TEST_CASE("a jammer's false contacts are picked and shot at like real ones", "[pick][fog]") {
    Scene s(130);
    s.sim.set_fog_presentation_enabled(true);
    const BoneData box = mesh(4, 1, 4);
    auto& jammer = s.unit(&box, 256, 256, 1);
    jammer.set_motion_type("RULEUMT_Land");
    jammer.set_jammer({3, 8, 30});
    jammer.init_intel("Jammer", 1);
    jammer.enable_intel("Jammer");
    auto& radar = s.unit(nullptr, 240, 240);
    radar.init_intel("Radar", 100);
    radar.enable_intel("Radar");
    auto& mine = s.unit(&box, 200, 256);
    s.arm(mine, 40);
    s.look_round();
    s.look_round(); // they come with the second look
    std::vector<u32> fakes;
    s.sim.entity_registry().for_each([&](const osc::sim::Entity& e) {
        if (e.is_decoy()) fakes.push_back(e.entity_id());
    });
    REQUIRE(fakes.size() == 3);
    const auto on = [&](u32 id) {
        const auto& p = s.sim.entity_registry().find(id)->position();
        return s.at(p.x, p.y, p.z);
    };
    for (u32 id : fakes) {
        CAPTURE(id);
        CHECK(s.under(on(id)) == id);
        CHECK(s.click(on(id)) == std::set<u32>{id});
    }
    const u32 fake = fakes.front();
    s.input.set_selected({mine.entity_id()});
    s.mouse(1, on(fake));
    REQUIRE_FALSE(mine.command_queue().empty());
    CHECK(mine.command_queue().front().type == CommandType::Attack);
    CHECK(mine.command_queue().front().target_id == fake);
    CHECK(mine.command_queue().front().blip == fake);
    const auto shoots = [&] { return mine.weapons().front()->target_entity_id == fake; };
    for (int i = 0; i < 400 && !shoots(); ++i) s.sim.tick();
    CHECK(shoots());

    // Who sees the place knows better.
    auto& scout = s.unit(nullptr, 256, 262);
    scout.init_intel("Vision", 60);
    scout.enable_intel("Vision");
    s.look_round();
    for (u32 id : fakes) CHECK(s.under(on(id)) != id);
}

TEST_CASE("an order at a blip is one on the wire too", "[pick][net]") {
    for (u32 blip : {0u, 77u}) {
        osc::sim::ScheduledCommand sent, got;
        sent.command.type = CommandType::Attack;
        sent.command.target_id = 77;
        sent.command.blip = blip;
        std::vector<osc::u8> bytes;
        osc::sim::write_command(bytes, sent);
        osc::ByteReader reader(bytes);
        REQUIRE(osc::sim::read_command(reader, got));
        CHECK(got.command.target_id == 77);
        CHECK(got.command.blip == blip);
    }
}

TEST_CASE("a contact on the radar is hit where its icon is", "[pick][fog]") {
    Scene s;
    s.sim.set_fog_presentation_enabled(true);
    osc::test::DrawnMatch shown;
    s.view.set_transforms(&shown);
    auto& contact = s.unit(nullptr, 256, 256, 1);
    contact.set_motion_type("RULEUMT_Land");
    auto& radar = s.unit(nullptr, 240, 240);
    radar.init_intel("Radar", 100);
    radar.enable_intel("Radar");
    s.look_round();
    shown.begin_frame(s.sim, 1);
    s.sim.tick();
    contact.set_position({276, 0, 256}); // from 256, in this tick
    s.sim.tick_recon(0);
    shown.begin_frame(s.sim, 0.5f);

    const auto* blip = s.sim.recon_presentation_for(contact.entity_id(), 0);
    REQUIRE(blip);
    REQUIRE_FALSE(blip->seen_in_vision());
    REQUIRE(blip->last_known_position.x == 276);
    REQUIRE(shown.position(contact).x == Catch::Approx(266));
    CHECK(s.under(266, 0, 256) == contact.entity_id());
    CHECK(s.under(276, 0, 256) == 0);
}

TEST_CASE("looking only along the line of sight loses nobody", "[pick]") {
    // Points in the air and on the ground, seen from everywhere: whoever is nearest to the
    // cursor of all within the tolerance has to be found, also from low down and in a map
    // seen from above, where seven pixels are many ogrids.
    Scene s;
    std::uint32_t seed = 479;
    const auto random = [&](f32 from, f32 to) {
        seed = seed * 1664525u + 1013904223u;
        return from + (to - from) * static_cast<f32>(seed >> 8) / 16777216.0f;
    };
    for (int i = 0; i < 400; ++i) {
        auto& u = s.unit(nullptr, random(5, 507), random(5, 507));
        u.set_position({u.position().x, i % 2 ? random(0, 60) : 0, u.position().z});
        u.snap_sim_position();
    }
    int asked = 0, wrong = 0;
    for (int look = 0; look < 40; ++look) {
        s.camera.set_ortho(look % 4 == 3);
        s.camera.set_target(random(60, 450), random(60, 450));
        s.camera.set_distance(random(20, 560));
        s.camera.set_yaw(look % 4 == 3 ? 0 : random(-3, 3));
        if (look % 4 < 2) s.camera.set_pitch(random(0.15f, 1.5f));
        for (int i = 0; i < 30; ++i) {
            const Scene::Pixel at{random(0, 1599), random(0, 899), true};
            f32 x = 0, y = 0, z = 0, best = 1e9f;
            if (!s.view.get_mouse_world_pos(at.x, at.y, x, y, z)) continue;
            u32 want = 0;
            s.sim.entity_registry().for_each_unit([&](const osc::sim::Entity& e) {
                const auto& p = e.position();
                f32 sx = 0, sy = 0;
                if (!s.view.project(p.x, p.y, p.z, sx, sy) || std::abs(sx - at.x) >= 40 ||
                    std::abs(sy - at.y) >= 40 || s.view.camera_depth(p.x, p.y, p.z) < 1)
                    return;
                const f32 d = (sx - at.x) * (sx - at.x) + (sy - at.y) * (sy - at.y);
                if (d < best) best = d, want = e.entity_id();
            });
            ++asked;
            wrong += s.under(at, 40) != want;
        }
    }
    INFO(wrong << " of " << asked);
    CHECK(asked > 800);
    CHECK(wrong == 0);
}

// -- A building that goes on a deposit --

namespace {

/// Two buildings that need a deposit and one that needs none, and the mode they are
/// placed in, from the script to the click.
struct Placing : Scene {
    using Deposit = osc::sim::ResourceDeposit;
    explicit Placing(f32 zoom = 200) : Scene(zoom) {
        REQUIRE(lua.do_string(R"(
            local function building(size, ground)
                return {Categories = {'STRUCTURE', 'DRAGBUILD'}, Footprint = {SizeX = size, SizeZ = size},
                        Physics = {BuildRestriction = ground}}
            end
            __blueprints = {mex = building(1, 'RULEUBR_OnMassDeposit'),
                            hydro = building(3, 'RULEUBR_OnHydrocarbonDeposit'),
                            house = building(1), pump = building(3), yard = building(4)}
            __blueprints.pump.Physics.BuildOnLayerCaps = {LAYER_Land = true, LAYER_Seabed = true}
            __blueprints.yard.Physics.BuildOnLayerCaps = {LAYER_Land = false, LAYER_Water = true}
            placing = false
            local mode = {GetCommandMode = function()
                return {placing and 'build', placing and {name = placing}}
            end}
            function import() return mode end
            __modules = {['/lua/ui/game/commandmode.lua'] = mode,
                         ['/lua/ui/controls/worldview.lua'] =
                             {WorldViewParams = {ui_ExtractSnapTolerance = 4}}}
        )").ok());
    }
    /// The ground rises from 0 in the west to 51 in the east, and the sea goes up to here.
    void sea(f32 level) {
        std::vector<osc::u16> heights(513 * 513);
        for (size_t i = 0; i < heights.size(); ++i) heights[i] = static_cast<osc::u16>(i % 513);
        osc::map::Heightmap slope(512, 512, 0.1f, std::move(heights));
        sim.set_terrain(std::make_unique<osc::map::Terrain>(std::move(slope), level, true));
        view.set_terrain(sim.terrain());
    }
    void deposit(f32 x, f32 z, Deposit::Type type = Deposit::Mass, f32 size = 1) {
        sim.add_resource_deposit({x, 0, z, size, type});
    }
    /// Nothing with "".
    void place(const std::string& what) {
        REQUIRE(lua.do_string("placing = " + (what.empty() ? "false" : "'" + what + "'")).ok());
        osc::ui::sync_build_ghost(L);
    }
    /// What counts as the place of the mouse when it is over this one.
    std::pair<f32, f32> over(f32 x, f32 z) {
        const auto p = at(x, 0, z);
        REQUIRE(p.shown);
        f32 wx = 0, wy = 0, wz = 0;
        REQUIRE(osc::ui::place_under_mouse(L, sim, view, p.x, p.y, wx, wy, wz));
        return {wx, wz};
    }
    /// It counts as that very place.
    bool stays(f32 x, f32 z) {
        const auto [wx, wz] = over(x, z);
        return std::abs(wx - x) < 0.05f && std::abs(wz - z) < 0.05f;
    }
    void send(osc::ui::UIEventType type, Pixel p, int mods = 0) {
        osc::ui::UIEvent e;
        e.type = type;
        e.mouse_x = p.x;
        e.mouse_y = p.y;
        e.modifiers = mods;
        dispatch.handle_world_view_click(L, &view, e);
    }
    osc::sim::Unit& engineer() {
        auto& u = unit(nullptr, 200, 200);
        u.add_category("ENGINEER");
        input.set_selected({u.entity_id()});
        return u;
    }
};
using Spot = std::pair<f32, f32>;

std::vector<Spot> building_at(const osc::sim::Unit& u) {
    std::vector<Spot> out;
    for (const auto& c : u.command_queue())
        if (c.type == CommandType::BuildMobile) out.push_back({c.target_pos.x, c.target_pos.z});
    return out;
}

} // namespace

TEST_CASE("a deposit draws the building for it from four ogrids, 20 to 90 pixels",
          "[pick]") {
    struct Case {
        f32 zoom, from, not_from;
    };
    // 1600 pixels are 60, 200 and 500 ogrids: 90 of them are 3.4, 20 are 6.3.
    const auto c = GENERATE(Case{60, 3, 4}, Case{200, 3, 5}, Case{500, 6, 7});
    CAPTURE(c.zoom);
    Placing s(c.zoom);
    s.deposit(256.5f, 256.5f);
    s.place("mex");
    for (const auto& [dx, dz] : {Spot{1, 0}, Spot{-1, 0}, Spot{0, 1}, Spot{0, -1}}) {
        CAPTURE(dx, dz);
        CHECK(s.over(256.5f + dx * c.from, 256.5f + dz * c.from) == Spot{256.5f, 256.5f});
        CHECK(s.stays(256.5f + dx * c.not_from, 256.5f + dz * c.not_from));
    }
    s.place("");
    CHECK(s.stays(257.5f, 256.5f));
}

TEST_CASE("which deposit draws which building", "[pick]") {
    Placing s;
    s.deposit(256.5f, 256.5f);
    s.deposit(261.5f, 256.5f);
    s.deposit(256.5f, 262.5f, Placing::Deposit::Hydrocarbon, 3);
    s.place("mex");
    CHECK(s.over(258.5f, 256.5f) == Spot{256.5f, 256.5f}); // the nearer
    CHECK(s.over(259.5f, 256.5f) == Spot{261.5f, 256.5f});
    CHECK(s.stays(257.5f, 262.5f)); // of its own kind only
    s.place("house");
    CHECK(s.stays(257.5f, 256.5f));
    s.place("hydro");
    CHECK(s.over(258.5f, 263.5f) == Spot{256.5f, 262.5f});
    // From the first ogrid it stands on to the middle one of the deposit, so what is three
    // wide is drawn from farther on one side than on the other.
    CHECK(s.over(260.5f, 263.5f) == Spot{256.5f, 262.5f});
    CHECK(s.stays(252.5f, 263.5f));
    CHECK(s.stays(257.5f, 256.5f));

    // What stands on it changes nothing: it is drawn there, red, and a click does nothing.
    s.place("mex");
    auto& builder = s.engineer();
    auto& there = s.unit(nullptr, 256.5f, 256.5f);
    there.add_category("STRUCTURE");
    there.set_footprint_size(1, 1);
    CHECK(s.over(258.5f, 256.5f) == Spot{256.5f, 256.5f});
    CHECK_FALSE(s.sim.can_order_build_at("mex", 256.5f, 256.5f, 0));
    s.mouse(0, s.at(258.5f, 0, 256.5f));
    CHECK(building_at(builder).empty());
}

TEST_CASE("a click and the beginning of a row go by the deposit", "[pick]") {
    using osc::ui::UIEventType;
    Placing s;
    s.deposit(256.5f, 256.5f);
    s.deposit(266.5f, 256.5f);
    s.place("mex");
    auto& builder = s.engineer();
    s.mouse(0, s.at(258.5f, 0, 257.5f));
    CHECK(building_at(builder) == std::vector<Spot>{{256.5f, 256.5f}});
    s.mouse(0, s.at(264.5f, 0, 255.5f), 1); // with Shift
    CHECK(building_at(builder) == std::vector<Spot>{{256.5f, 256.5f}, {266.5f, 256.5f}});

    builder.clear_commands();
    s.send(UIEventType::BUTTON_PRESS, s.at(254.5f, 0, 256.5f));
    s.send(UIEventType::BUTTON_RELEASE, s.at(268.5f, 0, 256.5f));
    CHECK(building_at(builder) == std::vector<Spot>{{256.5f, 256.5f}, {266.5f, 256.5f}});

    // The end is where the mouse is, and not the deposit near it: a row that stops short of
    // it does not have it.
    builder.clear_commands();
    s.send(UIEventType::BUTTON_PRESS, s.at(256.5f, 0, 256.5f));
    s.send(UIEventType::BUTTON_RELEASE, s.at(264.5f, 0, 256.5f));
    CHECK(building_at(builder) == std::vector<Spot>{{256.5f, 256.5f}});
}

TEST_CASE("A click builds where the mouse is, not where the building was drawn last",
          "[pick][gpu]") {
    using osc::ui::UIEventType;
    if (!osc::test::GpuProbe::instance()) SKIP(osc::test::GpuProbe::reason());
    osc::test::RealWindow window(800, 600);
    auto& renderer = window.renderer();
    for (const double dt : {1.0 / 60, 1.0 / 20}) {
        CAPTURE(dt);
        Placing s;
        auto& camera = renderer.camera();
        camera.init(512, 512);
        camera.set_terrain(s.sim.terrain());
        camera.set_distance(100);
        s.view.register_camera("WorldCamera", &camera);
        s.view.set_viewport(renderer.ui_width(), renderer.ui_height());
        renderer.set_player_army(0);
        renderer.build_scene(std::make_unique<osc::picture::PictureSource>(s.sim), nullptr, s.L, nullptr);
        s.place("house");
        auto& builder = s.engineer();
        const Scene::Pixel here{300, 300, true}, there{500, 200, true}, last{200, 400, true};
        /// The square under the pixel, by the camera as it is.
        const auto square = [&](Scene::Pixel p) {
            f32 x = 0, y = 0, z = 0;
            REQUIRE(s.view.get_mouse_world_pos(p.x, p.y, x, y, z));
            osc::ui::snap_build_site(1, 1, x, z);
            return Spot{x, z};
        };
        /// The mouse moves, and a frame shows the building there. The first frames of a
        /// scene are black.
        const auto drawn_at = [&](Scene::Pixel p) {
            window.point_at(p.x, p.y);
            for (int frame = 0; frame < 20; ++frame) {
                renderer.render(s.L);
                if (renderer.last_ghost_at()) break;
            }
            REQUIRE(renderer.last_ghost_at());
            REQUIRE(Spot{renderer.last_ghost_at()->x, renderer.last_ghost_at()->z} == square(p));
        };
        const auto ordered = [&] {
            auto at = building_at(builder);
            builder.clear_commands();
            return at;
        };

        // It moves and clicks before the next frame.
        drawn_at(here);
        REQUIRE(square(here) != square(there));
        s.mouse(0, there);
        CHECK(ordered() == std::vector<Spot>{square(there)});

        // It is still, and the camera moves on under it.
        drawn_at(here);
        const Spot before = square(here);
        camera.set_target_distance(300);
        renderer.poll_events(dt);
        renderer.move_camera(dt);
        REQUIRE(square(here) != before);
        s.mouse(0, here);
        CHECK(ordered() == std::vector<Spot>{square(here)});

        // Both ends of a row, each in the frame that the mouse gets there.
        camera.set_distance(100);
        drawn_at(here);
        s.send(UIEventType::BUTTON_PRESS, there);
        renderer.poll_events(dt);
        renderer.move_camera(dt);
        drawn_at(there);
        s.send(UIEventType::BUTTON_RELEASE, last);
        const auto row = ordered();
        REQUIRE_FALSE(row.empty());
        CHECK(row.front() == square(there));
        CHECK(row.back() == square(last));

        // The mode is as new as the click: nothing has drawn this one yet.
        s.deposit(square(there).first + 2, square(there).second);
        drawn_at(here);
        REQUIRE(s.lua.do_string("placing = 'mex'").ok());
        s.mouse(0, there);
        CHECK(ordered() == std::vector<Spot>{{square(there).first + 2, square(there).second}});
        renderer.clear_scene();
    }
}

TEST_CASE("a building for the water is shown and ordered on it, one for the sea floor below",
          "[pick]") {
    constexpr f32 kSea = 20;
    const f32 pitch = GENERATE(0.5f, 1.0f, 1.55f);
    CAPTURE(pitch);
    Placing s(80);
    s.sea(kSea);
    auto& builder = s.engineer();
    const auto point_at = [&](f32 x, f32 z) {
        s.camera.set_target(x, z);
        s.camera.set_pitch(pitch);
        return s.at(x, s.sim.surface_height(x, z), z);
    };
    struct Case {
        const char* building;
        f32 x, z, height;
    };
    // At x = 60 the ground is at 6, at x = 300 at 30.
    for (const auto& c : {Case{"yard", 60, 256, kSea}, Case{"house", 300.5f, 256.5f, 30.05f},
                          Case{"pump", 60.5f, 256.5f, 6.05f}, Case{"pump", 300.5f, 256.5f, 30.05f}}) {
        CAPTURE(c.building, c.x);
        s.place(c.building);
        const auto mouse = point_at(c.x, c.z);
        f32 x = 0, y = 0, z = 0;
        REQUIRE(osc::ui::place_under_mouse(s.L, s.sim, s.view, mouse.x, mouse.y, x, y, z));
        const auto planned = osc::ui::planned_buildings(s.L, s.sim, x, z, x, z, 0);
        REQUIRE(planned.size() == 1);
        const auto& at = planned.front().at;
        CHECK(at.x == c.x);
        CHECK(at.z == c.z);
        CHECK(at.y == Catch::Approx(c.height).margin(0.01));
        if (at.y == Catch::Approx(s.sim.surface_height(at.x, at.z))) {
            const auto shown = s.at(at.x, at.y, at.z);
            CHECK(std::hypot(shown.x - mouse.x, shown.y - mouse.y) < 1);
        }
        builder.clear_commands();
        s.mouse(0, mouse);
        const auto& queue = builder.command_queue();
        REQUIRE(queue.size() == (planned.front().allowed ? 1u : 0u));
        if (!queue.empty()) CHECK(queue.front().target_pos.y == at.y);
    }
}

TEST_CASE("the building in hand is drawn where it is planned, also over deep water", "[pick][gpu]") {
    if (!osc::test::GpuProbe::instance()) SKIP(osc::test::GpuProbe::reason());
    osc::test::RealWindow window(800, 600);
    auto& renderer = window.renderer();
    for (const char* building : {"yard", "house", "pump"}) {
        CAPTURE(building);
        Placing s;
        s.sea(20);
        auto& camera = renderer.camera();
        camera.init(512, 512);
        camera.set_terrain(s.sim.terrain());
        camera.set_target(60, 256);
        camera.set_distance(80);
        camera.set_pitch(0.7f);
        s.view.register_camera("WorldCamera", &camera);
        s.view.set_viewport(renderer.ui_width(), renderer.ui_height());
        renderer.set_player_army(0);
        renderer.build_scene(std::make_unique<osc::picture::PictureSource>(s.sim), nullptr, s.L, nullptr);
        s.place(building);
        f32 mx = 0, my = 0, x = 0, y = 0, z = 0;
        REQUIRE(s.view.project(60.5f, 20, 256.5f, mx, my));
        window.point_at(mx, my);
        renderer.render(s.L);
        for (int frame = 0; frame < 20 && !renderer.last_ghost_at(); ++frame) renderer.render(s.L);
        REQUIRE(renderer.last_ghost_at());
        REQUIRE(osc::ui::place_under_mouse(s.L, s.sim, s.view, mx, my, x, y, z));
        const auto planned = osc::ui::planned_buildings(s.L, s.sim, x, z, x, z, 0);
        REQUIRE(planned.size() == 1);
        CHECK(renderer.last_ghost_at()->x == planned.front().at.x);
        CHECK(renderer.last_ghost_at()->y == planned.front().at.y);
        CHECK(renderer.last_ghost_at()->z == planned.front().at.z);
        renderer.clear_scene();
    }
}

TEST_CASE("a building goes where the mouse was in the picture that is looked through", "[pick]") {
    Placing s;
    s.place("house");
    const auto p = s.at(230, 0, 240);
    f32 x = 0, y = 0, z = 0;
    REQUIRE(osc::ui::place_under_mouse(s.L, s.sim, s.view, p.x, p.y, x, y, z));
    const auto seen = *s.view.camera();
    s.view.camera()->target_location(300, 300);
    f32 x1 = 0, y1 = 0, z1 = 0;
    REQUIRE(osc::ui::place_under_mouse(s.L, s.sim, s.view, p.x, p.y, x1, y1, z1));
    CHECK(std::hypot(x1 - x, z1 - z) > 10);
    s.view.look_through(&seen, nullptr);
    REQUIRE(osc::ui::place_under_mouse(s.L, s.sim, s.view, p.x, p.y, x1, y1, z1));
    CHECK((x1 == x && z1 == z));
    s.view.look_through(nullptr, nullptr);
}

TEST_CASE("nothing in a frame asks the match any more when it has let go of it", "[pick][gpu]") {
    if (!osc::test::GpuProbe::instance()) SKIP(osc::test::GpuProbe::reason());
    osc::test::RealWindow window(800, 600);
    auto& renderer = window.renderer();
    Placing s;
    s.sea(20);
    auto& camera = renderer.camera();
    camera.init(512, 512);
    camera.set_terrain(s.sim.terrain());
    camera.set_target(60, 256);
    camera.set_distance(80);
    camera.set_pitch(0.7f);
    s.view.register_camera("WorldCamera", &camera);
    s.view.set_viewport(renderer.ui_width(), renderer.ui_height());
    renderer.set_player_army(0);
    renderer.build_scene(std::make_unique<osc::picture::PictureSource>(s.sim), nullptr, s.L, nullptr);
    s.place("yard"); // where it may stand only the match can say
    f32 mx = 0, my = 0;
    REQUIRE(s.view.project(60.5f, 20, 256.5f, mx, my));
    window.point_at(mx, my);

    // With a second view, as the minimap is one, and the lines of ShowStats over it.
    osc::ui::UIControlRegistry registry;
    osc::ui::WorldView minimap;
    minimap.create_camera("Second", s.sim.terrain(), 512, 512);
    minimap.set_cartographic(true);
    lua_newtable(s.L);
    for (const auto& [side, where] : {std::pair{"Left", 50}, {"Top", 40}, {"Right", 250}, {"Bottom", 240}}) {
        lua_pushstring(s.L, side);
        lua_pushnumber(s.L, where);
        lua_rawset(s.L, -3);
    }
    minimap.set_lua_table_ref(luaL_ref(s.L, LUA_REGISTRYINDEX));
    registry.add_world_view(&minimap);
    registry.add_world_view(&s.view);
    int asked = 0, asked_too_late = 0;
    renderer.performance_overlay().set_context([] { return osc::renderer::PerformanceOverlay::Context{}; }, [&] {
        ++asked;
        asked_too_late += !osc::MatchThread::match_rests();
        return std::vector<std::vector<std::string>>{{"a match"}};
    });
    auto& meter = osc::FrameMeter::instance();
    meter.show(osc::FrameMeter::Show::Chart);

    osc::MatchThread match;
    const auto before = osc::MatchThread::intrusions();
    int let_go = 0;
    for (int frame = 0; frame < 20 && osc::MatchThread::intrusions() == before; ++frame) {
        std::atomic<bool> drawn = false; // the beat goes on until then, so nobody can come after it
        osc::FrameMeter::next_frame();
        renderer.render(s.L, &registry, nullptr, 0, true, [&] {
            ++let_go;
            match.start([&] {
                for (int i = 0; i < 2000 && !drawn; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            });
        });
        drawn = true;
        match.finish();
    }
    meter.show(osc::FrameMeter::Show::Nothing);
    CHECK((let_go > 10 && let_go <= 20)); // the first frames of a scene are black
    CHECK(renderer.last_ghost_at());
    CHECK(osc::MatchThread::intrusions() == before);
    CHECK((asked > 0 && asked_too_late == 0));
    // Without the scripts there is nothing to let go of.
    const int with_scripts = let_go;
    renderer.render(s.L, &registry, nullptr, 0, false, [&] { ++let_go; });
    CHECK(let_go == with_scripts);
    renderer.clear_scene();
}

TEST_CASE("a template is drawn to mass in FAF only, and to hydrocarbon in neither",
          "[pick]") {
    struct Guard {
        osc::GameProfile was = osc::game_profile();
        ~Guard() { osc::set_game_profile(was); }
    } guard;
    for (const auto profile : {osc::GameProfile::VanillaExe, osc::GameProfile::FafExe}) {
        osc::set_game_profile(profile);
        const bool faf = profile == osc::GameProfile::FafExe;
        CAPTURE(faf);
        Placing s;
        s.deposit(256.5f, 256.5f);
        s.deposit(256.5f, 262.5f, Placing::Deposit::Hydrocarbon, 3);
        // As SetActiveBuildTemplate leaves it: its size, and then the buildings.
        lua_pushstring(s.L, "__osc_build_template");
        REQUIRE(luaL_loadbuffer(s.L, "return {3, 1, {'mex', 1, 0, 0}, {'house', 2, 2, 0}}", 51,
                                "template") == 0);
        REQUIRE(lua_pcall(s.L, 0, 1, 0) == 0);
        lua_rawset(s.L, LUA_REGISTRYINDEX);
        s.place("mex");
        CHECK((s.over(258.5f, 256.5f) == Spot{256.5f, 256.5f}) == faf);
        s.place("hydro");
        CHECK(s.stays(257.5f, 263.5f));
    }
}

/// What one pick costs. Not run by itself, because a time depends on the computer.
TEST_CASE("the cost of a pick", "[.][pick_cost]") {
    Scene s(140);
    const BoneData tank = mesh(1, 1, 1), tree = mesh(2, 4, 2);
    for (int i = 0; i < 20000; ++i)
        s.unit(&tank, 6 + static_cast<f32>(i % 200) * 2.5f, 6 + static_cast<f32>(i / 200) * 5.0f,
               i % 2);
    for (int i = 0; i < 40000; ++i)
        s.prop(&tree, 6 + static_cast<f32>(i % 200) * 2.5f, 8 + static_cast<f32>(i / 200) * 2.5f);
    s.sim.set_fog_presentation_enabled(false);
    int on_screen = 0;
    s.sim.entity_registry().for_each([&](const osc::sim::Entity& e) {
        on_screen += s.at(e.position().x, 0, e.position().z).shown;
    });
    int hits = 0;
    double best = 1e9;
    for (int round = 0; round < 10; ++round) {
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 100; ++i)
            hits += osc::ui::pick_command_target(s.view, s.sim, 0, 40.0f + 15 * i, 30.0f + 8 * i,
                                                 TOLERANCE, TargetWant::Enemy) != 0;
        const std::chrono::duration<double, std::milli> took =
            std::chrono::steady_clock::now() - start;
        best = std::min(best, took.count() / 100);
    }
    WARN("one pick: " << best << " ms; " << s.sim.entity_registry().count() << " entities, "
                      << on_screen << " on the screen, " << hits << " of 1000 hit something");
}
