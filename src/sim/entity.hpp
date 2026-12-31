#pragma once

#include "core/types.hpp"
#include "core/category_index.hpp"
#include "core/math_types.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

struct lua_State;

namespace osc::sim {

/// Radar, sonar, vision and so on. On Entity because scripts give intel to bare entities too.
struct IntelState {
    f32 radius = 0;
    bool enabled = false;
};

/// What an entity has painted into its army's intel grids: one circle for each
/// map::IntelLayer, where it is, its size and when it was last looked at
/// (retail's CIntelPosHandle). SimState owns the contents.
struct PaintedIntel {
    struct Circle {
        Vector3 at;
        u32 radius = 0;
        u32 tick = 0;
        bool on = false;
    };
    std::array<Circle, 8> circles;
    i32 army = -1;
    u32 revision = 0;    // the intel_revision() these circles are from
    bool stopped = true; // a unit's motion state at the last look
};

/// Only another name for osc::Vector3.
using Vector3 = osc::Vector3;

struct Quaternion {
    f32 x = 0, y = 0, z = 0, w = 1;
    bool operator==(const Quaternion&) const = default;
};

inline Vector3 quat_rotate(const Quaternion& q, const Vector3& v) {
    f32 t2  =  q.w * q.x;
    f32 t3  =  q.w * q.y;
    f32 t4  =  q.w * q.z;
    f32 t5  = -q.x * q.x;
    f32 t6  =  q.x * q.y;
    f32 t7  =  q.x * q.z;
    f32 t8  = -q.y * q.y;
    f32 t9  =  q.y * q.z;
    f32 t10 = -q.z * q.z;
    return {
        2.0f * ((t8 + t10) * v.x + (t6 -  t4) * v.y + (t3 + t7) * v.z) + v.x,
        2.0f * ((t4 +  t6) * v.x + (t5 + t10) * v.y + (t9 - t2) * v.z) + v.y,
        2.0f * ((t7 -  t3) * v.x + (t2 +  t9) * v.y + (t5 + t8) * v.z) + v.z
    };
}

/// Normalized linear interpolation the shorter way round, as the original's (exe 0x004f2580).
inline Quaternion quat_nlerp(const Quaternion& a, const Quaternion& b, f32 t) {
    f32 dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    f32 sign = dot < 0 ? -1.0f : 1.0f;
    Quaternion r = {
        a.x + t * (sign * b.x - a.x),
        a.y + t * (sign * b.y - a.y),
        a.z + t * (sign * b.z - a.z),
        a.w + t * (sign * b.w - a.w)
    };
    f32 len = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w);
    if (len > 1e-8f) {
        f32 inv = 1.0f / len;
        r.x *= inv; r.y *= inv; r.z *= inv; r.w *= inv;
    } else {
        r = a; // Degenerate case (near-antipodal): return start quaternion
    }
    return r;
}

inline Quaternion quat_multiply(const Quaternion& a, const Quaternion& b) {
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z
    };
}

/// Heading about Y, pitch about X, roll about Z, applied in that order (YXZ).
inline Quaternion euler_to_quat(f32 heading, f32 pitch, f32 roll) {
    f32 ch = std::cos(heading * 0.5f), sh = std::sin(heading * 0.5f);
    f32 cp = std::cos(pitch * 0.5f),   sp = std::sin(pitch * 0.5f);
    f32 cr = std::cos(roll * 0.5f),    sr = std::sin(roll * 0.5f);
    return {
        ch * sp * cr + sh * cp * sr,  // x
        sh * cp * cr - ch * sp * sr,  // y
        ch * cp * sr - sh * sp * cr,  // z
        ch * cp * cr + sh * sp * sr   // w
    };
}

/// Row-major, by Shepperd's method.
inline Quaternion rot_matrix_to_quat(const f32 m[9]) {
    f32 m00 = m[0], m01 = m[1], m02 = m[2];
    f32 m10 = m[3], m11 = m[4], m12 = m[5];
    f32 m20 = m[6], m21 = m[7], m22 = m[8];

    f32 trace = m00 + m11 + m22;
    Quaternion q;
    if (trace > 0) {
        f32 s = std::sqrt(trace + 1.0f) * 2.0f; // s = 4*w
        q.w = 0.25f * s;
        q.x = (m21 - m12) / s;
        q.y = (m02 - m20) / s;
        q.z = (m10 - m01) / s;
    } else if (m00 > m11 && m00 > m22) {
        f32 s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        q.w = (m21 - m12) / s;
        q.x = 0.25f * s;
        q.y = (m01 + m10) / s;
        q.z = (m02 + m20) / s;
    } else if (m11 > m22) {
        f32 s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        q.w = (m02 - m20) / s;
        q.x = (m01 + m10) / s;
        q.y = 0.25f * s;
        q.z = (m12 + m21) / s;
    } else {
        f32 s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        q.w = (m10 - m01) / s;
        q.x = (m02 + m20) / s;
        q.y = (m12 + m21) / s;
        q.z = 0.25f * s;
    }
    return q;
}

