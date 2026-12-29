#include "renderer/range_overlays.hpp"

#include "core/game_profile.hpp"
#include "lua/category_utils.hpp"
#include "sim/army_brain.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"

#include <algorithm>
#include <cctype>
#include <string_view>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace osc::renderer {

namespace {

// The combinations are never shown for one unit, only as a filter.
constexpr const char* ALL_MILITARY = "AllMilitary";
constexpr const char* ALL_INTEL = "AllIntel";

/// Field `key` of the table at the top of the stack goes on top of it.
void push_field(lua_State* L, const char* key) {
    lua_pushstring(L, key);
    if (lua_istable(L, -2)) {
        lua_gettable(L, -2);
    } else {
        lua_pop(L, 1);
        lua_pushnil(L);
    }
}

f32 number_field(lua_State* L, const char* key) {
    push_field(L, key);
    const f32 v = lua_isnumber(L, -1) ? static_cast<f32>(lua_tonumber(L, -1)) : 0;
    lua_pop(L, 1);
    return v;
}

bool true_field(lua_State* L, const char* key) {
    push_field(L, key);
    const bool v = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return v;
}

f32 max_of_range_field(lua_State* L, const char* key) {
    push_field(L, key);
    const f32 v = number_field(L, "Max");
    lua_pop(L, 1);
    return v;
}

std::string text_field(lua_State* L, const char* key) {
    push_field(L, key);
    std::string v = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    return v;
}

/// ERangeCategory: the order in which the exe's extractors are made (exe 0x007f3118).
int range_category(std::string_view name) {
    constexpr std::string_view NAMES[] = {
        "UWRC_Undefined", "UWRC_DirectFire", "UWRC_IndirectFire",
        "UWRC_AntiAir",   "UWRC_AntiNavy",   "UWRC_Countermeasure"};
    const auto* at = std::find(std::begin(NAMES), std::end(NAMES), name);
    return at == std::end(NAMES) ? 0 : static_cast<int>(at - std::begin(NAMES));
}
constexpr int ANY_CATEGORY = 6; // GetWeaponRange's "all of them" (0x8c5a78)
constexpr int COUNTERMEASURE = 5;

/// The weapon category an overlay shows, or -1.
int weapons_of(const std::string& overlay) {
    if (overlay == "DirectFire") return 1;
    if (overlay == "IndirectFire") return 2;
    if (overlay == "AntiAir") return 3;
    if (overlay == "AntiNavy") return 4;
    return -1;
}

std::array<f32, 4> color_field(lua_State* L, const char* key) {
    push_field(L, key);
    const std::array<f32, 4> c{number_field(L, "r"), number_field(L, "g"),
                               number_field(L, "b"), number_field(L, "a")};
    lua_pop(L, 1);
    return c;
}

RangeThickness thickness_field(lua_State* L, const char* key) {
    push_field(L, key);
    RangeThickness out;
    if (lua_istable(L, -1)) {
        lua_rawgeti(L, -1, 1);
        lua_rawgeti(L, -2, 2);
        out = {static_cast<f32>(lua_tonumber(L, -2)),
               static_cast<f32>(lua_tonumber(L, -1))};
        lua_pop(L, 2);
    }
    lua_pop(L, 1);
    return out;
}

} // namespace

void RangeOverlays::read_overlays(lua_State* L) {
    const int top = lua_gettop(L);
    lua_pushstring(L, "__osc_overlay_filters");
    lua_rawget(L, LUA_REGISTRYINDEX);
    std::vector<Overlay> now;
    if (lua_istable(L, -1)) {
        const int table = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, table) != 0) {
            if (lua_type(L, -2) == LUA_TSTRING && lua_istable(L, -1)) {
                Overlay o;
                o.name = lua_tostring(L, -2);
                o.normal = color_field(L, "normal");
                o.select = color_field(L, "select");
                o.rollover = color_field(L, "rollover");
                o.inner = thickness_field(L, "inner");
                o.outer = thickness_field(L, "outer");
                push_field(L, "categories");
                o.categories = lua_topointer(L, -1);
                lua_pop(L, 1);
                for (auto& old : overlays_)
                    if (old.name == o.name && old.categories == o.categories)
                        o.matches = std::move(old.matches);
                now.push_back(std::move(o));
            }
            lua_pop(L, 1);
        }
    }
    lua_settop(L, top);
    std::sort(now.begin(), now.end(),
              [](const Overlay& a, const Overlay& b) { return a.name < b.name; });
    overlays_ = std::move(now);
}

