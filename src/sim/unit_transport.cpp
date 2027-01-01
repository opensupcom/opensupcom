// Transports: loading, unloading, what hangs on them, and the orders for it.
//
// Addresses without a file are SupremeCommander.exe; "DLL" is MohoEngine.dll,
// whose same functions are easier to read. Units of time are sim ticks.

#include "core/game_profile.hpp"
#include "core/maths.h"
#include "lua/sim_bindings.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/terrain.hpp"
#include "sim/army_brain.hpp"
#include "sim/bone_data.hpp"
#include "sim/entity_registry.hpp"
#include "sim/route.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <spdlog/spdlog.h>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace osc::sim {
namespace {

constexpr int kOver = -1; // a step's answer: the task is done

Unit* unit_by_id(const EntityRegistry& registry, u32 id) {
    auto* e = id ? registry.find(id) : nullptr;
    return e && e->is_unit() && !e->destroyed() ? static_cast<Unit*>(e) : nullptr;
}

Unit* live_unit(const EntityRegistry& registry, u32 id) {
    auto* u = unit_by_id(registry, id);
    return u && !u->is_killed() ? u : nullptr;
}

/// It carries out the same order: one that was given to several units together.
bool has_same_order(const Unit& unit, const UnitCommand& cmd) {
    if (unit.command_queue().empty()) return false;
    const auto& theirs = unit.command_queue().front();
    if (cmd.shared || theirs.shared) return cmd.shared == theirs.shared;
    return theirs.type == cmd.type && theirs.target_id == cmd.target_id;
}

/// It has that order, in front or behind others. Who drops an order is no longer one
/// of those it was given to (CUnitCommand's unit set).
bool still_has_order(const Unit& unit, const UnitCommand& cmd) {
    const auto& queue = unit.command_queue();
    return std::any_of(queue.begin(), queue.end(), [&](const UnitCommand& theirs) {
        return cmd.shared ? theirs.shared == cmd.shared
                          : theirs.type == cmd.type && theirs.target_id == cmd.target_id;
    });
}

Vector3 along(const Vector3& from, const Vector3& to) {
    const f32 x = to.x - from.x, z = to.z - from.z, d = maths::length(x, z);
    return d > 1e-6f ? Vector3{x / d, 0, z / d} : Vector3{};
}

f32 ground_distance(const Vector3& a, const Vector3& b) { return maths::length(a.x - b.x, a.z - b.z); }

/// A method of the army's brain without arguments, if the script has it.
void tell_brain(lua_State* L, SimState* sim, i32 army, const char* method) {
    const auto* brain = sim ? sim->get_army(army) : nullptr;
    if (!L || !brain || brain->lua_table_ref() < 0) return;
    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, brain->lua_table_ref());
    lua_pushstring(L, method);
    lua_gettable(L, -2);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, -2);
        if (lua_pcall(L, 1, 0, 0) != 0) spdlog::warn("{} error: {}", method, lua_tostring(L, -1));
    }
    lua_settop(L, top);
}

/// `self:method(<unit>, <bone>)`, for the script of `self`.
void tell_of_unit_and_bone(lua_State* L, const Unit& self, const char* method, const Unit& unit, i32 bone) {
    if (!L || self.lua_table_ref() < 0 || unit.lua_table_ref() < 0) return;
    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, self.lua_table_ref());
    lua_pushstring(L, method);
    lua_gettable(L, -2);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, -2);
        lua_rawgeti(L, LUA_REGISTRYINDEX, unit.lua_table_ref());
        lua_pushnumber(L, bone);
        if (lua_pcall(L, 3, 0, 0) != 0) spdlog::warn("{} error: {}", method, lua_tostring(L, -1));
    }
    lua_settop(L, top);
}

Quaternion looking_along(const Vector3& way) {
    return way.x == 0 && way.z == 0 ? Quaternion{} : euler_to_quat(maths::atan2(way.x, way.z), 0, 0);
}

Quaternion conjugate(const Quaternion& q) { return {-q.x, -q.y, -q.z, q.w}; }

Quaternion blend(Quaternion a, const Quaternion& b, f32 t) {
    f32 d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (d < 0) {
        a = {-a.x, -a.y, -a.z, -a.w};
        d = -d;
    }
    f32 wa = 1 - t, wb = t;
    if (d < 0.9999f) {
        const f32 angle = maths::acos(d), s = maths::sin(angle);
        wa = maths::sin(wa * angle) / s;
        wb = maths::sin(wb * angle) / s;
    }
    const Quaternion q{a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb};
    const f32 n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return n > 0 ? Quaternion{q.x / n, q.y / n, q.z / n, q.w / n} : Quaternion{};
}

} // namespace

bool Unit::progress_transport_order(const UnitCommand& cmd, SimContext& ctx) {
    if (task_.work != Work::Transport || task_.order != cmd.queue_serial) {
        begin_task(Work::Transport, cmd.target_id, ctx.L, ctx.registry, ctx.pathfinding_grid);
        if (!is_current_order(cmd)) return true; // settle_task ends it
        begin_transport_order(cmd, ctx);
    }
    // A step may answer "go on at once" a few times in a row, never without end.
    for (int turn = 0; turn < 16; ++turn) {
        auto& now = transport_order_;
        // A script it told something may have taken the order away.
        if (now.order != cmd.queue_serial || !is_current_order(cmd)) return true;
        if (now.rest > 0) {
            --now.rest;
            return true;
        }
        if (now.going) {
            // One on foot is fetched as soon as a transport has a place for it.
            const bool fetched = now.assist && !now.load && !now.unload && !now.board && reserved_transport_ != 0;
            if (!fetched && go_on()) return true;
            now.going = false;
            landing_claim_.reset();
        }
        const int next = now.load     ? load_step(*now.load, cmd, ctx)
                         : now.unload ? unload_step(*now.unload, ctx)
                         : now.board  ? board_step(*now.board, cmd, ctx)
                         : now.ferry  ? ferry_step(*now.ferry, cmd, ctx)
                         : now.queue  ? ferry_queue_step(*now.queue, ctx)
                         : now.assist ? assist_step(*now.assist, cmd, ctx)
                                      : kOver;
        if (next == 0) continue;
        if (next > 0) {
            transport_order_.rest = next - 1;
            return true;
        }
        // What had it done goes on with its own next step.
        if (now.load) end_load(ctx.L, ctx.registry);
        else if (now.unload) end_unload();
        else if (now.board) end_board(ctx.L, ctx.registry);
        else break;
        if (!now.ferry && !now.queue && !now.assist) break;
    }
    if (!is_current_order(cmd)) return true;
    end_task(ctx.L, ctx.registry, ctx.pathfinding_grid);
    return !is_current_order(cmd);
}

