#include "sim/formation_instance.hpp"
#include "lua/category_utils.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/terrain.hpp"
#include "sim/sim_state.hpp"
#include "sim/surface_contact.hpp"
#include "sim/unit.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <string>
extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace osc::sim {
namespace {
bool same_formation_layer(const Unit &a, const Unit &b) {
    const auto &ac = a.command_queue(), &bc = b.command_queue();
    // UNITSTATE_Attacking is 3 (Moho 0x1014b095).
    return !ac.empty() && !bc.empty() &&
           ac.front().type != CommandType::Attack &&
           bc.front().type != CommandType::Attack && ac.front().formation &&
           ac.front().formation == bc.front().formation &&
           a.is_air_unit() == b.is_air_unit();
}
} // namespace

bool formation_destination_clear(const Unit &unit,
                                 const EntityRegistry &registry,
                                 Vector3 destination, bool anybody,
                                 const map::Footprint *body) {
    const float size =
        std::max(unit.footprint_size_x(), unit.footprint_size_z());
    const float x0 = std::nearbyint(
        destination.x - (body ? body->size_x : unit.footprint_size_x()) * .5f);
    const float z0 = std::nearbyint(
        destination.z - (body ? body->size_z : unit.footprint_size_z()) * .5f);
    const float x1 = x0 + size, z1 = z0 + size;
    // The original's square has the largest side of the footprint and starts at its origin; it
    // is not turned.
    const bool transport = unit.has_transport_controller();
    for (const Entity *entity : registry.units_touching(
             (x0 + x1) * .5f, (z0 + z1) * .5f, size * .7071067811865476f)) {
        if (entity == &unit) continue;
        const auto &other = static_cast<const Unit &>(*entity);
        // What is in the air is in nobody's way, a parked aircraft is (0x102f4958,
        // exe 0x00727c22: the layer is asked, not whether it flies).
        if (other.is_killed() || other.layer() == "Air" ||
            (unit.layer() == "Sub" && other.layer() != "Sub"))
            continue;
        if (other.has_category("FERRYBEACON") &&
            other.creator_id() == unit.entity_id())
            continue;
        const auto &shape = other.collision_shape();
        const auto box = world_collision_box(other);
        Vector3 extent{};
        if (shape.type == CollisionShapeType::SPHERE) {
            extent = {shape.sx, shape.sx, shape.sx};
        } else {
            for (int axis = 0; axis < 3; ++axis) {
                extent.x += std::abs(box.axis[axis].x) * box.extent[axis];
                extent.y += std::abs(box.axis[axis].y) * box.extent[axis];
                extent.z += std::abs(box.axis[axis].z) * box.extent[axis];
            }
        }
        // 0x102f53d0 compares Entity::UpdateAABox's primitive AABB;
        // touching intervals count. The native Y interval is [-1000,1000].
        if (box.center.x + extent.x < x0 || box.center.x - extent.x > x1 ||
            box.center.z + extent.z < z0 || box.center.z - extent.z > z1 ||
            box.center.y + extent.y < -1000 || box.center.y - extent.y > 1000)
            continue;
        // A transport that comes to fetch them is not in the way of those who move
        // or wait below (102f4a65), whoever else is asked about.
        if ((!anybody || transport) && (!other.has_transport_controller() ||
                         other.has_category("PODSTAGINGPLATFORM"))) {
            const auto velocity = other.tick_velocity();
            const bool moving =
                velocity.x != 0 || velocity.y != 0 || velocity.z != 0;
            if (moving ||
                (transport && unit.has_unit_state("TransportLoading")))
                continue;
        }
        if ((!anybody && same_formation_layer(unit, other)) || other.transport_id() != 0 ||
            other.has_unit_state("Attached"))
            continue;
        return false;
    }
    return true;
}

FormationInstance::FormationInstance(std::vector<u32> members, std::string name,
                                     Vector3 anchor, Quaternion orientation, u32 guarded)
    : guarded_(guarded), members_(std::move(members)), name_(std::move(name)),
      anchor_(anchor), orientation_(orientation) {}

void FormationInstance::move_to(const Vector3& anchor) {
    const f32 dx = anchor.x - anchor_.x, dz = anchor.z - anchor_.z;
    anchor_ = anchor;
    if (dx == 0 && dz == 0) return;
    for (auto& slot : locations_) {
        slot.authored_position.x += dx;
        slot.authored_position.z += dz;
        slot.authored_position.y = anchor.y;
        slot.position = slot.authored_position;
        slot.resolved = false;
    }
}

bool FormationInstance::holds(const Unit& unit) const {
    const auto& queue = unit.command_queue();
    if (guarded_)
        return !queue.empty() && queue.front().type == CommandType::Guard &&
               queue.front().target_id == guarded_;
    // Who is still on the order before this one belongs to it as well, and may
    // lead it (exe 0x005a0dd0): so a platoon stays together at a route point.
    return std::any_of(queue.begin(), queue.end(),
                       [&](const UnitCommand& c) { return c.formation.get() == this; });
}

void FormationInstance::initialize(const SimContext &ctx) {
    initialized_ = true;
    std::vector<const Unit *> eligible;
    for (u32 id : members_) {
        auto *e = ctx.registry.find(id);
        if (!e || e->destroyed() || !e->is_unit())
            continue;
        auto *u = static_cast<Unit *>(e);
        if (u->is_killed() || u->transport_id() || u->is_being_built() ||
            u->max_speed() <= 0 || u->lua_table_ref() < 0)
            continue;
        // A replacement before this queued order starts removes membership.
        if (!holds(*u))
            continue;
        eligible.push_back(u);
    }
    locations_ = authored_formation_locations(
        ctx.L, eligible, name_, anchor_, orientation_, [&](const Unit& u) {
            lua_rawgeti(ctx.L, LUA_REGISTRYINDEX, u.lua_table_ref());
        }, /*even_one=*/guarded_ != 0);
}

std::vector<FormationInstance::Location> authored_formation_locations(
    lua_State* L, const std::vector<const Unit*>& eligible,
    const std::string& name_, Vector3 anchor_, Quaternion orientation_,
    const std::function<void(const Unit&)>& push_member, bool even_one) {
    std::vector<FormationInstance::Location> locations_;
    float largest = 0;
    Vector3 forward{};
    for (const auto* u : eligible) {
        const float extent =
            u->is_air_unit()
                ? std::floor((u->footprint_size_x() + u->footprint_size_z()) *
                             .5f)
                : std::max(u->footprint_size_x(), u->footprint_size_z());
        largest = std::max(largest, extent);
        const auto f = quat_rotate(u->orientation(), {0, 0, 1});
        forward.x += f.x;
        forward.z += f.z;
    }
    if (eligible.size() <= (even_one ? 0u : 1u))
        return locations_;
    if (!L) {
        spdlog::warn(
            "[formation] '{}' has no sim Lua; slot generation unavailable",
            name_);
        return locations_;
    }
    struct StackRestore {
        lua_State *L;
        int top;
        ~StackRestore() { lua_settop(L, top); }
    } restore{L, lua_gettop(L)};
    lua_getglobal(L, "import");
    lua_pushstring(L, "/lua/formations.lua");
    if (lua_pcall(L, 1, 1, 0) != 0 || !lua_istable(L, -1)) {
        spdlog::warn("[formation] cannot import formations.lua for '{}': {}",
                     name_,
                     lua_tostring(L, -1) ? lua_tostring(L, -1) : "not a table");
        return locations_;
    }
    const int module = lua_gettop(L);
    const auto desired_forward = quat_rotate(orientation_, {0, 0, 1});
    float delta = std::atan2(desired_forward.x, desired_forward.z) -
                  std::atan2(forward.x, forward.z);
    constexpr float pi = 3.1415927410125732f;
    if (delta > pi)
        delta -= 2 * pi;
    if (delta < -pi)
        delta += 2 * pi;
    // Below 108 degrees everybody keeps the order; a reversal gives each the nearest slot (Moho
    // 0x101570e0).
    const Quaternion alignment = std::abs(delta) < 1.8849557638168335f
                                     ? euler_to_quat(delta, 0, 0)
                                     : Quaternion{};
    for (bool air : {false, true}) {
        std::vector<const Unit *> layer;
        for (auto *u : eligible)
            if (u->is_air_unit() == air)
                layer.push_back(u);
        if (layer.empty())
            continue;
        // "NoFormation" and "None" are no functions of formations.lua, and retail then gives no
        // slots (exe 0x0057d25e). A raw read, because the module's metatable raises an error on
        // an unknown name.
        lua_pushstring(L, name_.c_str());
        lua_rawget(L, module);
        if (!lua_isfunction(L, -1)) {
            static std::set<std::string> said;
            if (said.insert(name_).second)
                spdlog::warn("formations.lua has no function {}",
                             name_);
            lua_pop(L, 1);
            return locations_;
        }
        lua_newtable(L);
        // Retail's table counts from 0 (exe 0x00975430). FAF's GuardFormation makes one slot
        // for each unit that table.getn counts.
        for (size_t i = 0; i < layer.size(); ++i) {
            push_member(*layer[i]);
            lua_rawseti(L, -2, static_cast<int>(i));
        }
        luaL_setn(L, -1, static_cast<int>(layer.size()));
        if (lua_pcall(L, 1, 1, 0) != 0 || !lua_istable(L, -1)) {
            spdlog::warn("[formation] '{}' failed to return slots: {}", name_,
                         lua_tostring(L, -1) ? lua_tostring(L, -1)
                                             : "not a table");
            lua_pop(L, 1);
            continue;
        }
        const int result = lua_gettop(L);
        std::vector<FormationSlot> slots;
        bool align_units = false, valid = true;
        lua_pushnil(L);
        while (lua_next(L, result)) {
            if (!lua_istable(L, -1) || luaL_getn(L, -1) != 5) {
                valid = false;
                lua_pop(L, 2);
                break;
            }
            const int record = lua_gettop(L);
            FormationSlot slot;
            for (int field : {1, 2, 4}) {
                lua_rawgeti(L, record, field);
                if (!lua_isnumber(L, -1) || !std::isfinite(lua_tonumber(L, -1)))
                    valid = false;
                const float value = static_cast<float>(lua_tonumber(L, -1));
                if (field == 1)
                    slot.offset.x = value;
                if (field == 2)
                    slot.offset.z = value;
                if (field == 4)
                    slot.row = value;
                lua_pop(L, 1);
            }
            lua_rawgeti(L, record, 3);
            if (!osc::lua::is_category(L, -1))
                valid = false;
            for (size_t i = 0; i < layer.size(); ++i)
                if (osc::lua::entity_matches_category(L, -1, *layer[i]))
                    slot.eligible_members.push_back(i);
            lua_pop(L, 1);
            lua_rawgeti(L, record, 5);
            if (!lua_isboolean(L, -1))
                valid = false;
            align_units = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            slots.push_back(std::move(slot));
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
        if (!valid) {
            spdlog::warn(
                "[formation] '{}' returned a malformed five-field slot", name_);
            continue;
        }
        Vector3 centre{};
        for (auto *u : layer) {
            centre.x += u->position().x;
            centre.z += u->position().z;
        }
        const float inv = 1.f / static_cast<float>(layer.size());
        centre.x *= inv;
        centre.z *= inv;
        std::vector<Vector3> positions;
        for (auto *u : layer) {
            auto p = u->position();
            if (align_units) {
                auto relative =
                    quat_rotate(alignment, {p.x - centre.x, 0, p.z - centre.z});
                p.x = centre.x + relative.x;
                p.z = centre.z + relative.z;
            }
            positions.push_back(p);
        }
        auto placements = assign_formation_slots(positions, slots, orientation_,
                                                 1.f, largest);
        for (const auto &p : placements) {
            locations_.push_back(
                {layer[p.member]->entity_id(),
                 {anchor_.x + p.offset.x, anchor_.y, anchor_.z + p.offset.z},
                 p.row,
                 air, false, 0,
                 {anchor_.x + p.offset.x, anchor_.y, anchor_.z + p.offset.z}});
        }
        if (placements.size() != layer.size())
            spdlog::warn("[formation] '{}' assigned {}/{} {} members", name_,
                         placements.size(), layer.size(),
                         air ? "air" : "surface");
    }
    return locations_;
}

const FormationInstance::Location* FormationInstance::leading(
    const EntityRegistry& registry, bool air) const {
    // The one that got its slot last leads (Moho 0x1015609f, 0x1018a6d0).
    for (auto slot = locations_.rbegin(); slot != locations_.rend(); ++slot) {
        if (slot->air != air || slot->left) continue;
        const auto* e = registry.find(slot->entity_id);
        if (!e || e->destroyed() || e->is_killed() || !e->is_unit()) continue;
        if (holds(static_cast<const Unit&>(*e))) return &*slot;
    }
    return nullptr;
}

std::optional<Vector3> FormationInstance::moving_slot(u32 member) const {
    for (const auto& slot : locations_)
        if (slot.entity_id == member) return slot.moving_slot;
    return std::nullopt;
}

f32 FormationInstance::speed_of(const Unit& member, bool follows, f32 most) const {
    if (slowest_ <= 0) return most;
    f32 scale = 0.85f;
    for (const auto& slot : locations_)
        if (slot.entity_id == member.entity_id() && middle_ > 0 &&
            (follows || leader_ == member.entity_id()))
            scale = 1.f + 0.1f * std::clamp((slot.behind - middle_) * 4.f, -5.f, 20.f);
    return std::min(most, scale * std::min(slowest_, most));
}

void FormationInstance::advance(const SimContext& ctx) {
    if (!ctx.sim) return;
    if (!initialized_) initialize(ctx);
    const u32 now = ctx.sim->tick_count();
    if (advanced_on_ == now && now != 0) return;
    // Taken up again, by a patrol on its next round: the slots start afresh.
    if (advanced_on_ + 1 != now)
        for (auto& slot : locations_)
            slot.moving_slot = std::nullopt, slot.turned = std::nullopt, slot.left = false;
    advanced_on_ = now;
    leader_ = 0;
    arrived_ = false;
    slowest_ = middle_ = 0;
    const auto* led_by = guarded_ ? nullptr : leading(ctx.registry, /*air=*/false);
    auto* first = ctx.registry.find(guarded_ ? guarded_ : led_by ? led_by->entity_id : 0);
    if (!first || first->destroyed() || !first->is_unit()) return;
    leader_ = first->entity_id();
    auto& leader = static_cast<Unit&>(*first);
    const Vector3 at = leader.position();

    std::vector<std::pair<Location*, Unit*>> members;
    f32 widest = 0.001f, largest = 0;
    Vector3 middle = led_by ? led_by->authored_position : Vector3{};
    for (auto& slot : locations_) {
        auto* e = slot.air ? nullptr : ctx.registry.find(slot.entity_id);
        if (!e || e->destroyed() || e->is_killed() || !e->is_unit()) continue;
        auto& unit = static_cast<Unit&>(*e);
        const f32 top = unit.max_speed() * 0.85f;
        slowest_ = slowest_ > 0 ? std::min(slowest_, top) : top;
        if (slot.left || !holds(unit)) continue;
        members.emplace_back(&slot, &unit);
        largest = std::max({largest, static_cast<f32>(unit.footprint_size_x()),
                            static_cast<f32>(unit.footprint_size_z())});
        if (guarded_) {
            middle.x += std::nearbyint(slot.authored_position.x - unit.footprint_size_x() * .5f);
            middle.z += std::nearbyint(slot.authored_position.z - unit.footprint_size_z() * .5f);
        }
        widest = std::max(widest, std::hypot(unit.position().x - at.x, unit.position().z - at.z));
    }

    if (guarded_ && !members.empty()) {
        middle.x /= static_cast<f32>(members.size());
        middle.z /= static_cast<f32>(members.size());
    }
    // Beside something that cannot move there is nobody to keep up with.
    if (guarded_ && leader.max_speed() <= 0) slowest_ = 0;

    Vector3 ahead{};
    if (const auto to = guarded_ ? std::nullopt : leader.navigator().heading_for()) {
        ahead = {to->x - at.x, 0, to->z - at.z};
        const f32 way = std::hypot(ahead.x, ahead.z);
        if (way > 20.f) ahead = {ahead.x * 20.f / way, 0, ahead.z * 20.f / way};
    }
    const Vector3 last = guarded_ ? at : destination(leader, ctx);
    const auto cell = [&](f32 v, f32 size) { return std::nearbyint(v - size * .5f); };
    const f32 fx = leader.footprint_size_x(), fz = leader.footprint_size_z();
    const bool under_way = guarded_ || std::hypot(cell(last.x, fx) - cell(at.x, fx),
                                      cell(last.z, fz) - cell(at.z, fz)) >= 5.f;
    const auto looks = quat_rotate(leader.orientation(), {0, 0, 1});
    const auto faces = quat_rotate(orientation_, {0, 0, 1});
    constexpr f32 pi = 3.1415927410125732f;
    f32 turn = std::atan2(looks.x, looks.z) - std::atan2(faces.x, faces.z);
    if (turn > pi) turn -= 2 * pi;
    else if (turn < -pi) turn += 2 * pi;

    f32 nearest = guarded_ ? 0 : std::numeric_limits<f32>::max(), furthest = 0;
    for (auto [slot, unit] : members) {
        const Vector3 p = unit->position();
        Vector3 to;
        if (under_way) {
            // The further out, the slower a slot swings round.
            f32 angle = 0;
            if (slot->turned) {
                const f32 keep = std::hypot(p.x - at.x, p.z - at.z) / widest * 0.05f + 0.94f;
                angle = (1.f - keep) * turn + keep * *slot->turned;
            }
            slot->turned = angle;
            const auto off = quat_rotate(euler_to_quat(angle, 0, 0),
                                         {slot->authored_position.x - middle.x, 0,
                                          slot->authored_position.z - middle.z});
            to = {at.x + off.x + ahead.x, at.y, at.z + off.z + ahead.z};
            slot->moving_slot = slot->moving_slot
                ? Vector3{to.x * 0.1f + slot->moving_slot->x * 0.9f, to.y,
                          to.z * 0.1f + slot->moving_slot->z * 0.9f}
                : to;
        } else {
            to = destination(*unit, ctx);
            slot->moving_slot = to;
            slot->turned = std::nullopt;
        }
        slot->behind = std::hypot(p.x - to.x, p.z - to.z);
        nearest = std::min(nearest, slot->behind);
        furthest = std::max(furthest, slot->behind);
    }
    middle_ = (nearest + furthest) * 0.5f;

    // Near is twice the largest footprint, or what the group covers in a quarter of a
    // second. The original also has them look the way the formation does, and turns them so
    // where they stand (0x005a26c1, 0x006c9072); ours do not turn there.
    near_ = std::max(2.f * largest, 0.25f * slowest_);
    // Who has left the way to fight is not waited for: while it attacks, a unit heeds no
    // formation (IgnoreFormation, set at 0x005f9585, asked at 0x005a2572).
    const auto is_there = [&](Unit& unit) { return unit.attacked() || near_place(unit, ctx); };
    arrived_ = !guarded_ && is_there(leader) &&
               std::all_of(members.begin(), members.end(),
                           [&](const auto& member) { return is_there(*member.second); });
}

bool FormationInstance::near_place(Unit& unit, const SimContext& ctx) {
    const Vector3 at = unit.position(), to = destination(unit, ctx);
    return std::hypot(at.x - to.x, at.z - to.z) <= near_;
}

void FormationInstance::leave(u32 member) {
    for (auto& slot : locations_)
        if (slot.entity_id == member) slot.left = true;
}

std::optional<bool> FormationInstance::arrived(u32 member) const {
    if (guarded_ || leader_ == 0) return std::nullopt;
    for (const auto& slot : locations_)
        if (slot.entity_id == member && !slot.air) return arrived_;
    return std::nullopt;
}

FormationInstance::SteeringPriority FormationInstance::steering_priority(
    const Unit& unit, const EntityRegistry& registry) const {
    SteeringPriority result;
    const Location* own = nullptr;
    const Location* leader = leading(registry, unit.is_air_unit());
    for (const auto& slot : locations_)
        if (slot.entity_id == unit.entity_id()) own = &slot;
    if (own && own->row > 0)
        result.row = std::max(1, static_cast<int>(own->row) * 10); // 1018ab40
    if (leader) {
        result.leader = leader->entity_id;
        if (own) {
            // The leader's place before obstacles moved it, and the member's likewise (Moho
            // 0x1018b6b0).
            const double x = static_cast<double>(leader->authored_position.x) -
                             own->authored_position.x;
            const double z = static_cast<double>(leader->authored_position.z) -
                             own->authored_position.z;
            result.distance = static_cast<float>(std::sqrt(x*x+z*z));
        }
    }
    return result;
}

Vector3 FormationInstance::destination(Unit &unit, const SimContext &ctx) {
    if (!initialized_)
        initialize(ctx);
    for (auto &location : locations_)
        if (location.entity_id == unit.entity_id()) {
            if (location.resolved)
                return location.position;
            location.footprint =
                std::max(unit.footprint_size_x(), unit.footprint_size_z());
            if (!location.air && ctx.pathfinding_grid) {
                const auto available = [&](Vector3 p) {
                    // Moho 0x102167b0.
                    const float margin = location.footprint;
                    const float x0 = ctx.sim && ctx.sim->has_playable_rect()
                                         ? ctx.sim->playable_x0()
                                         : 0;
                    const float z0 = ctx.sim && ctx.sim->has_playable_rect()
                                         ? ctx.sim->playable_z0()
                                         : 0;
                    const float x1 =
                        ctx.sim && ctx.sim->has_playable_rect()
                            ? ctx.sim->playable_x1()
                            : ctx.pathfinding_grid->grid_width() *
                                  ctx.pathfinding_grid->cell_size();
                    const float z1 =
                        ctx.sim && ctx.sim->has_playable_rect()
                            ? ctx.sim->playable_z1()
                            : ctx.pathfinding_grid->grid_height() *
                                  ctx.pathfinding_grid->cell_size();
                    if (p.x - margin < x0 || p.z - margin < z0 ||
                        p.x + margin > x1 || p.z + margin > z1)
                        return false;
                    if (!unit.formation_terrain_available(*ctx.pathfinding_grid,
                                                          p))
                        return false;
                    if (!formation_destination_clear(unit, ctx.registry, p))
                        return false;
                    for (const auto &other : locations_)
                        if (other.resolved && other.air == location.air &&
                            formation_destinations_conflict(
                                p, location.footprint, other.position,
                                other.footprint))
                            return false;
                    return true;
                };
                const auto adjusted =
                    find_formation_destination(location.position, available);
                if (adjusted)
                    location.position = *adjusted;
                else {
                    // With another way to go after this, the point stays as it is; otherwise
                    // the unit's place serves (Moho 0x1018b132).
                    const auto &q = unit.command_queue();
                    const bool followed_by_travel =
                        q.size() > 1 &&
                        (q[1].type == CommandType::Move ||
                         q[1].type == CommandType::AggressiveMove ||
                         q[1].type == CommandType::Patrol ||
                         q[1].type == CommandType::Attack ||
                         q[1].type == CommandType::Guard);
                    if (!followed_by_travel)
                        location.position = unit.position();
                }
            }
            if (ctx.sim && ctx.sim->no_rush_active())
                location.position =
                    ctx.sim->clamp_to_no_rush(unit, location.position);
            location.resolved = true;
            return location.position;
        }
    return anchor_;
}
} // namespace osc::sim
