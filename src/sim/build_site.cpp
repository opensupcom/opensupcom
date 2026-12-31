// Where a building may stand. The builder, the AI that looks for a place and the interface ask
// the same.

#include "map/pathfinding_grid.hpp"
#include "map/terrain.hpp"
#include "sim/army_brain.hpp"
#include "sim/blueprint_bool.hpp"
#include "sim/sim_state.hpp"
#include "sim/surface_contact.hpp"
#include "sim/unit.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_map>

extern "C" {
#include <lua.h>
}

namespace osc::sim {

namespace {

enum class OnDeposit { Never, Mass, Hydrocarbon, Any };

/// What a blueprint says about the ground it wants.
struct SiteRules {
    bool mobile = false; // it has a MotionType and a speed (exe 0x00524f60, 0x00525d60)
    map::Footprint body; // and then this is all it needs of the ground
    bool in_rows = false; // DRAGBUILD
    Skirt foot, skirt;
    u8 layers = map::kLayerLand;  // Physics.BuildOnLayerCaps
    bool flattens = false;        // Physics.FlattenSkirt
    f32 max_variation = 1.0f;     // Physics.MaxGroundVariation (DLL 0x1010db3a)
    f32 min_water_depth = 0.0f;   // Footprint.MinWaterDepth
    OnDeposit deposit = OnDeposit::Never;
};

SiteRules read_site_rules(lua_State* L, const std::string& bp_id) {
    SiteRules r;
    if (!L) return r;
    r.foot = read_skirt(L, bp_id, true);
    r.skirt = read_skirt(L, bp_id);

    const int top = lua_gettop(L);
    const auto field = [&](int table, const char* key) {
        lua_pushstring(L, key);
        if (lua_istable(L, table)) lua_rawget(L, table);
        else { lua_pop(L, 1); lua_pushnil(L); }
        return lua_gettop(L);
    };
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    const int bp = field(lua_gettop(L), bp_id.c_str());
    if (const int categories = field(bp, "Categories"); lua_istable(L, categories))
        for (lua_pushnil(L); lua_next(L, categories) != 0; lua_pop(L, 1)) {
            const std::string_view name = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
            r.in_rows = r.in_rows || name == "DRAGBUILD";
        }
    const auto number = [&](int table, const char* key, f32& out) {
        if (const int v = field(table, key); lua_isnumber(L, v))
            out = static_cast<f32>(lua_tonumber(L, v));
        lua_pop(L, 1);
    };
    const int footprint = field(bp, "Footprint");
    number(footprint, "MinWaterDepth", r.min_water_depth);
    const int physics = field(bp, "Physics");
    f32 speed = 0;
    number(physics, "MaxSpeed", speed);
    const int motion_type = field(physics, "MotionType");
    const std::string_view motion = lua_isstring(L, motion_type) ? lua_tostring(L, motion_type) : "";
    if (speed != 0 && !motion.empty() && motion != "RULEUMT_None") {
        r.mobile = true;
        r.body.size_x = static_cast<u8>(std::clamp(r.foot.x.cells, 1.0f, 255.0f));
        r.body.size_z = static_cast<u8>(std::clamp(r.foot.z.cells, 1.0f, 255.0f));
        r.body.caps = motion == "RULEUMT_Air" ? u8{map::kLayerAir} : map::walked_layers(motion);
        r.body.min_water_depth = r.min_water_depth;
        number(footprint, "MaxWaterDepth", r.body.max_water_depth);
        number(footprint, "MaxSlope", r.body.max_slope);
    }
    number(physics, "MaxGroundVariation", r.max_variation);
    r.flattens = blueprint_bool(L, field(physics, "FlattenSkirt"), false);
    if (const int caps = field(physics, "BuildOnLayerCaps"); lua_istable(L, caps)) {
        r.layers = 0;
        for (const auto& [name, bit] : {std::pair{"LAYER_Land", map::kLayerLand},
                                        std::pair{"LAYER_Seabed", map::kLayerSeabed},
                                        std::pair{"LAYER_Sub", map::kLayerSub},
                                        std::pair{"LAYER_Water", map::kLayerWater}})
            if (blueprint_bool(L, field(caps, name), false)) r.layers |= bit;
    }
    if (const int v = field(physics, "BuildRestriction"); lua_isstring(L, v)) {
        const std::string_view name = lua_tostring(L, v);
        r.deposit = name == "RULEUBR_OnMassDeposit"          ? OnDeposit::Mass
                    : name == "RULEUBR_OnHydrocarbonDeposit" ? OnDeposit::Hydrocarbon
                    : name == "RULEUBR_Bridge"               ? OnDeposit::Any
                                                             : OnDeposit::Never;
    }
    lua_settop(L, top);
    return r;
}

} // namespace

/// SiteRules by blueprint id, of all that say how large they are or what ground they want. Both sides
/// ask, so it is written once and then only read.
struct SiteRuleBook {
    std::unordered_map<std::string, SiteRules> known;
    SiteRules unknown;