void Unit::begin_transport_order(const UnitCommand& cmd, SimContext& ctx) {
    transport_order_.order = cmd.queue_serial;
    const std::vector<u32> together = cmd.shared ? cmd.shared->units : std::vector<u32>{};
    const bool target_is_me = cmd.target_id == entity_id();
    switch (cmd.type) {
    case CommandType::TransportLoad: {
        // What waits at a ferry's beacon, or at a factory whose transports go on
        // from there, waits for a transport to come (DLL 0x101f4a50).
        const auto* target = ctx.registry.find(cmd.target_id);
        const bool at_a_ferry = target && (target->has_category("FERRYBEACON") ||
                                           (target->has_category("FACTORY") &&
                                            !target->has_category("AIRSTAGINGPLATFORM") &&
                                            !target->has_category("TELEPORTATION")));
        if (at_a_ferry) begin_ferry_queue(cmd.target_id, ctx);
        else if (target_is_me) begin_load(together, ctx);
        else begin_board(cmd.target_id, ctx);
        break;
    }
    case CommandType::TransportReverseLoad: // DLL 0x101f4f36
        if (!target_is_me) {
            begin_load({cmd.target_id}, ctx);
        } else if (auto t = std::find_if(together.begin(), together.end(), [&](u32 id) { return id != entity_id(); });
                   t != together.end()) {
            begin_board(*t, ctx);
        }
        break;
    case CommandType::TransportUnload:
    case CommandType::TransportUnloadSpecific:
        if (has_transport_controller()) {
            // At a unit: where that is by now, and nowhere if it is gone (0x005e9560).
            const auto* at = ctx.registry.find(cmd.target_id);
            if (at || !cmd.target_id) begin_unload(at ? at->position() : cmd.target_pos, together, ctx);
        }
        break;
    case CommandType::Ferry: begin_ferry(cmd, ctx); break;
    case CommandType::AssistMove:
        transport_order_.assist.emplace();
        if (has_transport_controller()) transport_order_.assist->step = AssistTask::Step::Begin;
        set_unit_state("AssistMoving", has_transport_controller());
        break;
    default: break;
    }
}

void Unit::end_transport_order(lua_State* L, EntityRegistry& registry) {
    if (transport_order_.load) end_load(L, registry);
    if (transport_order_.unload) end_unload();
    if (transport_order_.board) end_board(L, registry);
    if (transport_order_.ferry) {
        navigator_.abort_move();
        navigator_.set_speed_through_goal(false);
        set_unit_state("ForceSpeedThrough", false);
        set_unit_state("Ferrying", false);
    }
    if (transport_order_.queue) {
        set_focus_entity_id(0);
        set_unit_state("WaitForFerry", false);
    }
    if (transport_order_.assist && has_unit_state("AssistMoving")) {
        set_unit_state("AssistMoving", false);
        // What it still carries has nothing more to do (DLL 0x101dd1a9).
        for (u32 id : std::vector<u32>(cargo_ids_))
            if (auto* u = live_unit(registry, id)) u->drop_commands(registry, L, nullptr, "AssistMove");
    }
    transport_order_ = {};
    landing_claim_.reset();
}

/// Where it can come down: a square of its longer side on level ground that
/// nobody stands on or has claimed, and over water the water too (0x00632250 with
/// the footprint of DLL 0x10215562..0x10215628).
std::optional<Vector3> Unit::place_to_land(const Vector3& near, const SimContext& ctx) const {
    PlaceSearch how;
    map::Footprint body = footprint();
    body.size_x = body.size_z = std::max(body.size_x, body.size_z);
    body.caps = static_cast<u8>((body.caps & ~map::kLayerAir) | map::kLayerLand);
    if (ctx.terrain && ctx.terrain->has_water() &&
        has_category(faf_landing_on_water_by_category() ? "CANLANDONWATER" : "TRANSPORTATION") &&
        ctx.terrain->water_elevation() > ctx.terrain->get_terrain_height(near.x, near.z))
        body.caps |= map::kLayerWater;
    how.body = body;
    how.step = 2 * body.size_x;
    return place_beside(*this, near, GroundRect{}, ctx, how);
}

/// To there and down, as a task of its own (CUnitMoveTask, exe 0x0061ec40).
void Unit::go_down_at(const Vector3& near, const Vector3& facing, SimContext& ctx) {
    const Vector3 place = place_to_land(near, ctx).value_or(near);
    const map::Footprint body = footprint();
    landing_claim_ = body.rect(body.origin(place.x, place.z));
    navigator_.land_at(place, facing);
    transport_order_.going = true;
}

