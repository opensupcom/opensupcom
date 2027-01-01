#include "sim/route.hpp"

#include "map/pathfinder.hpp"
#include "map/pathfinding_grid.hpp"
#include "sim/sim_state.hpp"
#include "sim/surface_contact.hpp"
#include "sim/unit.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace osc::sim {

using map::Ogrid;
using map::PathCell;

namespace {

/// Ticks on the very same spot after which a unit gives in (exe 0x005b560a; 0x005aeb3a
/// in FAF's, where the other addresses here are from).
constexpr int kStoodTooLong = 30;
/// Ticks until it asks again (0x005af168, 0x005aec5c).
constexpr int kRetryTicks = 10;
constexpr int kRetries = 3, kRestarts = 3; // 0x005aefdf, 0x005aefeb
/// It looks at the ground just ahead on one tick in this many (0x005ae32c).
constexpr u32 kLookEvery = 7;
/// In formation it is one in this many (0x005ae34b).
constexpr u32 kLookEveryInFormation = 13;
/// Ticks it goes its own way when its slot was out of reach (0x005ae655).
constexpr u32 kLostTicks = 100;
/// Ogrids of the way to its slot that it looks at (0x00dff31c).
constexpr f32 kSlotLook = 10.f;
/// Entries of the path looked at for a short cut, and how near the first one
/// must be to be passed over when somebody stands behind it (0x00dff31c).
constexpr int kLookEntries = 10;
constexpr f32 kPassNear = 10.f;

Ogrid ogrid(PathCell c) { return {c.x, c.z}; }
PathCell cell(Ogrid o) { return {static_cast<u16>(o.x), static_cast<u16>(o.z)}; }
f32 distance(Ogrid a, Ogrid b) {
    const f32 x = static_cast<f32>(a.x - b.x), z = static_cast<f32>(a.z - b.z);
    return std::sqrt(x * x + z * z);
}
int steps(Ogrid a, Ogrid b) { return std::abs(a.x - b.x) + std::abs(a.z - b.z); }

Vector3 middle(const map::Footprint& body, Ogrid o, const Unit& unit) {
    return {body.centre_x(o), unit.position().y, body.centre_z(o)};
}

} // namespace

/// Moho::CAiPathFinder: the request as the army's queue sees it.
class Route::Finder final : public map::RectTraveler {
public:
    Finder(Route& route, SimState& sim, map::ClusterMap& clusters)
        : RectTraveler(clusters), route_(route), sim_(sim) {}

    map::Footprint body;
    Heed heed = Heed::None;
    bool start_open = false; // it stands where it may
    bool fresh = false;      // the whole way, not one round something

