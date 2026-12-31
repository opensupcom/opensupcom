#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "drawn_match.hpp"
#include "renderer/camera.hpp"
#include "renderer/frustum.hpp"
#include "renderer/input_handler.hpp"
#include "renderer/render_transform.hpp"
#include "sim/bone_data.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "lua/lua_state.hpp"
#include "ui/ui_dispatch.hpp"
#include "ui/world_view.hpp"
#include "core/game_profile.hpp"
#include <algorithm>
extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace {
struct SelectionFixture {
    osc::lua::LuaState lua;
    lua_State* L = lua.raw();
    osc::sim::SimState sim{L, nullptr};
    osc::renderer::InputHandler input;
    osc::renderer::Camera camera;
    osc::ui::WorldView view;
    osc::ui::UIDispatch dispatch;
    SelectionFixture() {
        input.set_player_army(1);
        camera.set_target(128,128);
        camera.set_distance(100);
        camera.set_pitch(0.9f);
        view.register_camera("selection", &camera);
        view.set_viewport(1600,900);
        lua_pushstring(L,"__osc_input_handler");
        lua_pushlightuserdata(L,&input);
        lua_settable(L,LUA_REGISTRYINDEX);
        lua_pushstring(L,"osc_sim_state");
        lua_pushlightuserdata(L,&sim);
        lua_settable(L,LUA_REGISTRYINDEX);
    }
    osc::sim::Unit& spawn(float x, const char* bp="fighter", int army=1) {
        auto u=std::make_unique<osc::sim::Unit>();
        u->set_army(army);
        u->set_position({x,0,128});
        u->set_blueprint_id(bp);
        u->add_category("SELECTABLE");
        u->add_category("AIR");
        u->set_health(100);
        const auto id=sim.entity_registry().register_entity(std::move(u));
        return static_cast<osc::sim::Unit&>(*sim.entity_registry().find(id));
    }
    void click(const osc::sim::Unit& unit, int mods=0, bool twice=false) {
        float x=0,y=0;
        REQUIRE(view.project(unit.position().x,unit.position().y,unit.position().z,x,y));
        osc::ui::UIEvent e;
        e.key_code=0; e.mouse_x=x; e.mouse_y=y; e.modifiers=mods;
        e.type=osc::ui::UIEventType::BUTTON_PRESS;
        REQUIRE(dispatch.handle_world_view_click(L,&view,e));
        e.type=osc::ui::UIEventType::BUTTON_RELEASE;
        REQUIRE(dispatch.handle_world_view_click(L,&view,e));
        if (twice) {
            e.type=osc::ui::UIEventType::BUTTON_DCLICK;
            REQUIRE(dispatch.handle_world_view_click(L,&view,e));
            e.type=osc::ui::UIEventType::BUTTON_RELEASE;
            dispatch.handle_world_view_click(L,&view,e);
        }
    }
    void box(int mods=0) {
        osc::ui::UIEvent e;
        e.key_code=0; e.mouse_x=0; e.mouse_y=0; e.modifiers=mods;
        e.type=osc::ui::UIEventType::BUTTON_PRESS;
        REQUIRE(dispatch.handle_world_view_click(L,&view,e));
        e.mouse_x=1599; e.mouse_y=899;
        e.type=osc::ui::UIEventType::BUTTON_RELEASE;
        REQUIRE(dispatch.handle_world_view_click(L,&view,e));
    }
};
}

