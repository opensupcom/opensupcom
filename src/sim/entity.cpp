#include "sim/entity.hpp"
#include "core/maths.h"
#include "sim/entity_registry.hpp"
#include "sim/aa_stats.hpp"

#include <spdlog/spdlog.h>

#include <cmath>

extern "C" {
#include <lua.h>
}

namespace osc::sim {

void Entity::set_health(f32 h) {
    const auto before = health_;
    health_ = std::max(0.0f, h);
    look_changed();
    AaStats::instance().observe_target_health(entity_id_, before, health_);
}

void Entity::set_health(f32 h, lua_State* L) {
    // Rounded down: a full unit is at 1, and one scratch puts it at 0.75.
    const auto quarter = [&](f32 health) {
        return std::floor(1.0f / max_health_ * health * 4.0f) * 0.25f;
    };
    const f32 before = health_;
    set_health(h);
    if (!L || lua_table_ref_ < 0 || max_health_ <= 0.0f) return;
    const f32 was = quarter(before), now = quarter(health_);
    if (was == now) return;

    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_table_ref_);
    const int self = lua_gettop(L);
    lua_pushstring(L, "OnHealthChanged");
    lua_gettable(L, self);
    if (lua_isfunction(L, -1)) {
        lua_pushvalue(L, self);
        lua_pushnumber(L, now);
        lua_pushnumber(L, was);
        if (lua_pcall(L, 3, 0, 0) != 0)
            spdlog::warn("OnHealthChanged error: {}", lua_tostring(L, -1));
    }
    lua_settop(L, self - 1);
}

void Entity::adjust_health(f32 delta, lua_State* L) {
    if (delta == 0.0f || (killed_ && delta > 0.0f)) return;
    const f32 h = std::max(0.0f, std::min(max_health_, health_ + delta));
    if (h != health_) set_health(h, L);
}

bool Entity::mark_killed() {
    if (killed_) return false;
    killed_ = true;
    look_changed();
    AaStats::instance().observe_target_kill(entity_id_, registry_ ? registry_->current_tick() : 0);
    return true;
}

void Entity::set_collision_shape(const CollisionShape& s) {
    collision_shape_ = s;
    const f32 radius = s.type == CollisionShapeType::NONE     ? 0.0f
                       : s.type == CollisionShapeType::SPHERE ? s.sx
                                                              : maths::length(s.sx, s.sy, s.sz);
    // A little more, for the rounding of a turned box.
    collision_reach_ = (maths::length(s.cx, s.cy, s.cz) + radius) * 1.0001f + 0.001f;
    if (!registry_) return;
    registry_->notify_collision_shape_changed(*this);
    registry_->update_collision_cells(*this);
}

void Entity::mark_destroyed() {
    if (!destroyed_ && registry_) registry_->note_gone(entity_id_);
    destroyed_ = true;
    look_changed();
}

bool Entity::set_position(const Vector3& p) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
        // Said where it arises: one step later nobody knows whose position it was.
        if (!registry_ || registry_->note_bad_position(*this))
            spdlog::error("({}, {}, {}) is no position. #{} '{}' of army {} stays "
                          "at ({:.1f}, {:.1f}, {:.1f}), tick {}. {}",
                          p.x, p.y, p.z, entity_id_, blueprint_id_, army_,
                          position_.x, position_.y, position_.z,
                          registry_ ? registry_->current_tick() : 0, activity());
        return false;
    }
    position_ = p;
    staged_motion_scale_ = 1;
    stir();
    if (registry_) registry_->notify_position_changed(*this);
    look_changed();
    return true;
}

bool Entity::set_orientation(const Quaternion& o) {
    if (!std::isfinite(o.x + o.y + o.z + o.w)) {
        // A bone of it would be no place either, and a shot from there none.
        if (!registry_ || registry_->note_bad_position(*this))
            spdlog::error("({}, {}, {}, {}) is no orientation. #{} '{}' of army {} "
                          "keeps its own, tick {}. {}",
                          o.x, o.y, o.z, o.w, entity_id_, blueprint_id_, army_,
                          registry_ ? registry_->current_tick() : 0, activity());
        return false;
    }
    orientation_ = o;
    staged_motion_scale_ = 1;
    stir();
    look_changed();
    return true;
}

void Entity::site_changed() {
    if (registry_) registry_->note_site(*this);
}

void Entity::tell_look() {
    if (registry_) registry_->note_look(*this);
}

void Entity::rouse() {
    if (registry_) registry_->wake(*this);
}

bool Entity::stands_still() const {
    const auto same_place = [](const Vector3& a, const Vector3& b) {
        return a.x == b.x && a.y == b.y && a.z == b.z;
    };
    const auto same_turn = [](const Quaternion& a, const Quaternion& b) {
        return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
    };
    return sink_away_displacement_y_ == 0.0f && !scroller_.engaged() &&
           same_place(position_, published_position_) &&
           same_place(position_, previous_published_position_) &&
           same_turn(orientation_, published_orientation_) &&
           same_turn(orientation_, previous_published_orientation_) &&
           published_motion_scale_ == staged_motion_scale_;
}

void Entity::publish_sim_position() {
    // FAF 0x00678f10. A second publication without a move in between clears the movement.
    previous_published_position_ = published_position_;
    published_position_ = position_;
    previous_published_orientation_ = published_orientation_;
    published_orientation_ = orientation_;
    published_motion_scale_ = staged_motion_scale_;
    if (registry_) registry_->update_collision_cells(*this);
}