    /// Whoever sticks in a wall is not asked what it walks over: that is how it
    /// gets out (0x005aa7b4).
    bool traversable(PathCell c) override {
        const Ogrid at = ogrid(c);
        if (start_open && !sim_.pathfinding_grid()->may_stand(body, at)) return false;
        return heed == Heed::None || !occupied(at);
    }
    /// Ours. In the original an edge of a cluster leads to its far end whoever stands there
    /// (0x005b1150), and units walked round a taken goal for good.
    bool allow_step(PathCell from, PathCell to, f32& cost) override {
        return RectTraveler::allow_step(from, to, cost) &&
               (heed == Heed::None || !occupied(ogrid(to)));
    }
    /// Round units the goal is often taken. What can be had then is the nearest free ogrid
    /// round it, looked for ring by ring.
    f32 least_heuristic() override {
        if (heed == Heed::None) return -1.0f;
        constexpr i32 kRings = 16;
        const auto& source = clusters().source();
        f32 least = std::numeric_limits<f32>::max();
        for (i32 r = 0; r <= kRings && static_cast<f32>(r) < least; ++r)
            for (i32 z = goal.z0 - r; z <= goal.z0 + r; ++z)
                for (i32 x = goal.x0 - r; x <= goal.x0 + r;
                     x += std::abs(z - goal.z0) == r || r == 0 ? 1 : 2 * r) {
                    if (x < 0 || z < 0 || x >= source.width() || z >= source.height()) continue;
                    const PathCell at{static_cast<u16>(x), static_cast<u16>(z)};
                    f32 cost = 0;
                    if (traversable(at) && allow_step(at, at, cost))
                        least = std::min(least, heuristic(at));
                }
        return std::min(least, static_cast<f32>(kRings + 1));
    }
    void on_found(const std::vector<PathCell>& path) override {
        sim_.pathfinder()->note(map::PathStatus::Found);
        route_.answer(path);
    }
    /// The way to the place nearest the goal: it is walked all the same.
    void on_failed(map::PathStatus why, const std::vector<PathCell>& path) override {
        sim_.pathfinder()->note(why);
        route_.answer(path);
    }
    void forget_units() { near_.clear(); }
    SimState& sim() { return sim_; }

private:
    /// Is one of the units it heeds there? Looked up a block of ogrids at a time.
    bool occupied(Ogrid at) {
        constexpr i32 kBlock = 8;
        const u32 key = static_cast<u32>(at.z / kBlock) << 16 | static_cast<u32>(at.x / kBlock);
        auto [entry, first] = near_.try_emplace(key);
        Block& block = entry->second;
        if (first) {
            const f32 side = kBlock + std::max(body.size_x, body.size_z);
            block.units = obstacles_near(route_.unit_, sim_.entity_registry(),
                                         static_cast<f32>(at.x / kBlock * kBlock) + side * .5f,
                                         static_cast<f32>(at.z / kBlock * kBlock) + side * .5f,
                                         side * .70710678f, heed == Heed::All);
        }
        const u64 bit = u64{1} << (at.z % kBlock * kBlock + at.x % kBlock);
        if (!(block.asked & bit)) { // a search comes to most ogrids from several sides
            block.asked |= bit;
            if (std::any_of(block.units.begin(), block.units.end(),
                            [&](const Obstacle& o) { return obstacle_on(body, at, o); }))
                block.taken |= bit;
        }
        return block.taken & bit;
    }
    struct Block {
        std::vector<Obstacle> units;
        u64 asked = 0, taken = 0; ///< by the ogrid
    };

    Route& route_;
    SimState& sim_;
    std::unordered_map<u32, Block> near_; // looked up only
};

Route::Route(const Unit& unit) : unit_(unit) {}
Route::~Route() = default;
u32 Route::unit_id() const { return unit_.entity_id(); }

std::optional<Ogrid> Route::target() const {
    if (state_ != State::Following || target_ == at_) return std::nullopt;
    return target_;
}

void Route::go(SimState& sim, Ogrid goal) {
    if (active() && (next_goal_ ? *next_goal_ : goal_) == goal) return;
    if (behind()) stop(); // the way to a slot is not one to go on with meanwhile
    // A new place to go is a new start for everything that counts failures.
    retries_ = restarts_ = retry_in_ = stood_ = 0;
    blocked_at_ = {-1, -1};
    interrupted_ = heed_all_ = gave_up_ = false;
    start_in_ = 0;
    leave_formation();
    if (finder_ && finder_->queued() && finder_->fresh) {
        next_goal_ = goal; // it keeps its place in the queue
        return;
    }
    old_path_ = state_ == State::Following && !path_.empty();
    if (!old_path_) {
        path_.clear();
        state_ = State::Waiting;
    }
    goal_ = goal;
    at_ = unit_.footprint().origin(unit_.position().x, unit_.position().z);
    if (no_way_to(sim, goal)) return finish(false);
    request(sim, Heed::None);
}

bool Route::no_way_to(const SimState& sim, Ogrid goal) const {
    const map::Footprint body = unit_.footprint();
    return dead_end_.goal == goal && dead_end_.body == body &&
           dead_end_.from == body.origin(unit_.position().x, unit_.position().z) &&
           dead_end_.openings == sim.pathfinder()->openings() && dead_end_.bounds == bounds(sim, unit_);
}

void Route::go_behind(SimState&, Ogrid goal, u32 leader) {
    stop();
    at_ = target_ = unit_.footprint().origin(unit_.position().x, unit_.position().z);
    goal_ = goal;
    path_ = {cell(goal)};
    state_ = State::Following;
    progress_ = std::numeric_limits<f32>::infinity();
    in_formation_ = leader_waits_ = true;
    leader_ = leader;
}

