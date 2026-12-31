#pragma once
/// What the match hands over when a beat is done, for all that shows it to the player. Plain data:
/// nobody changes it afterwards, and whoever has one needs nothing of the match for it. PictureMaker
/// makes it.

#include "core/math_types.hpp"
#include "core/quaternion.hpp"
#include "core/types.hpp"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace osc::sim {
struct BoneData;
struct CopiedPose;
} // namespace osc::sim

namespace osc::picture {

using Matrix = std::array<f32, 16>; ///< by columns

struct Place {
    Vector3 position{};
    Quaternion orientation{};
    bool operator==(const Place&) const = default;
};

/// A string that many things share, such as the name of a blueprint. Good for as long as the picture.
class Name {
public:
    Name() : text_(&nothing()) {}
    explicit Name(const std::string& kept) : text_(&kept) {}
    const std::string& str() const { return *text_; }
    operator const std::string&() const { return *text_; }
    bool empty() const { return text_->empty(); }
    bool operator==(const Name& other) const { return text_ == other.text_ || *text_ == *other.text_; }

private:
    static const std::string& nothing() {
        static const std::string none;
        return none;
    }
    const std::string* text_;
};

enum class Kind : u8 { Unit, Prop, Shot, Shield, Beam, Decoy, Other };

/// Anything that stands or flies about.
struct Thing {
    u32 id = 0;
    i32 army = -1; ///< from 0; below that it is nobody's
    Kind kind = Kind::Other;
    // By the army that watches, now. Of its own it is both; without a map to look at neither.
    bool detected = false; ///< in any way, by radar as well
    bool in_sight = false;
    bool destroyed = false; ///< it goes at the end of the beat
    bool killed = false;
    bool hidden = false;    ///< from everybody, by its script (SetVizTo...)
    bool in_water = false;  ///< of a shot
    u32 jumps = 0;          ///< when this goes on there is nothing between its place before and this one
    Place place;            ///< a shot that is about to hit is where it hits
    std::array<f32, 3> scale{1, 1, 1};
    f32 fraction_complete = 1;
    f32 health = 0, max_health = 0;
    f32 radius = 0; ///< of a shield
    Name blueprint;
    Name mesh; ///< that a script gave it, instead of its blueprint's
    u32 parent = 0;
    i32 parent_bone = -1;
    Vector3 parent_offset{};
    /// Of its body, from its place: what bone -1 means. Known of a unit and of what something hangs on.
    Vector3 middle{};
    const sim::BoneData* bones = nullptr; ///< at rest; they stay for as long as the match
    /// How far the two strips on its texture have moved, a beat ago and now (mesh.fx, material.z and .w).
    std::array<f32, 2> scroll_before{}, scroll_now{};

