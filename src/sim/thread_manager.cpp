#include "sim/thread_manager.hpp"

#include "core/profiler.hpp"
#include "sim/waitable.hpp"

#include <algorithm>
#include <map>

#include <chrono>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <spdlog/spdlog.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::sim {

// The stack of a coroutine as debug.traceback writes it. After an error lua_resume has usually
// taken the frames away already; the place of the error is then only in the message.
static std::string build_thread_traceback(lua_State* co) {
    std::string tb;
    lua_Debug ar;
    for (int level = 0; lua_getstack(co, level, &ar); ++level) {
        if (!lua_getinfo(co, "Snl", &ar)) break;
        tb += "\n\t";
        const char* src = ar.short_src[0] ? ar.short_src
                                          : (ar.source ? ar.source : "?");
        tb += src;
        if (ar.currentline > 0) {
            tb += ":";
            tb += std::to_string(ar.currentline);
        }
        if (ar.name && ar.name[0]) {
            tb += ": in function '";
            tb += ar.name;
            tb += "'";
        } else if (ar.what && std::strcmp(ar.what, "main") == 0) {
            tb += ": in main chunk";
        } else if (ar.what && std::strcmp(ar.what, "C") == 0) {
            tb += ": in ?";
        }
    }
    return tb;
}

void ThreadManager::instruction_hook(lua_State* L, lua_Debug*) {
    luaL_error(L, "instruction count exceeded");
}

// For OSC_RUNAWAY_WATCHDOG: a thread that never yields stops the simulation without a word.
// This names it and does not end it, for retail has no limit.
// Describes a value without calling metamethods, since the thread may be in a bad state.
static std::string describe_value(lua_State* co, int idx) {
    switch (lua_type(co, idx)) {
        case LUA_TNUMBER:  return std::to_string(lua_tonumber(co, idx));
        case LUA_TSTRING:  return std::string("\"") + lua_tostring(co, idx) + "\"";
        case LUA_TBOOLEAN: return lua_toboolean(co, idx) ? "true" : "false";
        case LUA_TNIL:     return "nil";
        case LUA_TTABLE: {
            // The id says which entity or platoon it is.
            int abs = idx < 0 ? lua_gettop(co) + 1 + idx : idx;
            std::string out = "table";
            for (const char* key : {"_entity_id", "EntityId"}) {
                lua_pushstring(co, key);
                lua_rawget(co, abs);
                if (lua_isnumber(co, -1)) {
                    out += "(entity #" +
                           std::to_string(static_cast<long>(lua_tonumber(co, -1))) + ")";
                    lua_pop(co, 1);
                    break;
                }
                lua_pop(co, 1);
            }
            return out;
        }
        default:           return lua_typename(co, lua_type(co, idx));
    }
}

// When this resume began.
static std::chrono::steady_clock::time_point g_resume_started{};

// Counters for the log, for each manager: there is one for the simulation and one for the
// interface.
namespace {
constexpr u64 kThreadReportWindow = 1000;

struct ThreadProfileState {
    u64 window_ticks = 0;   // resume_all calls since last report
    u64 live_sum = 0;       // live population walked, summed per tick
    u64 resumed_sum = 0;    // resumes, summed per tick
    u64 lua_us_sum = 0;     // wall time inside lua_resume, summed per tick
    bool source_enabled = false; // OSC_THREAD_PROFILE=1 — per-fork-site buckets
    struct SourceBucket { u64 total_us = 0; u64 calls = 0; };
    std::map<std::string, SourceBucket> sources;
};
std::map<const ThreadManager*, ThreadProfileState> g_thread_profile;
} // namespace