void Route::wait_first(u32 ticks) {
    if (!active() || ticks == 0) return;
    if (finder_) finder_->cancel();
    next_goal_.reset();
    old_path_ = false;
    start_in_ = ticks;
    state_ = State::Waiting;
}

void Route::leave_formation() {
    in_formation_ = leader_waits_ = false;
    leader_ = 0;
    slot_.reset();
    lost_on_.reset();
}

void Route::own_way(SimState& sim) {
    slot_.reset();
    path_.clear();
    target_ = at_;
    state_ = State::Waiting;
    request(sim, Heed::None);
}

void Route::stop() {
    if (finder_) finder_->cancel();
    state_ = State::Idle;
    path_.clear();
    next_goal_.reset();
    old_path_ = interrupted_ = heed_all_ = gave_up_ = next_step_ = false;
    retries_ = restarts_ = retry_in_ = stood_ = 0;
    start_in_ = 0;
    told_ = {};
    leave_formation();
    target_ = at_;
}

void Route::finish(bool there) {
    stop();
    gave_up_ = !there;
}

bool Route::can_walk(SimState& sim, Ogrid from, Ogrid to) const {
    return sim.pathfinding_grid()->may_walk(unit_.footprint(), from, to);
}

bool Route::clear_between(SimState& sim, Ogrid from, Ogrid to) const {
    const map::Footprint body = unit_.footprint();
    if (from == to)
        return !surface_footprint_occupied(unit_, sim.entity_registry(), middle(body, to, unit_), heed_all_);
    return !surface_way_occupied(unit_, sim.entity_registry(), middle(body, from, unit_),
                                 middle(body, to, unit_), heed_all_);
}

bool Route::clear_way_to(SimState& sim, Ogrid to) const {
    return !surface_way_occupied(unit_, sim.entity_registry(), unit_.position(),
                                 middle(unit_.footprint(), to, unit_), heed_all_) &&
           clear_between(sim, to, to);
}

map::PathRect Route::bounds(const SimState& sim, const Unit& unit) {
    if (!sim.confined_to_play(unit.army())) return {}; // +0x74 in 0x005b1150
    const map::Footprint body = unit.footprint();
    const i32 margin = std::max(body.size_x, body.size_z);
    const map::PathRect inside{static_cast<i32>(sim.playable_x0()) + margin,
                               static_cast<i32>(sim.playable_z0()) + margin,
                               static_cast<i32>(sim.playable_x1()) - margin,
                               static_cast<i32>(sim.playable_z1()) - margin};
    const auto& p = unit.position();
    if (p.x >= inside.x0 && p.z >= inside.z0 && p.x <= inside.x1 && p.z <= inside.z1) return inside;
    return {};
}

void Route::ask(SimState& sim, Ogrid goal, Heed heed) {
    auto& grid = *sim.pathfinding_grid();
    auto& pathfinder = *sim.pathfinder();
    const map::Footprint body = unit_.footprint();
    map::ClusterMap& clusters = pathfinder.clusters(body);
    if (!finder_) finder_ = std::make_unique<Finder>(*this, sim, clusters);
    finder_->cancel();
    finder_->set_clusters(clusters);
    finder_->body = body;
    finder_->heed = heed;
    finder_->start_open = grid.may_stand(body, at_);
    finder_->forget_units();
    const auto on_map = [&](Ogrid o) {
        return Ogrid{std::clamp(o.x, 0, static_cast<i32>(grid.grid_width()) - 1),
                     std::clamp(o.z, 0, static_cast<i32>(grid.grid_height()) - 1)};
    };
    const Ogrid to = on_map(goal);
    finder_->start = cell(on_map(at_));
    finder_->goal = {to.x, to.z, to.x + 1, to.z + 1};
    if (heed == Heed::None) finder_->repath_rects.clear();
    else finder_->note_repath();
    finder_->bounds = bounds(sim, unit_);
    finder_->step_limit = pathfinder.step_limit(body, to);
    ++requests_;
    pathfinder.queue(unit_.army()).add(*finder_);
}

