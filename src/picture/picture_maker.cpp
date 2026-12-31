#include "picture/picture_maker.hpp"

#include "core/profiler.hpp"
#include "sim/army_brain.hpp"
#include "sim/bone_data.hpp"
#include "sim/projectile.hpp"
#include "sim/prop.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <algorithm>
#include <unordered_set>

namespace osc::picture {

/// Each string once. What is in it stays where it is, so a picture may be read while this grows.
class PictureMaker::Names {
public:
    /// `before` is what the same thing was called in the last picture; mostly it still is.
    Name keep(const std::string& text, const Name& before) {
        if (before.str() == text) return before;
        return text.empty() ? Name{} : Name{*kept_.insert(text).first};
    }

private:
    std::unordered_set<std::string> kept_;
};

namespace {

Kind kind_of(const sim::Entity& e) {
    if (e.is_projectile()) return Kind::Shot;
    if (e.is_shield()) return Kind::Shield;
    if (e.is_collision_beam()) return Kind::Beam;
    if (e.is_decoy()) return Kind::Decoy;
    return Kind::Other;
}

/// Moves along rows that are sorted by id, as whoever asks for one after the other does.
template <class Row>
class Before {
public:
    explicit Before(const std::vector<Row>* rows) : rows_(rows) {}
    const Row* operator()(u32 id) {
        while (rows_ && at_ < rows_->size() && (*rows_)[at_].id < id) ++at_;
        return rows_ && at_ < rows_->size() && (*rows_)[at_].id == id ? &(*rows_)[at_] : nullptr;
    }

private:
    const std::vector<Row>* rows_;
    size_t at_ = 0;
};

template <class Names>
void describe(Thing& t, const sim::Entity& e, Kind kind, const Thing& was, Names& names) {
    t.id = e.entity_id();
    t.army = e.army();
    t.kind = kind;
    t.destroyed = e.destroyed();
    t.killed = e.is_killed();
    t.hidden = e.viz_focus_player() == sim::VizMode::NEVER && e.viz_allies() == sim::VizMode::NEVER &&
               e.viz_enemies() == sim::VizMode::NEVER && e.viz_neutrals() == sim::VizMode::NEVER;
    t.jumps = e.jumps();
    t.place = {e.position(), e.orientation()};
    t.scale = {e.scale_x(), e.scale_y(), e.scale_z()};
    t.fraction_complete = e.fraction_complete();
    t.health = e.health();
    t.max_health = e.max_health();
    t.blueprint = names.keep(e.blueprint_id(), was.blueprint);
    t.mesh = names.keep(e.mesh_override(), was.mesh);
    t.parent = e.parent_entity_id();
    t.parent_bone = e.parent_bone();
    t.parent_offset = e.parent_offset();
    t.bones = e.bone_data();
    t.scroll_before = e.scroll_before();
    t.scroll_now = e.scroll_now();
}

std::shared_ptr<const Pose> pose_of(const sim::Unit& unit) {
    auto pose = std::make_shared<Pose>();
    pose->skeleton = unit.bone_data();
    pose->revision = unit.pose_revision();
    pose->jumped_from = unit.first_jumped_bone();
    const auto& local = unit.pose_local();
    if (pose->skeleton && local.size() == pose->skeleton->bones.size()) {
        pose->local = local;
    } else {
        pose->world = unit.world_pose();
        pose->palette = unit.animated_bone_matrices();
    }
    return pose;
}

} // namespace

PictureMaker::PictureMaker() = default;
PictureMaker::~PictureMaker() = default;

void PictureMaker::forget() {
    last_ = nullptr;
    names_ = nullptr;
    made_.clear();
    props_seen_ = 0;
}

std::shared_ptr<Picture> PictureMaker::empty_one() {
    for (const auto& picture : made_)
        if (picture.use_count() == 1) return picture; // only this list has it
    return made_.emplace_back(std::make_shared<Picture>());
}

std::shared_ptr<const Picture> PictureMaker::make(const sim::SimState& sim, i32 viewer) {
    PROFILE_ZONE("Picture::make");
    const Picture::Match match{&sim, sim::SimState::sim_generation()};
    if (!last_ || last_->match != match) {
        forget();
        names_ = std::make_shared<Names>();
    }
    const auto& registry = sim.entity_registry();
    const auto picture = empty_one();
    auto& p = *picture;
    p.match = match;
    p.tick = sim.tick_count();
    p.viewer = viewer;
    p.names = names_;
    p.in_fog = viewer >= 0 && sim.fog_presentation_enabled() && sim.visibility_grid();

    const i32 armies = static_cast<i32>(sim.army_count());
    p.armies.resize(static_cast<size_t>(armies));
    for (i32 a = 0; a < armies; ++a) {
        auto& army = p.armies[static_cast<size_t>(a)];
        army.color = sim.army_at(static_cast<size_t>(a))->color();
        army.regards.resize(static_cast<size_t>(armies));
        for (i32 b = 0; b < armies; ++b)
            army.regards[static_cast<size_t>(b)] = sim.is_ally(a, b)    ? Army::Regard::Ally
                                                   : sim.is_enemy(a, b) ? Army::Regard::Enemy
                                                                        : Army::Regard::Neutral;
    }

    static const Unit new_unit;
    static const Thing new_thing;
    static const Prop new_prop;
    static const Blip new_blip;
    const auto detect = [&](Thing& t, const sim::Entity& e) {
        const u8 flags = viewer < 0 ? u8{0} : sim.recon_flags(&e, static_cast<u32>(viewer));
        t.detected = (flags & sim::kReconNow) != 0;
        t.in_sight = (flags & sim::kReconLosNow) != 0;
    };

    // -- Units --
    p.units.resize(registry.unit_count());
    size_t at = 0;
    Before unit_before(last_ ? &last_->units : nullptr);
    registry.for_each_unit([&](const sim::Entity& e) {
        const auto& unit = static_cast<const sim::Unit&>(e);
        const Unit* known = unit_before(e.entity_id());
        const Unit& was = known ? *known : new_unit;
        Unit& u = p.units[at++];
        describe(u, unit, Kind::Unit, was, *names_);
        detect(u, unit);
        u.middle = sim::entity_middle(unit);
        u.pose = was.pose && was.pose->revision == unit.pose_revision() && was.pose->skeleton == unit.bone_data()
                     ? was.pose : pose_of(unit);
        u.bone_count = unit.animated_bone_count();
        u.hidden_bones = unit.hidden_bone_bits();
        u.footprint_x = unit.footprint_size_x();
        u.shield = unit.shield_ratio();
        u.fuel = unit.fuel_ratio();
        u.work = unit.work_progress();
        u.being_built = unit.is_being_built();
        u.being_upgraded = unit.has_unit_state("BeingUpgraded");
        u.flies = unit.is_air_unit();
        u.carried = unit.carried();
        u.on_carrier = false;
        if (u.carried) {
            const auto* by = registry.find(unit.transport_id() ? unit.transport_id() : unit.parent_entity_id());
            u.on_carrier = by && by->has_category("CARRIER");
        }
        u.as_blip = false;
        u.custom_name = names_->keep(unit.custom_name(), was.custom_name);
        u.underlay = names_->keep(unit.strategic_underlay(), was.underlay);
    });

    // -- Shots, shields and the like --
    p.others.clear();
    Before other_before(last_ ? &last_->others : nullptr);
    registry.for_each_other([&](const sim::Entity& e) {
        const Thing* known = other_before(e.entity_id());
        const Thing& was = known ? *known : new_thing;
        Thing& t = p.others.emplace_back();
        describe(t, e, kind_of(e), was, *names_);
        // Of one's own and of an ally's nobody asks.
        if (!p.friendly(t.army)) detect(t, e);
        if (t.kind == Kind::Shot) {
            const auto& shot = static_cast<const sim::Projectile&>(e);
            t.in_water = shot.in_water;
            // Its own place is already at the end of the beat, beyond what it hits.
            if (shot.impact_pending) t.place.position = shot.pending_position;
        } else if (t.kind == Kind::Shield) {
            t.radius = static_cast<const sim::Shield&>(e).radius();
        }
    });

    // -- Trees, rocks and wrecks --
    const u64 clock = registry.prop_clock();
    if (last_ && last_->props && props_seen_ == clock) {
        p.props = last_->props;
    } else {
        PROFILE_ZONE("Picture::props");
        // Only the cells in which something has changed are looked at again, and in them only what has.
        const bool goes_on = last_ && last_->props && last_->props->cells.size() == registry.prop_cells();
        auto props = goes_on ? std::make_shared<Props>(*last_->props) : std::make_shared<Props>();
        props->cells.resize(registry.prop_cells());
        for (size_t c = 0; c < props->cells.size(); ++c) {
            if (goes_on && registry.props_changed(c) <= props_seen_) continue;
            const auto before = props->cells[c];
            auto cell = std::make_shared<PropCell>();
            if (before) cell->props.reserve(before->props.size() + 1);
            registry.for_each_prop(c, [&](const sim::Entity& e) {
                const size_t i = cell->props.size();
                const Prop* known =
                    before && i < before->props.size() && before->props[i].id == e.entity_id() ? &before->props[i] : nullptr;
                if (known && e.look() <= props_seen_) {
                    cell->props.push_back(*known);
                    return;
                }
                Prop& t = cell->props.emplace_back();
                describe(t, e, Kind::Prop, known ? *known : new_prop, *names_);
                t.wreck = static_cast<const sim::Prop&>(e).copied_pose();
            });
            if (registry.grid_initialized()) {
                const auto box = registry.prop_box(c);
                cell->bounded = true;
                std::copy_n(box.lo, 3, cell->lo.begin());
                std::copy_n(box.hi, 3, cell->hi.begin());
            }
            props->cells[c] = cell->props.empty() ? nullptr : std::move(cell);
        }
        p.props = std::move(props);
    }

    // -- What something hangs on that is no unit --
    p.bearers.clear();
    const auto place_in = [](auto& rows, u32 id) {
        return std::lower_bound(rows.begin(), rows.end(), id, [](const auto& row, u32 wanted) { return row.id < wanted; });
    };
    for (const Thing& t : p.others) {
        const auto* e = t.parent == 0 ? nullptr : registry.find(t.parent);
        if (!e || e->is_unit()) continue;
        if (!e->is_prop()) {
            const auto bearer = place_in(p.others, t.parent);
            if (bearer != p.others.end() && bearer->id == t.parent) bearer->middle = sim::entity_middle(*e);
            continue;
        }
        const auto place = place_in(p.bearers, t.parent);
        if (place != p.bearers.end() && place->id == t.parent) continue;
        Prop bearer;
        describe(bearer, *e, Kind::Prop, new_prop, *names_);
        bearer.wreck = static_cast<const sim::Prop&>(*e).copied_pose();
        bearer.middle = sim::entity_middle(*e);
        detect(bearer, *e);
        p.bearers.insert(place, std::move(bearer));
    }

    // -- What the viewer knows of what it does not see --
    p.blips.clear();
    if (viewer >= 0) {
        Before blip_before(last_ && last_->viewer == viewer ? &last_->blips : nullptr);
        auto unit = p.units.begin();
        for (const auto* snap : sim.recon_presentations(static_cast<u32>(viewer))) {
            const Blip* known = blip_before(snap->entity_id);
            const Blip& was = known ? *known : new_blip;
            Blip& b = p.blips.emplace_back();
            b.id = snap->entity_id;
            b.army = snap->entity_army;
            using Presentation = sim::BlipSnapshot::Presentation;
            const auto shown = snap->presentation();
            b.shown = shown == Presentation::FrozenStructure ? Blip::Shown::Building
                      : shown == Presentation::KnownContact  ? Blip::Shown::Known
                                                             : Blip::Shown::Contact;
            b.layer = snap->layer;
            b.mobile = snap->mobile;
            b.seen = snap->seen_in_vision();
            b.dead = snap->dead;
            b.maybe_dead = (snap->flags & sim::kReconMaybeDead) != 0;
            b.place = {snap->last_known_position, snap->last_known_orientation};
            b.scale = {snap->scale_x, snap->scale_y, snap->scale_z};
            b.fraction_complete = snap->fraction_complete;
            b.health = snap->health;
            b.max_health = snap->max_health;
            b.footprint_x = snap->footprint_x;
            b.blueprint = names_->keep(snap->blueprint_id, was.blueprint);
            b.mesh = names_->keep(snap->mesh_override, was.mesh);
            b.source_blueprint = names_->keep(snap->source_blueprint, was.source_blueprint);
            b.palette_revision = snap->pose_revision;
            if (was.palette && was.palette_revision == snap->pose_revision &&
                was.palette->size() == snap->bone_matrices.size())
                b.palette = was.palette;
            else if (!snap->bone_matrices.empty())
                b.palette = std::make_shared<const std::vector<Matrix>>(snap->bone_matrices);

            while (unit != p.units.end() && unit->id < b.id) ++unit;
            if (p.in_fog && unit != p.units.end() && unit->id == b.id) unit->as_blip = true;
        }
    }

    p.deposits.clear();
    for (const auto& d : sim.resource_deposits())
        p.deposits.push_back({d.x, d.y, d.z, d.size, static_cast<u8>(d.type)});

    props_seen_ = clock;
    last_ = picture;
    return last_;
}

std::shared_ptr<const Picture> picture_of(const sim::SimState& sim, i32 viewer) {
    return PictureMaker{}.make(sim, viewer);
}

} // namespace osc::picture
