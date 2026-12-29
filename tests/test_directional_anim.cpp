#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "sim/manipulator.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
extern "C" {
#include <lua.h>
}

TEST_CASE("directional animator reverses relative to owner forward", "[anim]") {
    using namespace osc::sim;
    Unit owner;
    AnimManipulator anim;
    anim.set_owner(&owner);
    anim.play_anim("/synthetic.sca", true);
    anim.set_rate(2);
    REQUIRE_FALSE(anim.directional_anim());
    anim.set_directional_anim(true);
    REQUIRE(anim.directional_anim());
    // Also for one that is tilted, because the angle is in space.
    for (const Quaternion q : {Quaternion{}, euler_to_quat(1.1f, 0.6f, 0.2f)}) {
        owner.set_orientation(q);
        const auto forward = quat_rotate(q, {0,0,1});
        for (float direction : {1.f,-1.f,0.f}) {
            owner.set_position({0,0,0});
            owner.sample_tick_velocity();
            owner.set_position({forward.x*direction,forward.y*direction,forward.z*direction});
            owner.sample_tick_velocity();
            anim.set_animation_fraction(.5f);
            anim.tick(.1f);
            CHECK(anim.animation_fraction() == Catch::Approx(direction < 0 ? .3f : .7f));
            CHECK(anim.rate() == 2);
        }
    }
    anim.set_directional_anim(false);
    owner.set_orientation({});
    owner.set_position({0,0,0}); owner.sample_tick_velocity();
    owner.set_position({0,0,-1}); owner.sample_tick_velocity();
    anim.set_animation_fraction(.5f); anim.tick(.1f);
    CHECK(anim.animation_fraction() == Catch::Approx(.7f));
}

TEST_CASE("SetDirectionalAnim is a void animator binding", "[anim][lua]") {
    osc::lua::LuaState vm;
    osc::sim::SimState sim(vm.raw(), nullptr);
    osc::lua::register_moho_bindings(vm, sim);
    osc::sim::AnimManipulator anim;
    auto* L=vm.raw();
    lua_newtable(L);
    lua_pushstring(L,"_c_object"); lua_pushlightuserdata(L,&anim); lua_rawset(L,-3);
    lua_setglobal(L,"anim");
    REQUIRE(vm.do_string("assert(type(moho.AnimationManipulator.SetDirectionalAnim)=='cfunction' or type(moho.AnimationManipulator.SetDirectionalAnim)=='function')").ok());
    REQUIRE(vm.do_string("assert(moho.AnimationManipulator.SetDirectionalAnim(anim,true)==nil)").ok());
    CHECK(anim.directional_anim());
    REQUIRE(vm.do_string("moho.AnimationManipulator.SetDirectionalAnim(anim,false)").ok());
    CHECK_FALSE(anim.directional_anim());
    anim.mark_destroyed();
    REQUIRE(vm.do_string("moho.AnimationManipulator.SetDirectionalAnim(anim,true)").ok());
    CHECK_FALSE(anim.directional_anim());
}