/// Whether the scripts have given somebody to two transports, or have taken from this one the
/// order that it still stands at, or it does not get on with this one's orders by our fault, is
/// asked of the log (tests/data/shipped-script-faults.tsv). Nobody leaves an order to board because
/// the transport has another one by now (exe 0x0060683a to 0x0060685d).
static void tell_whom_it_waits_for(const Unit& transport, const Unit& unit) {
    const auto& first = unit.command_queue().front();
    const bool boards = first.type == CommandType::TransportLoad;
    const char* taken_by = first.shared ? first.shared->taken_by : nullptr;
    spdlog::debug("Transport: #{} of army {} waits for #{}, which {}", transport.entity_id(), transport.army(),
                  unit.entity_id(),
                  !boards ? "has something else to do first"
                  : first.target_id != transport.entity_id() ? fmt::format("is to board #{} first", first.target_id)
                  : taken_by ? fmt::format("is still at an order to board it that {} took from it", taken_by)
                             : "is still at an older order to board it");
}

void Unit::begin_load(std::vector<u32> units, SimContext& ctx) {
    transport_order_.load.emplace();
    std::erase(units, entity_id());
    transport_order_.load->asked = std::move(units);
    set_unit_state("TransportLoading", true);
    call_lua_method(ctx.L, "OnStartTransportLoading");
}

void Unit::end_load(lua_State* L, EntityRegistry& registry) {
    const LoadTask task = std::move(*transport_order_.load);
    transport_order_.load.reset();
    set_unit_state("TransportLoading", false);
    set_unit_state("HoldingPattern", false);
    landing_claim_.reset();
    pickup_ = {};
    for (u32 id : task.taken)
        if (auto* u = unit_by_id(registry, id); u && u->reserved_transport_ == entity_id())
            u->release_transport_reservation(registry);
    call_lua_method(L, "OnStopTransportLoading");
    if (task.done) return;
    call_lua_method(L, "OnTransportAborted");
    // Who is still on the way to it stops there (0x0062b82d), and hears of it at once, so that
    // it finds the transport no longer loading. One that walked on would still be on this order
    // when the next one comes, and the transport would wait for it for ever.
    for (u32 id : task.taken) {
        auto* u = unit_by_id(registry, id);
        if (!u || u->transport_id() == entity_id()) continue;
        u->navigator_.abort_move();
        u->transport_order_.going = false;
    }
}

int Unit::load_step(LoadTask& task, const UnitCommand& cmd, SimContext& ctx) {
    using Step = LoadTask::Step;
    switch (task.step) {
    case Step::Gather: {
        // It waits until everybody who is to come along has got to this order.
        if (!transport_order_.ferry && !transport_order_.assist) {
            set_unit_state("HoldingPattern", true);
            std::erase_if(task.asked, [&](u32 id) {
                const auto* u = live_unit(ctx.registry, id);
                return !u || !still_has_order(*u, cmd);
            });
            for (u32 id : task.asked) {
                const auto* u = live_unit(ctx.registry, id);
                if (!u || u->is_being_built() || u->is_loaded() || has_same_order(*u, cmd)) continue;
                if (++task.gathering % 100 == 50) tell_whom_it_waits_for(*this, *u);
                return 1;
            }
            set_unit_state("HoldingPattern", false);
        }
        task.step = Step::Fly;
        give_places(task, ctx); // the brain may answer by taking the order away
        return 0;
    }
    case Step::Fly:
        task.step = Step::There;
        if (task.taken.empty()) return 1;
        call_lua_method(ctx.L, "OnTransportOrdered");
        if (!is_current_order(cmd)) return 1; // and so may the script
        // On the ground already and not far from them: they come to it.
        if (layer() == "Air" || ground_distance(position(), pickup_.at) > guard_scan_radius_)
            go_down_at(pickup_.at, pickup_.facing, ctx);
        return 1;
    case Step::There:
        pickup_.ready = true;
        task.step = Step::Wait;
        return 1;
    case Step::Wait: {
        constexpr i32 kPatience = 300; // 0x0062c7f8
        std::erase_if(pickup_.units, [&](u32 id) { return !live_unit(ctx.registry, id); });
        if (++task.waited <= kPatience && !pickup_.units.empty()) return 1;
        task.done = task.waited <= kPatience;
        return kOver;
    }
    }
    return kOver;
}

/// Who comes along: the nearest first, each to a bone of its class that is free.
/// The transport comes down in the middle of them (exe 0x0062bbe0, DLL 0x1020ef50).
void Unit::give_places(LoadTask& task, SimContext& ctx) {
    std::vector<std::pair<f32, u32>> near;
    for (u32 id : task.asked) {
        const auto* u = live_unit(ctx.registry, id);
        if (!u || u->is_loaded() || u->has_unit_state("WaitingForTransport")) continue;
        const auto &a = position(), &b = u->position();
        const f32 x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
        near.emplace_back(x * x + y * y + z * z, id);
    }
    std::sort(near.begin(), near.end()); // retail sorts by the distance alone
    pickup_ = {};
    Vector3 sum{};
    bool full = false;
    for (const auto& [distance, id] : near) {
        auto& u = *live_unit(ctx.registry, id);
        if (!could_carry(u, ctx.registry) || !u.reserve_transport_slot(*this, ctx.registry)) {
            full = true;
            continue;
        }
        sum = {sum.x + u.position().x, 0, sum.z + u.position().z};
        pickup_.units.push_back(id);
        std::erase(task.asked, id);
    }
    task.taken = pickup_.units;
    if (full && !transport_order_.assist && !transport_order_.ferry)
        tell_brain(ctx.L, ctx.sim, army(), "OnTransportFull");
    if (pickup_.units.empty()) return;
    const f32 share = 1.f / static_cast<f32>(pickup_.units.size());
    const Vector3 middle{sum.x * share, 0, sum.z * share};
    pickup_.at = place_to_land(middle, ctx).value_or(middle);
    // With one bone and one unit it looks where that looks (DLL 0x101d2ba1).
    const auto* only = pickup_.units.size() == 1 && attach_point_bone_count() == 1
                           ? live_unit(ctx.registry, pickup_.units.front()) : nullptr;
    pickup_.facing = only ? along({}, quat_rotate(only->orientation(), {0, 0, 1}))
                          : along(position(), pickup_.at);
}