TEST_CASE("ordinary area selection chooses authored priority not unit category", "[worldview]") {
    SelectionFixture f;
    REQUIRE(f.lua.do_string("__blueprints={factory={General={SelectionPriority=5}},"
        "engineer={General={SelectionPriority=3}},tank={General={}},"
        "special={General={SelectionPriority=2}}}").ok());
    auto& factory=f.spawn(128,"factory"); factory.add_category("STRUCTURE");
    auto& factory2=f.spawn(133,"factory"); factory2.add_category("STRUCTURE");
    f.box(); // structures only must remain selectable
    CHECK(f.input.selected()==std::set<osc::u32>{factory.entity_id(),factory2.entity_id()});
    auto& engineer=f.spawn(138,"engineer");
    f.box();
    CHECK(f.input.selected()==std::set<osc::u32>{engineer.entity_id()});
    auto& special=f.spawn(118,"special"); special.add_category("STRUCTURE");
    f.box(); // a mod-authored building may outrank a mobile engineer
    CHECK(f.input.selected()==std::set<osc::u32>{special.entity_id()});
    auto& tank=f.spawn(148,"tank");
    auto& tank2=f.spawn(153,"tank");
    REQUIRE(f.sim.entity_registry().ordered_ids().size()==6);
    const auto digest=f.sim.compute_sync_digest().aggregate();
    const int top=lua_gettop(f.L);
    f.box(); // omitted field defaults to the native minimum, 1
    CHECK(f.input.selected()==std::set<osc::u32>{tank.entity_id(),tank2.entity_id()});
    REQUIRE(f.lua.do_string("__blueprints.special.General.SelectionPriority=-7").ok());
    f.box(); // native clamp is max(1, priority)
    CHECK(f.input.selected()==std::set<osc::u32>{tank.entity_id(),tank2.entity_id(),special.entity_id()});
    CHECK(lua_gettop(f.L)==top);
    CHECK(f.sim.compute_sync_digest().aggregate()==digest);
}

TEST_CASE("Shift area selection bypasses priority and toggles the entire candidate set", "[worldview]") {
    SelectionFixture f;
    REQUIRE(f.lua.do_string("__blueprints={factory={General={SelectionPriority=5}}}").ok());
    auto& tank=f.spawn(128);
    auto& factory=f.spawn(138,"factory");
    auto& outside=f.spawn(1000);
    f.input.set_selected({tank.entity_id(),outside.entity_id()});
    f.box(1);
    CHECK(f.input.selected()==std::set<osc::u32>{tank.entity_id(),factory.entity_id(),outside.entity_id()});
    f.box(1);
    CHECK(f.input.selected()==std::set<osc::u32>{outside.entity_id()});
}

TEST_CASE("a unit being built is selected only with FACTORY, on FAF also CQUEMOV", "[worldview]") {
    struct RestoreProfile {
        osc::GameProfile saved=osc::game_profile();
        ~RestoreProfile() { osc::set_game_profile(saved); }
    } restore;
    SelectionFixture f;
    auto& site=f.spawn(128); site.set_is_being_built(true);
    auto& factory=f.spawn(138); factory.set_is_being_built(true);
    factory.add_category("FACTORY");
    auto& experimental=f.spawn(148); experimental.set_is_being_built(true);
    experimental.add_category("CQUEMOV");
    osc::set_game_profile(osc::GameProfile::VanillaExe);
    f.box();
    CHECK(f.input.selected()==std::set<osc::u32>{factory.entity_id()});
    osc::set_game_profile(osc::GameProfile::FafExe);
    f.box();
    CHECK(f.input.selected()==std::set<osc::u32>{factory.entity_id(),experimental.entity_id()});
}

TEST_CASE("FAF unfinished LOWSELECTPRIO override is profile scoped", "[worldview]") {
    struct RestoreProfile {
        osc::GameProfile saved=osc::game_profile();
        ~RestoreProfile() { osc::set_game_profile(saved); }
    } restore;
    SelectionFixture f;
    REQUIRE(f.lua.do_string("__blueprints={building={General={SelectionPriority=5}}}").ok());
    auto& unfinished=f.spawn(128); unfinished.add_category("LOWSELECTPRIO");
    unfinished.set_is_being_built(true);
    unfinished.add_category("FACTORY"); // so that it can be selected at all
    auto& building=f.spawn(138,"building");
    osc::set_game_profile(osc::GameProfile::VanillaExe);
    f.box();
    CHECK(f.input.selected()==std::set<osc::u32>{unfinished.entity_id()});
    osc::set_game_profile(osc::GameProfile::FafExe);
    f.box();
    CHECK(f.input.selected()==std::set<osc::u32>{building.entity_id()});
    unfinished.set_is_being_built(false);
    f.box();
    CHECK(f.input.selected()==std::set<osc::u32>{unfinished.entity_id()});
}

