#include "lua/weak_tables.hpp"

#include "lua/lua_handles.hpp"
#include "sim/army_brain.hpp"
#include "sim/entity.hpp"
#include "sim/ieffect.hpp"
#include "sim/manipulator.hpp"
#include "sim/platoon.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"
#include "sim/weapon.hpp"
#include "lua/bindings/moho_internal.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstring>
#include <set>
#include <utility>

extern "C" {
#include <lua.h>
#include <lgc.h>
#include <lobject.h>
#include <lstate.h>
#include <lstring.h>
#include <ltable.h>
#include <ltm.h>
}

namespace osc::lua {
namespace {

/// Nothing is collected while the collector's list is walked.
class NoCollection {
public:
    explicit NoCollection(lua_State* L) : g_(G(L)), before_(g_->GCthreshold) {
        g_->GCthreshold = MAX_LUMEM;
    }
    ~NoCollection() { g_->GCthreshold = before_; }
    NoCollection(const NoCollection&) = delete;
    NoCollection& operator=(const NoCollection&) = delete;

private:
    global_State* g_;
    lu_mem before_;
};

template <typename Fn> void for_each_table(lua_State* L, Fn&& fn) {
    for (GCObject* o = G(L)->rootgc; o; o = o->gch.next)
        if (o->gch.tt == LUA_TTABLE) fn(&o->h);
}

/// fn(key, value) for what is in it; the key of the array part is made up in `index`.
template <typename Fn> void for_each_pair(const Table* t, Fn&& fn) {
    for (int i = 0; i < t->sizearray; ++i) {
        if (ttisnil(&t->array[i])) continue;
        TObject index;
        setnvalue(&index, static_cast<lua_Number>(i + 1));
        fn(&index, &t->array[i]);
    }
    for (int i = 0; i < sizenode(t); ++i) {
        const Node* n = &t->node[i];
        if (!ttisnil(&n->i_val)) fn(&n->i_key, &n->i_val);
    }
}

/// The field itself, without a metatable; null for nil.
const TObject* raw_field(lua_State* L, const Table* t, const char* name) {
    const TObject* v = luaH_getstr(const_cast<Table*>(t), luaS_new(L, name));
    return ttisnil(v) ? nullptr : v;
}

bool has_weak_values(lua_State* L, const Table* t) {
    if (!t->metatable) return false;
    const TObject* mode = luaH_getstr(t->metatable, G(L)->tmname[TM_MODE]);
    return ttisstring(mode) && std::strchr(svalue(mode), 'v');
}

std::string text_of(const TObject* key) {
    if (ttisstring(key)) return svalue(key);
    if (ttisnumber(key)) return std::to_string(static_cast<long long>(nvalue(key)));
    return std::string("a ") + (ttistable(key) ? "table" : "value");
}

/// By which names one gets to a table, up to four steps back. For a finding only: each
/// step looks through the whole heap.
std::string way_to(lua_State* L, const Table* wanted) {
    std::string way;
    for (int step = 0; step < 4 && wanted != hvalue(gt(L)); ++step) {
        const Table* holder = nullptr;
        std::string name;
        for_each_table(L, [&](const Table* t) {
            if (holder || t == wanted) return;
            for_each_pair(t, [&](const TObject* key, const TObject* value) {
                if (holder || !ttistable(value) || hvalue(value) != wanted) return;
                holder = t;
                name = text_of(key);
            });
        });
        if (!holder) break;
        way = way.empty() ? name : name + "." + way;
        wanted = holder;
    }
    return way.empty() ? "a table without a name" : way;
}

struct Handle {
    bool engine = false; ///< a table that stands, or stood, for an engine object
    std::string living;  ///< its kind while that is alive
    u32 id = 0;
};

const char* kind_of(const sim::Entity& e) {
    if (e.is_unit()) return "units";
    if (e.is_prop()) return "props";
    if (e.is_projectile()) return "projectiles";
    if (e.is_shield()) return "shields";
    return "other entities";
}

/// A handle that no check takes for a living thing: is its object known to be over?
bool surely_over(lua_State* L, sim::SimState& sim, const Table* t, u32 id) {
    const TObject* object = raw_field(L, t, "_c_object");
    if (!object || !ttislightuserdata(object) || !pvalue(object)) return true; // the engine cleared it
    if (const TObject* made = raw_field(L, t, "_c_sim_gen");
        made && ttisnumber(made) && static_cast<u32>(nvalue(made)) != sim::SimState::sim_generation())
        return true;
    if (raw_field(L, t, "_c_platoon_id")) return true; // its brain no longer has it
    if (const TObject* owner = raw_field(L, t, "_c_owner_id"); owner && ttisnumber(owner))
        id = static_cast<u32>(nvalue(owner));
    const auto* e = id ? sim.entity_registry().find(id) : nullptr;
    return id && (!e || e->destroyed());
}

/// What the table on top of the stack stands for, as every binding would decide it.
Handle handle_on_top(lua_State* L, sim::SimState& sim) {
    Handle h;
    const Table* t = static_cast<const Table*>(lua_topointer(L, -1));
    const auto number = [&](const char* name) {
        const TObject* v = raw_field(L, t, name);
        return v && ttisnumber(v) ? static_cast<f64>(nvalue(v)) : -1.0;
    };
    if (const TObject* blip = raw_field(L, t, "_c_blip")) {
        h.engine = true;
        h.id = static_cast<u32>(number("_c_entity_id"));
        if (!l_isfalse(blip) && (sim.entity_registry().find(h.id) || sim.any_blip_snapshot(h.id)))
            h.living = "blips";
        return h;
    }
    if (const f64 id = number("_c_id"); id >= 0) {
        h.engine = true;
        h.id = static_cast<u32>(id);
        if (const auto* fx = sim.effect_registry().find(h.id); fx && !fx->destroyed())
            h.living = fx->type() == sim::EffectType::DECAL ? "decals" : "effects";
        return h;
    }
    if (!raw_field(L, t, "_c_object")) return h;
    h.engine = true;
    h.id = handle_entity_id(L, -1);
    if (const auto* e = check_entity(L, -1)) {
        h.id = e->entity_id();
        if (!e->destroyed()) h.living = kind_of(*e);
    } else if (check_weapon(L, -1)) {
        h.living = "weapons";
    } else if (check_navigator(L, -1)) {
        h.living = "navigators";
    } else if (check_manipulator(L, -1)) {
        h.living = "manipulators";
    } else if (check_brain(L, -1)) {
        h.living = "brains";
    } else if (check_platoon(L, -1)) {
        h.living = "platoons";
    } else if (const TObject* p = raw_field(L, t, "_c_object");
               !raw_field(L, t, "_c_unit") && ttislightuserdata(p) && pvalue(p) &&
               sim::Waitable::is_live(Side::Match, static_cast<sim::Waitable*>(pvalue(p)))) {
        h.living = "events";
    } else if (!surely_over(L, sim, t, h.id)) {
        h.living = "unrecognised"; // nothing passes for dead because it was not understood
    }
    return h;
}

struct Entry {
    const Table* bag;
    const Table* value;
    std::string key;
    Handle handle;
};

} // namespace

WeakTableCheck collect_and_check_weak_tables(lua_State* L) {
    WeakTableCheck result;
    auto* sim = get_sim(L);
    if (!sim || !lua_checkstack(L, 8)) return result;

    std::vector<Entry> entries;
    std::map<const Table*, std::string> names; // of those that a finding is about
    {
        const NoCollection none(L);
        std::vector<const Table*> bags;
        for_each_table(L, [&](const Table* t) { if (has_weak_values(L, t)) bags.push_back(t); });
        for (const Table* bag : bags) {
            const size_t before = entries.size();
            for_each_pair(bag, [&](const TObject* key, const TObject* value) {
                if (!ttistable(value)) return;
                setobj2s(L->top, value);
                ++L->top;
                if (auto h = handle_on_top(L, *sim); h.engine)
                    entries.push_back({bag, hvalue(value), text_of(key), std::move(h)});
                lua_pop(L, 1);
            });
            result.tables += entries.size() > before;
        }
        // Where a dead one lies can only be said while the garbage around it is still there.
        if (spdlog::should_log(spdlog::level::debug))
            for (const auto& e : entries)
                if (e.handle.living.empty() && !names.contains(e.bag))
                    names.emplace(e.bag, way_to(L, e.bag));
    }
    for (const auto& e : entries) {
        if (e.handle.living.empty()) ++result.dead;
        else ++result.living[e.handle.living];
    }

    lua_setgcthreshold(L, 0); // all of it, now

    const NoCollection none(L);
    std::set<const Table*> bags;
    std::set<std::pair<const Table*, const Table*>> left;
    for_each_table(L, [&](const Table* t) {
        if (!has_weak_values(L, t)) return;
        bags.insert(t);
        for_each_pair(t, [&](const TObject*, const TObject* value) {
            if (ttistable(value)) left.emplace(t, hvalue(value));
        });
    });
    for (const auto& e : entries) {
        // A bag that was garbage itself has lost nothing that anybody could miss.
        if (!bags.contains(e.bag) || left.contains({e.bag, e.value})) continue;
        const std::string what = "#" + std::to_string(e.handle.id) + " out of " +
            (names.contains(e.bag) ? names[e.bag] : way_to(L, e.bag)) + "[" + e.key + "]";
        if (!e.handle.living.empty()) {
            result.lost.push_back("one of the " + e.handle.living + ", " + what);
        } else {
            ++result.dead_gone;
            spdlog::debug("[weak] dead and gone: {}", what);
        }
    }
    return result;
}

void log_weak_table_check(lua_State* L, unsigned tick) {
    const auto check = collect_and_check_weak_tables(L);
    std::string living;
    u32 all = 0;
    for (const auto& [kind, n] : check.living) {
        living += (living.empty() ? "" : ", ") + std::to_string(n) + " " + kind;
        all += n;
    }
    spdlog::info("[weak] tick={} tables={} living={} ({}) lost={} dead={} gone={}", tick,
                 check.tables, all, living.empty() ? "none" : living, check.lost.size(),
                 check.dead, check.dead_gone);
    for (const auto& what : check.lost)
        spdlog::error("[FAIL] weak tables: alive, and a collection took it: {}, tick {}", what, tick);
}

} // namespace osc::lua