void Unit::begin_board(u32 transport, SimContext&) {
    auto& task = transport_order_.board.emplace();
    task.transport = transport;
    if (transport_order_.queue) task.step = BoardTask::Step::Walk; // DLL 0x101eaeb3
    set_unit_state("TransportLoading", true);
}

void Unit::end_board(lua_State* L, EntityRegistry& registry) {
    const BoardTask task = *transport_order_.board;
    transport_order_.board.reset();
    set_unit_state("TransportLoading", false);
    set_unit_state("WaitingForTransport", false);
    if (task.aboard) return;
    // Whether the scripts leave somebody behind or we do is asked of the log
    // (tests/data/shipped-script-faults.tsv).
    if (!destroyed() && !is_killed())
        spdlog::debug("Transport: entity #{} of army {} is not aboard #{}: {}", entity_id(), army(),
                     task.transport, task.why);
    if (task.step == BoardTask::Step::Lift) {
        if (task.lift > 0) call_lua_method(L, "OnStopTransportBeamUp");
        set_unit_state("Teleporting", false);
        if (!destroyed() && !is_loaded()) drop_from_transport(registry, L); // DLL 0x101eafa6
    }
    if (auto* t = unit_by_id(registry, task.transport)) std::erase(t->pickup_.units, entity_id());
    if (reserved_transport_ == task.transport) release_transport_reservation(registry);
}

int Unit::board_step(BoardTask& task, const UnitCommand& cmd, SimContext& ctx) {
    using Step = BoardTask::Step;
    const auto give_up = [&](const char* why) {
        task.why = why;
        return kOver;
    };
    auto* transport = live_unit(ctx.registry, task.transport);
    if (!transport) return give_up("it is gone");
    if (is_loaded()) return give_up("it hangs on another");
    const bool loading = transport->has_unit_state("TransportLoading");
    if (task.step != Step::Call && !loading) return give_up("it does not load any more");
    const auto& pickup = transport->pickup_;
    const auto* bones = transport->bone_data();
    switch (task.step) {
    case Step::Call:
        if (!loading || transport->has_unit_state("HoldingPattern") ||
            !(has_same_order(*transport, cmd) || transport->has_unit_state("AssistMoving")))
            return 10;
        task.step = Step::Walk;
        return 3;
    case Step::Walk: {
        const auto mine = std::find(pickup.units.begin(), pickup.units.end(), entity_id());
        if (mine == pickup.units.end() || !bones) return give_up("it has no place for it");
        set_unit_state("WaitingForTransport", true);
        // Until it is there they stand twice as far apart as they will hang on it.
        Vector3 place = pickup.at;
        if (pickup.ready) {
            place = entity_bone_world_position(*transport, reserved_slot_.anchor);
        } else if (transport->attach_point_bone_count() != 1) {
            const Vector3 off = quat_rotate(looking_along(pickup.facing), bones->bone_offset(reserved_slot_.anchor));
            place = {pickup.at.x + 2 * off.x, 0, pickup.at.z + 2 * off.z};
        }
        navigator_.set_goal(place);
        transport_order_.going = true;
        task.step = Step::Wait;
        return 1;
    }
    case Step::Wait: {
        if (!pickup.ready) return 1;
        const auto body = transport->footprint();
        const Vector3 bone = entity_bone_world_position(*transport, reserved_slot_.anchor);
        if (ground_distance(position(), bone) <= 2.f * std::max(body.size_x, body.size_z)) {
            navigator_.abort_move();
            task.from = position();
            task.from_turn = orientation();
            task.step = Step::Lift;
            set_unit_state("Teleporting", true);
            tell_of_unit_and_bone(ctx.L, *this, "OnStartTransportBeamUp", *transport, reserved_slot_.anchor);
            return 1;
        }
        if (++task.tries > 5) return give_up("it came no nearer in five tries");
        task.step = Step::Walk;
        return 0;
    }
    case Step::Lift: {
        if (task.lift > 1) {
            const f32 way = 0.5f + 0.5f * maths::cos(task.lift * std::numbers::pi_v<f32> * 0.1f);
            Vector3 to = entity_bone_world_position(*transport, reserved_slot_.anchor);
            to.y -= blueprint_size().y;
            set_position({task.from.x + (to.x - task.from.x) * way, task.from.y + (to.y - task.from.y) * way,
                          task.from.z + (to.z - task.from.z) * way});
            set_orientation(blend(task.from_turn,
                                  entity_bone_world_orientation(*transport, reserved_slot_.anchor), way));
            task.lift -= 1;
            return 1;
        }
        set_unit_state("Teleporting", false);
        task.lift = 0; // the script has heard the beam stop
        call_lua_method(ctx.L, "OnStopTransportBeamUp");
        if (!is_current_order(cmd) || !transport_order_.board) return 1;
        if (reserved_transport_ != transport->entity_id()) return give_up("its place there is gone");
        task.aboard = true;
        std::erase(transport->pickup_.units, entity_id());
        attach_to_transport(transport, ctx.registry, ctx.L);
        return kOver;
    }
    }
    return kOver;
}

void Unit::begin_unload(const Vector3& at, const std::vector<u32>& units, SimContext& ctx) {
    auto& task = transport_order_.unload.emplace();
    task.at = at;
    for (u32 id : units) { // DLL 0x1020fdeb
        const auto* u = live_unit(ctx.registry, id);
        if (!u || id == entity_id() || !u->is_loaded()) continue;
        task.some = true;
        if (u->transport_id() == entity_id()) task.units.push_back(id);
    }
    set_unit_state("TransportUnloading", true);
}

void Unit::end_unload() {
    transport_order_.unload.reset();
    set_unit_state("TransportUnloading", false);
}

