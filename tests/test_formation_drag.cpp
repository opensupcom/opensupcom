#include "ui/ui_dispatch.hpp"
#include "ui/world_view.hpp"
#include "lua/lua_state.hpp"
#include "lua/category_utils.hpp"
#include "renderer/camera.hpp"
#include "renderer/input_handler.hpp"
#include "sim/sim_state.hpp"
#include "sim/formation_instance.hpp"
#include "sim/command_names.hpp"
#include "core/game_profile.hpp"
#include "sim/unit.hpp"
#include "sim/manipulator.hpp"
#include "map/terrain.hpp"
#include <cmath>
#include <GLFW/glfw3.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <iostream>
extern "C" {
#include <lua.h>
#include <lauxlib.h>
}
namespace {
using namespace osc;
struct DragFixture {
    lua::LuaState sim_lua, ui_lua; // different states: UI tables cannot be sim refs
    sim::SimState sim{sim_lua.raw(), nullptr};
    renderer::InputHandler input;
    renderer::Camera camera;
    ui::WorldView view;
    ui::UIDispatch dispatch;
    std::vector<u32> ids;
    DragFixture() {
        auto* L = ui_lua.raw();
        lua_pushstring(L, "__osc_input_handler"); lua_pushlightuserdata(L, &input);
        lua_rawset(L, LUA_REGISTRYINDEX);
        lua_pushstring(L, "osc_sim_state"); lua_pushlightuserdata(L, &sim);
        lua_rawset(L, LUA_REGISTRYINDEX);
        input.set_player_army(0);
        sim.add_army("ARMY_1", "ARMY_1");
        camera.set_target(128,128); camera.set_distance(150);
        camera.set_yaw(0); camera.set_pitch(.9f);
        view.register_camera("test", &camera); view.set_viewport(1600,900);
        for (auto* state : {&sim_lua, &ui_lua}) {
            lua::push_category_name(state->raw(), "MOBILE");
            lua_setglobal(state->raw(), "filter");
            REQUIRE(state->do_string(R"(
                local module = {
                  SurfaceFormations={'TestFormation'},
                  PickBestFinalFormationIndex=function(t,d) return 0 end,
                  TestFormation=function(units)
                    layoutCalls=(layoutCalls or 0)+1
                    assert(units[0] and units[1] and not units[2])
                    return {{-1,0,filter,0,true},{1,0,filter,0,true}}
                  end,
                }
                function import(path)
                  if path=='/lua/ui/game/commandmode.lua' then
                    return {GetCommandMode=function() return {mode,{name='RULEUCC_Move'}} end}
                  end
                  return module
                end
                __modules={['/lua/ui/game/commandmode.lua']=import('/lua/ui/game/commandmode.lua')}
            )").ok());
        }
        for (int i=0; i<2; ++i) {
            auto u = std::make_unique<sim::Unit>();
            u->set_army(0); u->set_position({100.f+10*i,0,80});
            u->set_max_speed(4); u->set_footprint_size(2,2); u->add_category("MOBILE");
            u->set_motion_type("RULEUMT_Land"); u->add_command_cap("RULEUCC_Move");
            lua_newtable(sim_lua.raw());
            u->set_lua_table_ref(luaL_ref(sim_lua.raw(),LUA_REGISTRYINDEX));
            ids.push_back(sim.entity_registry().register_entity(std::move(u)));
        }
        input.set_selected({ids[0],ids[1]});
    }
    ui::UIEvent event(ui::UIEventType type, float x, float z, int button=1, int mods=0) {
        float sx,sy; REQUIRE(view.project(x,0,z,sx,sy));
        ui::UIEvent e{}; e.type=type; e.mouse_x=sx; e.mouse_y=sy;
        e.key_code=button; e.modifiers=mods; return e;
    }
    void send(ui::UIEventType type, float x=128, float z=128, int button=1, int mods=0) {
        dispatch.handle_world_view_click(ui_lua.raw(), &view, event(type,x,z,button,mods));
    }
    u64 digest() { return sim.compute_sync_digest().aggregate(); }
    sim::Unit& first() { return *static_cast<sim::Unit*>(sim.entity_registry().find(ids[0])); }
    void drag() {
        send(ui::UIEventType::BUTTON_PRESS);
        dispatch.advance_input_time(.6);
        send(ui::UIEventType::MOUSE_MOTION,148,128);
        REQUIRE(dispatch.formation_drag().visible());
    }
};
}

TEST_CASE("press drag cancel and focus loss never mutate the sim", "[formation]") {
    for (bool focus_loss : {false,true}) {
        DragFixture f;
        const auto before = f.digest();
        f.drag();
        CHECK(f.digest() == before);
        REQUIRE(f.dispatch.formation_drag().locations().size() == 2);
        CHECK(f.first().command_queue().empty());
        if (focus_loss) f.dispatch.on_focus(false);
        else {
            ui::UIEvent escape{}; escape.type=ui::UIEventType::KEY_DOWN; escape.key_code=GLFW_KEY_ESCAPE;
            f.dispatch.handle_world_view_click(f.ui_lua.raw(), &f.view, escape);
        }
        f.send(ui::UIEventType::BUTTON_RELEASE,148,128);
        CHECK_FALSE(f.dispatch.formation_drag().active());
        CHECK(f.digest() == before);
        std::cout << "formation drag: cancel focus=" << focus_loss << " before=" << std::hex << before
                  << " after=" << f.digest() << std::dec << '\n';
    }
    SECTION("factory rally is deferred and cancellation leaves it alone") {
        DragFixture f;
        auto factory=std::make_unique<sim::Unit>();
        factory->set_army(0); factory->set_position({50,0,50});
        factory->add_category("FACTORY"); factory->add_category("RALLYPOINT");
        factory->add_command_cap("RULEUCC_Move");
        auto* ptr=factory.get();
        const auto id=f.sim.entity_registry().register_entity(std::move(factory));
        f.input.set_selected({id});
        const auto before=f.digest();
        f.send(ui::UIEventType::BUTTON_PRESS);
        CHECK(ptr->factory_orders().empty());
        CHECK(f.digest()==before);
        f.dispatch.on_focus(false);
        f.send(ui::UIEventType::BUTTON_RELEASE);
        CHECK(ptr->factory_orders().empty());
        CHECK(f.digest()==before);
        f.send(ui::UIEventType::BUTTON_PRESS);
        f.send(ui::UIEventType::BUTTON_RELEASE,140,128);
        REQUIRE(ptr->factory_orders().size()==1);
        CHECK(ptr->factory_orders().front().target_pos.x==Catch::Approx(140));
        // Shift adds to the list (exe 0x006f806c clears only without it).
        f.send(ui::UIEventType::BUTTON_PRESS,128,128,1,GLFW_MOD_SHIFT);
        f.send(ui::UIEventType::BUTTON_RELEASE,120,128,1,GLFW_MOD_SHIFT);
        REQUIRE(ptr->factory_orders().size()==2);
        CHECK(ptr->factory_orders().back().target_pos.x==Catch::Approx(120));
        CHECK(ptr->command_queue().empty());
    }
    SECTION("army or order-mode changes invalidate captured input") {
        for (bool army_change : {false,true}) {
            DragFixture f;
            f.drag();
            const auto before=f.digest();
            if (army_change) f.input.set_player_army(1);
            else REQUIRE(f.ui_lua.do_string("mode='order'").ok());
            f.send(ui::UIEventType::BUTTON_RELEASE);
            CHECK_FALSE(f.dispatch.formation_drag().active());
            CHECK(f.digest()==before);
        }
    }
}

TEST_CASE("several units travel in formation when it is dragged out, or with Ctrl",
          "[formation][ui]") {
    using ui::UIEventType;
    struct Guard { GameProfile was = game_profile(); ~Guard() { set_game_profile(was); } } guard;
    const auto given = [](bool one, int mods, bool hold) {
        DragFixture f;
        if (one) f.input.set_selected({f.ids[0]});
        f.send(UIEventType::BUTTON_PRESS, 128, 128, 1, mods);
        if (hold) {
            f.dispatch.advance_input_time(.6);
            f.send(UIEventType::MOUSE_MOTION, 148, 128, 1, mods);
        }
        f.send(UIEventType::BUTTON_RELEASE, 128, 128, 1); // the keys count at the press
        REQUIRE(f.first().command_queue().size() == 1);
        return std::string(sim::describe_command(f.first().command_queue().front()).command);
    };
    for (const auto profile : {GameProfile::VanillaExe, GameProfile::FafExe}) {
        set_game_profile(profile);
        const bool faf = profile == GameProfile::FafExe;
        CHECK(given(false, 0, false) == "Move");
        CHECK(given(false, 0, true) == "FormMove");
        CHECK(given(false, GLFW_MOD_ALT, true) == "FormAggressiveMove");
        CHECK(given(false, GLFW_MOD_CONTROL, false) == (faf ? "Move" : "FormMove"));
        CHECK(given(false, GLFW_MOD_CONTROL | GLFW_MOD_ALT, false) == (faf ? "AggressiveMove" : "FormAggressiveMove"));
        CHECK(given(true, GLFW_MOD_CONTROL, false) == "Move");
    }
}

TEST_CASE("hold threshold anchors and rotates without changing spacing", "[formation]") {
    DragFixture f;
    f.send(ui::UIEventType::BUTTON_PRESS);
    f.dispatch.advance_input_time(.49);
    f.send(ui::UIEventType::MOUSE_MOTION,148,128);
    CHECK_FALSE(f.dispatch.formation_drag().visible());
    f.dispatch.advance_input_time(.02);
    f.send(ui::UIEventType::MOUSE_MOTION,148,128);
    const auto short_drag=f.dispatch.formation_drag().locations();
    REQUIRE(short_drag.size()==2);
    CHECK(f.dispatch.formation_drag().command().formation_heading==Catch::Approx(90));
    CHECK(f.dispatch.formation_drag().command().target_pos.x==Catch::Approx(128));
    REQUIRE(f.ui_lua.do_string("savedCalls=layoutCalls").ok());
    f.send(ui::UIEventType::MOUSE_MOTION,148,128);
    REQUIRE(f.ui_lua.do_string("assert(layoutCalls==savedCalls)").ok());
    f.send(ui::UIEventType::MOUSE_MOTION,188,128);
    REQUIRE(f.dispatch.formation_drag().locations().size()==2);
    for (size_t i=0;i<2;++i) {
        CHECK(f.dispatch.formation_drag().locations()[i].position.x==Catch::Approx(short_drag[i].position.x));
        CHECK(f.dispatch.formation_drag().locations()[i].position.z==Catch::Approx(short_drag[i].position.z));
    }
    f.send(ui::UIEventType::MOUSE_MOTION,128,108);
    CHECK(std::abs(f.dispatch.formation_drag().command().formation_heading)==Catch::Approx(180));

    // This, too, stays with the player: it goes through the shapes in their order and begins
    // the waiting time anew (Moho 0x10400940). The distances stay.
    DragFixture cycle;
    REQUIRE(cycle.ui_lua.do_string(R"(
      local m=import('/lua/formations.lua')
      m.SurfaceFormations[2]='OtherFormation'
      m.OtherFormation=m.TestFormation
    )").ok());
    const auto unchanged=cycle.digest();
    cycle.send(ui::UIEventType::BUTTON_PRESS);
    cycle.send(ui::UIEventType::BUTTON_PRESS,128,128,0);
    CHECK(cycle.dispatch.formation_drag().command().formation_name=="OtherFormation");
    REQUIRE(cycle.dispatch.formation_drag().locations().size()==2);
    cycle.send(ui::UIEventType::BUTTON_RELEASE,128,128,0);
    CHECK(cycle.digest()==unchanged);
    cycle.send(ui::UIEventType::BUTTON_PRESS,128,128,0);
    CHECK(cycle.dispatch.formation_drag().command().formation_name=="TestFormation");
    CHECK(cycle.digest()==unchanged);
}

TEST_CASE("release issues exactly once and equals the same explicit click order", "[formation]") {
    for (int button : {0,1}) for (bool append : {false,true}) {
        DragFixture drag, click;
        if (button==0) REQUIRE(drag.ui_lua.do_string("mode='order'").ok());
        const int mods=append ? GLFW_MOD_SHIFT : 0;
        if (append) for (auto* f : {&drag,&click}) {
            sim::UnitCommand old; old.type=sim::CommandType::Move; old.target_pos={80,0,80};
            old.command_id=f->sim.next_command_id(); f->sim.route_command(f->ids,old,false);
        }
        drag.send(ui::UIEventType::BUTTON_PRESS,128,128,button,mods);
        CHECK(drag.digest()==click.digest());
        drag.dispatch.advance_input_time(.6);
        drag.send(ui::UIEventType::MOUSE_MOTION,148,128,button,mods);
        CHECK(drag.digest()==click.digest());
        auto same_order=drag.dispatch.formation_drag().command();
        const auto preview=drag.dispatch.formation_drag().locations();
        same_order.command_id=click.sim.next_command_id();
        click.sim.route_command(click.ids,same_order,!append);
        drag.send(ui::UIEventType::BUTTON_RELEASE,148,128,button,mods);
        const auto issued=drag.digest();
        CHECK(issued==click.digest());
        drag.send(ui::UIEventType::BUTTON_RELEASE,148,128,button,mods);
        CHECK(drag.digest()==issued);
        CHECK(drag.first().command_queue().size()==(append ? 2 : 1));
        if (!append) {
            // By the places that the shape has, and not by where they end up when some are
            // taken.
            auto formation=drag.first().command_queue().front().formation;
            REQUIRE(formation);
            sim::SimContext ctx{drag.sim.entity_registry(), drag.sim_lua.raw(),
                nullptr, nullptr, nullptr, nullptr, &drag.sim};
            formation->destination(drag.first(),ctx);
            REQUIRE(formation->locations().size()==preview.size());
            for (size_t i=0;i<preview.size();++i) {
                CHECK(formation->locations()[i].entity_id==preview[i].entity_id);
                CHECK(formation->locations()[i].authored_position.x==preview[i].authored_position.x);
                CHECK(formation->locations()[i].authored_position.z==preview[i].authored_position.z);
            }
        }
        std::cout << "formation drag: release button=" << button << " append=" << append
                  << " drag=" << std::hex << issued << " explicit-click=" << click.digest()
                  << std::dec << '\n';
    }
    SECTION("losing group membership during a hold cannot retain stale ghosts") {
        for (bool remove_all : {false,true}) {
            DragFixture f;
            f.drag();
            f.sim.entity_registry().unregister_entity(f.ids[0]);
            if (remove_all) f.sim.entity_registry().unregister_entity(f.ids[1]);
            const auto after_death=f.digest();
            f.send(ui::UIEventType::MOUSE_MOTION,148,128);
            CHECK(f.dispatch.formation_drag().locations().empty());
            CHECK(f.digest()==after_death);
            f.send(ui::UIEventType::BUTTON_RELEASE,148,128);
            CHECK_FALSE(f.dispatch.formation_drag().active());
            if (remove_all) CHECK(f.digest()==after_death);
            else {
                const auto* survivor=static_cast<const sim::Unit*>(f.sim.entity_registry().find(f.ids[1]));
                REQUIRE(survivor);
                REQUIRE(survivor->command_queue().size()==1);
                CHECK(survivor->command_queue().front().target_pos.x==Catch::Approx(148));
                CHECK_FALSE(survivor->command_queue().front().formation);
            }
        }
    }
}

TEST_CASE("preview ignores hidden occupancy and non-owned selected units", "[formation]") {
    DragFixture clean, hidden;
    for (auto* f : {&clean,&hidden}) {
        map::Heightmap hm(256,256,.1f,std::vector<u16>(257*257,0));
        f->sim.set_terrain(std::make_unique<map::Terrain>(std::move(hm),0,false));
        f->sim.build_visibility_grid();
        f->sim.set_fog_presentation_enabled(true);
    }
    auto enemy=std::make_unique<sim::Unit>(); enemy->set_army(1);
    enemy->set_position({128,0,128}); enemy->set_footprint_size(100,100);
    const auto enemy_id=hidden.sim.entity_registry().register_entity(std::move(enemy));
    hidden.input.set_selected({hidden.ids[0],hidden.ids[1],enemy_id});
    const auto before=hidden.digest();
    clean.drag(); hidden.drag();
    REQUIRE(hidden.dispatch.formation_drag().members().size()==2);
    REQUIRE(hidden.dispatch.formation_drag().locations().size()==2);
    for (size_t i=0;i<2;++i) {
        CHECK(hidden.dispatch.formation_drag().locations()[i].entity_id==clean.dispatch.formation_drag().locations()[i].entity_id);
        CHECK(hidden.dispatch.formation_drag().locations()[i].position.x==clean.dispatch.formation_drag().locations()[i].position.x);
        CHECK(hidden.dispatch.formation_drag().locations()[i].position.z==clean.dispatch.formation_drag().locations()[i].position.z);
    }
    CHECK(hidden.digest()==before);
}