/// What moves an entity's tread or panel texture (Moho CTextureScroller).
/// An entity has one; adding another kind replaces what the first one does
/// (exe 0x0077ec20), and what it moved stays where it is.
struct ScrollerState {
    enum class Kind : u8 { NONE, TREAD, PINGPONG };

    Kind kind = Kind::NONE;
    /// As the script gave them. TREAD: sideDist, scrollMult. PINGPONG: ping1, pingSpeed1,
    /// pong1, pongSpeed1, ping2, pingSpeed2, pong2, pongSpeed2, where a speed is how many
    /// seconds the texture stays at that end.
    f32 params[8] = {};
    bool at_ping[2] = {};
    i32 ticks_left[2] = {};

    bool engaged() const { return kind != Kind::NONE; }
};

enum class VizMode : u8 { ALWAYS, INTEL, NEVER };

enum class CollisionShapeType : u8 { NONE, SPHERE, BOX };
struct CollisionShape {
    CollisionShapeType type = CollisionShapeType::NONE;
    f32 cx = 0, cy = 0, cz = 0; // center offset
    f32 sx = 0, sy = 0, sz = 0; // radius (sphere) or half-extents (box)
};

struct ChildAttachment {
    u32 entity_id = 0;
    i32 bone = -1; // which bone of parent the child is attached to
};

struct BoneData; // forward decl
class EntityRegistry; // forward decl for grid auto-notify

class Entity {
public:
    Entity() = default;
    virtual ~Entity() = default;

    u32 entity_id() const { return entity_id_; }
    void set_entity_id(u32 id) { entity_id_ = id; }

    i32 army() const { return army_; }
    void set_army(i32 a) { army_ = a; }

    const Vector3& position() const { return position_; }
    /// False for a position that is not a number: it is refused, the entity stays, and what
    /// moved it has to stop.
    bool set_position(const Vector3& p);
    /// What it is doing, for a report about it.
    virtual std::string activity() const { return {}; }

    /// Retail publishes all positions together after every job has run. What aims at a
    /// projectile reads the published position and movement.
    void publish_sim_position();
    void snap_sim_position();

    /// The cells of the collision grid that this entity is in, four ogrids wide, and
    /// when it came into them. EntityRegistry keeps both, for vanilla alone.
    struct GridCells {
        i32 x = 0, z = 0, across = 0, down = 0;
        bool operator==(const GridCells&) const = default;
        bool hold(i32 cx, i32 cz) const {
            return cx >= x && cx < x + across && cz >= z && cz < z + down;
        }
    };
    const GridCells& collision_cells() const { return collision_cells_; }
    u64 in_cells_since() const { return in_cells_since_; }
    void set_collision_cells(const GridCells& cells, u64 now) {
        collision_cells_ = cells;
        in_cells_since_ = now;
    }
    const Vector3& published_position() const { return published_position_; }
    const Vector3& previous_published_position() const { return previous_published_position_; }
    const Quaternion& published_orientation() const { return published_orientation_; }
    Vector3 published_movement() const;
    /// Did its last tick take it anywhere? A warp does not (exe 0x004f7550 on the two
    /// places; Moho keeps them at +0xac and +0xc8).
    bool has_moved() const {
        const Vector3 &now = published_position_, &before = previous_published_position_;
        return now.x != before.x || now.y != before.y || now.z != before.z;
    }
    f32 published_motion_scale() const { return published_motion_scale_; }
    f32 staged_motion_scale() const { return staged_motion_scale_; }
    void set_staged_motion_scale(f32 scale) { staged_motion_scale_ = scale; stir(); }

