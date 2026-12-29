/// What turns, moves and animates the bones of a unit.
#include "lua/bindings/moho_internal.hpp"

#include "sim/manipulator.hpp"
#include "sim/unit.hpp"
#include "sim/sim_state.hpp"
#include "sim/entity_registry.hpp"

namespace osc::lua {

sim::Manipulator* check_manip_base_at(lua_State* L, int index) {
    return check_manipulator(L, index);
}

sim::Manipulator* check_manip_base(lua_State* L) {
    return check_manip_base_at(L, 1);
}

/// For manipulator:Destroy() and Unit:KillManipulator(). Wakes whoever waits for it.
void destroy_manipulator(lua_State* L, sim::Manipulator* m) {
    if (!m || m->is_destroyed()) return;

    const int waiter = m->waiting_thread_ref();
    m->set_waiting_thread_ref(-2);
    m->mark_destroyed();

    if (waiter < 0) return;
    lua_pushstring(L, "osc_thread_mgr");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* mgr = lua_isuserdata(L, -1)
        ? static_cast<sim::ThreadManager*>(lua_touserdata(L, -1))
        : nullptr;
    lua_pop(L, 1);
    if (mgr) mgr->wake_thread(waiter);
}

static int manip_Destroy(lua_State* L) {
    destroy_manipulator(L, check_manip_base(L));
    return 0;
}

static int manip_Enable(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) m->set_enabled(true);
    // The setters return self, so that calls can be chained.
    lua_pushvalue(L, 1);
    return 1;
}

static int manip_Disable(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) m->set_enabled(false);
    lua_pushvalue(L, 1);
    return 1;
}

static int manip_SetEnabled(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) m->set_enabled(lua_toboolean(L, 2) != 0);
    lua_pushvalue(L, 1);
    return 1;
}

static int manip_SetPrecedence(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m && m->owner())
        m->owner()->set_manipulator_precedence(
            m, static_cast<i32>(lua_tonumber(L, 2)));
    lua_pushvalue(L, 1);
    return 1;
}

