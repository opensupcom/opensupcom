#pragma once

#include "core/types.hpp"

#include <vector>

struct lua_State;

namespace osc::sim {
class Unit;
class SimState;
struct BuildQueueEntry;
}

namespace osc::lua {

/// Which unit the production panel shows. The queue itself is Unit::display_build_queue().
class FactoryQueueDisplay {
public:
    void set_current(lua_State* L, sim::Unit* factory);
    void peek(lua_State* L, sim::Unit* factory);
    void clear() { current_factory_id_ = 0; }
    u32 current_factory_id() const { return current_factory_id_; }

private:
    u32 current_factory_id_ = 0;
    static void push_queue_table(lua_State* L, sim::Unit* factory);
};

/// Calls gamemain.OnQueueChanged(queue) when the queue on show has changed since the last time;
/// otherwise the icons would stay as they were at the click. Pass the same `cached_fid` and
/// `cached_rows` every frame. True if it was called.
bool dispatch_queue_changed(lua_State* uiL, sim::SimState& sim,
                            FactoryQueueDisplay& fq, u32& cached_fid,
                            std::vector<sim::BuildQueueEntry>& cached_rows);

} // namespace osc::lua