    const SiteRules& of(const std::string& bp_id) const {
        const auto at = known.find(bp_id);
        return at != known.end() ? at->second : unknown;
    }
};

namespace {

/// They may touch.
bool overlap(const GroundRect& a, const GroundRect& b) {
    return a.x0 < b.x1 && b.x0 < a.x1 && a.z0 < b.z1 && b.z0 < a.z1;
}

GroundRect skirt_of(const Unit& u) {
    return Skirt{{u.footprint_size_x(), u.skirt_size_x(), u.skirt_offset_x()},
                 {u.footprint_size_z(), u.skirt_size_z(), u.skirt_offset_z()}}
        .at(u.position().x, u.position().z);
}

/// Whether the box around its body, along the axes of the map, touches the rectangle.
bool body_touches(const Unit& u, const GroundRect& r) {
    const auto& shape = u.collision_shape();
    if (shape.type == CollisionShapeType::NONE) return false;
    const ContactBox box = world_collision_box(u);
    f32 x = shape.sx, z = shape.sx; // a ball
    if (shape.type == CollisionShapeType::BOX) {
        x = z = 0;
        for (size_t i = 0; i < box.axis.size(); ++i) {
            x += std::abs(box.axis[i].x) * box.extent[i];
            z += std::abs(box.axis[i].z) * box.extent[i];
        }
    }
    return box.center.x - x <= r.x1 && box.center.x + x >= r.x0 && box.center.z - z <= r.z1 &&
           box.center.z + z >= r.z0;
}

/// The layers left of the blueprint's once the ground under the skirt has been
/// looked at (exe 0x0056bcc0, 0x0056ba50, 0x0056c04c): too uneven leaves only
/// water, any of it under water no land, any of it too shallow only land. A
/// building that flattens its skirt is asked about the ring just outside it,
/// against the height it will flatten to.
u8 open_layers(const SiteRules& r, const GroundRect& skirt, const map::Heightmap& ground,
               f32 water) {
    f32 low = std::numeric_limits<f32>::max(), high = std::numeric_limits<f32>::lowest();
    const auto look = [&](i32 x, i32 z) {
        const f32 h = ground.get_height_at_grid(
            static_cast<u32>(std::clamp(x, 0, static_cast<i32>(ground.map_width()))),
            static_cast<u32>(std::clamp(z, 0, static_cast<i32>(ground.map_height()))));
        low = std::min(low, h);
        high = std::max(high, h);
    };
    const i32 x0 = static_cast<i32>(skirt.x0), z0 = static_cast<i32>(skirt.z0);
    const i32 x1 = static_cast<i32>(skirt.x1), z1 = static_cast<i32>(skirt.z1);
    f32 variation = 0;
    if (r.flattens) {
        for (i32 x = x0 - 1; x <= x1 + 1; ++x) { look(x, z0 - 1); look(x, z1 + 1); }
        for (i32 z = z0; z <= z1; ++z) { look(x0 - 1, z); look(x1 + 1, z); }
        const f32 flat = std::ceil(low);
        variation = std::max(high - flat, flat - low);
    } else {
        for (i32 x = x0; x <= x1; ++x)
            for (i32 z = z0; z <= z1; ++z) look(x, z);
        variation = high - low;
    }
    u8 layers = r.layers;
    if (variation > r.max_variation) layers &= ~(map::kLayerLand | map::kLayerSeabed);
    if (water > low) layers &= ~map::kLayerLand;
    if (high > water - r.min_water_depth)
        layers &= ~(map::kLayerSeabed | map::kLayerSub | map::kLayerWater);
    return layers;
}

/// A deposit as retail keeps it: whole ogrids (DLL 0x10133c60).
GroundRect ground_of(const ResourceDeposit& d) {
    const f32 size = std::trunc(d.size);
    const f32 x = std::nearbyint(d.x - size * 0.5f), z = std::nearbyint(d.z - size * 0.5f);
    return {x, z, x + size, z + size};
}

bool deposits_agree(const SiteRules& r, f32 x, f32 z,
                    const std::vector<ResourceDeposit>& deposits) {
    if (r.deposit == OnDeposit::Any) return true;
    const auto within = [](const GroundRect& a, const GroundRect& b) {
        return a.x0 >= b.x0 && a.z0 >= b.z0 && a.x1 <= b.x1 && a.z1 <= b.z1;
    };
    const GroundRect foot = r.foot.at(x, z), skirt = r.skirt.at(x, z);
    for (const auto& d : deposits) {
        const bool mass = d.type == ResourceDeposit::Mass;
        const GroundRect at = ground_of(d);
        if (r.deposit == OnDeposit::Never) {
            // The skirt keeps clear of it, by half an ogrid or by one and a
            // half (DLL 0x10134630).
            const f32 gap = mass ? 0.5f : 1.5f;
            if (overlap(skirt, {at.x0 - gap, at.z0 - gap, at.x1 + gap, at.z1 + gap}))
                return false;
        } else if (mass == (r.deposit == OnDeposit::Mass) &&
                   (within(foot, at) || within(at, foot))) {
            return true;
        }
    }
    return r.deposit == OnDeposit::Never;
}

/// What the blueprint, the ground and the deposits say (exe 0x0056bdb0), the
/// same to the simulation and to the interface. Empty when they agree.
///
/// What can move is asked one thing (0x0056bdc5): may it stand there, as on any
/// step it takes later. Its skirt, the layers and the unevenness that a building
/// is judged by, and deposits do not come into it.
const char* ground_refuses(const SiteRules& r, f32 x, f32 z, const map::Terrain* terrain,
                           const map::PathfindingGrid* grid,
                           const std::vector<ResourceDeposit>& deposits, u8& layers) {
    if (r.mobile) {
        const map::Ogrid at = r.body.origin(x, z);
        layers = grid ? grid->ground_layers(r.body, at) : r.body.caps;
        if (layers) return nullptr;
        const map::OgridRect rect = r.body.rect(at);
        const bool on_map = rect.x0 >= 0 && rect.z0 >= 0 &&
                            rect.x1 < static_cast<i32>(grid->grid_width()) &&
                            rect.z1 < static_cast<i32>(grid->grid_height());
        return on_map ? "ground" : "off-map";
    }
    layers = r.layers;
    if (terrain) {
        const GroundRect s = r.skirt.at(x, z);
        if (std::floor(s.x0) < 0 || std::floor(s.z0) < 0 ||
            std::ceil(s.x1) > static_cast<f32>(terrain->map_width()) ||
            std::ceil(s.z1) > static_cast<f32>(terrain->map_height()))
            return "off-map";
        layers = open_layers(r, s, terrain->heightmap(),
                             terrain->has_water() ? terrain->water_elevation() : -10000.0f);
        if (!layers) return "ground";
    }
    if (!deposits_agree(r, x, z, deposits))
        return r.deposit == OnDeposit::Never ? "on-deposit" : "needs-deposit";
    return nullptr;
}

/// The skirts of what the army has ordered and not begun, but for one order.
std::vector<GroundRect> ordered_skirts(const SiteRuleBook& book, const EntityRegistry& registry,
                                       i32 army, u64 but_for = 0) {
    std::vector<GroundRect> out;
    for (u32 id : registry.ordered_unit_ids(army)) {
        const Entity* e = registry.find(id);
        if (!e || e->destroyed() || e->army() != army) continue;
        for (const auto& c : static_cast<const Unit&>(*e).command_queue()) {
            if (c.type != CommandType::BuildMobile || c.blueprint_id.empty() ||
                (but_for != 0 && c.made == but_for))
                continue;
            out.push_back(book.of(c.blueprint_id).skirt.at(c.target_pos.x, c.target_pos.z));
        }
    }
    return out;
}

bool any_overlap(const std::vector<GroundRect>& rects, const GroundRect& with) {
    return std::any_of(rects.begin(), rects.end(),
                       [&](const GroundRect& r) { return overlap(r, with); });
}

/// Everything a site is held against. The list of the orders is made when a place first
/// gets as far as to need it, and serves all of them.
class Claims {
public:
    Claims(const SiteRuleBook& book, const EntityRegistry& registry, i32 army, u32 except)
        : book_(book), registry_(registry), army_(army), except_(except) {}