int Unit::unload_step(UnloadTask& task, SimContext& ctx) {
    using Step = UnloadTask::Step;
    std::erase_if(task.units, [&](u32 id) {
        const auto* u = unit_by_id(ctx.registry, id);
        return !u || u->transport_id() != entity_id();
    });
    if (cargo_ids_.empty() || (task.some && task.units.empty())) return kOver;
    // A carrier and a pad stay where they are (0x0062cf99); of the others only
    // what flies has a place to come down.
    const bool carrier = is_staging_platform() && has_category("CARRIER");
    switch (task.step) {
    case Step::Fly:
        if (carrier) navigator_.abort_move();
        if (layer() == "Sub" && motion_type() == "RULEUMT_SurfacingSub") { // 0x0062ced2, 0x0060c9c0
            begin_dive_or_surface(ctx.L);
            task.step = Step::Surface;
            return 1;
        }
        task.step = carrier ? Step::Send : Step::Drop;
        if (is_staging_platform() || !is_mobile()) return 0;
        if (is_air_unit()) {
            go_down_at(task.at, {}, ctx);
        } else {
            navigator_.set_goal(task.at);
            transport_order_.going = true;
        }
        return 1;
    case Step::Surface:
        if (layer() == "Sub") return 1;
        task.step = carrier ? Step::Send : Step::Drop;
        return 0;
    case Step::Drop: {
        task.step = Step::Over;
        if (is_air_transport()) {
            const auto chosen = task.units;
            if (!task.some) let_all_go(false, *ctx.sim, ctx.L);
            else for (u32 id : chosen) let_go(id, *ctx.sim, ctx.L);
            navigator_.rise();
            return 0;
        }
        const auto chosen = task.some ? task.units : cargo_ids_;
        const Vector3 at = task.at; // a script may end the task
        std::vector<u32> off_the_pad;
        for (u32 id : chosen) {
            detach_cargo(id, ctx.registry, ctx.L);
            if (auto* u = live_unit(ctx.registry, id); u && is_staging_platform() && !u->is_loaded())
                off_the_pad.push_back(id);
        }
        // What leaves a pad goes to the place, by one order (0x0062d4cc).
        send(*ctx.sim, off_the_pad, CommandType::Move, at);
        return 1;
    }
    case Step::Over: return 1;
    case Step::Send: {
        if (!task.some) task.units = cargo_ids_;
        task.some = true;
        std::sort(task.units.begin(), task.units.end()); // as every set of units is (0x005899a8)
        task.step = Step::Launch;
        // They are to keep watch there, by one order for all (0x0060dcb0), and have it before
        // they are out.
        send(*ctx.sim, std::vector<u32>(task.units), CommandType::Guard, Vector3(task.at));
        return 0;
    }
    case Step::Launch:
        launch_aircraft(task.units.front(), ++task.launched, ctx);
        return 2;
    }
    return kOver;
}

/// An order for all of them, in place of all they have. It is given as any other (exe 0x006f7d40).
void Unit::send(SimState& sim, const std::vector<u32>& units, CommandType type, const Vector3& at) {
    UnitCommand order;
    order.type = type;
    order.target_pos = at;
    if (!units.empty()) sim.carry_out(units, order, /*clear_existing=*/true);
}

/// Off one of the launch points, the `nth` of this order, at full speed (0x0060dd9a
/// to 0x0060dea4).
void Unit::launch_aircraft(u32 id, i32 nth, SimContext& ctx) {
    const auto points = launch_points();
    detach_cargo(id, ctx.registry, ctx.L);
    auto* u = live_unit(ctx.registry, id);
    if (!u || u->is_loaded()) return;
    if (!points.empty()) {
        const i32 bone = points[static_cast<size_t>(nth) % points.size()];
        u->set_position(entity_bone_world_position(*this, bone));
        u->set_orientation(entity_bone_world_orientation(*this, bone));
        u->snap_presentation_transform();
    }
    const Vector3 ahead = quat_rotate(u->orientation(), {0, 0, 1});
    const f32 speed = u->max_airspeed();
    u->set_velocity({ahead.x * speed, ahead.y * speed, ahead.z * speed});
    u->navigator_.thrown_into_the_air();
    if (u->layer() != "Air") u->set_layer_with_callback("Air", ctx.L);
}

/// Whether it may carry it at all, and has a bone for it.
bool Unit::could_carry(const Unit& cargo, const EntityRegistry& registry) const {
    if (cargo.has_category("COMMAND") && !has_category("CANTRANSPORTCOMMANDER")) return false;
    TransportSlot slot;
    return cargo.find_transport_slot(*this, registry, slot);
}

void Unit::begin_ferry(const UnitCommand& cmd, SimContext& ctx) {
    auto& task = transport_order_.ferry.emplace();
    set_unit_state("Ferrying", true);
    task.home = position();
    if (!cargo_ids_.empty()) task.step = FerryTask::Step::Out;
    if (!cmd.shared) return;
    // The first of them to get there puts up the beacon that stands for the order.
    if (!live_unit(ctx.registry, cmd.shared->beacon) && !beacon_name_.empty()) {
        const u64 order = cmd.queue_serial;
        const f32 y = ctx.sim->surface_height(cmd.target_pos.x, cmd.target_pos.z);
        const auto* made = lua::create_unit(ctx.L, beacon_name_.c_str(), army(), cmd.target_pos.x, y, cmd.target_pos.z);
        if (made) {
            cmd.shared->beacon = made->entity_id();
            ctx.sim->remember_ferry(cmd.shared);
            call_lua_method(ctx.L, "OnFerryPointSet");
        }
        if (transport_order_.order != order || !transport_order_.ferry) return;
    }
    transport_order_.ferry->beacon = cmd.shared->beacon;
}

