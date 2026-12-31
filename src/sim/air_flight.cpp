#include "sim/air_flight.hpp"
#include "core/maths.h"

#include <numbers>

namespace osc::sim {
namespace {
Vector3 add(Vector3 a, Vector3 b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
Vector3 sub(Vector3 a, Vector3 b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
Vector3 scale(Vector3 a, f32 k) { return {a.x*k,a.y*k,a.z*k}; }
f32 dot(Vector3 a, Vector3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
f32 length(Vector3 a) { return std::sqrt(dot(a,a)); }
Vector3 normal(Vector3 a) { const auto n=length(a); return n>0 ? scale(a,1/n) : Vector3{}; }
Vector3 cross(Vector3 a, Vector3 b) {
    return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
}
Quaternion conjugate(Quaternion q) { return {-q.x,-q.y,-q.z,q.w}; }
Quaternion normalize(Quaternion q) {
    const auto n=std::sqrt(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w);
    return n>0 ? Quaternion{q.x/n,q.y/n,q.z/n,q.w/n} : Quaternion{};
}
Quaternion frame(Vector3 forward, Vector3 up) {
    // Up is kept, not forward (0x100dc060).
    const auto right=normal(cross(up,forward));
    forward=normal(cross(right,up));
    up=cross(forward,right);
    const f32 m[]={right.x,up.x,forward.x,right.y,up.y,forward.y,
                   right.z,up.z,forward.z};
    return rot_matrix_to_quat(m);
}
}

AirDestinationResult step_air_control(const AirDestinationParameters& p,
    AirDestinationState& s, const AirDestinationInput& i, Vector3 delta,
    Vector3 desired, Vector3 forward, f32 dt, bool target_chaser_damping) {
    AirDestinationResult r{i.position,i.velocity,i.orientation,false};
    if (dt<=0) return r;
    const auto distance=length(delta); // before the winged helper changes it
    const auto horizontal=maths::length(delta.x,delta.z);
    if (!s.initialized) { s.previous_velocity=i.velocity; s.initialized=true; }
    Quaternion target_q;
    f32 turn_gain=p.turn;
    if (i.winged) {
        const auto up=quat_rotate(i.orientation,{0,1,0});
        const f32 speed=std::min(horizontal,i.max_speed);
        const bool near=speed<p.start_turn_distance;
        // Near the end of a flight it lines up; in combat it never does
        // (1029c1ca), and coming round it does not slow down (1029c261).
        if (near && i.combat==0) {
            desired=i.target_forward;
        } else {
            auto steered=scale(forward,speed*(i.combat>2 ? 1.f : std::max(.5f,dot(desired,forward))));
            const f32 lift_limit=(up.y-.5f)*p.lift_factor;
            steered.y=lift_limit>0 ? std::min(delta.y,lift_limit)
                : (i.altitude<i.elevation*.5f ? i.elevation*.5f-i.altitude : lift_limit);
            delta=steered;
        }
        // The heading ignores height, but the target frame keeps it, or the climb would be lost
        // (0x1029c2f6).
        const auto desired_xz=normal(Vector3{desired.x,0,desired.z});
        const f32 angle=std::remainder(maths::atan2(desired_xz.x,desired_xz.z)-
            maths::atan2(forward.x,forward.z),2*std::numbers::pi_v<f32>);
        const f32 rate=i.combat==3 ? i.combat_turn_speed : i.turn_speed; // 1029c435
        const f32 turn=std::clamp(angle,-rate*.1f,rate*.1f);
        const auto rotated=quat_rotate(euler_to_quat(turn*10,0,0),forward);
        const auto next_forward=normal(Vector3{rotated.x,desired.y,rotated.z});
        const f32 ratio=std::min(speed/p.start_turn_distance,near?.5f:1.0f);
        const auto side=Vector3{forward.z,0,-forward.x};
        const f32 sign=dot(side,desired)<0 ? -1.0f : 1.0f;
        f32 straight=dot(desired_xz,forward), bank_factor=i.bank_factor;
        if (i.combat==2) { // behind another aircraft it leans into every turn (1029c578)
            straight*=straight; straight*=straight; straight*=straight;
            bank_factor*=10;
        }
        const f32 bank=(i.landing ? i.altitude/i.elevation : 1.0f)
            * sign*bank_factor*ratio*(1-std::max(0.0f,straight));
        if (i.combat==3) turn_gain+=i.tight_turn*ratio*i.load; // 1029c76e; the load is divided out below
        else if (i.combat==1 || i.combat==2) turn_gain+=ratio*i.load;
        // A rotation by a quarter turn: the height of the next forward survives (0x1029c650).
        const auto next_side=Vector3{next_forward.z,next_forward.y,-next_forward.x};
        const auto next_up=sub(add(Vector3{0,1,0},scale(next_side,bank)),
                               scale(desired_xz,next_forward.y*ratio));
        target_q=frame(next_forward,normal(next_up));
    } else {
        auto change=sub(i.velocity,s.previous_velocity);
        const auto body_forward=quat_rotate(i.orientation,{0,0,1});
        if (!p.bank_forward && dot(body_forward,body_forward)>0)
            change=sub(change,scale(body_forward,dot(change,body_forward)/dot(body_forward,body_forward)));
        const auto factor=i.bank_factor*std::min(i.altitude/i.elevation,1.0f);
        target_q=frame(i.target_forward,add(scale(change,factor),{0,.49f,0}));
    }
    s.previous_velocity=i.velocity;

    const auto inverse=conjugate(i.orientation);
    auto error=quat_multiply(inverse,target_q);
    if (error.w<0) error={-error.x,-error.y,-error.z,-error.w};
    const f32 sine2=error.x*error.x+error.y*error.y+error.z*error.z;
    // 0x1029f550.
    const f32 angle_scale=sine2>1e-6f
        ? 2*maths::acos(std::clamp(error.w,-1.0f,1.0f))/std::sqrt(sine2) : 0;
    const Vector3 rotation{error.x*angle_scale,error.y*angle_scale,error.z*angle_scale};
    const Vector3 inv_i{1/(i.mass*p.inertia.x),1/(i.mass*p.inertia.y),1/(i.mass*p.inertia.z)};
    auto omega=quat_rotate(inverse,s.angular_momentum);
    omega={omega.x*inv_i.x,omega.y*inv_i.y,omega.z*inv_i.z};
    Vector3 torque{(turn_gain/i.load*rotation.x-p.turn_damping*omega.x)/inv_i.x,
                   (turn_gain/i.load*rotation.y-p.turn_damping*omega.y)/inv_i.y,
                   (p.roll/i.load*rotation.z-p.roll_damping*omega.z)/inv_i.z};
    torque=quat_rotate(i.orientation,torque);
    const auto next_momentum=add(s.angular_momentum,scale(torque,dt));
    auto rotation_step=quat_rotate(inverse,scale(add(s.angular_momentum,next_momentum),dt*.5f));
    rotation_step={rotation_step.x*inv_i.x,rotation_step.y*inv_i.y,rotation_step.z*inv_i.z};
    const f32 arc=length(rotation_step);
    const auto half=maths::sincos(arc*.5f);
    const f32 qscale=arc>0 ? half.sin/arc : 0;
    r.orientation=normalize(quat_multiply(i.orientation,
        {rotation_step.x*qscale,rotation_step.y*qscale,rotation_step.z*qscale,half.cos}));
    s.angular_momentum=next_momentum;

    const f32 damping=target_chaser_damping ? 1.f
        : air_destination_damping(p,distance,i.max_speed);
    // Retail cancels gravity in the force and adds it again in the step; both are kept for the
    // rounding.
    const Vector3 force{(p.move*delta.x-damping*i.velocity.x)*i.mass,
        (p.lift/i.load*delta.y-p.lift_damping*i.velocity.y+4.9f)*i.mass,
        (p.move*delta.z-damping*i.velocity.z)*i.mass};
    r.velocity=add(add(i.velocity,{0,-4.9f*dt,0}),scale(force,dt/i.mass));
    auto centre=add(i.position,quat_rotate(i.orientation,p.centre_of_mass));
    centre=add(centre,scale(add(i.velocity,r.velocity),dt*.5f));
    r.position=sub(centre,quat_rotate(r.orientation,p.centre_of_mass));
    return r;
}

AirDestinationResult step_air_flight(const AirDestinationParameters& p,
    AirFlightState& s, const AirFlightInput& i, f32 dt) {
    auto delta=sub(i.target,i.position); delta.y=0;
    const auto horizontal=length(delta);
    delta=scale(normal(delta),i.speed_through ? i.max_speed : std::min(horizontal,i.max_speed));
    auto input=static_cast<AirDestinationInput>(i);
    const bool approaching=horizontal>p.start_turn_distance && !i.landing_mode;
    const bool landing=i.landing && !approaching;
    if (approaching) input.target_forward=delta;
    // Slows down for ground that rises ahead (0x1029e052).
    if (std::max(0.f,i.lookahead_ground-i.position.y)>p.lift_factor && i.lookahead_distance>1) {
        const auto half=i.lookahead_distance*.5f;
        const auto rise=std::max(0.f,i.half_lookahead_ground*1.5f-i.position.y);
        const auto scale_factor=std::max(.2f,(half-rise)/half);
        delta=scale(delta,scale_factor*scale_factor);
    }
    const auto lift_step=p.lift_factor*dt*(s.filtered_ground>i.lookahead_ground && !landing ? .5f : 1.f);
    s.filtered_ground=std::clamp(i.lookahead_ground,s.filtered_ground-lift_step,s.filtered_ground+lift_step);
    input.altitude=i.position.y-i.ground;
    const bool hovers=landing && !i.place_height && i.hover_height>0;
    const f32 desired_elevation=landing && i.place_height ? *i.place_height-i.ground
        : hovers ? i.hover_height
        : landing ? (horizontal<.5f ? 0.f : i.elevation*.5f) : i.elevation;
    delta.y=s.filtered_ground+desired_elevation-i.position.y;
    bool settled=false;
    if (landing) {
        // Over the place, and low enough or on that layer already (1029e2df, exe
        // 0x006c656e). On uneven ground the hull touches first: that is down too.
        settled=horizontal<.5f && (input.altitude-desired_elevation<.1f || i.is_down);
        if (settled && !hovers) {
            s.body.previous_velocity=i.velocity;
            s.body.angular_momentum={};
            s.body.initialized=true;
            return {i.position,{},i.orientation,true};
        }
        if (delta.y<0)
            delta.y=i.transportation ? std::min(delta.y,-3.f)
                                     : std::min(delta.y*.5f,-.25f);
    }
    if (!hovers && desired_elevation>0 && input.altitude<desired_elevation*.5f && length(i.velocity)<i.max_speed*.08f) {
        const auto factor=std::min(input.altitude/desired_elevation,1.f);
        delta.x*=factor;delta.z*=factor;
    }
    if (i.pattern) {
        delta=i.pattern_way;
        input.target_forward=dot(i.pattern_facing,i.pattern_facing)>0 ? i.pattern_facing : delta;
    }
    const auto forward=quat_rotate(i.orientation,{0,0,1});
    input.landing=i.moving_down;
    // In mode 2 retail turns a winged aircraft like one without wings (Moho 0x1029d049, FAF
    // 0x006be79d). Being sent to the ground layer does not do it.
    if (i.landing_mode) input.winged=false;
    // A body that hovers has arrived and still flies.
    auto result=step_air_control(p,s.body,input,delta,normal(delta),
                           normal(Vector3{forward.x,0,forward.z}),dt,i.target_chaser_damping);
    result.landed=settled;
    return result;
}
void resolve_air_ground_contact(const AirDestinationParameters& p, AirFlightState& s,
    f32 mass, AirDestinationResult& r, std::span<const AirGroundContact> contacts) {
    auto omega=quat_rotate(conjugate(r.orientation),s.body.angular_momentum);
    omega={omega.x/(mass*p.inertia.x),omega.y/(mass*p.inertia.y),omega.z/(mass*p.inertia.z)};
    omega=quat_rotate(r.orientation,omega);
    const auto centre=add(r.position,quat_rotate(r.orientation,p.centre_of_mass));
    Vector3 velocity_change{},momentum_change{};
    f32 penetration=0;
    unsigned count=0;
    for (const auto& c: contacts) {
        if (c.point.y>c.floor) continue;
        penetration=std::max(penetration,c.floor-c.point.y);
        const auto arm=sub(c.point,centre);
        const auto point_velocity=add(r.velocity,cross(omega,arm));
        if (point_velocity.y>=0) continue;
        velocity_change=sub(velocity_change,point_velocity);
        momentum_change=sub(momentum_change,cross(arm,point_velocity));
        ++count;
    }
    if (count==0) return; // penetrating but separating does NOT snap upward
    const f32 gain=.5f/static_cast<f32>(count);
    s.body.angular_momentum=scale(add(s.body.angular_momentum,scale(momentum_change,mass*gain)),.9f);
    r.velocity=scale(add(r.velocity,scale(velocity_change,gain)),.9f);
    r.position.y+=penetration;
}
} // namespace osc::sim