    /// `in_reach`: only a building whose body touches the skirt as well.
    bool building_on(const GroundRect& skirt, bool in_reach = false) const {
        return registry_.any_site_near(
            skirt.x0, skirt.z0, skirt.x1, skirt.z1, [&](const Entity& e) {
                const auto& u = static_cast<const Unit&>(e);
                return e.entity_id() != except_ && !u.is_mobile() && overlap(skirt_of(u), skirt) &&
                       (!in_reach || body_touches(u, skirt));
            });
    }
    const std::vector<GroundRect>& orders() const {
        if (!orders_)
            orders_ = army_ >= 0 ? ordered_skirts(book_, registry_, army_) : std::vector<GroundRect>{};
        return *orders_;
    }

private:
    const SiteRuleBook& book_;
    const EntityRegistry& registry_;
    i32 army_;
    u32 except_;
    mutable std::optional<std::vector<GroundRect>> orders_;
};

/// Exe 0x00727810: the ground, then the skirt of everything that cannot move,
/// finished or not and whoever's it is, then the ogrids under the footprint.
/// What can move is not asked about skirts (0x007278dc): its footprint may stand
/// on that of a building, and what flies or dives may be begun above or under one.
const char* refuses(const SiteRules& r, const Claims& claims, f32 x, f32 z,
                    const map::Terrain* terrain, const map::PathfindingGrid* grid,
                    const std::vector<ResourceDeposit>& deposits) {
    u8 layers = 0;
    if (const char* why = ground_refuses(r, x, z, terrain, grid, deposits, layers)) return why;
    if (!r.mobile && claims.building_on(r.skirt.at(x, z))) return "building";
    if (grid) {
        const GroundRect foot = r.foot.at(x, z);
        bool ground = false, water = false;
        for (i32 gz = static_cast<i32>(foot.z0); gz < static_cast<i32>(foot.z1); ++gz)
            for (i32 gx = static_cast<i32>(foot.x0); gx < static_cast<i32>(foot.x1); ++gx) {
                ground = ground || grid->ground_taken({gx, gz});
                water = water || grid->water_taken({gx, gz});
            }
        if (ground) layers &= ~(map::kLayerLand | map::kLayerSeabed);
        if (water) layers &= ~map::kLayerWater;
        if (!layers) return "occupied";
    }
    return nullptr;
}

/// A computer that looks for a place (exe 0x00583680) keeps every skirt clear of the
/// buildings, also that of what can move, and of what it has ordered. Those in the way of what
/// can move it finds by their bodies (0x00583957): two skirts that only overlap are no matter.
const char* refuses_who_looks(const SiteRules& r, const Claims& claims, f32 x, f32 z,
                              const map::Terrain* terrain, const map::PathfindingGrid* grid,
                              const std::vector<ResourceDeposit>& deposits) {
    if (const char* why = refuses(r, claims, x, z, terrain, grid, deposits)) return why;
    const GroundRect skirt = r.skirt.at(x, z);
    if (r.mobile && claims.building_on(skirt, /*in_reach=*/true)) return "building";
    // Ours: what the army has ordered. Retail's brain keeps a list of what `BuildStructure`
    // ordered.
    if (any_overlap(claims.orders(), skirt)) return "pending-build";
    return nullptr;
}

} // namespace

void SimState::read_site_rules() const {
    const auto book = std::make_shared<SiteRuleBook>();
    site_rules_ = book;
    if (!L_) return;
    const int top = lua_gettop(L_);
    book->unknown = osc::sim::read_site_rules(L_, "");
    lua_pushstring(L_, "__blueprints");
    lua_rawget(L_, LUA_GLOBALSINDEX);
    if (lua_istable(L_, -1)) {
        const int all = lua_gettop(L_);
        for (lua_pushnil(L_); lua_next(L_, all) != 0; lua_pop(L_, 1)) {
            if (lua_type(L_, -2) != LUA_TSTRING || !lua_istable(L_, -1)) continue;
            bool says = false;
            for (const char* what : {"Physics", "Footprint", "SizeX", "SizeZ"}) {
                if (says) break;
                lua_pushstring(L_, what);
                lua_rawget(L_, -2);
                says = !lua_isnil(L_, -1);
                lua_pop(L_, 1);
            }
            if (!says) continue;
            const std::string id = lua_tostring(L_, -2);
            book->known.emplace(id, osc::sim::read_site_rules(L_, id));
        }
    }
    lua_settop(L_, top);
}

bool SimState::can_build_at(const std::string& blueprint_id, f32 x, f32 z,
                            u32 exclude_entity_id, i32 army, std::string* refusal) const {
    if (blueprint_id.empty()) return true;
    if (!site_rules_) read_site_rules();
    const auto asked = army < 0 ? refuses : refuses_who_looks;
    const char* why = asked(site_rules_->of(blueprint_id),
                            Claims(*site_rules_, entity_registry_, army, exclude_entity_id), x, z,
                            terrain_.get(), pathfinding_grid_.get(), resource_deposits_);
    if (why && refusal) *refusal = why;
    return !why;
}

std::optional<Vector3> SimState::deposit_for_site(const std::string& blueprint_id, f32 x, f32 z,
                                                  f32 reach, bool mass_only) const {
    if (!site_rules_) read_site_rules();
    const SiteRules& rules = site_rules_->of(blueprint_id);
    const bool mass = rules.deposit == OnDeposit::Mass;
    if (!mass && rules.deposit != OnDeposit::Hydrocarbon) return std::nullopt;
    if (mass_only && !mass) return std::nullopt;

    // In whole ogrids, from the first one the building would stand on to the middle one
    // of the deposit. The first of two that are as near.
    const GroundRect foot = rules.foot.at(x, z);
    std::optional<Vector3> best;
    f32 nearest = std::numeric_limits<f32>::max();
    for (const auto& d : resource_deposits_) {
        if ((d.type == ResourceDeposit::Mass) != mass) continue;
        const GroundRect at = ground_of(d);
        const f32 middle = std::trunc(std::trunc(d.size) * 0.5f);
        const f32 mx = at.x0 + middle, mz = at.z0 + middle;
        const f32 away = std::sqrt((mx - foot.x0) * (mx - foot.x0) +
                                   (mz - foot.z0) * (mz - foot.z0));
        if (away >= nearest || away > reach) continue;
        nearest = away;
        best = Vector3{mx + 0.5f, 0.0f, mz + 0.5f};
    }
    if (best) best->y = build_height(blueprint_id, best->x, best->z);
    return best;
}

f32 SimState::build_row_step(const std::string& blueprint_id) const {
    if (!site_rules_) read_site_rules();
    const SiteRules& rules = site_rules_->of(blueprint_id);
    if (!rules.in_rows) return 0;
    const auto wide = [](const Skirt::Side& s) { return s.width != 0 ? s.width : s.cells; };
    return std::max(wide(rules.skirt.x), wide(rules.skirt.z));
}

Vector3 SimState::build_place(const std::string& blueprint_id, f32 x, f32 z) const {
    if (!site_rules_) read_site_rules();
    const GroundRect foot = site_rules_->of(blueprint_id).foot.at(x, z);
    x = (foot.x0 + foot.x1) * 0.5f;
    z = (foot.z0 + foot.z1) * 0.5f;
    return {x, build_height(blueprint_id, x, z), z};
}

f32 SimState::build_height(const std::string& blueprint_id, f32 x, f32 z) const {
    if (!terrain_) return 0;
    if (!site_rules_) read_site_rules();
    const SiteRules& rules = site_rules_->of(blueprint_id);
    u8 layers = rules.layers;
    if (rules.mobile) { // those it can stand on just there (0x00511d60)
        const auto* grid = pathfinding_grid_.get();
        const u8 there = grid ? grid->ground_layers(rules.body, rules.body.origin(x, z)) : u8{0};
        layers = there ? there : rules.body.caps;
    }
    return layers & map::kLayerSeabed ? terrain_->get_terrain_height(x, z) : surface_height(x, z);
}

bool SimState::can_order_build_at(const std::string& blueprint_id, f32 x, f32 z, i32 army,
                                  std::string* refusal, u64 but_for_order) const {
    if (!site_rules_) read_site_rules();
    const SiteRules& rules = site_rules_->of(blueprint_id);
    const auto refuse = [&](const char* why) {
        if (refusal) *refusal = why;
        return false;
    };
    u8 layers = 0;
    if (const char* why = ground_refuses(rules, x, z, terrain_.get(), pathfinding_grid_.get(),
                                         resource_deposits_, layers))
        return refuse(why);
    const GroundRect skirt = rules.skirt.at(x, z);
    if (const auto play = ground_in_play(); terrain_ && play) {
        constexpr f32 kMargin = 2.0f;
        if (skirt.x0 <= play->x0 + kMargin || skirt.z0 <= play->z0 + kMargin ||
            skirt.x1 >= play->x1 - kMargin || skirt.z1 >= play->z1 - kMargin)
            return refuse("edge");
    }
    const bool taken = entity_registry_.any_site_near(
        skirt.x0, skirt.z0, skirt.x1, skirt.z1, [&](const Entity& e) {
            const auto& u = static_cast<const Unit&>(e);
            // Only what the player knows of: a site that turns red would tell of a
            // building nobody has seen.
            return (!u.is_mobile() || u.is_being_built()) && overlap(skirt, skirt_of(u)) &&
                   (army < 0 || knows_of(u, static_cast<u32>(army)));
        });
    if (taken) return refuse("building");
    if (army >= 0 && any_overlap(ordered_skirts(*site_rules_, entity_registry_, army, but_for_order),
                                 skirt))
        return refuse("pending-build");
    return true;
}

bool SimState::find_valid_build_site(const std::string& blueprint_id, f32 x, f32 z, i32 army,
                                     u32 exclude_entity_id, f32* out_x, f32* out_z,
                                     f32 max_radius, i32 step) const {
    if (out_x) *out_x = x;
    if (out_z) *out_z = z;
    ai_build_site_census().snap_probes++;
    if (!site_rules_) read_site_rules();
    const SiteRules& rules = site_rules_->of(blueprint_id);
    if (blueprint_id.empty()) return true;
    const Claims claims(*site_rules_, entity_registry_, army, exclude_entity_id);
    if (rules.mobile) {
        if (step <= 0) step = std::max<i32>(8, std::max(rules.body.size_x, rules.body.size_z));
        // That far from the edge of the ground in play, or of the map for an army that may leave
        // that ground (0x00633530, asked at 0x005813c0).
        const f32 gap = static_cast<f32>(step);
        const auto take = [&](f32 px, f32 pz) {
            if (!on_army_ground(army, {px, 0, pz}, gap)) return false;
            if (refuses(rules, claims, px, pz, terrain_.get(), pathfinding_grid_.get(),
                        resource_deposits_))
                return false;
            const map::Ogrid at = rules.body.origin(px, pz);
            if (out_x) *out_x = rules.body.centre_x(at);
            if (out_z) *out_z = rules.body.centre_z(at);
            return true;
        };
        if (take(x, z)) return true;
        for (i32 ring = 1, tries = 0; tries < 900; ++ring)
            for (i32 i = -ring; i <= ring; ++i)
                for (i32 j = -ring; j <= ring; j += std::abs(i) == ring ? 1 : 2 * ring) {
                    ++tries;
                    ai_build_site_census().snap_probes++;
                    if (take(x + static_cast<f32>(i * step), z + static_cast<f32>(j * step)))
                        return true;
                }
        return false;
    }
    const auto open = [&](f32 px, f32 pz) {
        return !refuses_who_looks(rules, claims, px, pz, terrain_.get(), pathfinding_grid_.get(),
                                  resource_deposits_);
    };
    if (open(x, z)) return true;

    const int max_ring = static_cast<int>(max_radius);
    // By true distance, so the nearest place comes first; (dz, dx) decides between equals, so
    // every machine agrees.
    std::vector<std::pair<int, int>> ring;
    for (int r = 1; r <= max_ring; ++r) {
        ring.clear();
        for (int dz = -r; dz <= r; ++dz)
            for (int dx = -r; dx <= r; ++dx)
                if (std::max(std::abs(dx), std::abs(dz)) == r)
                    ring.emplace_back(dx, dz);
        std::sort(ring.begin(), ring.end(),
                  [](const std::pair<int, int>& a,
                     const std::pair<int, int>& b) {
                      const int da = a.first * a.first + a.second * a.second;
                      const int db = b.first * b.first + b.second * b.second;
                      if (da != db) return da < db;
                      if (a.second != b.second) return a.second < b.second;
                      return a.first < b.first;
                  });
        for (const auto& [dx, dz] : ring) {
            const f32 cx = x + static_cast<f32>(dx);
            const f32 cz = z + static_cast<f32>(dz);
            ai_build_site_census().snap_probes++;
            if (!open(cx, cz)) continue;
            if (out_x) *out_x = cx;
            if (out_z) *out_z = cz;
            return true;
        }
    }
    return false;
}

i32 SimState::first_free_place(const std::string& blueprint_id, i32 army,
                               const std::vector<Vector3>& places) const {
    if (!site_rules_) read_site_rules();
    const SiteRules& rules = site_rules_->of(blueprint_id);
    const Claims claims(*site_rules_, entity_registry_, army, 0);
    for (size_t i = 0; i < places.size(); ++i) {
        ai_build_site_census().slot_probes++;
        if (!refuses_who_looks(rules, claims, places[i].x, places[i].z, terrain_.get(),
                               pathfinding_grid_.get(), resource_deposits_))
            return static_cast<i32>(i);
    }
    return -1;
}

} // namespace osc::sim