TEST_CASE("double click expands exact owned blueprint within view", "[worldview]") {
    SelectionFixture f;
    auto& anchor=f.spawn(128);
    auto& match=f.spawn(138);
    auto& other=f.spawn(148,"bomber");
    auto& enemy=f.spawn(118,"fighter",2);
    auto& outside=f.spawn(1000);
    REQUIRE(f.sim.entity_registry().ordered_ids().size()==5);
    const auto digest=f.sim.compute_sync_digest().aggregate();
    f.input.set_selected({other.entity_id()});
    f.click(anchor,0,true);
    CHECK(f.input.selected()==std::set<osc::u32>{anchor.entity_id(),match.entity_id()});
    CHECK_FALSE(f.input.selected().count(enemy.entity_id()));
    CHECK_FALSE(f.input.selected().count(outside.entity_id()));
    CHECK(f.sim.compute_sync_digest().aggregate()==digest);
}

TEST_CASE("Shift double click retains first click toggle and other types", "[worldview]") {
    SelectionFixture f;
    auto& anchor=f.spawn(128);
    auto& match=f.spawn(138);
    auto& other=f.spawn(148,"bomber");
    f.input.set_selected({other.entity_id()});
    f.click(anchor,1,true); // GLFW_MOD_SHIFT
    CHECK(f.input.selected().size()==3);
    f.click(anchor,1,true);
    CHECK(f.input.selected()==std::set<osc::u32>{match.entity_id(),other.entity_id()});
}

TEST_CASE("Ctrl selects map-wide and Ctrl Shift removes existing type", "[worldview]") {
    SelectionFixture f;
    auto& anchor=f.spawn(128);
    auto& outside=f.spawn(1000);
    auto& other=f.spawn(148,"bomber");
    f.click(anchor,2); // GLFW_MOD_CONTROL
    CHECK(f.input.selected()==std::set<osc::u32>{anchor.entity_id(),outside.entity_id()});
    outside.set_is_being_built(true); // no longer eligible to ADD, still removed
    auto selection=f.input.selected();
    selection.insert(other.entity_id());
    f.input.set_selected(selection);
    f.click(anchor,3);
    CHECK(f.input.selected()==std::set<osc::u32>{other.entity_id()});
}

TEST_CASE("double click and Ctrl use distinct retail eligibility", "[worldview]") {
    SelectionFixture f;
    auto& anchor=f.spawn(128);
    auto& built=f.spawn(138);
    built.set_is_being_built(true);
    auto& finished=f.spawn(158);
    auto& upgrading=f.spawn(148);
    upgrading.set_unit_state("BeingUpgraded",true);
    auto& killed=f.spawn(118);
    killed.mark_killed();
    REQUIRE(f.sim.entity_registry().ordered_ids().size()==5);
    // Every unit in view is asked whether it can be selected (exe 0x0086bb4d).
    CHECK(osc::ui::same_type_selection(f.view,f.sim,1,anchor.entity_id(),true)==
          std::vector<osc::u32>{finished.entity_id()});
    CHECK(osc::ui::same_type_selection(f.view,f.sim,1,anchor.entity_id(),false)==
          std::vector<osc::u32>{anchor.entity_id(),finished.entity_id(),upgrading.entity_id()});
    anchor.add_category("WALL"); // a double click's own rule: test_mouse_pick.cpp
    CHECK_FALSE(osc::ui::same_type_selection(f.view,f.sim,1,anchor.entity_id(),false).empty());
    CHECK(osc::ui::same_type_selection(f.view,f.sim,2,anchor.entity_id(),true).empty());
}

TEST_CASE("in view tests the mesh box not its origin", "[worldview]") {
    SelectionFixture f;
    auto& anchor=f.spawn(128);
    auto& edge=f.spawn(1000);
    const osc::renderer::Frustum frustum(f.view.view_proj_matrix());
    float x=128;
    while (x<1000 && frustum.is_box_visible(x,0,128,x,0,128)) x+=1;
    REQUIRE(x<1000);
    edge.set_position({x,0,128});
    REQUIRE_FALSE(frustum.is_box_visible(x,0,128,x,0,128));
    CHECK(osc::ui::same_type_selection(f.view,f.sim,1,anchor.entity_id(),true).empty());
    osc::sim::BoneData mesh;
    mesh.has_mesh_bounds=true;
    mesh.model_scale=0.1f;
    mesh.mesh_min={-30,-10,-10}; mesh.mesh_max={30,10,10};
    edge.set_bone_data(&mesh);
    CHECK(osc::ui::same_type_selection(f.view,f.sim,1,anchor.entity_id(),true)==
          std::vector<osc::u32>{edge.entity_id()});
}