/// Land units that wait at this beacon and have a place on us (DLL 0x101f90d0).
std::vector<u32> Unit::waiting_for_ferry(u32 beacon, SimContext& ctx) const {
    std::vector<u32> waiting;
    for (u32 id : ctx.registry.ordered_unit_ids(army())) {
        const auto* u = live_unit(ctx.registry, id);
        if (u && u->transport_order_.queue && u->transport_order_.queue->beacon == beacon && !u->is_being_built() &&
            u->has_category("LAND") && !u->is_loaded() && u->reserved_transport_ == 0 &&
            !u->has_unit_state("WaitingForTransport") && could_carry(*u, ctx.registry))
            waiting.push_back(id);
    }
    return waiting;
}

int Unit::ferry_step(FerryTask& task, const UnitCommand& cmd, SimContext& ctx) {
    using Step = FerryTask::Step;
    auto* beacon = live_unit(ctx.registry, task.beacon);
    if (!beacon) return kOver;
    // It stands where the order points, should that be moved.
    if (ground_distance(cmd.target_pos, beacon->position()) > 1)
        beacon->set_position({cmd.target_pos.x, ctx.sim->surface_height(cmd.target_pos.x, cmd.target_pos.z), cmd.target_pos.z});
    task.home = beacon->position();
    const i32 last = static_cast<i32>(command_queue_.size()) - 1;
    const auto point = [&](i32 i) { return command_queue_[static_cast<size_t>(std::clamp(i, 0, last))].target_pos; };
    // It does not slow down for a point on the way (0x101fa43f, 0x101fa475).
    const bool on_the_way = task.step == Step::Out || task.step == Step::Back;
    set_unit_state("ForceSpeedThrough", on_the_way);
    navigator_.set_speed_through_goal(on_the_way);
    switch (task.step) {
    case Step::PickUp:
        if (auto waiting = waiting_for_ferry(task.beacon, ctx); !waiting.empty()) {
            begin_load(std::move(waiting), ctx);
        } else if (!cargo_ids_.empty()) {
            task.point = 1;
            task.step = Step::Out;
        } else if (layer() == "Air") {
            go_down_at(task.home, {}, ctx);
        }
        return 10;
    case Step::Out:
        // As long as the one after it is a ferry's too, it flies on over it.
        if (task.point < last && command_queue_[static_cast<size_t>(task.point) + 1].type == CommandType::Ferry) {
            navigator_.set_goal(point(task.point));
            transport_order_.going = true;
            ++task.point;
        } else {
            task.step = Step::Unload;
        }
        return 1;
    case Step::Unload:
        task.point = std::clamp(task.point, 0, last);
        task.step = Step::Back;
        begin_unload(point(task.point), {}, ctx);
        return 1;
    case Step::Back:
        if (task.point > 0) {
            task.point = std::clamp(task.point - 1, 0, last);
            navigator_.set_goal(point(task.point));
            transport_order_.going = true;
        } else {
            task.step = Step::Home;
        }
        return 1;
    case Step::Home:
        task.step = Step::PickUp;
        if (layer() == "Land" && ground_distance(position(), task.home) <= air_destination_parameters_.start_turn_distance) return 1;
        if (waiting_for_ferry(task.beacon, ctx).empty()) {
            go_down_at(task.home, {}, ctx);
        } else {
            navigator_.set_goal(task.home);
            transport_order_.going = true;
        }
        return 1;
    }
    return kOver;
}

void Unit::begin_ferry_queue(u32 beacon, SimContext& ctx) {
    transport_order_.queue.emplace().beacon = beacon;
    set_unit_state("WaitForFerry", true);
    set_focus_entity_id(beacon);
    call_lua_method(ctx.L, "OnAssignedFocusEntity");
}

int Unit::ferry_queue_step(FerryQueueTask& task, SimContext& ctx) {
    using Step = FerryQueueTask::Step;
    const auto* beacon = live_unit(ctx.registry, task.beacon);
    if (!beacon) return kOver;
    switch (task.step) {
    case Step::Go: {
        const Vector3 site = beacon->position();
        const Vector3 place = place_beside(*this, site, read_skirt(ctx.L, beacon->blueprint_id()).at(site.x, site.z), ctx).value_or(site);
        const map::Footprint body = footprint();
        landing_claim_ = body.rect(body.origin(place.x, place.z));
        navigator_.set_goal(place);
        transport_order_.going = true;
        task.step = Step::There;
        return 1;
    }
    case Step::There:
        landing_claim_.reset();
        task.step = Step::Wait;
        return 0;
    case Step::Wait: {
        const auto* t = is_loaded() ? nullptr : live_unit(ctx.registry, reserved_transport_);
        if (!t || !t->has_category("TRANSPORTATION")) return 10;
        begin_board(reserved_transport_, ctx);
        task.step = Step::Aboard;
        return 1;
    }
    case Step::Aboard: return is_loaded() ? 10 : kOver;
    }
    return kOver;
}

/// CUnitRefuel (DLL 0x1020c140, 0x1020b560): to the pad and round it until there is a
/// place, down, and off again with full tanks and whole.
bool Unit::progress_dock(const UnitCommand& cmd, SimContext& ctx) {
    auto* pad = live_unit(ctx.registry, cmd.target_id);
    if (!pad || !is_air_unit() || !pad->has_transport_controller() || !pad->has_category("AIRSTAGINGPLATFORM") ||
        pad->army() != army() || is_loaded())
        return false;
    if (start_staging_on(*pad, ctx)) return true;
    if (!is_current_order(cmd)) return true;
    if (!navigator_.is_moving() || navigator_.goal().x != pad->position().x || navigator_.goal().z != pad->position().z)
        navigator_.set_goal(pad->position());
    go_on();
    return true;
}