    bool is_unit() const { return kind == Kind::Unit; }
    bool is_prop() const { return kind == Kind::Prop; }
    bool is_shot() const { return kind == Kind::Shot; }
    bool operator==(const Thing&) const = default;
};

/// How the bones of a unit stand. A new one only when it has changed.
struct Pose {
    const sim::BoneData* skeleton = nullptr;
    std::vector<Matrix> local; ///< each against its parent; empty if they do not fit the skeleton
    /// Bones from this one on did not come from where they were a beat ago: they jumped.
    i32 jumped_from = 0;
    u32 revision = 0; ///< sim::Unit::pose_revision
    /// Only without `local`: against the unit, and as the graphics card wants them.
    std::vector<Matrix> world, palette;
};

struct Unit : Thing {
    std::shared_ptr<const Pose> pose;
    u32 bone_count = 0;
    u64 hidden_bones = 0; ///< by a script; a bit for each of the first 64
    f32 footprint_x = 0;
    f32 shield = 0;       ///< how full, 0 without one
    f32 fuel = -1;        ///< how full, -1 for what needs none
    f32 work = 0;         ///< how far what it does has come
    bool being_built = false;
    bool being_upgraded = false; ///< it is what another one becomes
    bool flies = false;
    bool carried = false;
    bool on_carrier = false; ///< by a unit of the category CARRIER
    bool as_blip = false;    ///< who watches is shown what it knows of it, one of Picture::blips
    Name custom_name;
    Name underlay; ///< the mark under its strategic icon
};

/// A tree, a rock or a wreck.
struct Prop : Thing {
    std::shared_ptr<const sim::CopiedPose> wreck; ///< how the unit lay that it was
};

/// Those of one square of the map.
struct PropCell {
    bool bounded = false; ///< without a box while the map is not there yet
    std::array<f32, 3> lo{}, hi{}; ///< around their places
    std::vector<Prop> props;
};

struct Props {
    std::vector<std::shared_ptr<const PropCell>> cells; ///< null for one without any
};

/// What the army that watches knows of a unit that it does not see (sim::BlipSnapshot).
struct Blip {
    enum class Shown : u8 {
        Contact,  ///< detected, and nobody has looked at it yet
        Known,    ///< a unit that moves and has been seen
        Building, ///< as it was when somebody last saw it, whatever has become of it
    };
    u32 id = 0;
    i32 army = -1;
    Shown shown = Shown::Contact;
    u8 layer = 0; ///< the bit of sim::layer_to_bit
    bool mobile = false;
    bool seen = false;       ///< by somebody, once: so it is known what it is
    bool dead = false;       ///< and the army knows it
    bool maybe_dead = false; ///< gone, and nobody has looked since
    Place place;
    std::array<f32, 3> scale{1, 1, 1};
    f32 fraction_complete = 1;
    f32 health = 0, max_health = 0;
    f32 footprint_x = 0;
    Name blueprint, mesh; ///< as they were seen
    Name source_blueprint; ///< of the unit itself; not to be told to the player
    std::shared_ptr<const std::vector<Matrix>> palette; ///< of a building
    u32 palette_revision = 0;
};

struct Army {
    enum class Regard : u8 { Neutral, Ally, Enemy };
    std::array<u8, 3> color{};
    std::vector<Regard> regards; ///< the others, by number
};

/// A place for a mass or hydrocarbon extractor.
struct Deposit {
    f32 x = 0, y = 0, z = 0, size = 1;
    u8 type = 0; ///< 0 for mass, 1 for hydrocarbon
};

struct Picture {
    /// Which match it is of. The number of a unit means another one in the next.
    struct Match {
        const void* state = nullptr;
        u32 number = 0;
        bool operator==(const Match&) const = default;
    } match;
    u32 tick = 0;
    i32 viewer = -1; ///< the army for which it was made; below 0 somebody who only watches
    bool in_fog = false; ///< the viewer is shown a blip instead of a unit that its army does not see

    // By ascending id.
    std::vector<Unit> units;
    std::vector<Thing> others; ///< neither units nor props
    std::vector<Prop> bearers; ///< props that something hangs on, once more, for find()
    std::vector<Blip> blips;
    std::shared_ptr<const Props> props;
    std::vector<Army> armies;
    std::vector<Deposit> deposits;
    std::shared_ptr<const void> names; ///< keeps what each Name points to

    /// Null for what is not there, and for a prop on which nothing hangs.
    const Thing* find(u32 id) const;
    const Unit* find_unit(u32 id) const;
    const Blip* find_blip(u32 id) const;

    /// Does `army` take `other` for an ally? Each has its own opinion.
    bool is_ally(i32 army, i32 other) const { return regard(army, other) == Army::Regard::Ally; }
    bool is_enemy(i32 army, i32 other) const { return regard(army, other) == Army::Regard::Enemy; }
    /// Its own, or of one who takes who watches for an ally.
    bool friendly(i32 army) const { return army == viewer || (army >= 0 && is_ally(army, viewer)); }

private:
    Army::Regard regard(i32 army, i32 other) const;
};

} // namespace osc::picture