TEST_CASE("a rectangle tests the turned mesh, by its selection scale", "[worldview]") {
    SelectionFixture f;
    auto& unit=f.spawn(128,"ship");
    osc::sim::BoneData mesh;
    mesh.has_mesh_bounds=true; mesh.model_scale=0.1f;
    mesh.mesh_min={-5,-5,-100}; mesh.mesh_max={5,5,100}; // 20 long, 1 wide
    unit.set_bone_data(&mesh);
    const auto at=[&](float x,float z) {
        float sx=0,sy=0; REQUIRE(f.view.project(x,0,z,sx,sy));
        return osc::ui::WorldView::SelectionBox{sx-3,sy-3,sx+3,sy+3};
    };
    const std::array<float,3> whole{1,1,1}, third{1,1,0.3f};
    const auto ahead=at(128,135), beside=at(135,128);
    CHECK(f.view.mesh_in_box(unit,ahead,whole));
    CHECK_FALSE(f.view.mesh_in_box(unit,beside,whole));
    CHECK_FALSE(f.view.mesh_in_box(unit,ahead,third)); // 3 of 10 ahead
    CHECK(f.view.units_in_box(f.sim,1,ahead)==std::vector<osc::u32>{unit.entity_id()});
    unit.set_orientation(osc::sim::euler_to_quat(1.5707963f,0,0));
    CHECK(f.view.mesh_in_box(unit,beside,whole));
    CHECK_FALSE(f.view.mesh_in_box(unit,ahead,whole));
    // The blueprint's word for it decides a release, not the marking before.
    unit.set_orientation(osc::sim::Quaternion{});
    REQUIRE(f.lua.do_string("__blueprints={ship={SelectionMeshScaleZ=0.3}}").ok());
    const auto drag=[&](const osc::ui::WorldView::SelectionBox& b) {
        osc::ui::UIEvent e; e.key_code=0; e.mouse_x=b.x0; e.mouse_y=b.y0;
        e.type=osc::ui::UIEventType::BUTTON_PRESS;
        REQUIRE(f.dispatch.handle_world_view_click(f.L,&f.view,e));
        e.mouse_x=b.x1; e.mouse_y=b.y1;
        e.type=osc::ui::UIEventType::BUTTON_RELEASE;
        REQUIRE(f.dispatch.handle_world_view_click(f.L,&f.view,e));
        return f.input.selected().size();
    };
    CHECK(drag(ahead)==0);
    REQUIRE(f.lua.do_string("__blueprints.ship.SelectionMeshScaleZ=nil").ok());
    CHECK(drag(ahead)==1);
}

TEST_CASE("frustum planes reject an exterior tangent box", "[renderer]") {
    const std::array<float, 16> identity{
        1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const osc::renderer::Frustum frustum(identity);
    CHECK(frustum.is_box_visible(-.5f,-.5f,.2f,.5f,.5f,.8f));
    CHECK_FALSE(frustum.is_box_visible(1,-.5f,.2f,2,.5f,.8f));
    CHECK(frustum.is_box_visible(.9f,-.5f,.2f,2,.5f,.8f));
    CHECK_FALSE(frustum.is_box_visible(-.5f,-.5f,-1,.5f,.5f,0));
    CHECK(frustum.is_box_visible(-2,-2,-1,2,2,2));
}

TEST_CASE("spatial bounds union both tick endpoints without sim writes", "[renderer]") {
    SelectionFixture f;
    auto& unit=f.spawn(128);
    osc::test::DrawnMatch history;
    history.begin_frame(f.sim,0);
    f.sim.tick();
    unit.set_position({138,0,128});
    history.begin_frame(f.sim,0.5f);
    const auto digest=f.sim.compute_sync_digest().aggregate();
    const auto box=history.spatial_bounds(unit,{-10,-20,-30},{10,20,30},0.1f);
    CHECK(box[0].x==Catch::Approx(127)); CHECK(box[1].x==Catch::Approx(139));
    CHECK(box[0].y==Catch::Approx(-2)); CHECK(box[1].y==Catch::Approx(2));
    CHECK(box[0].z==Catch::Approx(125)); CHECK(box[1].z==Catch::Approx(131));
    CHECK(f.sim.compute_sync_digest().aggregate()==digest);
}