void Route::request(SimState& sim, Heed heed) {
    start_clear_ = sim.pathfinding_grid()->may_stand(unit_.footprint(), at_) && clear_way_to(sim, at_);
    next_step_ = interrupted_ = false;
    retry_in_ = 0;
    ask(sim, goal_, heed);
    finder_->fresh = true;
}

void Route::repath(SimState& sim, Heed heed) {
    if (!path_.empty() && ogrid(path_.front()) == at_) drop(1);
    if (path_.empty()) return finish(at_ == goal_);
    // From here to the first entry it could stand on that is not beside it.
    while (path_.size() > 1) {
        const Ogrid first = ogrid(path_.front());
        if (can_walk(sim, first, first) && clear_between(sim, first, first) && steps(first, at_) > 1)
            break;
        drop(1);
    }
    start_clear_ = sim.pathfinding_grid()->may_stand(unit_.footprint(), at_) && clear_way_to(sim, at_);
    // The state Attacking (FAF 0x005aedc9), which is an attack task's.
    if (unit_.attacked()) heed = Heed::All;
    if (heed == Heed::All) heed_all_ = true;
    next_step_ = false;
    retry_in_ = 0;
    state_ = State::Repathing;
    ask(sim, ogrid(path_.front()), heed);
    finder_->fresh = false;
}

void Route::answer(const std::vector<PathCell>& found) {
    const auto follow = [&] {
        state_ = State::Following;
        retry_in_ = 0;
        progress_ = std::numeric_limits<f32>::infinity();
    };
    answer_ = found;
    ++answers_;
    if (finder_->fresh) {
        path_ = found;
        old_path_ = false;
        const Ogrid goal = goal_;
        gave_up_ = path_.empty() || ogrid(path_.back()) != goal;
        if (gave_up_ && finder_->heed == Heed::None && path_.size() <= 1)
            dead_end_ = {finder_->body, ogrid(finder_->start), goal, finder_->bounds,
                         finder_->sim().pathfinder()->openings()};
        // The goal closes the path even if the way ends short of it: who gets as
        // far as he can looks for the rest from there (0x005af2bf..0x005af314).
        if (gave_up_ && finder_->sim().pathfinding_grid()->may_stand(finder_->body, goal))
            path_.push_back(cell(goal));
        if (path_.empty()) return finish(false);
        follow();
        if (next_goal_) {
            goal_ = *next_goal_;
            next_goal_.reset();
            old_path_ = true;
            gave_up_ = false;
            at_ = finder_->body.origin(unit_.position().x, unit_.position().z);
            request(finder_->sim(), Heed::None);
        }
        return;
    }
    if (path_.empty()) return finish(false);
    const auto try_later = [&] {
        ++retries_;
        retry_in_ = kRetryTicks;
    };
    if (found.empty()) {
        if (retries_ < kRetries) return try_later();
        if (++restarts_ >= kRestarts) return finish(false);
        retries_ = 0;
        return request(finder_->sim(), Heed::Standing);
    }
    auto end = found.end();
    if (found.back() == path_.front()) {
        retries_ = 0;
        blocked_at_ = {-1, -1};
        --end; // the path has it already
    } else if (found.size() <= 2) {
        // Not a step nearer. Wait for whoever stands there, but not for a wall.
        const Ogrid first = ogrid(path_.front());
        SimState& sim = finder_->sim();
        if (!can_walk(sim, first, first) || !clear_between(sim, first, first)) {
            if (retries_ < kRetries) return try_later();
            return finish(false);
        }
        if (blocked_at_ == first) return finish(false);
        blocked_at_ = first;
    }
    path_.insert(path_.begin(), found.begin(), end);
    follow();
}

void Route::drop(size_t entries) {
    path_.erase(path_.begin(), path_.begin() + static_cast<std::ptrdiff_t>(std::min(entries, path_.size())));
}

void Route::set_target(size_t entry) {
    drop(entry);
    target_ = ogrid(path_.front());
    state_ = State::Following;
    retry_in_ = 0;
    next_step_ = steps(at_, target_) <= 1;
}