/// Those with this order who would come later on foot than with us, near the one who
/// gains most (DLL 0x101dd460, 0x101dd280).
std::vector<u32> Unit::late_on_foot(const UnitCommand& cmd, SimContext& ctx, bool& ask_again) const {
    struct Late { u32 id; Vector3 at; };
    std::vector<Late> late;
    ask_again = false;
    Vector3 middle{};
    f32 most = 0;
    for (u32 id : ctx.registry.ordered_unit_ids(army())) {
        const auto* u = live_unit(ctx.registry, id);
        if (!u || u == this || u->is_being_built() || u->max_speed() <= 0 || !u->has_category("LAND") ||
            !u->has_category("MOBILE") || !has_same_order(*u, cmd) || u->is_loaded() ||
            u->reserved_transport_ != 0 || u->has_unit_state("TransportLoading") || !could_carry(*u, ctx.registry))
            continue;
        // It does not know its way yet: ask again when it does.
        const auto* route = u->navigator_.route();
        if (route && route->thinking()) {
            ask_again = true;
            continue;
        }
        const f32 left = ground_distance(u->position(), cmd.target_pos);
        const f32 away = ground_distance(u->position(), position());
        const f32 ours = max_airspeed_ > 0 ? max_airspeed_ : max_speed(), theirs = u->max_speed();
        if (ours < 0.001f || theirs < 0.001f) continue;
        const f32 flight = (away + left) / ours + 5;
        const f32 by_air = flight + (layer() == "Air" || away > guard_scan_radius_ ? 4 : away / theirs);
        if (left / theirs <= by_air && !(route && route->gave_up())) continue;
        late.push_back({id, u->position()});
        if (const f32 gain = left - away * 0.33f; gain > most) {
            most = gain;
            middle = u->position();
        }
    }
    std::vector<u32> taken;
    if (most > 0)
        for (const auto& l : late)
            if (ground_distance(l.at, middle) < guard_scan_radius_) taken.push_back(l.id);
    return taken;
}

int Unit::assist_step(AssistTask& task, const UnitCommand& cmd, SimContext& ctx) {
    using Step = AssistTask::Step;
    switch (task.step) {
    case Step::Begin: task.step = Step::PickUp; return 3;
    case Step::PickUp: {
        bool ask_again = false;
        auto late = late_on_foot(cmd, ctx, ask_again);
        if (!late.empty()) begin_load(std::move(late), ctx);
        else if (ask_again) task.step = Step::Begin;
        else task.step = cargo_ids_.empty() ? Step::Go : Step::Unload;
        return 1;
    }
    case Step::Unload: {
        // In the middle of where they are going to.
        Vector3 sum{};
        f32 n = 0;
        for (u32 id : cargo_ids_)
            if (const auto* u = live_unit(ctx.registry, id); u && has_same_order(*u, cmd)) {
                const auto& to = u->command_queue_.front().target_pos;
                sum = {sum.x + to.x, 0, sum.z + to.z};
                ++n;
            }
        task.step = Step::Begin;
        begin_unload(n > 0 ? Vector3{sum.x / n, 0, sum.z / n} : cmd.target_pos, {}, ctx);
        return 1;
    }
    case Step::Go:
        // On foot: a transport that has given it a place takes it along (CUnitMoveTask).
        if (!has_transport_controller() && reserved_transport_ != 0 && !is_loaded()) {
            begin_board(reserved_transport_, ctx);
            return 0;
        }
        if (is_loaded()) return 10;
        navigator_.set_goal(cmd.target_pos);
        transport_order_.going = true;
        task.step = Step::Over;
        return 1;
    case Step::Over:
        if (!has_transport_controller() && (reserved_transport_ != 0 || is_loaded())) {
            task.step = Step::Go;
            return 0;
        }
        return kOver;
    }
    return kOver;
}

f32 Unit::transport_load(const EntityRegistry& registry) const {
    if (cargo_ids_.empty() || faf_cargo_weighs_nothing() || collision_mass() <= 0) return 1;
    f32 sum = collision_mass();
    for (u32 id : cargo_ids_)
        if (const auto* u = unit_by_id(registry, id)) sum += u->collision_mass();
    return sum / collision_mass();
}

std::pair<Vector3, Quaternion> Unit::carried_pose(const Unit& transport) const {
    const auto* theirs = transport.bone_data();
    const i32 bone = theirs ? theirs->find_bone(attach_bone_) : -1;
    if (bone < 0) return {transport.position(), transport.orientation()};
    // Its own bone of that name comes there; without one the middle of its body,
    // and an aircraft's origin bone (GetBestAttachPoint, DLL 0x101d1960).
    Vector3 off = blueprint_collision_offset();
    off.y += blueprint_size().y * 0.5f;
    Quaternion turn{};
    if (const auto* own = bone_data()) {
        const auto found = std::find_if(own->bones.begin(), own->bones.end(),
                                        [](const BoneInfo& b) { return b.name == "AttachPoint"; });
        const i32 at = found != own->bones.end() ? static_cast<i32>(found - own->bones.begin())
                                                 : is_air_unit() && !own->bones.empty() ? 0 : -1;
        if (at >= 0) {
            off = own->bone_offset(at);
            turn = own->bones[static_cast<size_t>(at)].world_rotation;
        }
    }
    const Quaternion q = quat_multiply(entity_bone_world_orientation(transport, bone), conjugate(turn));
    const Vector3 at = entity_bone_world_position(transport, bone), back = quat_rotate(q, off);
    return {{at.x - back.x, at.y - back.y, at.z - back.z}, q};
}

/// Where the transport goes it goes, and its layer is the transport's (MotionTick,
/// DLL 0x10298a91..0x10298adc).
void Unit::ride(const Unit& transport, SimContext& ctx) {
    const auto [at, turn] = carried_pose(transport);
    set_position(at);
    set_orientation(turn);
    set_velocity({});
    if (layer() != transport.layer()) set_layer_with_callback(transport.layer(), ctx.L);
}

