#include "sim/navigator.hpp"
#include "core/game_profile.hpp"
#include "core/profiler.hpp"
#include <array>
#include "sim/surface_contact.hpp"
#include "sim/surface_steering.hpp"
#include "sim/formation_instance.hpp"
#include "sim/route.hpp"
#include <limits>

#include "map/pathfinding_grid.hpp"

#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "map/pathfinder.hpp"
#include "map/terrain.hpp"

#include <algorithm>
#include <cmath>
#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

namespace osc::sim {

constexpr f32 kPi = 3.14159265f;
constexpr f32 kTwoPi = 6.28318530f;

static f32 wrap_heading(f32 heading) {
    while (heading < 0) heading += kTwoPi;
    while (heading >= kTwoPi) heading -= kTwoPi;
    return heading;
}

static f32 shortest_angle(f32 from, f32 to) {
    f32 diff = to - from;
    while (diff > kPi) diff -= kTwoPi;
    while (diff < -kPi) diff += kTwoPi;
    return diff;
}

// The body is turned before it is moved, and what is left to turn slows it down, so a unit goes
// the way it looks.
static f32 turn_toward(Unit& unit, f32 desired, f64 dt, f32 base_turn_rate,
                       f32 extra_turn_mult = 1.0f) {
    f32 heading = unit.heading();
    const f32 diff = shortest_angle(heading, desired);
    const f32 max_turn = base_turn_rate * unit.turn_mult() * extra_turn_mult *
                         static_cast<f32>(dt);
    heading += std::clamp(diff, -max_turn, max_turn);
    heading = wrap_heading(heading);
    unit.set_level_orientation(euler_to_quat(heading, 0, 0));
    return shortest_angle(heading, desired);
}

namespace {
const CategoryName kNaval{"NAVAL"}, kStructure{"STRUCTURE"},
    kTransportation{"TRANSPORTATION"};
}

Navigator::Navigator(const Unit* owner) : owner_(owner) {}
Navigator::~Navigator() = default;

u32 Navigator::now() const {
    return sim_ ? sim_->tick_count() : local_clock_;
}

f32 Navigator::look_ahead(const Unit& unit) {
    // Exe 0x00631460: four times the larger of top speed and footprint.
    return 4.f * std::max({unit.max_speed(), unit.footprint_size_x(),
                           unit.footprint_size_z()});
}

bool Navigator::routed() const {
    return owner_ && !owner_->is_air_unit() && owner_->layer() != "Air" && sim_ &&
           sim_->pathfinder();
}

bool Navigator::takes(const Vector3& pos) const {
    return !routed() || owner_->footprint().origin(pos.x, pos.z) != map::Ogrid{0, 0};
}

void Navigator::set_goal(const Vector3& pos, u32 behind) {
    if (!takes(pos)) return;
    if (routed()) {
        const map::Footprint body = owner_->footprint();
        const map::Ogrid asked = body.origin(pos.x, pos.z);
        const bool under_way = status_ == Status::Moving && route_ && route_->active();
        goal_ = pos;
        if (under_way && asked == asked_for_ && !behind && !route_->behind()) return;
        if (!under_way) begin_travel();
        asked_for_ = asked;
        // A place nobody can stand on is exchanged for the nearest one: a goal
        // of one ogrid is moved before the way there is looked for (DLL
        // 0x10193c26..0x10193d0a).
        const auto stand = standing_place(*owner_, pos,
                                          static_cast<f32>(std::max(body.size_x, body.size_z)));
        const map::Ogrid to = stand ? body.origin(stand->x, stand->z) : asked;
        if (!route_) route_ = std::make_unique<Route>(*owner_);
        if (behind) route_->go_behind(*sim_, to, behind);
        else route_->go(*sim_, to);
        status_ = Status::Moving;
        return;
    }
    // In the air, or without a map: straight there.
    if (route_) route_->stop();
    goal_ = pos;
    air_down_ = false; // a goal without a layer is in the air (DLL 0x101946a0)
    air_place_height_.reset();
    begin_travel();
    status_ = Status::Moving;
}

void Navigator::land_at(const Vector3& place, const Vector3& facing, std::optional<f32> height) {
    set_goal(place);
    if (!owner_ || !owner_->is_air_unit()) return;
    air_down_ = true;
    air_place_height_ = height;
    air_landed_ = false;
    if (facing.x == 0 && facing.z == 0) return;
    air_hold_target_ = place;
    air_hold_initialized_ = true;
    air_final_forward_ = facing;
}

void Navigator::rise() {
    abort_move();
    air_down_ = false;
    air_landed_ = false;
    air_place_height_.reset();
}

Vector3 Navigator::current_target() const {
    if (is_moving() || !owner_ || !owner_->is_air_unit() || !air_hold_initialized_) return goal_;
    return air_hold_target_;
}

void Navigator::begin_travel() {
    clear_surface_spline();
    sidestep_ = false;
    local_stop_type_ = 0;
    stop_requested_ = false;
    prediction_ = {};
}

Vector3 Navigator::path_endpoint() const {
    if (!owner_ || !route_ || !route_->active()) return goal_;
    const map::Footprint body = owner_->footprint();
    return {body.centre_x(route_->goal()), goal_.y, body.centre_z(route_->goal())};
}

void Navigator::wait_first(u32 ticks) {
    if (status_ == Status::Moving && route_) route_->wait_first(ticks);
}

void Navigator::lead_formation() {
    if (status_ == Status::Moving && route_) route_->lead_formation();
}

void Navigator::follow(u32 leader, const std::optional<Vector3>& slot, bool leader_waits) {
    if (follows()) route_->follow(leader, slot, leader_waits);
}

bool Navigator::follows() const { return status_ == Status::Moving && route_ && route_->in_formation(); }
bool Navigator::in_slot() const { return follows() && route_->slot().has_value(); }
bool Navigator::waits_for_path() const {
    return status_ == Status::Moving && route_ && route_->thinking();
}

std::optional<Vector3> Navigator::heading_for() const {
    if (status_ != Status::Moving) return std::nullopt;
    if (!route_ || !route_->active()) return goal_;
    if (route_->slot()) return route_->slot();
    const auto at = route_->target();
    if (!at) return std::nullopt;
    const map::Footprint body = owner_->footprint();
    return Vector3{body.centre_x(*at), goal_.y, body.centre_z(*at)};
}

bool Navigator::begin_idle_sidestep(Vector3 target) {
    if (is_moving()) return false;
    begin_local_sidestep(target);
    return true;
}

void Navigator::begin_local_sidestep(Vector3 target) {
    clear_surface_spline();
    // Changes the target of the motion only; no way is searched, and goal_ stays (Moho
    // 0x101c03f8).
    sidestep_ = true;
    local_target_ = target;
    local_stop_type_ = 0;
    prediction_ = {};
}

void Navigator::begin_local_stop(unsigned type) {
    clear_surface_spline();
    sidestep_ = false;
    local_stop_type_ = type;
    prediction_ = {};
}

void Navigator::abort_move() {
    if (owner_ && owner_->is_air_unit()) {
        air_hold_target_=owner_->position();
        air_final_forward_=quat_rotate(owner_->orientation(),{0,0,1});
        air_hold_initialized_=true;
    }
    const bool braking = local_stop_type_ == 3;
    if (!braking) clear_surface_spline();
    sidestep_ = false;
    prediction_ = {};
    stop_requested_ = false;
    local_stop_type_ = 0;
    contact_interrupted_ = false;
    status_ = Status::Idle;
    if (route_) route_->stop();
    if (!braking) current_speed_ = 0.0f;
    // Asks for a stop once, not on every idle tick.
    if (owner_ && !owner_->is_air_unit() && !owner_->pushed() &&
        (owner_->max_acceleration() > 0 || owner_->max_brake() > 0) &&
        (owner_->speed() > 0 || braking)) {
        local_stop_type_ = 3;
        // It counts as moving until it stands, and an order to go where it was
        // going before must not take that for its own way there.
        goal_ = owner_->position();
    }
}

void Navigator::arrive() {
    clear_surface_spline();
    sidestep_ = false;
    local_stop_type_ = 0;
    stop_requested_ = false;
    prediction_ = {};
    contact_interrupted_ = false;
    status_ = Status::Idle;
    if (route_) route_->stop();
    current_speed_ = 0.0f;
}

void Navigator::gave_up(const Unit& unit) {
    const Vector3& at = unit.position();
    spdlog::debug("[wedge] entity {} ({}) ends its way at ({:.1f},{:.1f}), "
                  "sent to ({:.1f},{:.1f})", unit.entity_id(), unit.blueprint_id(),
                  at.x, at.z, goal_.x, goal_.z);

    // In a match of 74 minutes 140 units gave up a way, most of them once. In a crowd one
    // did so up to four times from where it stood; those that were shut in, 8 to 89 times.
    constexpr u32 kShutIn = 8;
    constexpr f32 kSameSpot = 0.1f; // ogrids
    const f32 dx = at.x - gave_up_.at.x, dz = at.z - gave_up_.at.z;
    if (gave_up_.times == 0 || dx * dx + dz * dz > kSameSpot * kSameSpot)
        gave_up_ = {at, now(), 0};
    if (++gave_up_.times != kShutIn) return;
    const map::Ogrid spot{static_cast<i32>(std::floor(at.x)), static_cast<i32>(std::floor(at.z))};
    if (std::find(named_spots_.begin(), named_spots_.end(), spot) != named_spots_.end()) return;
    named_spots_.push_back(spot);
    spdlog::info("Shut in: entity #{} ({}) of army {} gave up its way {} times in {:.0f} s at "
                 "({:.1f},{:.1f}), the last to ({:.1f},{:.1f})", unit.entity_id(),
                 unit.blueprint_id(), unit.army(), gave_up_.times,
                 (now() - gave_up_.since) * SimState::SECONDS_PER_TICK, at.x, at.z,
                 goal_.x, goal_.z);
}

// The radius from the footprint, for arrival and steering. Not the shape for contacts: a long
// narrow body needs its real box.

f32 Navigator::separation_radius(const Unit& u) {
    f32 sx = u.footprint_size_x();
    f32 sz = u.footprint_size_z();
    if (sx <= 0 && sz <= 0) {
        sx = u.mesh_extent_x();
        sz = u.mesh_extent_z();
    }
    f32 r = 0.5f * std::max(sx, sz);
    return std::max(r, 0.25f);
}

// A body on ground it may not stand on moves freely: that is how a unit leaves
// the factory it was built in. One that would step onto such ground from outside
// may not, and is put back where it was (CalcMoveCommon, exe 0x006c88a0, FAF
// 0x006c1e20: the test before the step at 0x006c8c17, the one after it at
// 0x006c93d8). It is the same test its route was made with.
bool Navigator::may_step(const Unit& self, const Vector3& from, const Vector3& to) const {
    if (!sim_ || !sim_->pathfinding_grid() || self.is_air_unit() || self.transport_id() != 0)
        return true;
    const auto& grid = *sim_->pathfinding_grid();
    const map::Footprint body = self.footprint();
    const map::Ogrid here = body.origin(from.x, from.z), there = body.origin(to.x, to.z);
    return here == there || grid.may_stand(body, there) || !grid.may_stand(body, here);
}

void Navigator::drop_step(Unit& unit, const Vector3& position) {
    unit.set_position(position);
    clear_surface_spline();
    current_speed_ = 0;
    unit.set_velocity({});
}

void Navigator::drop_flight(Unit& unit) {
    flight_state_ = {};
    unit.set_velocity({});
}

void Navigator::rebound(Unit& unit, Vector3 desired) {
    // Exe 0x006c93e5..0x006c947b: all motion is lost, and the body is pushed back
    // the way it came, by at most a hundredth of its top speed. The push is what
    // makes it look for another way (contact_interrupted_).
    const Vector3& at = unit.position();
    f32 x = at.x - desired.x, z = at.z - desired.z;
    const f32 length = std::sqrt(x * x + z * z);
    const f32 limit = unit.effective_speed() * .01f;
    if (length > limit) {
        x *= limit / length;
        z *= limit / length;
    }
    current_speed_ = 0;
    unit.set_velocity({});
    unit.add_surface_impulse(x, z, unit.effective_speed());
}

// Retail works the velocity out anew each tick as clamp(-step, limit) + 0.8 * step. Above the
// limit that shrinks it, below it collapses it, so a push always ends. The limit is (MaxBrake
// or MaxAccel) * AccelMult * 0.01 in ogrids a tick.
void Navigator::damp_velocity(Unit& unit, f64 dt) {
    Vector3 v = unit.velocity(); // per-second, XZ only
    if (dt <= 0) return;
    const f32 fdt = static_cast<f32>(dt);
    f32 tx = v.x * fdt; // per-tick, retail's units
    f32 tz = v.z * fdt;
    const f32 m2 = tx * tx + tz * tz;
    if (m2 <= 0.0f) return;
    const f32 brake = unit.max_brake() > 0.0f ? unit.max_brake()
                                              : unit.max_acceleration();
    const f32 limit = std::max(0.0f, brake) * unit.accel_mult() *
                      PUSHED_LIMIT_FRACTION;
    const f32 m = std::sqrt(m2);
    const f32 k = m > limit ? PUSHED_DECAY_PER_TICK - limit / m
                            : PUSHED_COLLAPSE_FACTOR;
    v.x = tx * k / fdt;
    v.z = tz * k / fdt;
    if (std::abs(v.x) < 1e-4f) v.x = 0;
    if (std::abs(v.z) < 1e-4f) v.z = 0;
    unit.set_velocity(v);
}

// Units that overlap push each other apart, each by the other's share of the mass. Three things
// keep it steady: the old velocity is halved before the push is added, the result is limited to
// 0.2 of the top speed, and a share below 0.1 does not move a unit at all.
void Navigator::apply_separation_impulses(Unit& self, f32 max_speed) {
    if (!sim_) return;
    PROFILE_ZONE("Sim::move_contact");
    // Nothing in the air or under water pushes (exe 0x006bfb15, FAF 0x006b9095),
    // and no ship does (exe 0x0059e7cb, FAF 0x00597cfb). A ship can still be
    // pushed, by a hovercraft. What keeps ships apart is steering and routing.
    if (self.is_air_unit() || self.transport_id() != 0 ||
        self.layer() == "Sub" || self.has_category(kNaval))
        return;

    // Unit contacts are looked for on every tick. The tick on which large bodies are due adds
    // to that (Moho 0x100e91c8).
    const auto physical_size = self.blueprint_size();
    const auto query = movement_query_box(self, self.position());
    const f32 physical_radius = .5f * std::max(physical_size.x, physical_size.z);
    const f32 r_self = separation_radius(self);

    const auto& registry = sim_->entity_registry();
    // MAX_NEIGHBOUR_EXTENT is for the round ones, whose circle may be larger than their body.
    const f32 reach = std::max(contact_box_bound(query), r_self);
    const auto near = registry.units_touching(self.position().x, self.position().z,
                                              reach + MAX_NEIGHBOUR_EXTENT);

    // Its own closing speed, limited.
    const f32 speed = std::min(
        self.speed() * static_cast<f32>(SimState::SECONDS_PER_TICK),
        self.max_speed() * IMPULSE_SPEED_FRACTION);

    for (Entity* e : near) { // by ascending id; we push it too
        if (e == &self) continue;
        auto* other = static_cast<Unit*>(e);
        f32 dx = self.position().x - other->position().x;
        f32 dz = self.position().z - other->position().z;
        f32 d2 = dx * dx + dz * dz;
        const auto shape = other->collision_shape().type;
        if (const f32 far = reach + other->collision_reach();
            shape == CollisionShapeType::BOX && d2 > far * far)
            continue;
        if (other->is_air_unit() || other->transport_id() != 0)
            continue;
        // Buildings are kept clear by may_step, not by pushing.
        if (other->has_category(kStructure)) continue;
        // Who pushes whom (exe 0x0059e996, FAF 0x00597ec6): only two on the
        // same layer, not two that wait for the same transport, not what this
        // one is upgrading to, and what walks over buildings only its like.
        if (!surface_prediction_pair_eligible(self, *other)) continue;

        ++sep_counts_.checks;

        f32 depth = 0;
        if (shape == CollisionShapeType::BOX) {
            const auto contact = box_surface_contact(world_collision_box(*other), query);
            if (!contact.intersects) continue;
            depth = contact.depth;
        } else {
            // Spheres against boxes are still done with circles, not as retail does it.
            // Counted.
            if (sep_counts_.sphere_legacy++ == 0)
                spdlog::warn("[surface-contact] unit {} encountered a sphere: "
                             "retail sphere-query response UNIMPLEMENTED; "
                             "using legacy circle path", self.entity_id());
            const f32 min_d = r_self + separation_radius(*other);
            if (d2 >= min_d * min_d) continue;
            depth = min_d - std::sqrt(d2);
        }

        if (other->pushed() || self.pushed()) ++sep_counts_.pushed_overlap;

        f32 d = std::sqrt(d2);
        if (depth < IMPULSE_MIN_DEPTH) continue;

        // Units with the same order do not push each other, once they overlap by more than a
        // little (Moho 0x10187977). When one has finished the order they do.
        if (!self.command_queue().empty() && !other->command_queue().empty()) {
            const auto& sc = self.command_queue().front();
            const auto& oc = other->command_queue().front();
            if (sc.command_id != 0 && sc.command_id == oc.command_id) {
                ++sep_counts_.sameorder;
                return;
            }
        }

        if (d2 < 1e-6f) {
            // Retail draws two components in [-1, 1] and normalizes them (Moho 0x10187a1c).
            dx = sim_->sim_rand_range(-1.f, 1.f);
            dz = sim_->sim_rand_range(-1.f, 1.f);
            d = std::sqrt(dx * dx + dz * dz);
        }
        const float inv_length = d > 1e-6f ? 1.f / d : 0.f;
        dx *= inv_length;
        dz *= inv_length;

        // Half the larger side of the body, not of the footprint (Moho 0x10187a97).
        const f32 strength = std::max(depth, physical_radius) + speed;
        const f32 m_self = self.collision_mass();
        const f32 m_other = other->collision_mass();
        const f32 total = m_self + m_other;
        if (total <= 0) continue;
        // Not a mistake: the share applied to a unit is the other's mass over the sum, so the
        // heavy one keeps its ground.
        const f32 f_other = m_self / total;
        const f32 f_me = 1.0f - f_other;
        // What is immobile is moved by nobody, and what walks over buildings
        // only by its like; the other one of the pair still gets its share
        // (exe 0x0059eb56-0x0059ebea, FAF 0x00598086-0x0059810d).
        const auto yields = [](const Unit& pushed, const Unit& by) {
            const u32 flags = pushed.footprint_flags();
            return (flags == 0 || (flags & by.footprint_flags() & 1)) &&
                   !pushed.immobile();
        };

        if (f_me > IMPULSE_MIN_SHARE && yields(self, *other)) {
            ++sep_counts_.impulses;
            self.add_surface_impulse(dx * strength * f_me, dz * strength * f_me,
                             max_speed);
        }
        // What is not finished pushes back and stays (exe 0x006c07a6).
        if (f_other > IMPULSE_MIN_SHARE && yields(*other, self) && !other->is_being_built()) {
            ++sep_counts_.impulses;
            other->add_surface_impulse(-dx * strength * f_other,
                               -dz * strength * f_other,
                               other->effective_speed());
        }
    }
}

namespace {
bool same_surface_formation(const Unit& a, const Unit& b) {
    const auto& own = a.command_queue();
    const auto& other = b.command_queue();
    return !own.empty() && !other.empty() &&
        own.front().type != CommandType::Attack &&
        other.front().type != CommandType::Attack &&
        own.front().formation && own.front().formation == other.front().formation &&
        a.is_air_unit() == b.is_air_unit();
}
SurfacePredictionBody prediction_body(const Unit& unit) {
    const auto size = unit.blueprint_size();
    // With a push from this tick already in it.
    const auto v = unit.velocity();
    return {unit.position(), {v.x * .1f, v.y * .1f, v.z * .1f},
            quat_rotate(unit.level_orientation(), {1, 0, 0}),
            quat_rotate(unit.level_orientation(), {0, 0, 1}),
            size.x, size.z, unit.max_acceleration()};
}
} // namespace

SurfacePriorityBody priority_body(const Unit& unit, const EntityRegistry& registry) {
    SurfacePriorityBody result;
    result.id = unit.entity_id();
    result.immobile = unit.immobile();
    result.upgrading = unit.has_unit_state("Upgrading");
    result.naval = unit.has_category(kNaval);
    result.can_fly = unit.is_air_unit();
    result.air_layer = unit.layer() == "Air";
    result.waiting = unit.has_unit_state("WaitingForTransport");
    // Whether it has a move order, not whether it moves (Moho 0x10288390): a step aside must
    // not raise its priority.
    result.moving = unit.has_move_task();
    result.footprint_flags = unit.footprint_flags();
    result.footprint = std::max(unit.footprint_size_x(), unit.footprint_size_z());
    result.position = unit.position();
    result.forward = quat_rotate(unit.level_orientation(), {0, 0, 1});
    const auto& commands = unit.command_queue();
    if (!commands.empty()) {
        const auto& command = commands.front();
        if (command.type == CommandType::Guard) result.guarded_unit = command.target_id;
        if (command.formation && command.type != CommandType::Attack) {
            result.formation = command.command_id;
            const auto metadata = command.formation->steering_priority(unit, registry);
            result.leader = metadata.leader;
            result.formation_row = metadata.row;
            result.formation_distance = metadata.distance;
        }
    }
    return result;
}

void Navigator::predictive_avoidance(Unit& self) {
    if (!sim_ || self.is_killed() || self.layer() == "Sub" || self.is_air_unit()) return;
    PROFILE_ZONE("Sim::move_avoid");
    prediction_ = {};
    const auto& registry = sim_->entity_registry();
    const auto size = self.blueprint_size();
    const float speed = self.max_speed();
    const float stopping = self.max_acceleration() > 0
        ? speed * speed / (2.f * self.max_acceleration()) : 0;
    const float radius = std::max(size.x, size.z) + stopping +
                         float(surface_spline_.size()) * speed * .1f;
    const auto own_priority = priority_body(self, registry);
    std::vector<Unit*> yield_to, ask_to_yield;
    for (u32 id : registry.collect_in_radius(self.position().x, self.position().z,
                            radius + registry.max_unit_collision_bound(),
                            EntityRegistry::Among::Units)) {
        auto* entity = registry.find(id);
        if (!entity || !entity->is_unit()) continue;
        auto& other = static_cast<Unit&>(*entity);
        if (!surface_prediction_pair_eligible(self, other)) continue;
        auto& nav = other.navigator();
        if (!nav.surface_spline_.empty() && nav.spline_path_type_ == 2) continue;
        if (other.army() == self.army() &&
            !surface_has_priority(priority_body(other, registry), own_priority))
            ask_to_yield.push_back(&other);
        else if (!nav.surface_spline_.empty() || other.is_air_unit())
            yield_to.push_back(&other);
    }
    const auto schedule = [&](Unit& receiver, Unit& partner) {
        auto& own = receiver.navigator();
        auto& other = partner.navigator();
        const auto path = [](const Navigator& n) {
            return SurfaceTrajectoryView{n.surface_spline_.empty() ? nullptr
                : n.surface_spline_.data(), n.surface_spline_.size(), n.spline_index_};
        };
        const auto* previous = registry.find(own.prediction_.partner);
        consider_surface_prediction(own.prediction_, now(), partner.entity_id(),
            prediction_body(receiver), prediction_body(partner), path(own), path(other),
            same_surface_formation(receiver, partner),
            previous && !previous->destroyed() && !previous->is_killed());
    };
    // Moho 0x101c0f70, 0x101c0fb3.
    for (auto* other : yield_to) schedule(self, *other);
    for (auto* other : ask_to_yield) schedule(*other, self);
}

std::optional<Vector3> Navigator::standing_place(const Unit& unit, Vector3 target,
                                                 f32 margin, bool free) const {
    if (!sim_ || !sim_->pathfinding_grid()) return target;
    const auto& grid = *sim_->pathfinding_grid();
    const float x0 = sim_->has_playable_rect() ? sim_->playable_x0() : 0;
    const float z0 = sim_->has_playable_rect() ? sim_->playable_z0() : 0;
    const float x1 = sim_->has_playable_rect() ? sim_->playable_x1() : grid.grid_width();
    const float z1 = sim_->has_playable_rect() ? sim_->playable_z1() : grid.grid_height();
    // Moho 0x10214f40 asks this for every candidate.
    if (target.x - margin < x0 || target.z - margin < z0 ||
        target.x + margin > x1 || target.z + margin > z1) return std::nullopt;
    // What it answers with is the middle of the cells it checked.
    const auto checked = [&](Vector3 p) -> std::optional<Vector3> {
        if (!unit.formation_terrain_available(grid, p)) return std::nullopt;
        if (free && (unit.claimed_by_another(grid, p) || // 10217770
                     !formation_destination_clear(unit, sim_->entity_registry(), p)))
            return std::nullopt;
        const f32 half_x = unit.footprint_size_x() * 0.5f, half_z = unit.footprint_size_z() * 0.5f;
        return Vector3{std::nearbyint(p.x - half_x) + half_x, p.y,
                       std::nearbyint(p.z - half_z) + half_z};
    };
    if (const auto here = checked(target)) return here;
    int tested = 0;
    for (int radius = 1; tested < 400; ++radius) {
        for (int x = -radius; x <= radius; ++x) {
            const int step = x == -radius || x == radius ? 1 : radius * 2;
            for (int z = -radius; z <= radius; z += step) {
                ++tested;
                if (const auto there = checked({target.x + x, target.y, target.z + z}))
                    return there;
            }
        }
    }
    return std::nullopt;
}

void Navigator::resolve_prediction(Unit& unit) {
    if (stop_requested_) {
        stop_requested_ = false;
        begin_local_stop(4); // event 5
        return;
    }
    if (!prediction_.pending || prediction_.due_tick > now() || !sim_) return;
    const auto partner_id = prediction_.partner;
    prediction_ = {};
    auto* entity = sim_->entity_registry().find(partner_id);
    if (!entity || !entity->is_unit() || entity->destroyed() || entity->is_killed()) return;
    auto& partner = static_cast<Unit&>(*entity);
    const bool same = same_surface_formation(unit, partner);
    const auto receiver_body = prediction_body(unit), partner_body = prediction_body(partner);
    if (!surface_prediction_closing(receiver_body, partner_body, same)) return;
    // Aircraft answer in another way.
    if (unit.is_air_unit() || partner.is_air_unit()) return;
    const auto response = surface_yield_response(receiver_body, partner_body, same,
        true, unit.has_category(kNaval), partner.has_category(kNaval),
        unit.footprint_flags(), partner.footprint_flags());
    if (response.stop_partner) partner.navigator().stop_requested_ = true;
    if (response.event == 4) begin_local_stop(4);
    else if (response.event == 2 && sidestep_reachable(unit, response.target))
        // To the original target, not the corrected one (Moho 0x10187262).
        begin_local_sidestep(response.target);
}
void Navigator::generate_trajectory(Unit& unit, f32 max_speed, Vector3 target,
                                    unsigned path_type, const map::Terrain* terrain,
                                    bool fresh) {
    const auto pos = unit.position();
    SurfaceSplineParameters params;
    params.max_speed = unit.max_speed();
    params.reverse_speed = unit.reverse_speed();
    params.acceleration = unit.max_acceleration();
    params.brake = unit.max_brake();
    params.steer_force = unit.max_steer_force();
    params.turn_radius = unit.turn_radius();
    params.turn_rate_degrees = unit.surface_turn_rate_degrees();
    params.speed_multiplier = unit.speed_mult();
    params.acceleration_multiplier = unit.accel_mult();
    params.turn_multiplier = unit.turn_mult();
    params.speed_limit = unit.speed_mult() > 0
        ? max_speed / unit.speed_mult() : 0;
    params.rotate_on_spot = unit.rotate_on_spot();
    params.rotate_threshold = unit.rotate_on_spot_threshold();
    params.backup_distance = unit.backup_distance();
    params.size_x = unit.blueprint_size().x;
    params.size_z = unit.blueprint_size().z;
    params.footprint_x = unit.footprint_size_x();
    params.footprint_z = unit.footprint_size_z();
    const auto& commands = unit.command_queue();
    if (follows()) params.horizon = 5;
    if (!commands.empty() && commands.front().formation) {
        const auto type = commands.front().type;
        // In formation it looks five points ahead and not twenty (Moho 0x10157f80, 0x101a1f34).
        if (type == CommandType::Move || type == CommandType::AggressiveMove ||
            type == CommandType::Patrol || type == CommandType::Guard)
            params.horizon = 5;
    }
    const auto velocity = unit.velocity();
    SurfaceSplinePoint initial{
        pos, quat_rotate(unit.level_orientation(), {0, 0, 1}),
        {velocity.x * .1f, 0, velocity.z * .1f}, 7};
    SurfaceSplineEnvironment environment;
    if (terrain) {
        environment.height = [&](Vector3 p) {
            return terrain->get_surface_height(p.x, p.z);
        };
        if (unit.motion_type() == "RULEUMT_AmphibiousFloating" &&
            unit.layer_change_offset_height() < 0) {
            environment.speed_limit_factor = [&](Vector3 p) {
                const float depth = terrain->get_terrain_height(p.x, p.z)
                                    - terrain->water_elevation();
                const float full = unit.layer_change_offset_height() * 3.f;
                return depth < 0 && depth > full
                    ? std::max(.5f, depth / full) : 1.f;
            };
        }
    }
    if (sim_ && sim_->pathfinding_grid()) {
        environment.blocked = [&](Vector3 p) {
            const auto& grid = *sim_->pathfinding_grid();
            const float margin = std::max(params.footprint_x,
                                           params.footprint_z);
            const float x0 = sim_->has_playable_rect() ? sim_->playable_x0() : 0;
            const float z0 = sim_->has_playable_rect() ? sim_->playable_z0() : 0;
            const float x1 = sim_->has_playable_rect() ? sim_->playable_x1() : grid.grid_width();
            const float z1 = sim_->has_playable_rect() ? sim_->playable_z1() : grid.grid_height();
            return p.x - margin < x0 || p.z - margin < z0 ||
                   p.x + margin > x1 || p.z + margin > z1 ||
                   !unit.formation_terrain_available(grid, p);
        };
    }
    if (sim_) environment.occupied = [&](Vector3 p) {
        return surface_footprint_occupied(unit, sim_->entity_registry(), p);
    };
    const auto resume = spline_continuation_;
    prediction_ = {};
    surface_spline_ = path_type >= 3
        ? generate_surface_stop_spline(params, initial, path_type, environment)
        : generate_surface_spline(
        params, initial, target, path_type, environment, fresh,
        &spline_continuation_, fresh ? nullptr : &resume);
    spline_index_ = 0;
    spline_target_ = target;
    spline_path_type_ = path_type;
    // An ordinary stop looks for others too (Moho 0x101c00bb), but what yields does not, or the
    // two would feed each other.
    if (path_type <= 1 || path_type == 3) predictive_avoidance(unit);
}

bool Navigator::update_local_steering(Unit& unit, f32 max_speed, f64 dt,
                                       const map::Terrain* terrain) {
    const auto start = unit.position();
    if (!surface_spline_.empty() &&
        (start.x != spline_committed_position_.x || start.z != spline_committed_position_.z))
        clear_surface_spline();
    const bool fresh = surface_spline_.empty();
    if (fresh || spline_index_ + 1 >= surface_spline_.size()) {
        if (!fresh && (local_stop_type_ ||
            same_footprint_cell(start, local_target_, unit.footprint_size_x(),
                                unit.footprint_size_z()))) {
            clear_surface_spline();
            sidestep_ = false;
            local_stop_type_ = 0;
            unit.set_velocity({});
            current_speed_ = 0;
            return status_ == Status::Moving;
        }
        generate_trajectory(unit, max_speed, local_target_,
                             local_stop_type_ ? local_stop_type_ : 2,
                             terrain, fresh);
    }
    if (surface_spline_.empty()) {
        sidestep_ = false;
        local_stop_type_ = 0;
        current_speed_ = 0;
        unit.set_velocity({});
        return status_ == Status::Moving;
    }
    const auto sample = surface_spline_[spline_index_++];
    auto position = sample.position;
    if (!std::isfinite(position.x + position.z)) {
        drop_step(unit, position);
        sidestep_ = false;
        local_stop_type_ = 0;
        return status_ == Status::Moving;
    }
    if (sim_) position = sim_->clamp_to_playable(position);
    if (!may_step(unit, start, position)) {
        // A step aside that leads where it cannot stand is over.
        rebound(unit, position);
        return true;
    }
    if (terrain) position.y = unit.standing_height(*terrain, position.x, position.z);
    const float heading = wrap_heading(std::atan2(sample.forward.x, sample.forward.z));
    unit.set_level_orientation(euler_to_quat(heading, 0, 0));
    current_speed_ = std::hypot(sample.velocity.x, sample.velocity.z) * 10.f;
    if (dt > 0) unit.set_velocity({(position.x - start.x) / float(dt), 0,
                                  (position.z - start.z) / float(dt)});
    unit.set_position(position);
    if (position.x != sample.position.x || position.z != sample.position.z)
        clear_surface_spline();
    spline_committed_position_ = position;
    return true;
}

bool Navigator::update(Unit& unit, f32 max_speed, f64 dt,
                        const map::Terrain* terrain) {
    PROFILE_ZONE("Sim::move");
    Entity& entity = unit;
    updated_this_tick_ = true;
    ++local_clock_; // fallback clock for a Navigator with no SimState attached

    // A stunned or immobile unit halts and keeps its order (exe 0x005d96d0, 0x005d980b). True,
    // because false would mean "arrived" and end the order. Here and not at the callers, so
    // that it holds for every order.
    if (unit.is_stunned() || (unit.immobile() && !unit.pushed())) {
        clear_surface_spline();
        unit.set_velocity({0, 0, 0});
        return true;
    }

    // Contacts are looked for before the way of moving is chosen, so a new push stops the
    // unit's own motion in this very tick. What decides is whether the body moved in the last
    // tick or was just placed, not its orders (exe 0x006c0898).
    const Vector3 v = unit.velocity();
    constexpr f32 kTick = static_cast<f32>(SimState::SECONDS_PER_TICK);
    const bool in_motion =
        (v.x * v.x + v.y * v.y + v.z * v.z) * kTick * kTick > 1e-6f;
    if (!unit.pushed() && (in_motion || just_placed_) && max_speed > 0)
        apply_separation_impulses(unit, max_speed);
    just_placed_ = false;

    // The unit may have been pushed onto its goal, or its order may have ended since the last
    // tick.
    if (status_ == Status::Moving && route_ && routed()) {
        route_->update(*sim_);
        if (route_->gave_up() != problem_flagged_) {
            // For IsUnitState().
            problem_flagged_ = route_->gave_up();
            unit.set_unit_state("ProblemGettingToGoal", problem_flagged_);
        }
        if (!route_->active()) {
            if (route_->gave_up()) gave_up(unit);
            arrive();
        }
    }

    // A pushed unit slides on whether it has an order or not, until it has nearly stopped.
    if (unit.pushed() && max_speed > 0) {
        clear_surface_spline();
        sidestep_ = false;
        local_stop_type_ = 0;
        unit.tick_pushed();
        // The push has ended its own motion, and it starts again from nothing.
        current_speed_ = 0.0f;
        // First work the velocity out anew, then move by it (0x102a0e51).
        damp_velocity(unit, dt);
        Vector3 p = entity.position();
        p.x += unit.velocity().x * static_cast<f32>(dt);
        p.z += unit.velocity().z * static_cast<f32>(dt);
        if (!std::isfinite(p.x + p.z)) {
            drop_step(unit, p);
            p = entity.position();
        }
        if (!may_step(unit, entity.position(), p)) { // it rests against what is in the way
            p = entity.position();
            unit.set_velocity({});
        }
        if (terrain) p.y = unit.standing_height(*terrain, p.x, p.z);
        entity.set_position(p);
        const bool nearly_stopped =
            unit.speed() < unit.max_speed() * PUSHED_RELEASE_FRACTION;
        if (!nearly_stopped) return status_ == Status::Moving;
        // What is left of the velocity stays (Moho 0x101c0216), so that the body looks for
        // contacts once more where it has come to a stop.
        unit.set_pushed(false);
        // Only if it was interrupted on its way (Moho 0x101c0220).
        if (contact_interrupted_ && route_) route_->interrupt();
        contact_interrupted_ = false;
        return status_ == Status::Moving;
    }

    // While its way is being looked for a unit stands, or brakes.
    const bool routed_now = status_ == Status::Moving && route_ && route_->active();
    const auto ahead = routed_now ? route_->target() : std::nullopt;
    if (ahead && local_stop_type_ == 3) begin_travel();
    else if (routed_now && !ahead && !sidestep_ && !local_stop_type_ &&
             (unit.max_acceleration() > 0 || unit.max_brake() > 0) && unit.speed() > 0)
        begin_local_stop(3);

    resolve_prediction(unit);
    if ((sidestep_ || local_stop_type_) && max_speed > 0)
        return update_local_steering(unit, max_speed, dt, terrain);

    if (status_ == Status::Idle || max_speed <= 0) {
        unit.set_velocity({0, 0, 0});
        return false;
    }

    if (routed_now && !ahead) {
        unit.set_velocity({});
        current_speed_ = 0;
        return true;
    }

    Vector3 start = entity.position();
    auto pos = entity.position();

    // What floats and walks slows down at the shore: half speed there, full speed at three
    // times LayerChangeOffsetHeight below. Speed only, no rule for the way.
    f32 water_speed_factor = 1.0f;
    if (terrain && unit.motion_type() == "RULEUMT_AmphibiousFloating" &&
        unit.layer_change_offset_height() < 0.0f) {
        const f32 terrain_from_water =
            terrain->get_terrain_height(pos.x, pos.z) -
            terrain->water_elevation();
        const f32 full_depth = unit.layer_change_offset_height() * 3.0f;
        if (terrain_from_water < 0.0f && terrain_from_water > full_depth) {
            water_speed_factor = std::max(
                0.5f, terrain_from_water / full_depth);
        }
    }

    // What it steers for: the middle of its footprint on the ogrid the route
    // gives, or on that of a goal it goes straight to. The motion ends when the
    // unit stands on that very ogrid (DLL 0x1019d746), not near a point.
    const map::Footprint body = unit.footprint();
    const bool whole_ogrids = unit.footprint_size_x() > 0 && unit.footprint_size_z() > 0;
    Vector3 wp = goal_;
    if (ahead || whole_ogrids) {
        const map::Ogrid at = ahead ? *ahead : body.origin(goal_.x, goal_.z);
        wp = {body.centre_x(at), goal_.y, body.centre_z(at)};
        if (ahead && route_->slot()) wp = *route_->slot(); // the very point (0x005b4397)
    }
    const bool is_final = !ahead || route_->target_is_goal();

    // Settle onto the ground/water surface, keep inside the playable area and off
    // what it may not stand on, then write the position back.
    auto commit = [&](Vector3 p) {
        // A push is turned into motion above, never here.
        if (!std::isfinite(p.x + p.z)) {
            drop_step(unit, p);
            return start;
        }
        if (sim_) p = sim_->clamp_to_playable(p);
        const Vector3 wanted = p;
        const bool allowed = may_step(unit, start, p);
        if (!allowed) p = start;
        if (terrain) p.y = unit.standing_height(*terrain, p.x, p.z);
        // On the ground and on the water nothing leaves the map, not even briefly.
        check_map_bounds(unit, p, wp, terrain);
        // The way it went, in ogrids a second.
        if (dt > 0) {
            const f32 inv_dt = 1.0f / static_cast<f32>(dt);
            unit.set_velocity({(p.x - start.x) * inv_dt, 0,
                               (p.z - start.z) * inv_dt});
        }
        entity.set_position(p);
        if (!allowed) rebound(unit, wanted);
        return p;
    };

    const f32 dx = wp.x - pos.x;
    const f32 dz = wp.z - pos.z;
    const f32 dist = std::sqrt(dx * dx + dz * dz);
    if (!ahead && (whole_ogrids ? body.origin(pos.x, pos.z) == body.origin(wp.x, wp.z)
                                : dist <= ARRIVAL_TOLERANCE)) {
        // It stays where it stopped, within the ogrid of its goal, and is not put on the exact
        // point.
        commit(pos);
        arrive();
        return false;
    }

    // One step only: split in two directions it would slide sideways.
    if ((unit.max_acceleration() > 0 || unit.max_brake() > 0) &&
        std::abs(dt - SimState::SECONDS_PER_TICK) < 1e-7) {
        // The spline is made once and then followed; made anew each tick it would forget that
        // it brakes or backs.
        const unsigned path_type = sidestep_ ? 2u
            : (is_final && !speed_through_goal_ ? 0u : 1u);
        const bool moved_externally = !surface_spline_.empty() &&
            (pos.x != spline_committed_position_.x ||
             pos.z != spline_committed_position_.z);
        if (moved_externally || spline_target_.x != wp.x ||
            spline_target_.z != wp.z || spline_path_type_ != path_type)
            clear_surface_spline();
        const bool fresh = surface_spline_.empty();
        if (fresh || spline_index_ + 1 >= surface_spline_.size()) {
            generate_trajectory(unit, max_speed, wp, path_type, terrain, fresh);
        }
        if (surface_spline_.empty()) {
            unit.set_velocity({});
            current_speed_ = 0;
        } else {
            const auto& sample = surface_spline_[spline_index_++];
            pos = sample.position;
            const float heading = wrap_heading(std::atan2(sample.forward.x,
                                                           sample.forward.z));
            unit.set_level_orientation(euler_to_quat(heading, 0, 0));
            current_speed_ = std::hypot(sample.velocity.x, sample.velocity.z) * 10.f;
        }
    } else {
        // For bodies without acceleration, and for callers with a time step of their own.
        const f32 inv_dist = 1.0f / dist;
        const f32 new_x = dx * inv_dist;
        const f32 new_z = dz * inv_dist;
        const Vector3 old_forward =
            quat_rotate(unit.level_orientation(), {0.0f, 0.0f, 1.0f});
        const f32 old_x = old_forward.x;
        const f32 old_z = old_forward.z;
        const f32 desired_heading = std::atan2(new_x, new_z);
        const f32 ground_turn_rate =
            unit.turn_rate_rad() > 0 ? unit.turn_rate_rad() : 1.5708f;
        const f32 remaining_turn =
            turn_toward(unit, desired_heading, dt, ground_turn_rate,
                        sidestep_ ? 2.f : 1.f);

        // Slower through a corner by (cos + 1) / 2, the cosine at least -0.5, so a unit still
        // creeps through a full turn.
        const f32 alignment = old_x * new_x + old_z * new_z;
        const f32 corner_speed =
            0.5f * (std::max(-0.5f, alignment) + 1.0f);

        // The speed from which it can still stop in the distance left.
        const f32 profile_max = max_speed * water_speed_factor;
        f32 target_speed = profile_max * corner_speed;
        if (dt > 0 && unit.turn_mult() > 0) {
            // A TurnRadius of 0 means that the turn has no limit (Moho 0x105aaa50).
            const f32 radius = unit.turn_radius() != 0
                ? unit.turn_radius() / unit.turn_mult()
                : std::numeric_limits<f32>::infinity();
            const f32 cap = surface_turn_speed(
                profile_max * static_cast<f32>(dt),
                ground_turn_rate * unit.turn_mult() * static_cast<f32>(dt),
                radius, {dx, 0, dz}, old_forward, unit.rotate_on_spot(),
                unit.rotate_on_spot_threshold(),
                profile_max > 0 ? current_speed_ / profile_max : 0);
            target_speed = std::min(target_speed, cap / static_cast<f32>(dt));
        }
        const f32 accel = std::max(0.0f, unit.max_acceleration() *
                                             unit.accel_mult());
        const f32 brake = std::max(0.0f, unit.max_brake() *
                                             unit.accel_mult());
        const f32 stopping_accel = std::max(accel, brake);
        if (is_final && !speed_through_goal_ && stopping_accel > 0.0f) {
            const f32 stopping_distance =
                current_speed_ * current_speed_ / (2.0f * stopping_accel);
            // Brake for the edge of the ogrid, not for a radius around the middle: that could
            // end on the wrong ogrid.
            const f32 remaining = whole_ogrids
                ? dist : std::max(0.0f, dist - ARRIVAL_TOLERANCE);
            if (remaining <= stopping_distance) {
                target_speed = std::min(
                    target_speed, std::sqrt(2.0f * stopping_accel * remaining));
            }
        }

        const f32 fdt = static_cast<f32>(dt);
        const f32 heading = unit.heading();
        const Vector3 forward{std::sin(heading), 0, std::cos(heading)};
        Vector3 displacement{};
        if (accel <= 0.0f && brake <= 0.0f) {
            // Without an acceleration it has its speed at once.
            current_speed_ = target_speed;
            displacement = {forward.x * target_speed * fdt, 0,
                            forward.z * target_speed * fdt};
        } else {
            // MaxSteerForce limits how fast the velocity follows the bow, so the velocity is a
            // vector and not only a speed.
            const auto v = unit.velocity();
            const f32 time2 = fdt * fdt;
            const f32 response = sidestep_ ? 2.f : 1.f;
            const f32 steer = unit.max_steer_force() != 0
                ? std::max(0.f, unit.max_steer_force() * unit.accel_mult()) : accel;
            displacement = surface_step_velocity(
                {v.x * fdt, 0, v.z * fdt}, forward,
                target_speed * fdt, profile_max * fdt,
                accel * time2 * response,
                (brake != 0 ? brake : accel) * time2 * response,
                steer * time2);
            current_speed_ = fdt > 0
                ? std::sqrt(displacement.x * displacement.x +
                            displacement.z * displacement.z) / fdt : 0;
        }
        const f32 step = std::min(current_speed_ * fdt, dist);
        unit.set_level_orientation(euler_to_quat(heading, 0.0f, 0.0f));

        // Only one that looks the right way, or it would be moved sideways.
        if (step >= dist && std::abs(remaining_turn) < 1e-4f) {
            pos.x = wp.x;
            pos.z = wp.z;
            commit(pos);
            if (ahead) return true;
            arrive();
            return false;
        }

        pos.x += displacement.x;
        pos.z += displacement.z;
    }

    const auto predicted_position = pos;
    pos = commit(pos);
    if (pos.x != predicted_position.x || pos.z != predicted_position.z)
        clear_surface_spline();
    spline_committed_position_ = pos;

    return true;
}

// A warning for what is off the map. Units on the ground or water never leave it, aircraft may
// for a while. One that stays away makes RandomLocation of the AI scripts search for ever, and
// the game stands still without an error.
void Navigator::check_map_bounds(const Unit& unit, const Vector3& pos,
                                 const Vector3& wp,
                                 const map::Terrain* terrain) {
    if (!terrain) return;
    const f32 w = static_cast<f32>(terrain->heightmap().map_width());
    const f32 h = static_cast<f32>(terrain->heightmap().map_height());
    if (pos.x >= 0 && pos.x <= w && pos.z >= 0 && pos.z <= h) {
        off_map_ticks_ = 0;
        return;
    }

    // Ten seconds, longer than any pursuit or turn.
    static constexpr u32 AIR_EXCURSION_GRACE_TICKS = 100;

    ++off_map_ticks_;
    if (unit.is_air_unit() && off_map_ticks_ < AIR_EXCURSION_GRACE_TICKS) return;
    if (unit.is_air_unit() && off_map_ticks_ > AIR_EXCURSION_GRACE_TICKS) return;

    if (off_map_reported_) return;
    off_map_reported_ = true;
    spdlog::warn("[off-map] {} entity {} at ({:.1f},{:.1f}) is outside the "
                 "{}x{} map{}; heading for waypoint ({:.1f},{:.1f})",
                 unit.is_air_unit() ? "air" : "ground/naval",
                 unit.entity_id(), pos.x, pos.z, w, h,
                 unit.is_air_unit() ? " and has not returned in 100 ticks" : "",
                 wp.x, wp.z);
}

// Moho 0x102980c0. By the blueprint's top speed, not the speed it has.
f32 Navigator::air_arrival_tolerance(const Unit& u) {
    const f32 approach_speed = u.max_airspeed() * u.speed_mult();
    if (!u.air_winged()) return std::max(0.25f, approach_speed * 0.25f);
    return std::max(0.25f, approach_speed);
}

bool Navigator::integrate_air(Unit& unit, Vector3 target, bool landing,
                               f64 dt, const map::Terrain* terrain,
                               const AirPattern* pattern) {
    PROFILE_ZONE("Sim::move_air");
    AirFlightInput input;
    input.position=unit.position(); input.velocity=unit.velocity();
    input.orientation=unit.orientation(); input.target=target;
    input.target_forward=air_final_forward_;
    input.max_speed=unit.max_airspeed()*unit.speed_mult();
    // SetTurnMult does not count for aircraft (exe 0x006c4265).
    input.turn_speed=unit.turn_rate_rad();
    input.bank_factor=unit.bank_factor();
    input.elevation=unit.has_elevation_override() ? unit.elevation_override() : unit.elevation_target();
    input.mass=unit.collision_mass();
    if (sim_) input.load=unit.transport_load(sim_->entity_registry());
    input.winged=unit.air_winged();
    input.transportation=unit.has_category(kTransportation);
    input.landing=landing;
    input.place_height=air_place_height_;
    input.hover_height=unit.hovers_to_land() ? unit.transport_hover_height() : 0;
    input.is_down=unit.layer()=="Land";
    input.moving_down=air_moving_down_;
    input.speed_through=speed_through_goal_ && !landing;
    input.target_chaser_damping=game_profile()==GameProfile::FafExe &&
        unit.has_category("TARGETCHASER");
    input.ground=terrain ? terrain->get_terrain_height(input.position.x,input.position.z) : 0;
    // One that can fly low goes by the ground, any other by the higher of ground and water
    // (Moho 0x1029d8b2).
    if (terrain && !unit.air_can_fly_low() && terrain->has_water())
        input.ground=std::max(input.ground,terrain->water_elevation());
    input.lookahead_distance=std::min(input.max_speed*5.f,
        std::hypot(target.x-input.position.x,target.z-input.position.z));
    const auto sample=[&](f32 radius) {
        if (!terrain) return 0.f;
        auto h=terrain->heightmap().get_air_lookahead_height(target.x,target.z,radius);
        if (!unit.air_can_fly_low() && terrain->has_water())
            h=std::max(h,terrain->water_elevation());
        return h;
    };
    input.lookahead_ground=sample(input.lookahead_distance);
    input.half_lookahead_ground=sample(input.lookahead_distance*.5f);
    if (!flight_state_.body.initialized) flight_state_.filtered_ground=input.ground;
    auto body=unit.air_destination_parameters();
    if (pattern) {
        input.pattern=true;
        input.pattern_way=pattern->way;
        input.pattern_facing=pattern->facing;
        input.combat=static_cast<u8>(pattern->phase);
        input.combat_turn_speed=unit.combat_turn_speed(); // 0x006c45f7
        input.tight_turn=unit.air_combat_blueprint().tight_turn_multiplier;
        if (!input.winged) body.turn*=unit.circling_turn_mult(); // Moho 0x1029d15a
    }
    auto result=step_air_flight(body,flight_state_,input,
                               static_cast<f32>(dt));
    bool ground_contact=false;
    // By the body, not the footprint. FAF leaves this out (AirNoneCollisionFix).
    const auto size=unit.blueprint_size();
    if (terrain && !faf_air_skips_ground_contact() && !result.landed &&
        input.position.y-input.ground<=2*std::max(size.x,size.z)) {
        std::array<AirGroundContact,8> contacts;
        size_t count=0;
        const auto admit=[&](Vector3 local,f32 radius) {
            auto point=quat_rotate(result.orientation,local);
            point={point.x+result.position.x,point.y+result.position.y,point.z+result.position.z};
            const auto ground=terrain->get_terrain_height(point.x,point.z);
            if (point.y<=ground+radius-unit.ground_collision_offset()) {
                contacts[count++]={point,ground};
                ground_contact=true;
            }
            // Water changes the layer but does not push.
            if (!unit.air_can_fly_low() && terrain->has_water() &&
                point.y<=terrain->water_elevation()) ground_contact=true;
        };
        const auto& shape=unit.collision_shape();
        if (shape.type==CollisionShapeType::BOX) {
            for (int z:{-1,1}) for (int y:{-1,1}) for (int x:{-1,1})
                admit({shape.cx+x*shape.sx,shape.cy+y*shape.sy,shape.cz+z*shape.sz},0);
        } else if (shape.type==CollisionShapeType::SPHERE) {
            admit({shape.cx,shape.cy,shape.cz},shape.sx);
        }
        resolve_air_ground_contact(unit.air_destination_parameters(),flight_state_,input.mass,
                                   result,std::span(contacts.data(),count));
    }
    if (!unit.set_orientation(result.orientation) || !unit.set_position(result.position)) {
        drop_flight(unit);
        return false;
    }
    unit.set_velocity(result.velocity); // instantaneous physical velocity, NOT secant displacement
    const auto forward=quat_rotate(result.orientation,{0,0,1});
    unit.set_pitch_angle(-std::asin(std::clamp(forward.y,-1.f,1.f)));
    const auto right=quat_rotate(result.orientation,{1,0,0});
    const auto up=quat_rotate(result.orientation,{0,1,0});
    unit.set_bank_angle(std::atan2(right.y,up.y));
    unit.set_current_airspeed(std::hypot(result.velocity.x,result.velocity.z));
    const auto ground=terrain ? terrain->get_terrain_height(result.position.x,result.position.z) : 0;
    unit.set_current_altitude(result.position.y-ground);
    air_moving_down_=landing && std::hypot(target.x-input.position.x,target.z-input.position.z)
        <=unit.air_destination_parameters().start_turn_distance && !result.landed;
    air_landed_=result.landed;
    // A landing that is over (Moho 0x1029e313). FAF leaves out only the branch of the contact.
    const char* next_layer=nullptr;
    if (result.landed || (!faf_air_skips_ground_contact() && ground_contact &&
        landing && std::hypot(target.x-input.position.x,target.z-input.position.z)<.5f))
        next_layer="Land";
    else next_layer="Air";
    if (next_layer && unit.layer()!=next_layer) {
        // Tests have no Lua state. The script hears of a change once.
        if (sim_ && sim_->lua_state()) unit.set_layer_with_callback(next_layer,sim_->lua_state());
        else unit.set_layer(next_layer);
    }
    unit.hear_flight(air_landed_,air_moving_down_,sim_ ? sim_->lua_state() : nullptr);
    return result.landed;
}

bool Navigator::update_air(Unit& unit, f64 dt, const map::Terrain* terrain) {
    if (updated_this_tick_) return is_moving();
    if (status_==Status::Idle) return false;
    if (unit.is_stunned() || dt<=0) return true;
    updated_this_tick_=true;
    unit.reset_air_idle_time();
    const auto wp=goal_;
    if (!air_hold_initialized_ || wp.x!=air_hold_target_.x || wp.z!=air_hold_target_.z) {
        const f32 dx=wp.x-unit.position().x,dz=wp.z-unit.position().z;
        const f32 d=std::hypot(dx,dz);
        air_final_forward_=d>0 ? Vector3{dx/d,0,dz/d} : quat_rotate(unit.orientation(),{0,0,1});
    }
    air_hold_target_=wp;
    air_hold_initialized_=true;
    integrate_air(unit,wp,air_down_,dt,terrain);
    const auto pos=unit.position();
    check_map_bounds(unit,pos,wp,terrain); // aircraft may legitimately cross the map edge
    if (air_down_) { // it has arrived when it is down (CUnitMotion::AtTarget, DLL 0x102980d4)
        if (air_landed_) status_=Status::Idle;
        return !air_landed_;
    }
    const auto tolerance=air_arrival_tolerance(unit);
    if (std::hypot(wp.x-pos.x,wp.z-pos.z)<=tolerance) {
        status_=Status::Idle;
        return false;
    }
    return true;
}

void Navigator::update_air_combat(Unit& unit, const Vector3& way, AirCombatPhase phase,
                                  const Vector3& facing, f64 dt, const map::Terrain* terrain) {
    if (updated_this_tick_ || unit.is_stunned() || dt<=0) return;
    updated_this_tick_=true;
    air_down_=false;
    unit.reset_air_idle_time();
    const AirPattern pattern{way,facing,phase};
    integrate_air(unit,goal_,false,dt,terrain,&pattern);
    check_map_bounds(unit,unit.position(),goal_,terrain);
}

void Navigator::release_air_attachment(const Unit& unit, Quaternion parent_orientation) {
    // Let go, it starts one step behind along its parent's facing, without an order or a speed
    // (Moho 0x10297f40).
    const auto forward=quat_rotate(parent_orientation,{0,0,1});
    const auto pos=unit.position();
    air_hold_target_={pos.x-forward.x,pos.y-forward.y,pos.z-forward.z};
    if (!air_hold_initialized_)
        air_final_forward_=quat_rotate(unit.orientation(),{0,0,1});
    air_hold_initialized_=true;
    air_landed_=false;
}

void Navigator::update_air_idle(Unit& unit, f64 dt, const map::Terrain* terrain,
                                bool allow_autoland, const LandingPlace& find_place) {
    if (updated_this_tick_ || dt<=0 || unit.is_stunned()) return;
    updated_this_tick_=true;
    if (allow_autoland) unit.advance_air_idle_time(static_cast<f32>(dt));
    else unit.reset_air_idle_time();
    if (!air_hold_initialized_) {
        air_hold_target_=unit.position();
        air_final_forward_=quat_rotate(unit.orientation(),{0,0,1});
        air_hold_initialized_=true;
    }
    // A delay of 0 means never. Once it comes down it stays down until it is sent somewhere
    // (+0x74). Without room it stays up and looks again after the same time (0x1029de48).
    if (allow_autoland && !air_down_ && unit.auto_land_time()>0 && unit.air_idle_time()>unit.auto_land_time()) {
        const auto place=find_place ? find_place(air_hold_target_) : std::optional(air_hold_target_);
        unit.set_unit_state("CannotFindPlaceToLand",!place);
        if (place) {
            air_hold_target_=*place;
            air_down_=true;
        } else {
            unit.reset_air_idle_time();
        }
    }
    if (!air_landed_ || !air_down_ || unit.hovers_to_land())
        integrate_air(unit,air_hold_target_,air_down_,dt,terrain);
}

} // namespace osc::sim