int Route::straight_run(SimState& sim) {
    // Entries that follow each other in one direction, step by step, and that
    // it can go straight to: the furthest of those needs no search.
    if (path_.empty()) return 0;
    if (path_.size() > 1 && ogrid(path_.front()) == at_) drop(1);
    const auto reachable = [&](Ogrid to) { return can_walk(sim, at_, to) && clear_way_to(sim, to); };
    Ogrid here = ogrid(path_.front());
    const Ogrid step{here.x - at_.x, here.z - at_.z};
    if (std::abs(step.x) > 1 || std::abs(step.z) > 1 || !reachable(here)) return 0;
    int run = 0;
    while (static_cast<size_t>(run) + 1 < path_.size()) {
        const Ogrid next = ogrid(path_[static_cast<size_t>(run) + 1]);
        if (Ogrid{next.x - here.x, next.z - here.z} != step || !reachable(next)) break;
        here = next;
        ++run;
    }
    return run;
}

bool Route::skip_ahead(SimState& sim) {
    const int first = start_clear_ ? std::max(0, straight_run(sim)) : 0;
    const int size = static_cast<int>(path_.size());
    const int last = std::min(size - 1, start_clear_ ? std::max(kLookEntries, first) : 1);
    // FAF's script makes this limit so large that it never applies.
    const f32 reach = sim.navigator_personal_pos_max_distance();
    for (int i = last; i >= first; --i) {
        const Ogrid entry = ogrid(path_[static_cast<size_t>(i)]);
        if (reach <= distance(entry, at_) && i != first) continue;
        // Whether somebody stands there first: the ground is asked ogrid by ogrid.
        const bool clear =
            (steps(entry, at_) > 1 ? clear_way_to(sim, entry) : clear_between(sim, entry, entry)) &&
            can_walk(sim, at_, entry);
        if (clear) start_clear_ = true;
        else if (start_clear_ || interrupted_) continue;
        if (i == 0 && last > first &&
            !clear_between(sim, entry, ogrid(path_[1])) && distance(entry, at_) < kPassNear) {
            drop(1);
            return false;
        }
        if (i == 0 && stood_ > kStoodTooLong) return false;
        set_target(static_cast<size_t>(i));
        heed_all_ = false;
        return true;
    }
    if (heed_all_ && last > 0) {
        set_target(0);
        heed_all_ = false;
        return true;
    }
    if (first > 1) drop(static_cast<size_t>(first) - 1);
    return false;
}

bool Route::to_slot(SimState& sim) {
    if (told_.leader == 0 || !told_.slot) { // there is no formation any more
        const bool lost = slot_ || leader_waits_;
        leave_formation();
        if (lost) own_way(sim);
        return lost;
    }
    const bool changed = told_.leader != leader_;
    leader_ = told_.leader;
    if (!behind()) { // it leads
        leader_waits_ = false;
        if (changed) own_way(sim);
        return changed;
    }
    leader_waits_ = told_.leader_waits;
    if (leader_waits_) {
        target_ = at_;
        return true;
    }
    const u32 tick = sim.tick_count();
    if (slot_ && tick % kLookEveryInFormation != unit_.entity_id() % kLookEveryInFormation) return true;
    const map::Footprint body = unit_.footprint();
    const Vector3 slot = *told_.slot;
    const Ogrid there = body.origin(slot.x, slot.z);
    if (there == target_) {
        slot_ = slot;
        return true;
    }
    const f32 left = distance(there, at_);
    Ogrid end = there;
    if (left > kSlotLook)
        end = {at_.x + static_cast<i32>(static_cast<f32>(there.x - at_.x) * kSlotLook / left),
               at_.z + static_cast<i32>(static_cast<f32>(there.z - at_.z) * kSlotLook / left)};
    if (sim.on_army_ground(unit_.army(), slot, 1) && can_walk(sim, at_, end) && clear_way_to(sim, end)) {
        progress_ = left * .5f;
        target_ = there;
        slot_ = slot;
        state_ = State::Following;
        next_step_ = false;
        path_ = {cell(goal_)};
        return true;
    }
    lost_on_ = tick;
    // A way of its own that it is still on is kept.
    if (!slot_ && path_.size() != 1) return false;
    own_way(sim);
    return true;
}