/// From a transport in the air only what may stand below it gets off.
bool Unit::can_leave_here(const Unit& cargo, const map::PathfindingGrid* grid) const {
    return layer() != "Air" || !grid || cargo.formation_terrain_available(*grid, cargo.position());
}

void Unit::drop_from_transport(EntityRegistry& registry, lua_State* L) {
    if (auto* t = unit_by_id(registry, transport_id_)) t->remove_cargo(entity_id());
    transport_id_ = 0;
    storage_engaged_ = false;
    pre_transport_layer_.clear();
    set_unit_state("Attached", false);
    release_transport_reservation(registry);
    clear_attach_bone();
    if (is_air_unit()) {
        navigator_.release_air_attachment(*this, orientation());
        if (layer() != "Air") set_layer_with_callback("Air", L);
    } else {
        begin_fall(L);
    }
}

void Unit::begin_fall(lua_State* L) {
    navigator_.abort_move();
    velocity_ = {tick_velocity_.x * 10, tick_velocity_.y * 10, tick_velocity_.z * 10};
    angular_velocity_ = {};
    motion_ballistic_ = true;
    if (layer() != "Air") set_layer_with_callback("Air", L);
}

bool Unit::let_go(u32 cargo_id, SimState& sim, lua_State* L) {
    auto& registry = sim.entity_registry();
    auto* cargo = unit_by_id(registry, cargo_id);
    if (!cargo || cargo->transport_id() != entity_id() || !can_leave_here(*cargo, sim.pathfinding_grid()))
        return false;
    const std::string bone = cargo->attach_bone();
    cargo->drop_from_transport(registry, L);
    spdlog::debug("Transport: entity #{} unloaded from transport #{} (bone '{}')", cargo_id, entity_id(), bone);
    if (!L || lua_table_ref() < 0 || cargo->lua_table_ref() < 0) return true;
    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref());
    lua_pushstring(L, "OnTransportDetach");
    lua_gettable(L, -2);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, -2);
        lua_pushstring(L, bone.c_str());
        lua_rawgeti(L, LUA_REGISTRYINDEX, cargo->lua_table_ref());
        if (lua_pcall(L, 3, 0, 0) != 0) spdlog::warn("OnTransportDetach error: {}", lua_tostring(L, -1));
    }
    lua_settop(L, top);
    return true;
}

/// The end of one that hangs on a dying transport (0x005ee0e7..0x005ee1da). False:
/// it may not be killed, and gets off.
static bool dies_with(Unit& cargo, Unit& transport, lua_State* L) {
    if (cargo.script_says(L, "CheckCanBeKilled")) {
        lua::kill_entity_through_lua(L, cargo, &transport, "Damage");
        return true;
    }
    if (!cargo.has_category("COMMAND") || !cargo.script_says(L, "CheckCanTakeDamage")) return false;
    const int top = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, cargo.lua_table_ref());
    lua_pushstring(L, "OnDamage");
    lua_gettable(L, -2);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, -2);
        lua_rawgeti(L, LUA_REGISTRYINDEX, transport.lua_table_ref());
        lua_pushnumber(L, 10000);
        lua_pushboolean(L, 0);
        lua_pushstring(L, "Damage");
        if (lua_pcall(L, 5, 0, 0) != 0) spdlog::warn("OnDamage error: {}", lua_tostring(L, -1));
    }
    lua_settop(L, top);
    return true;
}

void Unit::let_all_go(bool destroy, SimState& sim, lua_State* L) {
    auto& registry = sim.entity_registry();
    std::vector<u32> hanging, stored;
    for (u32 id : cargo_ids_) {
        const auto* cargo = live_unit(registry, id);
        if (!cargo || cargo->transport_id() != entity_id()) continue;
        if (!destroy && !can_leave_here(*cargo, sim.pathfinding_grid())) continue;
        (cargo->storage_engaged() ? stored : hanging).push_back(id);
    }
    std::sort(hanging.begin(), hanging.end()); // as every set of units is (0x005899a8)
    std::sort(stored.begin(), stored.end());
    for (u32 id : hanging) {
        auto* cargo = live_unit(registry, id);
        if (!cargo || cargo->transport_id() != entity_id()) continue;
        if (destroy && registry.sim_random().range(0.f, 1.f) < 0.99f && dies_with(*cargo, *this, L)) continue;
        let_go(id, sim, L);
    }
    // What lies in storage has nowhere to go: it is not killed but gone, and leaves no wreck.
    for (u32 id : stored) {
        auto* cargo = unit_by_id(registry, id);
        if (!cargo) continue;
        cargo->call_lua_method(L, "DestroyedOnTransport");
        sim.queue_destroy(*cargo);
    }
}

void Unit::drop_the_rest(EntityRegistry& registry, lua_State* L) {
    const std::vector<u32> aboard = cargo_ids_;
    for (u32 id : aboard)
        if (auto* cargo = unit_by_id(registry, id); cargo && cargo->transport_id() == entity_id())
            cargo->drop_from_transport(registry, L);
}

/// Down (CalcMoveBallistic, 0x006c74a0 / DLL 0x1029ea20): it is where it fell, and
/// dies of it where its kind cannot stand or when it lies on its side.
void Unit::touch_down(bool over_water, SimContext& ctx) {
    navigator_.note_placed();
    const bool wades = motion_type_ == "RULEUMT_Amphibious";
    set_layer_with_callback(!over_water ? "Land" : wades ? "Seabed" : "Water", ctx.L);
    if (destroyed() || is_killed()) return;
    const bool upright = quat_rotate(orientation(), {0, 1, 0}).y >= 0.667f;
    if (upright && (!ctx.pathfinding_grid || formation_terrain_available(*ctx.pathfinding_grid, position())))
        return;
    lua::kill_entity_through_lua(ctx.L, *this, nullptr, "");
}

} // namespace osc::sim