void ThreadManager::runaway_hook(lua_State* L, lua_Debug*) {
    lua_sethook(L, nullptr, 0, 0);

    // The number of instructions only says when to look; what counts is the time. Much work
    // done once is no fault.
    constexpr double kReportAfterMs = 60.0;
    const double elapsed_ms =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - g_resume_started).count();
    if (elapsed_ms < kReportAfterMs) {
        // Not slow yet: look again after as many instructions.
        if (auto* mgr = [&]() -> ThreadManager* {
                lua_pushstring(L, "osc_thread_mgr");
                lua_rawget(L, LUA_REGISTRYINDEX);
                auto* m = static_cast<ThreadManager*>(lua_touserdata(L, -1));
                lua_pop(L, 1);
                return m;
            }()) {
            if (mgr->runaway_watchdog() > 0)
                lua_sethook(L, runaway_hook, LUA_MASKCOUNT,
                            mgr->runaway_watchdog());
        }
        return;
    }

    std::string tb = build_thread_traceback(L);

    lua_Debug ar;
    for (int level = 0; level < 3 && lua_getstack(L, level, &ar); ++level) {
        std::string locals;
        for (int n = 1; n <= 24; ++n) {
            const char* name = lua_getlocal(L, &ar, n);
            if (!name) break;
            if (name[0] != '(') {
                if (!locals.empty()) locals += ", ";
                locals += name;
                locals += "=";
                locals += describe_value(L, -1);
            }
            lua_pop(L, 1);
        }
        if (!locals.empty()) {
            tb += "\n\t  [level ";
            tb += std::to_string(level);
            tb += " locals] ";
            tb += locals;
        }
    }

    // A loop would be reported on every tick, so each stack is reported once.
    static std::set<std::string> reported;
    if (!reported.insert(tb).second) return;

    spdlog::warn("[runaway-thread] a forked thread has not yielded within the "
                 "watchdog budget; the sim cannot advance while it runs:{}",
                 tb.empty() ? std::string(" <no Lua frames>") : tb);
}

ThreadManager::ThreadManager(lua_State* L) : L_(L) {
    // OSC_STRICT_THREADS makes the first error of a thread fatal.
    if (const char* env = std::getenv("OSC_RUNAWAY_WATCHDOG")) {
        runaway_watchdog_ = static_cast<i32>(std::strtol(env, nullptr, 10));
        if (runaway_watchdog_ > 0) {
            spdlog::info("ThreadManager: runaway watchdog armed at {} instructions",
                         runaway_watchdog_);
        }
    }
    // OSC_THREAD_PROFILE=1 counts the time by where a thread was forked.
    if (const char* env = std::getenv("OSC_THREAD_PROFILE")) {
        if (env[0] != '\0' && std::strcmp(env, "0") != 0 &&
            std::strcmp(env, "false") != 0) {
            g_thread_profile[this].source_enabled = true;
            spdlog::info("ThreadManager: per-source resume profiling enabled "
                         "(OSC_THREAD_PROFILE)");
        }
    }
    if (const char* env = std::getenv("OSC_STRICT_THREADS")) {
        strict_threads_ = env[0] != '\0' &&
                          std::strcmp(env, "0") != 0 &&
                          std::strcmp(env, "false") != 0;
    }
}

namespace {
ThreadManager* manager_from(lua_State* L) {
    lua_pushstring(L, "osc_thread_mgr");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* mgr = static_cast<ThreadManager*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return mgr;
}
} // namespace

// `thread:Destroy()`, called with the coroutine.
static int l_thread_destroy(lua_State* L) {
    auto* mgr = manager_from(L);
    if (!mgr) return 0;

    if (lua_type(L, 1) == LUA_TTHREAD) {
        mgr->kill_thread_by_coroutine(lua_tothread(L, 1));
        return 0;
    }
    if (!lua_istable(L, 1)) return 0;
    lua_pushstring(L, "_c_ref");
    lua_rawget(L, 1);
    if (lua_isnumber(L, -1)) {
        const int ref = static_cast<int>(lua_tonumber(L, -1));
        if (ref >= 0) mgr->kill_thread(ref);
    }
    lua_pop(L, 1);
    return 0;
}

void ThreadManager::kill_thread_by_coroutine(lua_State* co) {
    if (!co) return;
    for (auto& t : threads_)
        if (t.coroutine == co) { t.dead = true; return; }
    for (auto& t : pending_threads_)
        if (t.coroutine == co) { t.dead = true; return; }
}

