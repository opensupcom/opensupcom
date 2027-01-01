#pragma once
/// What the match hands over when a beat is done, for all that shows it to the player. Plain data:
/// nobody changes it afterwards, and whoever has one needs nothing of the match for it. PictureMaker
/// makes it.

#include "core/math_types.hpp"
#include "core/quaternion.hpp"
#include "core/types.hpp"
#include "map/heightmap.hpp"
#include "picture/effects.hpp"
#include "picture/name.hpp"
#include "picture/sight.hpp"

#include <array>
#include <memory>
#include <optional>
#include <vector>

namespace osc::sim {
struct BoneData;
struct CopiedPose;
} // namespace osc::sim

namespace osc::picture {

using Matrix = std::array<f32, 16>; ///< by columns

inline constexpr f64 BEAT_SECONDS = 0.1; ///< from one picture to the next

struct Place {
    Vector3 position{};
    Quaternion orientation{};
    bool operator==(const Place&) const = default;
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
    /// Of its body, from its place: what bone -1 means. Known of all but the props in their cells.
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

/// What a unit was told to do, as far as it is shown.
struct Order {
    /// The same for all who were given it (sim::UnitCommand::made). With its highest bit set nobody
    /// gave it, and it is its unit's alone.
    u64 id = 0;
    const char* name = nullptr; ///< and number, see sim::CommandName
    int number = 0;
    /// Where it leads: to a thing, wherever that is drawn, or to a place.
    enum class Goal : u8 { Nowhere, Place, Thing } goal = Goal::Nowhere;
    u32 thing = 0;
    Vector3 place{};
    bool goes_round = false; ///< to the back of the queue when it is done
    bool ferry = false;
    Name building; ///< that is to stand there
    Vector3 site{}; ///< where it would, on the ground
    bool operator==(const Order&) const = default;
};
struct Orders {
    std::vector<Order> queue;
    std::vector<Order> of_products; ///< what a factory that stands still tells them
    bool shown = false; ///< in the graph of orders (exe 0x0082c2e0)
    bool building = false; ///< there is something that it builds
    bool operator==(const Orders&) const = default;
};

/// How far what a unit has reaches now; its blueprint says how far it does at first.
struct Ranges {
    std::vector<std::array<f32, 2>> weapons; ///< least and most, by the number of the weapon
    f32 radar = 0, sonar = 0, omni = 0;
    f32 stealth = 0; ///< the widest of its fields that hide others
    bool jamming_off = false, stealth_off = false, intel_off = false; ///< by its switches
    u32 intel_revision = 0;
    bool operator==(const Ranges&) const = default;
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
    bool mobile = false;
    // Only of the viewer's own units, or of all if it has no army; null for one without any.
    std::shared_ptr<const Orders> orders;
    std::shared_ptr<const Ranges> ranges; ///< of its own alone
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

/// The beam of a weapon, from the muzzle to what it hits.
struct WeaponBeam {
    u32 id = 0; ///< of the thing that it is
    i32 side = -1; ///< the army of the unit that fires it
    Vector3 from{}, to{};
};

struct Circle {
    f32 x = 0, z = 0, radius = 0;
};

/// The ground shakes there, for one beat.
struct Shake {
    Circle where;
    f32 most = 0, least = 0; ///< in the middle and at the edge
};

/// What a script draws into the world to find its faults (DrawLine, DrawCircle), for one beat.
struct Drawn {
    bool circle = false;
    Vector3 from{}, to{};
    f32 radius = 0;
    std::array<f32, 4> color{};
};

/// The heights of the ground, by squares, where a building has levelled it since the first picture.
struct Heights {
    static constexpr u32 SIDE = 64;
    /// Row by row; the last ones of a row and of a column are as large as the map leaves them. Null
    /// where nothing has changed. Each has its heights a row at a time.
    std::vector<std::shared_ptr<const std::vector<u16>>> squares;
    /// Which part of a ground with so many heights a square is.
    static map::GridRect part(size_t square, u32 grid_width, u32 grid_height);
};

/// Which marks on the ground somebody has found, of the ids from number * Effects::PIECE on a bit for each.
struct MarksFound {
    u32 number = 0, ids = 0;
    bool operator==(const MarksFound&) const = default;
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
    std::shared_ptr<const Effects> effects;
    u32 newest_effect = 0; ///< no effect so far has a higher id
    std::vector<WeaponBeam> beams;

    // What the viewer sees; nothing without an army or without a map.
    std::shared_ptr<const Sight> sight;
    std::vector<Circle> looks; ///< around all that sees for it
    std::shared_ptr<const std::vector<MarksFound>> found; ///< by rising number, and none without a mark

    std::optional<Circle> no_rush; ///< the ground that is left to the viewer while it lasts
    std::vector<Shake> shakes;
    std::vector<Drawn> drawn;
    std::shared_ptr<const Heights> heights; ///< for who has a copy of the ground; null as long as it is as it was
    std::shared_ptr<const void> names; ///< keeps what each Name points to

    /// Null for what is not there, and for a prop on which nothing hangs.
    const Thing* find(u32 id) const;
    const Unit* find_unit(u32 id) const;
    const Blip* find_blip(u32 id) const;
    const WeaponBeam* find_beam(u32 id) const;
    /// Has the viewer found the mark? One without an army sees them all.
    bool shows_mark(u32 id) const { return marks_shown(id / Effects::PIECE) >> id % Effects::PIECE & 1u; }
    /// The same of a piece of Effects, by the bits of MarksFound.
    u32 marks_shown(u32 number) const;

    /// Does `army` take `other` for an ally? Each has its own opinion.
    bool is_ally(i32 army, i32 other) const { return regard(army, other) == Army::Regard::Ally; }
    bool is_enemy(i32 army, i32 other) const { return regard(army, other) == Army::Regard::Enemy; }
    /// Its own, or of one who takes who watches for an ally.
    bool friendly(i32 army) const { return army == viewer || (army >= 0 && is_ally(army, viewer)); }

private:
    friend class PictureMaker;
    Army::Regard regard(i32 army, i32 other) const;

    /// Where in a list by id the ids of each block begin: thousands of effects ask in every frame
    /// where the thing is that they hang on.
    struct Places {
        static constexpr u32 BLOCK = 64;
        std::vector<u32> first;
        template <class Rows>
        void note(const Rows& rows);
        template <class Rows>
        const typename Rows::value_type* find(const Rows& rows, u32 id) const;
    };
    Places units_at_, others_at_;
};

} // namespace osc::picture