    /// Does the simulation look at it each tick? Everything is awake but the trees,
    /// rocks and wrecks that stand still, which are most of what is on a map. What
    /// moves one or starts a motor of it wakes it, for the same tick if its turn is
    /// still to come.
    bool awake() const { return awake_; }
    void set_awake(bool awake) { awake_ = awake; } ///< EntityRegistry's.
    /// Asked after a publication: would the next tick change nothing at all?
    virtual bool at_rest() const { return false; }

    /// The transform has no predecessor to blend from (a warp). Without a renderer nobody hears
    /// of it.
    void snap_presentation_transform();

    /// Entity:SinkAway: sinks by this much every tick. Two calls add up.
    void add_sink_away_motor(f32 displacement_y);
    void tick_sink_away_motors();
    f32 sink_away_displacement_y() const { return sink_away_displacement_y_; }

    // Ticked at the start of the entity's beat, from the motion that the beat before published
    // (Moho 0x1025e570).
    void set_scroller(ScrollerState::Kind kind, const f32* params, u32 n);
    void clear_scroller();
    const ScrollerState& scroller() const { return scroller_; }
    void tick_scroller();
    /// How far the two scrolling strips have moved, mesh.fx material.z and .w;
    /// `blend` runs from the previous beat (0) to this one (1).
    std::array<f32, 2> scroll(f32 blend) const {
        return {previous_scroll_[0] + (scroll_[0] - previous_scroll_[0]) * blend,
                previous_scroll_[1] + (scroll_[1] - previous_scroll_[1]) * blend};
    }

    const Quaternion& orientation() const { return orientation_; }
    bool set_orientation(const Quaternion& o); ///< false as set_position

    f32 health() const { return health_; }
    /// The bare value: a new entity's first health.
    void set_health(f32 h);
    /// Health that changed in play (exe 0x006803d0). The script's
    /// OnHealthChanged hears of it when it passes a quarter of the maximum.
    /// It runs Lua: the entity may be destroyed() when this returns.
    void set_health(f32 h, lua_State* L);
    /// Damage, repair, regeneration, and the scripts' SetHealth and
    /// AdjustHealth (exe 0x006802f0): between 0 and the maximum, and never up
    /// for what has been killed.
    void adjust_health(f32 delta, lua_State* L);

    f32 max_health() const { return max_health_; }
    void set_max_health(f32 h) { max_health_ = h; }

    f32 regen_rate() const { return regen_rate_; }
    void set_regen_rate(f32 r) { regen_rate_ = r; }

    f32 fraction_complete() const { return fraction_complete_; }
    void set_fraction_complete(f32 f) { fraction_complete_ = f; }

    /// The tick of its last update (retail +0x174). In FAF a target that has already moved this
    /// tick does not have its velocity added again for the lead.
    u32 last_update_tick() const { return last_update_tick_; }
    void set_last_update_tick(u32 t) { last_update_tick_ = t; }

    bool destroyed() const { return destroyed_; }
    void mark_destroyed() { destroyed_ = true; }
    /// `Destroy` was called for it (exe +0x1b9, set at 0x0068059f), and that is all
    /// Destroy does: it goes when the tick is over (SimState::queue_destroy). Until
    /// then scripts find it, and it answers them; `BeenDestroyed` tells. The engine
    /// is done with it at once, which is what destroyed() says.
    bool destroy_begun() const { return destroyed_ || destroy_begun_; }
    bool destroy_queued() const { return destroy_begun_; }
    void begin_destroy() { destroy_begun_ = true; }
    /// Its OnDestroy has begun (exe +0x1ba): after that nothing finds it any more.
    bool gone() const { return gone_; }
    void mark_gone() { gone_ = true; }
    /// Another army has it now, as another unit: this one does not die.
    bool changed_hands() const { return changed_hands_; }
    void set_changed_hands() { changed_hands_ = true; }
    /// Dead, or gone when the tick is over: what the original's searches leave out
    /// (IUnit::IsDead and DestroyQueued, the first two tests of 0x0058e3c0).
    bool dead_or_going() const { return killed_ || destroy_begun(); }

    const std::string& blueprint_id() const { return blueprint_id_; }
    void set_blueprint_id(const std::string& id) { blueprint_id_ = id; }

    int lua_table_ref() const { return lua_table_ref_; }
    void set_lua_table_ref(int ref) { lua_table_ref_ = ref; }
    // GetPosition returns the same Lua table each time, and refreshes it only then.
    int lua_position_ref() const { return lua_position_ref_; }
    void set_lua_position_ref(int ref) { lua_position_ref_ = ref; }