bool RangeOverlays::matches(lua_State* L, Overlay& overlay,
                            const std::string& blueprint) {
    const auto known = overlay.matches.find(blueprint);
    if (known != overlay.matches.end()) return known->second;
    const int top = lua_gettop(L);
    lua_pushstring(L, "__osc_overlay_filters");
    lua_rawget(L, LUA_REGISTRYINDEX);
    push_field(L, overlay.name.c_str());
    push_field(L, "categories");
    const bool yes =
        lua::categories_match(L, lua_gettop(L), ranges_of(L, blueprint).categories);
    lua_settop(L, top);
    overlay.matches.emplace(blueprint, yes);
    return yes;
}

const RangeOverlays::Ranges& RangeOverlays::ranges_of(
    lua_State* L, const std::string& blueprint) {
    const auto known = blueprints_.find(blueprint);
    if (known != blueprints_.end()) return known->second;

    Ranges out;
    out.categories = lua::blueprint_categories(L, blueprint);
    const int top = lua_gettop(L);
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    std::string key = blueprint;
    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    push_field(L, key.c_str());

    push_field(L, "Weapon");
    if (lua_istable(L, -1)) {
        i32 next = 0;
        for (int i = 1;; ++i) {
            lua_rawgeti(L, -1, i);
            if (!lua_istable(L, -1)) {
                lua_pop(L, 1);
                break;
            }
            WeaponRange w;
            w.category = range_category(text_field(L, "RangeCategory"));
            w.min = number_field(L, "MinRadius");
            w.max = number_field(L, "EffectiveRadius");
            if (w.max <= 0) w.max = number_field(L, "MaxRadius");
            if (!true_field(L, "DummyWeapon")) w.index = next++;
            out.weapons.push_back(w);
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);

    push_field(L, "Intel");
    out.radar = number_field(L, "RadarRadius");
    out.sonar = number_field(L, "SonarRadius");
    out.omni = number_field(L, "OmniRadius");
    out.jammer = std::max(max_of_range_field(L, "JamRadius"),
                          max_of_range_field(L, "SpoofRadius"));
    // The original takes SonarStealth and Cloak, the two flags, where the two field radii were
    // meant (exe 0x007f2e10).
    out.counter_intel =
        std::max({number_field(L, "RadarStealthFieldRadius"), out.jammer,
                  true_field(L, "SonarStealth") ? 1.0f : 0.0f,
                  true_field(L, "Cloak") ? 1.0f : 0.0f});
    lua_pop(L, 1);

    push_field(L, "Defense");
    push_field(L, "Shield");
    out.half_shield = number_field(L, "ShieldSize") * 0.5f;
    lua_pop(L, 2);

    push_field(L, "AI");
    out.misc = number_field(L, "StagingPlatformScanRadius");
    if (out.misc <= 0) out.misc = number_field(L, "GuardScanRadius");
    lua_settop(L, top);
    return blueprints_.emplace(blueprint, std::move(out)).first->second;
}

bool RangeOverlays::of_blueprint(const std::string& overlay,
                                 const Ranges& r, RangeRing& out) {
    out.inner = 0;
    const auto weapons = [&](int category) {
        f32 min = 0, max = 0;
        bool any = false;
        for (const auto& w : r.weapons) {
            if (w.category != category) continue;
            min = any ? std::min(min, w.min) : w.min;
            max = std::max(max, w.max);
            any = true;
        }
        out.inner = min;
        out.outer = max;
        return max > 0;
    };
    const auto radius = [&](f32 v) {
        out.outer = v;
        return v > 0;
    };
    if (const int category = weapons_of(overlay); category >= 0)
        return weapons(category);                       // 0x7f21f0
    if (overlay == "Defense")                           // 0x7f2520
        return radius(r.half_shield) || weapons(COUNTERMEASURE);
    if (overlay == "Miscellaneous") return radius(r.misc); // 0x7f2fd0
    if (overlay == "Radar") return radius(r.radar);
    if (overlay == "Sonar") return radius(r.sonar);
    if (overlay == "Omni") return radius(r.omni);
    if (overlay == "CounterIntel") return radius(r.counter_intel);
    return false;
}

bool RangeOverlays::of_unit(const std::string& overlay, const Ranges& r,
                            const sim::Unit& unit, RangeRing& out) {
    out.inner = 0;
    // UserUnit::GetWeaponRange (exe 0x008c5a00): the ranges as they are now.
    const auto weapons = [&](int category) {
        f32 min = 0, max = 0;
        bool any = false;
        for (const auto& w : r.weapons) {
            if (category != ANY_CATEGORY && w.category != category) continue;
            const auto& live = unit.weapons();
            const bool has =
                w.index >= 0 && static_cast<size_t>(w.index) < live.size();
            const f32 lo = has ? live[static_cast<size_t>(w.index)]->min_range : w.min;
            const f32 hi = has ? live[static_cast<size_t>(w.index)]->max_range : w.max;
            min = any ? std::min(min, lo) : lo;
            max = std::max(max, hi);
            any = true;
        }
        out.inner = min;
        out.outer = max;
        return max > 0;
    };
    const auto radius = [&](f32 v) {
        out.outer = v;
        return v > 0;
    };
    const auto intel = [&](const char* type) {
        const auto& states = unit.intel_states();
        const auto at = states.find(type);
        return at == states.end() ? 0.0f : at->second.radius;
    };
    const auto off = [&](const char* cap, i32 bit) {
        return unit.has_toggle_cap(cap) && unit.get_script_bit(bit);
    };

    if (const int category = weapons_of(overlay); category >= 0)
        return weapons(category);
    if (overlay == "Defense")                              // 0x7f2420
        return radius(r.half_shield) || weapons(COUNTERMEASURE);
    if (overlay == "Miscellaneous") return radius(r.misc); // 0x7f2f10
    if (overlay == ALL_MILITARY)                           // 0x7f1f40
        return (r.categories.contains("OVERLAYMISC") && radius(r.misc)) ||
               weapons(ANY_CATEGORY);
    if (overlay == "CounterIntel") {                       // 0x8c5c00
        if (off("RULEUTC_JammingToggle", 2) || off("RULEUTC_StealthToggle", 5))
            return false;
        return radius(std::max({r.jammer, intel("RadarStealthField"),
                                intel("SonarStealthField"), intel("CloakField")}));
    }
    if (off("RULEUTC_IntelToggle", 3)) return false;       // 0x8c5b20
    if (overlay == "Radar") return radius(intel("Radar"));
    if (overlay == "Sonar") return radius(intel("Sonar"));
    if (overlay == "Omni") return radius(intel("Omni"));
    if (overlay == ALL_INTEL)                              // 0x7f27a0
        return radius(std::max({intel("Radar"), intel("Sonar"), intel("Omni")}));
    return false;
}

const std::vector<RangeRingGroup>& RangeOverlays::collect(
    lua_State* L, const sim::SimState& sim, const Request& request) {
    groups_.clear();
    if (L) collect_overlays(L, sim, request);
    // Last, and whatever overlays there are, the ground that No Rush leaves one's own army
    // while it lasts (exe 0x007f4773, 0x007f4d60).
    const auto* army = request.army < 0 ? nullptr : sim.army_at(static_cast<size_t>(request.army));
    if (army && sim.no_rush_active()) {
        const Vector3 at = army->no_rush_centre();
        groups_.push_back({{0.2f, 0.2f, 0.2f, 0.2f}, {0.1f, 1.0f}, {1.0f, 2.0f},
                           {{at.x, at.z, 0, sim.no_rush_radius()}}, 1});
    }
    return groups_;
}

void RangeOverlays::collect_overlays(lua_State* L, const sim::SimState& sim,
                                     const Request& request) {

    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (const void* table = lua_topointer(L, -1); table != blueprint_table_) {
        blueprint_table_ = table;
        blueprints_.clear();
        overlays_.clear();
    }
    lua_pop(L, 1);
    read_overlays(L);
    if (overlays_.empty()) return;

    const auto single = [](const Overlay& o) {
        return o.name != ALL_MILITARY && o.name != ALL_INTEL;
    };
    const auto add = [&](const Overlay& o, const std::array<f32, 4>& color,
                         std::vector<RangeRing> rings, size_t in_view) {
        if (!rings.empty())
            groups_.push_back({color, o.inner, o.outer, std::move(rings), in_view});
    };

    // The building in hand, around the mouse itself (exe 0x007f49f0).
    if (request.render_build && !request.building.empty()) {
        const Ranges& ranges = ranges_of(L, request.building);
        for (auto& o : overlays_) {
            RangeRing ring{request.building_x, request.building_z, 0, 0};
            if (single(o) && matches(L, o, request.building) &&
                of_blueprint(o.name, ranges, ring))
                add(o, o.normal, {ring}, 1);
        }
    }

    // One's own units that are selected, and the one under the mouse (exe 0x007f4e20,
    // 0x007f4fc0).
    const auto own = [&](u32 id) -> const sim::Unit* {
        const auto* e = sim.entity_registry().find(id);
        if (!e || !e->is_unit() || e->destroyed() || e->army() != request.army)
            return nullptr;
        return static_cast<const sim::Unit*>(e);
    };
    const auto ring_of = [&](Overlay& o, const sim::Unit& unit,
                             std::vector<RangeRing>& out) {
        const Vector3 at = request.position(unit);
        RangeRing ring{at.x, at.z, 0, 0};
        if (!matches(L, o, unit.blueprint_id()) ||
            !of_unit(o.name, ranges_of(L, unit.blueprint_id()), unit, ring))
            return false;
        out.push_back(ring);
        return true;
    };
    std::vector<std::pair<const Overlay*, std::vector<RangeRing>>> chosen;
    std::set<u32> shown; // the units that have a ring among them
    if (request.render_selected && request.selected) {
        for (auto& o : overlays_) {
            if (!single(o)) continue;
            auto& rings = chosen.emplace_back(&o, std::vector<RangeRing>{}).second;
            for (const u32 id : *request.selected)
                if (const auto* unit = own(id); unit && ring_of(o, *unit, rings))
                    shown.insert(id);
        }
    }

    // The overlays that are switched on, for one's own units (exe 0x007f4c50, 0x007aede8).
    std::vector<Overlay*> active;
    lua_pushstring(L, "__osc_active_overlays");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_istable(L, -1)) {
        for (int i = 1, n = luaL_getn(L, -1); i <= n; ++i) {
            lua_rawgeti(L, -1, i);
            if (lua_type(L, -1) == LUA_TSTRING)
                for (auto& o : overlays_)
                    if (o.name == lua_tostring(L, -1)) active.push_back(&o);
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
    if (!active.empty()) {
        std::vector<std::array<std::vector<RangeRing>, 2>> rings(active.size());
        sim.entity_registry().for_each_unit([&](const sim::Entity& e) {
            if (e.army() != request.army || e.destroyed() || e.is_killed()) return;
            const auto& unit = static_cast<const sim::Unit&>(e);
            if (unit.is_being_built()) return;
            if (faf_selected_ranges_once() && shown.contains(unit.entity_id())) return;
            const Ranges& ranges = ranges_of(L, unit.blueprint_id());
            const Vector3 at = request.position(unit);
            const bool in_view = request.in_view(unit);
            for (size_t i = 0; i < active.size(); ++i) {
                RangeRing ring{at.x, at.z, 0, 0};
                if (matches(L, *active[i], unit.blueprint_id()) &&
                    of_unit(active[i]->name, ranges, unit, ring))
                    rings[i][in_view ? 0 : 1].push_back(ring);
            }
        });
        for (size_t i = 0; i < active.size(); ++i) {
            const size_t in_view = rings[i][0].size();
            auto all = std::move(rings[i][0]);
            all.insert(all.end(), rings[i][1].begin(), rings[i][1].end());
            add(*active[i], active[i]->normal, std::move(all), in_view);
        }
    }

    for (auto& [o, rings] : chosen) {
        const size_t count = rings.size();
        add(*o, o->select, std::move(rings), count);
    }
    if (request.render_highlighted) {
        if (const auto* unit = own(request.hovered)) {
            for (auto& o : overlays_) {
                if (!single(o)) continue;
                std::vector<RangeRing> rings;
                ring_of(o, *unit, rings);
                const size_t count = rings.size();
                add(o, o.rollover, std::move(rings), count);
            }
        }
    }
}

} // namespace osc::renderer