/// `Destroy` for all coroutines, by the metatable they share. The interface's config.lua sets
/// one of its own.
void ThreadManager::create_thread_metatable(lua_State* L, int thread_idx) {
    lua_pushstring(L, "__osc_thread_mt");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const bool already = lua_istable(L, -1) != 0;
    lua_pop(L, 1);
    if (already || !lua_getmetatable(L, thread_idx)) return;
    lua_pushstring(L, "Destroy");
    lua_pushcfunction(L, l_thread_destroy);
    lua_rawset(L, -3);
    lua_pushstring(L, "__osc_thread_mt");
    lua_insert(L, -2);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

void ThreadManager::register_in_registry(lua_State* L) {
    lua_pushstring(L, "osc_thread_mgr");
    lua_pushlightuserdata(L, this);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

int ThreadManager::fork_thread(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    int nargs = lua_gettop(L) - 1;

    lua_State* co = lua_newthread(L);

    // A debug hook belongs to one coroutine, so the profiler has to hear of new ones. A
    // function pointer, because src/sim must not include src/lua.
    if (fork_observer) fork_observer(co, L);

    // Keeps it from being collected.
    lua_pushvalue(L, -1);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);

    lua_pushvalue(L, 1); // function
    lua_xmove(L, co, 1);
    for (int i = 2; i <= nargs + 1; i++) {
        lua_pushvalue(L, i);
        lua_xmove(L, co, 1);
    }

    // Who called: the script's own line if there is one, else ForkThread's.
    std::string source_info;
    {
        lua_Debug ar;
        bool found = false;
        for (int level = 2; level >= 1 && !found; --level) {
            if (lua_getstack(L, level, &ar)) {
                lua_getinfo(L, "Sl", &ar);
                if (ar.source && ar.currentline > 0) {
                    source_info = std::string(ar.source) + ":" +
                                  std::to_string(ar.currentline);
                    found = true;
                }
            }
        }
    }

    // For the log: which line of the engineer manager forks, and who called it.
    if (source_info.find("engineermanager.lua") != std::string::npos) {
        std::string key = source_info;
        for (int level = 3; level <= 4; level++) {
            lua_Debug up;
            if (!lua_getstack(L, level, &up)) break;
            lua_getinfo(L, "Sl", &up);
            if (up.source && up.currentline > 0)
                key += " <- " + std::string(up.source) + ":" +
                       std::to_string(up.currentline);
        }
        engineer_fork_sites_[key]++;
    }

    ThreadEntry entry;
    entry.coroutine = co;
    entry.lua_ref = ref;
    entry.id = next_thread_id_++;
    const u32 handle = entry.id;

    // (fn, unit, manager, ticks).
    if (source_info.find("engineermanager.lua") != std::string::npos &&
        lua_gettop(L) >= 3 && lua_istable(L, 3)) {
        lua_pushvalue(L, 3);
        entry.captured_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        // Together with the manager, since the unit may point at another one.
        if (lua_istable(L, 2)) {
            lua_pushvalue(L, 2);
            entry.captured_unit_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        }
    }
    entry.wait_until_tick = 0; // resume immediately on next tick
    entry.dead = false;
    entry.source = std::move(source_info);
    entry.origin = CombatTally::current();

    // A fork whose owner is torn down already is refused: its trash bag has been emptied, so
    // nothing would ever end the thread. The owner is argument 2, and an empty `_c_object`
    // shows it. Destroy leaves the handle until the tick is over, so this only concerns forks
    // from OnDestroy or later.
    if (lua_istable(L, 2)) {
        lua_pushstring(L, "_c_object");
        lua_rawget(L, 2);
        if (lua_islightuserdata(L, -1) && lua_touserdata(L, -1) == nullptr) {
            entry.dead = true;
            ++forks_orphaned_;
            // FAF's defaultunits.lua does this for an aircraft that comes down outside the map.
            spdlog::debug("refused a fork whose owner was already "
                          "reaped, from {}",
                          entry.source.empty() ? "?" : entry.source);
        }
        lua_pop(L, 1);
    }

    // While the threads are walked the list must not change.
    if (resuming_) {
        pending_threads_.push_back(entry);
    } else {
        threads_.push_back(entry);
    }

    // The coroutine itself, as in retail: the scripts call coroutine.resume on it.
    (void)handle;
    const int thread_idx = lua_gettop(L);
    create_thread_metatable(L, thread_idx);

    return 1;
}

void ThreadManager::kill_thread(int handle) {
    for (auto& t : threads_) {
        if (t.id == static_cast<u32>(handle)) { t.dead = true; return; }
    }
    for (auto& t : pending_threads_) {
        if (t.id == static_cast<u32>(handle)) { t.dead = true; return; }
    }
}

void ThreadManager::kill_forked_since(u32 first_id) {
    for (auto* list : {&threads_, &pending_threads_})
        for (auto& t : *list)
            if (t.id >= first_id) t.dead = true;
}

namespace {
constexpr i32 kThreadDone = -1; // finished, errored or yielded no count
} // namespace

/// One turn (exe 0x004d0220): the number of ticks it yielded, or that it is over.
i32 ThreadManager::execute_thread(ThreadEntry& t, u64& lua_us_total) {
    // No hook for a very large budget, since a hook costs time.
    bool need_hook = (instruction_budget_ > 0 &&
                      instruction_budget_ < 1000000);
    if (need_hook) {
        lua_sethook(t.coroutine, instruction_hook,
                    LUA_MASKCOUNT, instruction_budget_);
    } else if (runaway_watchdog_ > 0) {
        lua_sethook(t.coroutine, runaway_hook,
                    LUA_MASKCOUNT, runaway_watchdog_);
    }

    // At first the function and its arguments are on the stack, after a yield nothing.
    int nargs = std::max(0, lua_gettop(t.coroutine) - 1);
    t.resumes++;
    g_resume_started = std::chrono::steady_clock::now();
    ++resumed_last_tick_;
    int status;
    // One steady_clock read pair per RESUME (not per walked thread).
    const auto lua_start = std::chrono::steady_clock::now();
    {
        PROFILE_ZONE("Sim::threads_lua");
        running_ = &t;
        const CombatTally::Scope scope(t.origin);
        status = lua_resume(t.coroutine, nargs);
        running_ = nullptr;
    }
    const u64 lua_us = static_cast<u64>(std::chrono::duration_cast<
        std::chrono::microseconds>(std::chrono::steady_clock::now() -
                                   lua_start).count());
    lua_us_total += lua_us;
    auto& profile = g_thread_profile[this];
    if (profile.source_enabled) {
        auto& b = profile.sources[t.source.empty() ? "<unknown>" : t.source];
        b.total_us += lua_us;
        ++b.calls;
    }

    if (need_hook || runaway_watchdog_ > 0) {
        lua_sethook(t.coroutine, nullptr, 0, 0);
    }

    if (status == 0) {
        // lua_resume returns 0 for a yield and for the end, so this looks at the frames, as
        // coroutine.status does.
        lua_Debug ar;
        if (lua_getstack(t.coroutine, 0, &ar) == 0) {
            // It is over.
            lua_settop(t.coroutine, 0);
            return kThreadDone;
        }
        if (lua_type(t.coroutine, 1) == LUA_TLIGHTUSERDATA) {
            // WaitFor: it sleeps until that is done.
            auto* waitable =
                static_cast<Waitable*>(lua_touserdata(t.coroutine, 1));
            waitable->set_waiting_thread_ref(static_cast<int>(t.id));
            lua_settop(t.coroutine, 0);
            t.suspended = t.parked = true;
            if (waitable->polled()) t.until = waitable;
            return 1;
        }
        // The first yielded value is the tick count, truncated. Nothing
        // yielded ends the thread quietly; anything that is not a count ends
        // it with an error (0x004d0336..0x004d03fa).
        const int type = lua_type(t.coroutine, 1);
        const double value =
            type == LUA_TNUMBER ? lua_tonumber(t.coroutine, 1) : 0.0;
        lua_settop(t.coroutine, 0); // clear yielded values
        if (type == LUA_TNONE) return kThreadDone;
        // Out of the integer range retail's conversion gives INT_MIN.
        const i32 count = value > -2147483649.0 && value < 2147483648.0
                              ? static_cast<i32>(value)
                              : INT32_MIN;
        if (type == LUA_TNUMBER && count >= 0) return count;
        ++error_count_;
        spdlog::error("Forked-thread error: Invalid args to yield(); {} "
                      "[forked at {}]",
                      type == LUA_TNUMBER ? "tick count must be >=0"
                                          : "expected tick count",
                      t.source.empty() ? "?" : t.source);
        return kThreadDone;
    } else {
        // As in retail the thread ends and the game goes on. The message is copied before
        // anything else, because after an error there is usually no stack to print, and an
        // error may be a value that is not a string.
        const char* err = lua_tostring(t.coroutine, -1);
        std::string err_msg =
            err ? std::string(err)
                : std::string("(non-string error object: ") +
                      lua_typename(t.coroutine,
                                   lua_type(t.coroutine, -1)) +
                      ")";
        std::string traceback = build_thread_traceback(t.coroutine);
        ++error_count_;
        spdlog::error("Forked-thread error: {} [forked at {}]{}",
                      err_msg,
                      t.source.empty() ? "?" : t.source,
                      traceback.empty()
                          ? std::string(" (stack unwound; Lua 5.0 resume "
                                        "errors carry no traceback)")
                          : ("\nstack traceback:" + traceback));
        // Logged above; now the process ends.
        if (strict_threads_) {
            spdlog::critical(
                "OSC_STRICT_THREADS: forked-thread error is fatal — {} "
                "[forked at {}]",
                err_msg,
                t.source.empty() ? "?" : t.source);
            std::abort();
        }
        return kThreadDone;
    }
}

void ThreadManager::take_turn(ThreadEntry& t, u32 current_tick, u64& lua_us_total) {
    // Exe 0x004091f0. The count is lowered before it is tested, so WaitTicks(n) goes on max(1,
    // n - 1) ticks later, and the scripts reckon with that. A count of zero runs the thread
    // again at once.
    i32 count = 0;
    while (count == 0 && !t.dead) {
        count = execute_thread(t, lua_us_total);
        if (count == kThreadDone) t.dead = true;
    }
    if (t.suspended) {
        t.wait_until_tick = INT32_MAX;
    } else if (count > 0) {
        t.wait_until_tick = static_cast<i32>(std::min<i64>(
            static_cast<i64>(current_tick) + std::max(1, count - 1),
            INT32_MAX));
    }
}

void ThreadManager::still_in_this_beat(u32 first) {
    if (resuming_ || first == next_thread_id_) return;
    if (this_beat_first_ == 0) this_beat_first_ = first;
    this_beat_end_ = next_thread_id_;
}

void ThreadManager::run_in_this_beat(u32 current_tick) {
    if (this_beat_first_ == 0) return;
    const u32 first = std::exchange(this_beat_first_, 0);
    size_t at = threads_.size();
    while (at > 0 && threads_[at - 1].id != first) --at;
    if (at == 0) return; // it has had its turn
    --at;
    const size_t there = threads_.size();
    u64 lua_us = 0;
    resuming_ = true;
    for (;;) {
        for (; at < threads_.size(); ++at) {
            auto& t = threads_[at];
            const bool asked = at >= there || (t.id >= first && t.id < this_beat_end_);
            if (asked && !t.dead && t.wait_until_tick <= static_cast<i32>(current_tick))
                take_turn(t, current_tick, lua_us);
        }
        if (pending_threads_.empty()) break;
        threads_.insert(threads_.end(), pending_threads_.begin(), pending_threads_.end());
        pending_threads_.clear();
    }
    resuming_ = false;
    lua_resume_us_total_ += lua_us;
}

void ThreadManager::resume_all(u32 current_tick) {
    // Only lua_resume is timed here. What the scheduler itself costs is the rest of
    // Sim::threads.
    auto& profile = g_thread_profile[this];
    ++profile.window_ticks;
    size_t live_this_tick = 0;
    u64 lua_us_this_tick = 0;

    resuming_ = true;
    resumed_last_tick_ = 0;
    this_beat_first_ = 0;

    // Threads that are forked here still have their turn in this pass. FAF's PlatoonDisband
    // depends on it, by comparing CreationTime with the present time. The limit keeps a storm
    // of forks from stopping the game.
    constexpr int kMaxDrainPasses = 8;
    int drain_passes = 0;
    size_t i = 0;
    for (;;) {
    for (; i < threads_.size(); i++) {
        auto& t = threads_[i];
        if (!t.dead) ++live_this_tick;
        if (t.until && (!Waitable::is_live(Side::Watcher, t.until) || t.until->is_done())) {
            t.until = nullptr;
            t.suspended = t.parked = false;
            t.wait_until_tick = 0;
        }
        if (t.dead || t.wait_until_tick > static_cast<i32>(current_tick))
            continue;
        take_turn(t, current_tick, lua_us_this_tick);
    }

        if (pending_threads_.empty()) break;
        if (++drain_passes > kMaxDrainPasses) break;
        // i already sits at threads_.size(), i.e. the first new entry.
        threads_.insert(threads_.end(), pending_threads_.begin(),
                        pending_threads_.end());
        pending_threads_.clear();
    }

    resuming_ = false;

    // The rest has its turn on the next tick.
    if (!pending_threads_.empty()) {
        threads_.insert(threads_.end(), pending_threads_.begin(),
                        pending_threads_.end());
        pending_threads_.clear();
    }

    cleanup_dead_threads();

    profile.live_sum += live_this_tick;
    profile.resumed_sum += resumed_last_tick_;
    profile.lua_us_sum += lua_us_this_tick;
    lua_resume_us_total_ += lua_us_this_tick;
    if (profile.window_ticks >= kThreadReportWindow) {
        const u64 n = profile.window_ticks;
        // Only for a profile.
        const bool asked = profile.source_enabled || Profiler::instance().enabled();
        spdlog::log(asked ? spdlog::level::info : spdlog::level::debug,
                    "[THREADS] {} ticks: avg live {:.1f}, avg resumed "
                    "{:.1f}/tick, avg lua_resume {:.0f}us/tick",
                    n,
                    static_cast<double>(profile.live_sum) / n,
                    static_cast<double>(profile.resumed_sum) / n,
                    static_cast<double>(profile.lua_us_sum) / n);
        if (profile.source_enabled) {
            std::vector<std::pair<u64, std::pair<u64, std::string>>> ranked;
            ranked.reserve(profile.sources.size());
            for (const auto& [src, b] : profile.sources)
                ranked.emplace_back(b.total_us, std::make_pair(b.calls, src));
            std::sort(ranked.rbegin(), ranked.rend());
            const size_t top = std::min<size_t>(ranked.size(), 10);
            spdlog::info("[THREADS] top {} resume-cost sources by us:", top);
            for (size_t k = 0; k < top; ++k)
                spdlog::info("[THREADS]   {:>8}us  {:>6} calls  {}",
                             ranked[k].first, ranked[k].second.first,
                             ranked[k].second.second);
        }
        profile.window_ticks = 0;
        profile.live_sum = 0;
        profile.resumed_sum = 0;
        profile.lua_us_sum = 0;
        if (profile.source_enabled) profile.sources.clear();
    }
}

std::vector<std::pair<int, int>> ThreadManager::captured_manager_unit_pairs() const {
    std::vector<std::pair<int, int>> out;
    auto tally = [&](const ThreadEntry& t) {
        if (!t.dead && t.captured_ref >= 0 && t.captured_unit_ref >= 0)
            out.push_back({t.captured_ref, t.captured_unit_ref});
    };
    for (const auto& t : threads_) tally(t);
    for (const auto& t : pending_threads_) tally(t);
    return out;
}

std::vector<ThreadSyncSnapshot> ThreadManager::sync_snapshot() const {
    std::vector<ThreadSyncSnapshot> out;
    auto add = [&](const ThreadEntry& t) {
        out.push_back(
            {t.coroutine, t.id, t.wait_until_tick, t.dead, t.resumes, t.source});
    };
    for (const auto& t : threads_) add(t);
    for (const auto& t : pending_threads_) add(t);
    std::sort(out.begin(), out.end(),
              [](const auto& a, const auto& b) { return a.id < b.id; });
    return out;
}

std::vector<int> ThreadManager::captured_manager_refs() const {
    std::vector<int> out;
    for (const auto& t : threads_)
        if (!t.dead && t.captured_ref >= 0) out.push_back(t.captured_ref);
    for (const auto& t : pending_threads_)
        if (!t.dead && t.captured_ref >= 0) out.push_back(t.captured_ref);
    return out;
}

std::vector<std::string> ThreadManager::thread_resume_sources(size_t top_n) const {
    struct Agg { size_t live = 0; u64 resumes = 0; i32 max_wait = -1; };
    std::map<std::string, Agg> hist;
    auto tally = [&](const ThreadEntry& t) {
        if (t.dead) return;
        auto& e = hist[t.source.empty() ? "<unknown>" : t.source];
        e.live++;
        e.resumes += t.resumes;
        e.max_wait = std::max(e.max_wait, t.wait_until_tick);
    };
    for (const auto& t : threads_) tally(t);
    for (const auto& t : pending_threads_) tally(t);
    // By how many there are, not by how often they ran.
    std::vector<std::pair<size_t, std::string>> v;
    v.reserve(hist.size());
    for (auto& [src, e] : hist)
        v.push_back({e.live, fmt::format("{} live={} resumes={} maxWait={}",
                                         src, e.live, e.resumes, e.max_wait)});
    std::sort(v.rbegin(), v.rend());
    std::vector<std::string> out;
    for (size_t i = 0; i < v.size() && i < top_n; i++) out.push_back(v[i].second);
    return out;
}

std::vector<std::string> ThreadManager::live_thread_sources(size_t top_n) const {
    std::map<std::string, size_t> hist;
    for (const auto& t : threads_)
        if (!t.dead) hist[t.source.empty() ? "<unknown>" : t.source]++;
    for (const auto& t : pending_threads_)
        if (!t.dead) hist[t.source.empty() ? "<unknown>" : t.source]++;
    std::vector<std::pair<size_t, std::string>> v;
    v.reserve(hist.size());
    for (auto& [src, n] : hist) v.push_back({n, src});
    std::sort(v.rbegin(), v.rend());
    std::vector<std::string> out;
    for (size_t i = 0; i < v.size() && i < top_n; i++)
        out.push_back(std::to_string(v[i].first) + " " + v[i].second);
    return out;
}

size_t ThreadManager::active_count() const {
    size_t count = 0;
    for (const auto& t : threads_) {
        if (!t.dead)
            count++;
    }
    return count;
}

bool ThreadManager::suspend_current(lua_State* co) {
    if (!running_ || running_->coroutine != co) return false;
    running_->suspended = true;
    return true;
}

bool ThreadManager::resume_thread(lua_State* co) {
    for (size_t i = 0; i < threads_.size(); ++i) {
        ThreadEntry& t = threads_[i];
        if (t.coroutine != co || t.dead) continue;
        if (t.parked) return true;
        t.wait_until_tick = 0;
        if (t.suspended) rouse(i);
        return true;
    }
    // Forked during this pass and not run yet: it has no wait to end.
    for (const auto& t : pending_threads_)
        if (t.coroutine == co && !t.dead) return true;
    return false;
}

void ThreadManager::wake_thread(int handle) {
    for (size_t i = 0; i < threads_.size(); ++i) {
        const ThreadEntry& t = threads_[i];
        if (t.id != static_cast<u32>(handle) || t.dead) continue;
        if (t.parked) rouse(i);
        return;
    }
}

void ThreadManager::rouse(size_t index) {
    ThreadEntry t = std::move(threads_[index]);
    t.suspended = t.parked = false;
    t.wait_until_tick = 0;
    if (!resuming_) {
        threads_.erase(threads_.begin() + static_cast<std::ptrdiff_t>(index));
        threads_.push_back(std::move(t));
        return;
    }
    // An empty slot stays, because resume_all walks by index.
    threads_[index] = ThreadEntry{};
    threads_[index].dead = true;
    pending_threads_.push_back(std::move(t));
}

void ThreadManager::cleanup_dead_threads() {
    // In one walk, or each death would move everything behind it.
    const auto release = [this](int& ref) {
        if (ref >= 0) luaL_unref(L_, LUA_REGISTRYINDEX, ref);
        ref = -2; // LUA_NOREF
    };
    size_t kept = 0;
    for (size_t i = 0; i < threads_.size(); ++i) {
        ThreadEntry& t = threads_[i];
        if (!t.dead) {
            if (kept != i) threads_[kept] = std::move(t);
            ++kept;
            continue;
        }
        release(t.lua_ref);
        release(t.wrapper_ref);
        release(t.captured_ref);
        release(t.captured_unit_ref);
    }
    threads_.erase(threads_.begin() + static_cast<std::ptrdiff_t>(kept), threads_.end());
}

} // namespace osc::sim
