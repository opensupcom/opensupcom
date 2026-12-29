#pragma once

// Measures Lua calls by a hook on every call and return, without what a function's own calls
// take. The hook costs time, so trust the order and not the numbers. For diagnosis only.

#include <cstddef>
#include <string>
#include <vector>

struct lua_State;

namespace osc::lua {

struct ProfileEntry {
    std::string name;
    long long   calls = 0;
    double      self_ms = 0.0;
    double      total_ms = 0.0;
};

// One at a time on a state. Replaces any other hook.
void hook_profiler_start(lua_State* L);

// By own time, the largest first.
std::vector<ProfileEntry> hook_profiler_stop(lua_State* L);

// Logs the first `top`; `label` stands before each line.
void hook_profiler_report(lua_State* L, const char* label, std::size_t top = 15);

// Asked before a coroutine is hooked.
bool hook_profiler_is_active(lua_State* main_state);

// A hook belongs to one state, and a coroutine is a state, so each has to be hooked for itself.
// Its times go into the totals of `main_state`. Does nothing if nobody measures.
void hook_profiler_attach_thread(lua_State* co, lua_State* main_state);

// Looks once in `every` instructions which functions are running, so it can stay on for a whole
// match. It sees all threads, but not what the bindings themselves cost.
void sampler_start(int every);
// A coroutine is a state of its own. Does nothing before sampler_start.
void sampler_attach(lua_State* L);
// Since the last report: samples in the function itself, and in it or what it called.
void sampler_report(std::size_t top);

// The name a binding was registered under, by its pointer. Lua itself often cannot name a C
// function that is being called.
void note_cfunction_name(int (*fn)(lua_State*), const char* name);

} // namespace osc::lua
