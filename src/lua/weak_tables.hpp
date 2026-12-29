#pragma once
/// What is alive must not drop out of the scripts' weak tables. FAF keeps units, props, decals
/// and manipulators in tables with weak values, and the collector takes out what nobody holds.
/// In retail every engine object holds its script table; here that is a reference of our own
/// for each kind, and forgetting one changes what the scripts decide, by the size of the heap.
#include <map>
#include <string>
#include <vector>

struct lua_State;

namespace osc::lua {

struct WeakTableCheck {
    unsigned tables = 0;                    ///< with weak values and something of the engine in them
    std::map<std::string, unsigned> living; ///< handles of engine objects that are alive, by kind
    unsigned dead = 0;                      ///< handles of those that are not any more
    unsigned dead_gone = 0;                 ///< of these, how many the collection took out
    std::vector<std::string> lost;          ///< living ones that it took out: there must be none
};

/// Look into every table with weak values, collect all garbage, and look again. The walk is
/// over the collector's own list and holds nothing itself.
WeakTableCheck collect_and_check_weak_tables(lua_State* L);

/// The same with a line in the log: an error for each living one that is gone. Which dead
/// ones went, and out of what, at log level debug.
void log_weak_table_check(lua_State* L, unsigned tick);

} // namespace osc::lua