    /// The loop its script has set for it (SetAmbientSound), none if null. When it
    /// is heard is SimState::update_sounds()'s.
    struct AmbientSound {
        std::string bank, cue, cutoff;
        bool operator==(const AmbientSound&) const = default;
    };
    const AmbientSound* ambient_sound() const { return ambient_sound_.get(); }
    void set_ambient_sound(std::unique_ptr<AmbientSound> sound) {
        ambient_sound_ = std::move(sound);
    }
    u32 ambient_sound_handle() const { return ambient_sound_handle_; }
    void set_ambient_sound_handle(u32 h) { ambient_sound_handle_ = h; }

    const BoneData* bone_data() const { return bone_data_; }
    void set_bone_data(const BoneData* bd) { bone_data_ = bd; }
    /// Bones of this entity's own, not its blueprint's: a collision beam's.
    void set_own_bone_data(std::shared_ptr<const BoneData> bd) {
        own_bone_data_ = std::move(bd);
        bone_data_ = own_bone_data_.get();
    }

    bool do_not_target() const { return do_not_target_; }
    void set_do_not_target(bool b) { do_not_target_ = b; }
    bool reclaimable() const { return reclaimable_; }
    void set_reclaimable(bool b) { reclaimable_ = b; }

    const std::string& custom_name() const { return custom_name_; }
    void set_custom_name(const std::string& name) { custom_name_ = name; }

    f32 scale_x() const { return scale_x_; }
    f32 scale_y() const { return scale_y_; }
    f32 scale_z() const { return scale_z_; }
    void set_scale(f32 sx, f32 sy, f32 sz) { scale_x_ = sx; scale_y_ = sy; scale_z_ = sz; }

    VizMode viz_allies() const { return viz_allies_; }
    VizMode viz_enemies() const { return viz_enemies_; }
    VizMode viz_focus_player() const { return viz_focus_player_; }
    VizMode viz_neutrals() const { return viz_neutrals_; }
    void set_viz_allies(VizMode m) { viz_allies_ = m; }
    void set_viz_enemies(VizMode m) { viz_enemies_ = m; }
    void set_viz_focus_player(VizMode m) { viz_focus_player_ = m; }
    void set_viz_neutrals(VizMode m) { viz_neutrals_ = m; }

    const CollisionShape& collision_shape() const { return collision_shape_; }
    void set_collision_shape(const CollisionShape& s);
    /// No point of the shape is further from position() than this, however it is
    /// turned.
    f32 collision_reach() const { return collision_reach_; }

    // The mesh that a script gave it with SetMesh.
    const std::string& mesh_override() const { return mesh_override_; }
    void set_mesh_override(const std::string& path) { mesh_override_ = path; }

    /// Set once by Entity:Kill and never cleared. The scripts take seconds from there to
    /// Destroy, and code that must not act on a corpse asks this.
    bool is_killed() const { return killed_; }
    bool mark_killed();

    /// The mark under its strategic icon, by the name of the picture; empty is none
    /// (SetStrategicUnderlay, exe 0x00681b50).
    const std::string& strategic_underlay() const { return strategic_underlay_; }
    void set_strategic_underlay(std::string name) { strategic_underlay_ = std::move(name); }

    bool unselectable() const { return unselectable_; }
    void set_unselectable(bool b) { unselectable_ = b; }

    /// The interface shows something of this that has changed. If it is selected, the scripts
    /// hear of the same selection again and their panels ask anew (Moho 0x10456be0).
    /// AsNew is ours and vanilla's only, for a unit that can be selected again: after a short
    /// load the first selection may come before the panels exist, so it is reported as a new
    /// one.
    enum class UiRefresh : u8 { None, Again, AsNew };
    void request_ui_refresh(UiRefresh how = UiRefresh::Again) { ui_refresh_ = std::max(ui_refresh_, how); }
    UiRefresh take_ui_refresh() { return std::exchange(ui_refresh_, UiRefresh::None); }

    u32 parent_entity_id() const { return parent_entity_id_; }
    i32 parent_bone() const { return parent_bone_; }
    i32 attached_bone() const { return attached_bone_; }
    /// The offset is the attachment's: a new one starts without (exe 0x00692c2a).
    void set_parent(u32 pid, i32 pbone, i32 abone = -1) {
        parent_entity_id_ = pid; parent_bone_ = pbone; attached_bone_ = abone;
        parent_offset_ = {};
    }
    void clear_parent() { parent_entity_id_ = 0; parent_bone_ = -1; attached_bone_ = -1; }
    const Vector3& parent_offset() const { return parent_offset_; }
    void set_parent_offset(const Vector3& off) { parent_offset_ = off; }