static int rotate_SetGoal(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::RotateManipulator*>(m)->set_goal(
            static_cast<f32>(lua_tonumber(L, 2)));
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int rotate_SetSpeed(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::RotateManipulator*>(m)->set_speed(
            static_cast<f32>(lua_tonumber(L, 2)));
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int rotate_SetAccel(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::RotateManipulator*>(m)->set_accel(
            static_cast<f32>(lua_tonumber(L, 2)));
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int rotate_SetCurrentAngle(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::RotateManipulator*>(m)->set_current_angle(
            static_cast<f32>(lua_tonumber(L, 2)));
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int rotate_GetCurrentAngle(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        lua_pushnumber(L, static_cast<sim::RotateManipulator*>(m)->current_angle());
    } else {
        lua_pushnumber(L, 0);
    }
    return 1;
}

static int rotate_SetSpinDown(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::RotateManipulator*>(m)->set_spin_down(
            lua_toboolean(L, 2) != 0);
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int rotate_SetTargetSpeed(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::RotateManipulator*>(m)->set_target_speed(
            static_cast<f32>(lua_tonumber(L, 2)));
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int rotate_ClearGoal(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::RotateManipulator*>(m)->clear_goal();
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int anim_PlayAnim(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        const char* path = lua_type(L, 2) == LUA_TSTRING
                               ? lua_tostring(L, 2) : "";
        bool loop = lua_toboolean(L, 3) != 0;
        auto* sim = get_sim(L);
        auto* cache = sim ? sim->anim_cache() : nullptr;
        static_cast<sim::AnimManipulator*>(m)->play_anim(path, loop, cache);
    }
    lua_pushvalue(L, 1); // return self for chaining
    return 1;
}

static int anim_SetRate(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::AnimManipulator*>(m)->set_rate(
            static_cast<f32>(lua_tonumber(L, 2)));
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int anim_GetRate(lua_State* L) {
    // The field that SetRate writes (exe 0x006474b8, 0x00647635).
    auto* m = check_manip_base(L);
    lua_pushnumber(L, m ? static_cast<sim::AnimManipulator*>(m)->rate() : 0);
    return 1;
}

static int anim_SetDirectionalAnim(lua_State* L) {
    // Exe 0x00648580. Returns nothing.
    auto* m = check_manip_base(L);
    if (m) static_cast<sim::AnimManipulator*>(m)->set_directional_anim(
        lua_toboolean(L, 2) != 0);
    return 0;
}

static int anim_SetAnimationFraction(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::AnimManipulator*>(m)->set_animation_fraction(
            static_cast<f32>(lua_tonumber(L, 2)));
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int anim_GetAnimationFraction(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        lua_pushnumber(L, static_cast<sim::AnimManipulator*>(m)->animation_fraction());
    } else {
        lua_pushnumber(L, 0);
    }
    return 1;
}

static int anim_GetAnimationDuration(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        lua_pushnumber(L, static_cast<sim::AnimManipulator*>(m)->animation_duration());
    } else {
        lua_pushnumber(L, 1);
    }
    return 1;
}

static int anim_GetAnimationTime(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        lua_pushnumber(L, static_cast<sim::AnimManipulator*>(m)->animation_time());
    } else {
        lua_pushnumber(L, 0);
    }
    return 1;
}

static int anim_SetAnimationTime(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::AnimManipulator*>(m)->set_animation_time(
            static_cast<f32>(lua_tonumber(L, 2)));
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int slide_SetGoal(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::SlideManipulator*>(m)->set_goal(
            static_cast<f32>(lua_tonumber(L, 2)),
            static_cast<f32>(lua_tonumber(L, 3)),
            static_cast<f32>(lua_tonumber(L, 4)));
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int slide_SetSpeed(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::SlideManipulator*>(m)->set_speed(
            static_cast<f32>(lua_tonumber(L, 2)));
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int slide_SetAcceleration(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::SlideManipulator*>(m)->set_accel(
            static_cast<f32>(lua_tonumber(L, 2)));
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int slide_SetWorldUnits(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::SlideManipulator*>(m)->set_world_units(
            lua_toboolean(L, 2) != 0);
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int aim_SetFiringArc(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::AimManipulator*>(m)->set_firing_arc(
            static_cast<f32>(lua_tonumber(L, 2)),
            static_cast<f32>(lua_tonumber(L, 3)),
            static_cast<f32>(lua_tonumber(L, 4)),
            static_cast<f32>(lua_tonumber(L, 5)),
            static_cast<f32>(lua_tonumber(L, 6)),
            static_cast<f32>(lua_tonumber(L, 7)));
    }
    lua_pushvalue(L, 1);
    return 1;
}

// Both speak radians, as the servo does (exe 0x006394e6).
constexpr f32 kDegreesPerRadian = 180.0f / 3.14159265f;

static int aim_SetHeadingPitch(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::AimManipulator*>(m)->set_heading_pitch(
            static_cast<f32>(lua_tonumber(L, 2)) * kDegreesPerRadian,
            static_cast<f32>(lua_tonumber(L, 3)) * kDegreesPerRadian);
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int aim_GetHeadingPitch(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        auto* aim = static_cast<sim::AimManipulator*>(m);
        lua_pushnumber(L, aim->heading() / kDegreesPerRadian);
        lua_pushnumber(L, aim->pitch() / kDegreesPerRadian);
    } else {
        lua_pushnumber(L, 0);
        lua_pushnumber(L, 0);
    }
    return 2;
}

static int aim_OnTarget(lua_State* L) {
    auto* m = check_manip_base(L);
    lua_pushboolean(L, m && static_cast<sim::AimManipulator*>(m)->on_target() ? 1 : 0);
    return 1;
}

static int aim_SetResetPoseTime(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::AimManipulator*>(m)->set_reset_pose_time(
            static_cast<f32>(lua_tonumber(L, 2)));
    }
    lua_pushvalue(L, 1);
    return 1;
}

static int aim_SetAimHeadingOffset(lua_State* L) {
    auto* m = check_manip_base(L);
    if (m) {
        static_cast<sim::AimManipulator*>(m)->set_aim_heading_offset(
            static_cast<f32>(lua_tonumber(L, 2)));
    }
    lua_pushvalue(L, 1);
    return 1;
}

// The scripts' build threads ask this before each use.
static int slide_BeenDestroyed(lua_State* L) {
    lua_pushboolean(L, check_manip_base(L) == nullptr);
    return 1;
}

const MethodEntry manipulator_methods[] = {
    {"Destroy",                 manip_Destroy},
    {"Enable",                  manip_Enable},
    {"Disable",                 manip_Disable},
    {"SetPrecedence",           manip_SetPrecedence},
    {nullptr, nullptr},
};

const MethodEntry aim_manipulator_methods[] = {
    {"SetFiringArc",            aim_SetFiringArc},
    {"SetHeadingPitch",         aim_SetHeadingPitch},
    {"GetHeadingPitch",         aim_GetHeadingPitch},
    {"OnTarget",                aim_OnTarget},
    {"SetEnabled",              manip_SetEnabled},
    {"SetResetPoseTime",        aim_SetResetPoseTime},
    {"SetAimHeadingOffset",     aim_SetAimHeadingOffset},
    {nullptr, nullptr},
};

// animator:SetBoneEnabled(boneName, enabled)
static int anim_SetBoneEnabled(lua_State* L) {
    auto* m = check_manip_base(L);
    if (!m || !m->owner()) return 0;
    auto* anim = static_cast<sim::AnimManipulator*>(m);
    i32 bone_idx = resolve_bone_index(m->owner(), L, 2);
    bool enabled = lua_toboolean(L, 3) != 0;
    anim->set_bone_enabled(bone_idx, enabled);
    return 0;
}

const MethodEntry animation_manipulator_methods[] = {
    {"PlayAnim",                anim_PlayAnim},
    {"SetRate",                 anim_SetRate},
    {"GetRate",                 anim_GetRate},
    {"SetDirectionalAnim",      anim_SetDirectionalAnim},
    {"SetAnimationFraction",    anim_SetAnimationFraction},
    {"GetAnimationFraction",    anim_GetAnimationFraction},
    {"GetAnimationDuration",    anim_GetAnimationDuration},
    {"GetAnimationTime",        anim_GetAnimationTime},
    {"SetAnimationTime",        anim_SetAnimationTime},
    {"SetBoneEnabled",          anim_SetBoneEnabled},
    {nullptr, nullptr},
};

const MethodEntry rotate_manipulator_methods[] = {
    {"SetGoal",                 rotate_SetGoal},
    {"SetSpeed",                rotate_SetSpeed},
    {"SetAccel",                rotate_SetAccel},
    {"SetCurrentAngle",         rotate_SetCurrentAngle},
    {"GetCurrentAngle",         rotate_GetCurrentAngle},
    {"SetSpinDown",             rotate_SetSpinDown},
    {"SetTargetSpeed",          rotate_SetTargetSpeed},
    {"ClearGoal",               rotate_ClearGoal},
    {nullptr, nullptr},
};

const MethodEntry slide_manipulator_methods[] = {
    {"SetGoal",                 slide_SetGoal},
    {"SetSpeed",                slide_SetSpeed},
    {"SetAcceleration",         slide_SetAcceleration},
    {"SetWorldUnits",           slide_SetWorldUnits},
    {"BeenDestroyed",           slide_BeenDestroyed},
    {nullptr, nullptr},
};

// ThrustManipulator:SetThrustingParam(xCapMin, xCapMax, yCapMin, yCapMax, zCapMin, zCapMax,
// turnForceMult, turnSpeed). Does nothing, since the jets are not animated here, but returns
// self for the chain of calls.
static int thrust_SetThrustingParam(lua_State* L) {
    lua_pushvalue(L, 1); // return self
    return 1;
}

const MethodEntry thrust_manipulator_methods[] = {
    {"SetThrustingParam",       thrust_SetThrustingParam},
    {nullptr, nullptr},
};

// A builder's arm is an aim manipulator here, so the two share their functions. The scripts
// pass the angles from the arm to the gun and back.
const MethodEntry builder_arm_methods[] = {
    {"SetAimingArc",            aim_SetFiringArc},
    {"SetHeadingPitch",         aim_SetHeadingPitch},
    {"GetHeadingPitch",         aim_GetHeadingPitch},
    {nullptr, nullptr},
};

} // namespace osc::lua
