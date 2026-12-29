#include "lua/lua_profiler.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <map>
#include <memory>
#include <unordered_map>
#include <utility>

extern "C" {
#include <lua.h>
}
#include <spdlog/spdlog.h>

namespace osc::lua {
namespace {

using clk = std::chrono::steady_clock;

struct Frame {
    std::string key;
    clk::time_point start;
    double children_ms = 0.0;
};

// The totals of one run, shared by the state and all its coroutines.
struct Run {
    // Ordered, so that the report is the same every time.
    std::map<std::string, ProfileEntry> totals;
    // All that were hooked, the main state first.
    std::vector<lua_State*> states;
};

struct State {
    // Each coroutine has its own, or one would close the calls of another.
    std::vector<Frame> stack;
    // The run this state belongs to; null only for an entry no run owns.
    std::shared_ptr<Run> run;
};

// By state, for the simulation and the interface can be measured apart. A coroutine has an
// entry of its own that points to the shared totals. Entries of dead coroutines do no harm.
std::unordered_map<lua_State*, State>& registry() {
    static std::unordered_map<lua_State*, State> r;
    return r;
}

// By which name a function was registered.
std::unordered_map<lua_CFunction, std::string>& cfunction_names() {
    static std::unordered_map<lua_CFunction, std::string> m;
    return m;
}

// A C function by its name, a Lua function by where it is defined, because it may have several
// names.
std::string describe(lua_State* L, lua_Debug* ar) {
    if (lua_getinfo(L, "nS", ar) == 0) return "?";
    const char* what = ar->what ? ar->what : "?";
    if (what[0] == 'C') {
        // First by the pointer, which is certain whatever the script calls it.
        if (lua_getinfo(L, "f", ar) != 0) {
            lua_CFunction cf = lua_iscfunction(L, -1) ? lua_tocfunction(L, -1)
                                                      : nullptr;
            std::string closure_name;
            // Checked methods share one C function, and the name is in its second upvalue.
            if (cf && lua_getupvalue(L, -1, 2) != nullptr) {
                if (lua_type(L, -1) == LUA_TSTRING) {
                    const char* value = lua_tostring(L, -1);
                    constexpr const char* prefix = "OSC_BINDING:";
                    if (value && std::string(value).find(prefix) == 0)
                        closure_name =
                            value + std::char_traits<char>::length(prefix);
                }
                lua_pop(L, 1); // closure upvalue
            }
            lua_pop(L, 1);
            if (!closure_name.empty()) return "C:" + closure_name;
            if (cf) {
                auto& names = cfunction_names();
                auto it = names.find(cf);
                if (it != names.end()) return "C:" + it->second;
            }
        }
        const char* n = (ar->name && *ar->name) ? ar->name : nullptr;
        if (n) return std::string("C:") + n;
        // Without a name: by the line it was called from.
        lua_Debug up;
        if (lua_getstack(L, 1, &up) && lua_getinfo(L, "Sl", &up) &&
            up.currentline > 0) {
            char cbuf[320];
            std::snprintf(cbuf, sizeof(cbuf), "C:? from %s:%d", up.short_src,
                          up.currentline);
            return cbuf;
        }
        return "C:? from <no lua frame>";
    }
    char buf[320];
    std::snprintf(buf, sizeof(buf), "%s:%d%s%s", ar->short_src,
                  ar->linedefined, (ar->name && *ar->name) ? " " : "",
                  (ar->name && *ar->name) ? ar->name : "");
    return buf;
}

void hook(lua_State* L, lua_Debug* ar) {
    auto it = registry().find(L);
    if (it == registry().end()) return;
    State& st = it->second;
    if (!st.run) return;

    if (ar->event == LUA_HOOKCALL) {
        st.stack.push_back({describe(L, ar), clk::now(), 0.0});
        return;
    }
    // There may be no frame, if the measuring began within a call.
    if (ar->event != LUA_HOOKRET && ar->event != LUA_HOOKTAILRET) return;
    if (st.stack.empty()) return;

    Frame f = st.stack.back();
    st.stack.pop_back();
    const double total =
        std::chrono::duration<double, std::milli>(clk::now() - f.start).count();
    const double self = total - f.children_ms;

    // Into the shared totals.
    ProfileEntry& e = st.run->totals[f.key];
    if (e.name.empty()) e.name = f.key;
    ++e.calls;
    e.self_ms += self;
    e.total_ms += total;

    if (!st.stack.empty()) st.stack.back().children_ms += total;
}

struct Sampled {
    std::string source;
    std::string name; // as the first call that was seen spelled it
    int line = 0;
    unsigned long long self = 0;
    unsigned long long within = 0; // counted once for a sample, however deep
    unsigned long long last = 0;   // the sample it was last counted for
};

struct Sampler {
    int every = 0;
    unsigned phase = 1;
    unsigned long long samples = 0;
    std::map<std::pair<const void*, int>, Sampled> functions;
} g_sampler;

void take_sample(lua_State* L, lua_Debug*) {
    lua_sethook(L, take_sample, LUA_MASKCOUNT, g_sampler.every);
    ++g_sampler.samples;
    lua_Debug ar;
    for (int level = 0; level < 64 && lua_getstack(L, level, &ar); ++level) {
        if (lua_getinfo(L, "S", &ar) == 0 || !ar.source || ar.linedefined < 0) continue;
        auto& f = g_sampler.functions[{ar.source, ar.linedefined}];
        if (f.source != ar.source) { // new, or the text of a freed function was here
            f = {};
            f.source = ar.source;
            f.line = ar.linedefined;
            if (lua_getinfo(L, "n", &ar) != 0 && ar.name) f.name = ar.name;
        }
        if (level == 0) ++f.self;
        if (f.last != g_sampler.samples) ++f.within;
        f.last = g_sampler.samples;
    }
}

} // namespace

void sampler_start(int every) { g_sampler.every = every; }

void sampler_attach(lua_State* L) {
    if (!L || g_sampler.every <= 0) return;
    // A thread that lives for 300 instructions must have its chance, so the first sample comes
    // after any number up to `every`.
    g_sampler.phase = g_sampler.phase * 1103515245u + 12345u;
    lua_sethook(L, take_sample, LUA_MASKCOUNT,
                1 + static_cast<int>((g_sampler.phase >> 8) %
                                     static_cast<unsigned>(g_sampler.every)));
}

void sampler_report(std::size_t top) {
    if (g_sampler.samples == 0) return;
    std::vector<const Sampled*> ranked;
    for (const auto& [key, f] : g_sampler.functions) ranked.push_back(&f);
    const auto share = [](unsigned long long n) {
        return 100.0 * static_cast<double>(n) / static_cast<double>(g_sampler.samples);
    };
    const auto list = [&](const char* what, unsigned long long Sampled::*count) {
        std::stable_sort(ranked.begin(), ranked.end(), [&](const auto* a, const auto* b) {
            return a->*count > b->*count;
        });
        spdlog::info("[LUASAMPLE] {} samples, one in {} instructions, {}:",
                     g_sampler.samples, g_sampler.every, what);
        for (std::size_t i = 0; i < std::min(top, ranked.size()); ++i)
            spdlog::info("[LUASAMPLE]   {:>5.1f}% self {:>5.1f}% with callees  {}:{} {}",
                         share(ranked[i]->self), share(ranked[i]->within),
                         ranked[i]->source, ranked[i]->line, ranked[i]->name);
    };
    list("by their own work", &Sampled::self);
    list("by what they and their callees did", &Sampled::within);
    g_sampler.functions.clear();
    g_sampler.samples = 0;
}

void note_cfunction_name(lua_CFunction fn, const char* name) {
    if (!fn || !name || !*name) return;
    auto& slot = cfunction_names()[fn];
    if (slot.empty()) { slot = name; return; }
    // One function may have several names; all are listed.
    if (slot.find(name) != std::string::npos) return;
    if (std::count(slot.begin(), slot.end(), '/') >= 3) return; // keep it short
    slot += '/';
    slot += name;
}

void hook_profiler_start(lua_State* L) {
    if (!L) return;
    State& st = registry()[L];
    st.stack.clear();
    st.run = std::make_shared<Run>();
    st.run->states.push_back(L);
    lua_sethook(L, hook, LUA_MASKCALL | LUA_MASKRET, 0);
}

bool hook_profiler_is_active(lua_State* main_state) {
    return main_state && registry().find(main_state) != registry().end();
}

void hook_profiler_attach_thread(lua_State* co, lua_State* main_state) {
    if (!co || !main_state) return;
    auto it = registry().find(main_state);
    if (it == registry().end()) return; // no live run — attach is a no-op
    State& st = registry()[co];
    st.stack.clear();
    st.run = it->second.run; // SAME totals as the main state's run
    st.run->states.push_back(co);
    lua_sethook(co, hook, LUA_MASKCALL | LUA_MASKRET, 0);
}

std::vector<ProfileEntry> hook_profiler_stop(lua_State* L) {
    std::vector<ProfileEntry> out;
    if (!L) return out;
    lua_sethook(L, nullptr, 0, 0);
    auto it = registry().find(L);
    if (it == registry().end()) return out;
    // All states of the run go, or a later one could meet an old entry at the same address.
    std::shared_ptr<Run> run = it->second.run;
    for (auto& kv : run->totals) out.push_back(kv.second);
    for (lua_State* s : run->states) registry().erase(s);
    std::sort(out.begin(), out.end(),
              [](const ProfileEntry& a, const ProfileEntry& b) {
                  return a.self_ms > b.self_ms;
              });
    return out;
}

void hook_profiler_report(lua_State* L, const char* label, std::size_t top) {
    auto entries = hook_profiler_stop(L);
    double whole = 0.0;
    for (const auto& e : entries) whole += e.self_ms;
    spdlog::info("[LUAPROF] {} — {} distinct function(s), {:.1f}ms of self "
                 "time (hook overhead included; rank, not magnitude)",
                 label, entries.size(), whole);
    const std::size_t n = std::min(top, entries.size());
    for (std::size_t i = 0; i < n; ++i) {
        const auto& e = entries[i];
        spdlog::info("[LUAPROF]   {:>6.1f}ms self {:>6.1f}ms total {:>7} call(s) "
                     "{:>5.1f}%  {}",
                     e.self_ms, e.total_ms, e.calls,
                     whole > 0.0 ? 100.0 * e.self_ms / whole : 0.0, e.name);
    }
}

} // namespace osc::lua