    const std::vector<ChildAttachment>& children() const { return children_; }
    void add_child(u32 eid, i32 bone) { children_.push_back({eid, bone}); }
    void remove_child(u32 eid) {
        children_.erase(std::remove_if(children_.begin(), children_.end(),
            [eid](const ChildAttachment& c) { return c.entity_id == eid; }),
            children_.end());
    }
    void remove_children_at_bone(i32 bone) {
        children_.erase(std::remove_if(children_.begin(), children_.end(),
            [bone](const ChildAttachment& c) { return c.bone == bone; }),
            children_.end());
    }

    i32 grid_cell_x() const { return grid_cell_x_; }
    i32 grid_cell_z() const { return grid_cell_z_; }
    void set_grid_cell(i32 cx, i32 cz) { grid_cell_x_ = cx; grid_cell_z_ = cz; }
    void set_registry(EntityRegistry* r) { registry_ = r; }
    const EntityRegistry* registry() const { return registry_; }

    // On Entity because bare entities carry radar and vision too; Unit adds cloak and stealth.
    virtual bool is_intel_enabled(const std::string& type) const;
    virtual f32 get_intel_radius(const std::string& type) const;
    virtual void init_intel(const std::string& type, f32 radius);
    virtual void enable_intel(const std::string& type);
    virtual void disable_intel(const std::string& type);
    virtual void set_intel_radius(const std::string& type, f32 radius);
    const std::unordered_map<std::string, IntelState>& intel_states() const {
        return intel_states_;
    }
    /// Counts the changes to intel_states(); 0 while there never was any.
    u32 intel_revision() const { return intel_revision_; }
    std::unique_ptr<PaintedIntel>& painted_intel() { return painted_intel_; }

    /// Warp puts the circles where the entity is at once, however small the
    /// jump (exe 0x0067fd0f). True once after each warp.
    void note_warp() { warped_ = true; }
    bool take_warp() { return std::exchange(warped_, false); }

    // Which army the intel is for, if not the entity's own (-1). Scripted intel entities belong
    // to no army, and InitIntel names one.
    i32 intel_army() const { return intel_army_; }
    void set_intel_army(i32 a) { intel_army_ = a; }

    // On Entity because props have categories too: the scripts ask whether one is INVULNERABLE.
    const CategorySet& categories() const {
        return categories_;
    }
    bool has_category(const std::string& cat) const {
        return categories_.count(cat) > 0;
    }
    bool has_category(const CategoryName& cat) const {
        CategoryIndex& index = CategoryIndex::of(Side::Match);
        return index.matches(cat.number, categories_.number_in(index, Side::Match), is_unit());
    }
    void add_category(std::string cat) { categories_.insert(std::move(cat)); }

    virtual bool is_unit() const { return false; }
    virtual bool is_projectile() const { return false; }
    virtual bool is_prop() const { return false; }
    virtual bool is_shield() const { return false; }
    virtual bool is_decoy() const { return false; }
    bool is_collision_beam() const { return is_collision_beam_; }
    void set_collision_beam(bool b) { is_collision_beam_ = b; }

    bool beam_enabled() const { return beam_enabled_; }
    void set_beam_enabled(bool b) { beam_enabled_ = b; }
    /// Bone 0 of a beam is its muzzle and bone 1 where it strikes; the script does its area
    /// damage there.
    const Vector3& beam_origin() const { return beam_origin_; }
    void set_beam_origin(const Vector3& p) { beam_origin_ = p; }
    const Vector3& beam_endpoint() const { return beam_endpoint_; }
    void set_beam_endpoint(const Vector3& p) { beam_endpoint_ = p; }
    u32 beam_launcher_id() const { return beam_launcher_id_; }
    void set_beam_launcher_id(u32 id) { beam_launcher_id_ = id; }
    int beam_fx_ref() const { return beam_fx_ref_; }
    void set_beam_fx_ref(int r) { beam_fx_ref_ = r; }
    /// The weapon that drives this beam, by its index in the launcher; -1 for none, and the
    /// beam does nothing.
    i32 beam_weapon_index() const { return beam_weapon_index_; }
    void set_beam_weapon_index(i32 i) { beam_weapon_index_ = i; }
    /// Ticks until the next cast.
    i32 beam_check_countdown() const { return beam_check_countdown_; }
    void set_beam_check_countdown(i32 t) { beam_check_countdown_ = t; }
    /// The interval in ticks that the script passed when it made the beam; -1 for the
    /// blueprint's.
    i32 beam_check_interval() const { return beam_check_interval_; }
    void set_beam_check_interval(i32 t) { beam_check_interval_ = t; }
    /// There is one beam for each muzzle of a weapon.
    const std::string& beam_muzzle_bone() const { return beam_muzzle_bone_; }
    void set_beam_muzzle_bone(const std::string& b) { beam_muzzle_bone_ = b; }