void Entity::snap_sim_position() {
    // Setting a position at once and warping publish twice.
    publish_sim_position();
    publish_sim_position();
}

Vector3 Entity::published_movement() const {
    // FAF 0x00678dc0: the displacement of a beat, not a velocity.
    return {(published_position_.x - previous_published_position_.x) * published_motion_scale_,
            (published_position_.y - previous_published_position_.y) * published_motion_scale_,
            (published_position_.z - previous_published_position_.z) * published_motion_scale_};
}

void Entity::add_sink_away_motor(f32 displacement_y) {
    sink_away_displacement_y_ += displacement_y;
    stir();
}

void Entity::tick_sink_away_motors() {
    if (sink_away_displacement_y_ == 0.0f) return;
    auto next = position_;
    next.y += sink_away_displacement_y_;
    set_position(next);
}

void Entity::set_scroller(ScrollerState::Kind kind, const f32* params, u32 n) {
    if (kind == ScrollerState::Kind::NONE) return;
    scroller_ = ScrollerState{};
    scroller_.kind = kind;
    for (u32 i = 0; i < 8 && i < n; ++i) scroller_.params[i] = params[i];
    stir();
}

void Entity::clear_scroller() {
    scroller_ = ScrollerState{};
    scroll_ = previous_scroll_; // exe 0x0077ec3e: it stops where it was
    look_changed();
}

void Entity::tick_scroller() {
    // CTextureScroller, exe 0x0077ecc0 (Moho 0x10342550).
    if (scroller_.kind == ScrollerState::Kind::PINGPONG) {
        // Each strip jumps between two places and waits at both.
        bool jumped = false;
        for (int i = 0; i < 2; ++i) {
            if (--scroller_.ticks_left[i] > 0) continue;
            jumped = true;
            scroller_.at_ping[i] = !scroller_.at_ping[i];
            const f32 seconds =
                scroller_.params[4 * i + (scroller_.at_ping[i] ? 1 : 3)];
            scroller_.ticks_left[i] = static_cast<i32>(std::floor(seconds * 10.0f));
        }
        if (!jumped) return;
        for (int i = 0; i < 2; ++i)
            scroll_[i] = scroller_.params[4 * i + (scroller_.at_ping[i] ? 0 : 2)];
        previous_scroll_ = scroll_;
        look_changed();
    } else if (scroller_.kind == ScrollerState::Kind::TREAD) {
        const Vector3 now = published_position_, before = previous_published_position_;
        if (now.x == before.x && now.y == before.y && now.z == before.z) return;
        // How far each tread, sideDist to either side, went forward.
        const Vector3 right = quat_rotate(published_orientation_, {1, 0, 0});
        const Vector3 right_before =
            quat_rotate(previous_published_orientation_, {1, 0, 0});
        const Vector3 ahead = quat_rotate(published_orientation_, {0, 0, 1});
        const Vector3 ahead_before =
            quat_rotate(previous_published_orientation_, {0, 0, 1});
        const auto went = [&](f32 side) {
            const Vector3 step{
                (now.x + right.x * side) - (before.x + right_before.x * side),
                (now.y + right.y * side) - (before.y + right_before.y * side),
                (now.z + right.z * side) - (before.z + right_before.z * side)};
            return 0.5f * (step.x * (ahead.x + ahead_before.x) +
                           step.y * (ahead.y + ahead_before.y) +
                           step.z * (ahead.z + ahead_before.z));
        };
        const f32 side = scroller_.params[0], multiplier = scroller_.params[1];
        previous_scroll_ = scroll_;
        scroll_[0] += went(side) * multiplier;
        scroll_[1] += went(-side) * multiplier;
        look_changed();
    }
}

bool Entity::is_intel_enabled(const std::string& type) const {
    auto it = intel_states_.find(type);
    return it != intel_states_.end() && it->second.enabled;
}

f32 Entity::get_intel_radius(const std::string& type) const {
    auto it = intel_states_.find(type);
    return it != intel_states_.end() ? it->second.radius : 0.0f;
}

void Entity::init_intel(const std::string& type, f32 radius) {
    // Declared, not switched on: a new handle is disabled (exe 0x00774dc0,
    // 0x007755a0) and only EnableIntel changes that. A radar under construction
    // sees nothing until its script says so.
    intel_states_[type] = IntelState{radius, false};
    ++intel_revision_;
    if (registry_) registry_->note_intel(entity_id_);
}

void Entity::enable_intel(const std::string& type) {
    // Only a type that was declared can be switched on. Unit.lua goes through a fixed list of
    // types for every unit, and would otherwise cloak them all.
    auto it = intel_states_.find(type);
    if (it == intel_states_.end()) return;
    it->second.enabled = true;
    ++intel_revision_;
}

void Entity::disable_intel(const std::string& type) {
    auto it = intel_states_.find(type);
    if (it == intel_states_.end()) return;
    it->second.enabled = false;
    ++intel_revision_;
}

void Entity::set_intel_radius(const std::string& type, f32 radius) {
    // Nothing for a type that was never declared (exe 0x006951ed).
    auto it = intel_states_.find(type);
    if (it == intel_states_.end()) return;
    it->second.radius = radius;
    ++intel_revision_;
}

} // namespace osc::sim