void Route::update(SimState& sim) {
    if (!active()) return;
    const map::Footprint body = unit_.footprint();
    const auto& position = unit_.position();
    at_ = body.origin(position.x, position.z);
    if (start_in_ > 0) {
        target_ = at_;
        if (--start_in_ > 0) return;
        if (!behind()) return request(sim, Heed::None);
        state_ = State::Following;
    }
    if (retry_in_ > 0) {
        if (--retry_in_ == 0) repath(sim, Heed::Standing);
        return;
    }
    while (path_.size() > 1) {
        const Ogrid second = ogrid(path_[1]);
        if (distance(ogrid(path_[0]), at_) < distance(second, at_) || !clear_way_to(sim, second)) break;
        drop(1);
    }
    if (state_ != State::Following || path_.empty()) return;
    if (at_ == ogrid(path_.back())) {
        target_ = at_;
        if (!old_path_) finish(at_ == goal_);
        return;
    }
    // A submarine that dived or came up stands by another rule now (0x005ae4ce).
    if (!old_path_ && finder_ && !behind() && finder_->body != body) return repath(sim, Heed::Standing);

    bool blocked = interrupted_;
    const f32 left = distance(target_, at_);
    const u32 tick = sim.tick_count();
    const u32 every = behind() ? kLookEveryInFormation : kLookEvery;
    if (target_ != at_ && !leader_waits_ && !next_step_ && !blocked &&
        tick % every == unit_.entity_id() % every &&
        sim.pathfinding_grid()->may_stand(body, at_)) {
        const f32 look = Navigator::look_ahead(unit_);
        Ogrid end = target_;
        if (left > look)
            end = {at_.x + static_cast<i32>(static_cast<f32>(target_.x - at_.x) * look / left),
                   at_.z + static_cast<i32>(static_cast<f32>(target_.z - at_.z) * look / left)};
        // What turns in a wide arc looks for a short cut as it goes along.
        blocked = !can_walk(sim, at_, end) || !clear_between(sim, at_, end) ||
                  (unit_.turn_radius() > unit_.surface_turn_rate_degrees() && tick > last_look_ + 10);
    }

    if (in_formation_ && !blocked && (!lost_on_ || tick > *lost_on_ + kLostTicks) && to_slot(sim)) return;
    if (leader_waits_) return;

    // Ours, not the original's (exe 0x005b55d2): what turns on the spot is not standing.
    // Vanilla's Tempest needs sixty ticks for that, and its order would end.
    const auto& q = unit_.orientation();
    const std::array<f32, 4> orientation{q.x, q.y, q.z, q.w};
    const bool turns = unit_.rotate_on_spot() && orientation != last_orientation_;
    const bool stood = position.x == last_position_.x && position.y == last_position_.y &&
                       position.z == last_position_.z && !turns && !unit_.immobile();
    last_position_ = position;
    last_orientation_ = orientation;
    stood_ = stood ? stood_ + 1 : 0;
    if (progress_ < left && !blocked && stood_ <= kStoodTooLong) return;

    last_look_ = tick;
    const Ogrid target = target_;
    if (skip_ahead(sim)) {
        progress_ = distance(target_, at_) * .5f;
        interrupted_ = false;
        slot_.reset();
        return;
    }
    if (old_path_) { // the new one is on its way
        target_ = at_;
        return;
    }
    // Three seconds on one spot: the order is over (0x005aebb9). MohoEngine.dll
    // looks for another way here, and goes on doing so.
    if (stood_ > kStoodTooLong) return finish(false);
    if (interrupted_) {
        interrupted_ = false;
        return repath(sim, Heed::All);
    }
    // Somebody stands on the goal: give him time to go. As in the original, the
    // ogrid's corner is taken for the body's middle, so that the ogrid asked
    // about may be the one before (0x005aec25..0x005aec4b).
    if (ogrid(path_.back()) == target && !unit_.has_unit_state("WaitingForTransport") &&
        surface_footprint_occupied(unit_, sim.entity_registry(),
                                   {static_cast<f32>(target.x), 0, static_cast<f32>(target.z)}, false)) {
        retry_in_ = kRetryTicks;
        return;
    }
    repath(sim, Heed::Standing);
}

} // namespace osc::sim