    /// No point of the ground it claims is further from position() than this, to
    /// either side: a unit's skirt.
    virtual f32 site_reach() const { return 0; }

protected:
    void site_changed();
    void stir() {
        if (!awake_) rouse();
    }
    /// No motor of its own, and published where it is, with no movement.
    bool stands_still() const;

private:
    void rouse();
    bool awake_ = true;
    CategorySet categories_;
    u32 entity_id_ = 0;
    i32 army_ = -1;
    i32 intel_army_ = -1; // see intel_army() above
    Vector3 position_;
    Vector3 published_position_;
    Vector3 previous_published_position_;
    Quaternion published_orientation_;
    Quaternion previous_published_orientation_;
    f32 staged_motion_scale_ = 1;
    f32 published_motion_scale_ = 1;
    f32 sink_away_displacement_y_ = 0;
    ScrollerState scroller_;
    std::array<f32, 2> scroll_{}, previous_scroll_{};
    Quaternion orientation_;
    f32 health_ = 0;
    f32 max_health_ = 0;
    f32 regen_rate_ = 0;
    f32 fraction_complete_ = 1.0f;
    bool destroyed_ = false;
    bool destroy_begun_ = false;
    bool gone_ = false;
    bool changed_hands_ = false;
    u32 last_update_tick_ = 0;  // retail entity+0x174
    std::string blueprint_id_;
    int lua_table_ref_ = -2; // LUA_NOREF
    int lua_position_ref_ = -2; // released on unregister / SimState teardown
    std::unique_ptr<AmbientSound> ambient_sound_;
    u32 ambient_sound_handle_ = 0; ///< Active ambient loop (SoundHandle)
    const BoneData* bone_data_ = nullptr; // shared per-blueprint, not owned
    std::shared_ptr<const BoneData> own_bone_data_;
    bool do_not_target_ = false;
    bool reclaimable_ = true;
    UiRefresh ui_refresh_ = UiRefresh::None;
    std::unordered_map<std::string, IntelState> intel_states_;
    u32 intel_revision_ = 0;
    bool warped_ = false;
    std::unique_ptr<PaintedIntel> painted_intel_;
    std::string custom_name_;
    f32 scale_x_ = 1.0f;
    f32 scale_y_ = 1.0f;
    f32 scale_z_ = 1.0f;
    VizMode viz_allies_ = VizMode::INTEL;
    VizMode viz_enemies_ = VizMode::INTEL;
    VizMode viz_focus_player_ = VizMode::ALWAYS;
    VizMode viz_neutrals_ = VizMode::INTEL;
    CollisionShape collision_shape_;
    f32 collision_reach_ = 0;
    GridCells collision_cells_;
    u64 in_cells_since_ = 0;
    std::string mesh_override_;
    bool unselectable_ = false;
    std::string strategic_underlay_;
    bool killed_ = false;
    u32 parent_entity_id_ = 0;
    i32 parent_bone_ = -1;
    i32 attached_bone_ = -1;
    Vector3 parent_offset_;
    std::vector<ChildAttachment> children_;
    i32 grid_cell_x_ = -1; // spatial grid cell, -1 = not in grid
    i32 grid_cell_z_ = -1;
    EntityRegistry* registry_ = nullptr; // back-pointer for auto grid update
    bool is_collision_beam_ = false;
    bool beam_enabled_ = false;
    Vector3 beam_origin_;
    Vector3 beam_endpoint_;
    u32 beam_launcher_id_ = 0;
    int beam_fx_ref_ = -2; // LUA_NOREF — stored IEffect Lua table ref
    i32 beam_weapon_index_ = -1;
    i32 beam_check_countdown_ = 0;
    i32 beam_check_interval_ = -1;
    std::string beam_muzzle_bone_;
};

} // namespace osc::sim
